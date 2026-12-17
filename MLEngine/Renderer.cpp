#include "Renderer.h"
#include "MLEngine.h"
#include "TimerClock.h"
#include "GraphicPlug.h"
#include "Device.h"
#include "World.h"
#include "MeshBatch.h"
#include "MathLib.h"
#include "Material.h"
#include "MaterialMgr.h"
#include "PipelineState.h"
#include "VertexStreamFactory.h"
#include "RHIbuffer.h"
#include "StaticMeshResources.h"
#include "Texture2D.h"
#include "RHItexture.h"
#include "LightShader.h"
#include "SkyLightSceneProxy.h"
#include "LightSceneProxy.h"
#include "LightSceneInfo.h"
#include "MeshDrawSortKey.h"
#include "DynamicConstantRing.h"
#include "DX12Device.h"
#include "DeferredDestroyQueue.h"

namespace ML
{
	// 可见批次的初始预留容量，省掉最初几次 2 倍扩容。
	// 只有本文件的构造函数用到，故放在 cpp —— 头文件只描述类接口，
	// 不暴露这种实现细节（改它也只需重编这一个 TU）。
	// constexpr 在命名空间作用域隐含 const，具备内部链接，不会跨 TU 冲突。
	constexpr uint32 InitialBatchReserve = 256;


	struct FPerDrawConstants
	{
		FMatrix44 MVP;
		FMatrix44 World;
	};
	static_assert(sizeof(FPerDrawConstants) == 128, "two row-major mat4");

	// Draws a list of mesh batches that all belong to one pass (opaque or
	// translucent). UE: the output of one FMeshPassProcessor. The PSO / root
	// signature switch is amortised - it only re-binds when the Material (and thus
	// its PSO) actually changes between consecutive batches.

	CRenderer::CRenderer(CGraphicPlug* plug)
	: mpGraphicPlug(plug)
	{
		// 一次性预留，之后每帧只 clear() 不再重新分配。
		mOpaqueBatches.reserve(InitialBatchReserve);
		mTranslucentBatches.reserve(InitialBatchReserve);
		mSkyBatches.reserve(InitialBatchReserve);
	}

	CRenderer::~CRenderer()
	{
		SafeDelete(mFrameConstants);
	}

	bool CRenderer::Initialise()
	{
		mFrameConstants = new CDynamicConstantRing();

		FrameLights.Ambient = { 0.15f, 0.15f, 0.2f, 0.0f };
		return mFrameConstants->Create(mpGraphicPlug->GetDevice(), 1u << 20);
	}

	void CRenderer::_Draw()
	{
		static CTimerClock time;
		while (GEngine->IsRun())
		{
			time.begin();
			_DrawSort();
			if (_Begin())
			{
				_Flush();
			}
			_End();
			//double costTime = time.getTimerSecond();
		}
		CFenceDeferredDestroyQueue::Get().FlushAndWait(GEngine->GetPlugs<CGraphicPlug>()->GetDevice());
	}

	bool CRenderer::_Begin()
	{
		mCurrentPSO = nullptr;
		mCurrentRS = nullptr;
		mpGraphicPlug->GetDevice()->BeginDraw();
		return true;
	}

	void CRenderer::_Flush()
	{
		//  Skip until the world finished loading (Parsing -> ... -> Ready).
		CWorld* pWorld = GEngine->GetWorld();
		if (nullptr == pWorld || !pWorld->IsReady())
		{
			return;
		}

		//mLightConstantsCB->UpdateData(&FrameLights, sizeof(FLightFrameConstants));

		//const D3D12_GPU_VIRTUAL_ADDRESS LightCBAddress = LightCB.GpuVA;
		const std::vector<FSceneView>& Views = mViewFamily.GetViews();
		if (Views.empty())
		{
			return;
		}


		CRHIDevice* pRHIDevice = mpGraphicPlug->GetDevice();
		// 帧首：非阻塞回收 ring 已完成区间 + 执行到期销毁（UE: 每帧 fence 确认后）
		const UINT64 CompletedFence = pRHIDevice->GetCompletedFrameFenceValue();
		CFenceDeferredDestroyQueue::Get().Flush(CompletedFence);

		CDynamicConstantRing::FAllocation LightCB = mFrameConstants->Alloc(
			sizeof(FLightFrameConstants), pRHIDevice->GetPendingFrameFenceValue());
		if (LightCB.CpuPtr)
		{
			memcpy(LightCB.CpuPtr, &FrameLights, sizeof(FLightFrameConstants));
		}
		else
		{
			return;
		}
	
		const FSceneView& SceneView = Views[0];
		const FViewMatrices& ViewMatrices = SceneView.ViewMatrices;
		const bool bWireframe = mViewFamily.IsWireframe();
		ID3D12GraphicsCommandList* pCmd = pRHIDevice->GetCommandList();
		const D3D12_GPU_VIRTUAL_ADDRESS LightCBAddress = LightCB.GpuVA;
		// Opaque first (writes depth), then translucent (sorted, no depth write).
		_DrawBatches(pCmd, pRHIDevice, ViewMatrices, mOpaqueBatches, bWireframe, LightCBAddress, EMeshPass::BasePass);
		_DrawBatches(pCmd, pRHIDevice, ViewMatrices, mSkyBatches, bWireframe, LightCBAddress, EMeshPass::SkyPass);
		_DrawBatches(pCmd, pRHIDevice, ViewMatrices, mTranslucentBatches, bWireframe, LightCBAddress, EMeshPass::Translucent);
	}

	void CRenderer::_DrawSort()
	{
		mViewFamily.ClearViews();
		mOpaqueBatches.clear();
		mTranslucentBatches.clear();
		mSkyBatches.clear();
		mSortedLights.SortedLights.clear();

		CWorld* pWorld = GEngine->GetWorld();
		if (nullptr == pWorld || !pWorld->IsReady())
		{
			return;
		}
		pWorld->CopyViewFamilyTo(mViewFamily);
		const std::vector<FSceneView>& Views = mViewFamily.GetViews();
		if (Views.empty())
		{
			return;
		}
		const FSceneView& SceneView = Views[0];
		const FViewMatrices& ViewMatrices = SceneView.ViewMatrices;

		//灯光相关的处理
		_GatherAndSortLights(pWorld->GetScene(), SceneView);
		_SetupLightShaderParameters(pWorld->GetScene());

		// 单视图 bring-up（UE: 每个视图独立跑一遍 InitViews → pass 链；
		// 多视图后这里改成 for each view，那时 CollectVisibleMeshes /
		// GatherAndSortLights 的 per-view 化正好接上）。

		//const Vec3F& Eye = ViewMatrices.ViewOrigin;   // 透明排序基准点不再是硬编码原点
		pWorld->CollectVisibleMeshes(SceneView, mSkyBatches, mOpaqueBatches, mTranslucentBatches);
		if (mOpaqueBatches.empty() && mTranslucentBatches.empty() && mSkyBatches.empty())
		{
			return;
		}

		std::sort(mOpaqueBatches.begin(), mOpaqueBatches.end(),
			[](const FMeshBatch& A, const FMeshBatch& B)
			{
				return CalculateBasePassMeshStaticSortKey(A) < CalculateBasePassMeshStaticSortKey(B);
			});
		std::sort(mSkyBatches.begin(), mSkyBatches.end(),
			[](const FMeshBatch& A, const FMeshBatch& B)
			{
				return CalculateMeshStaticSortKey(A) < CalculateMeshStaticSortKey(B);
			});
		std::sort(mTranslucentBatches.begin(), mTranslucentBatches.end(),
			[&ViewMatrices](const FMeshBatch& A, const FMeshBatch& B)
			{
				return CalculateTranslucentMeshStaticSortKey(A, ViewMatrices)
					< CalculateTranslucentMeshStaticSortKey(B, ViewMatrices);
			});
	}

	void CRenderer::_End()
	{
		mpGraphicPlug->GetDevice()->EndDraw();
	}

	void CRenderer::_DrawBatches(ID3D12GraphicsCommandList* pCmd, CRHIDevice* pRHIDevice,
		const FViewMatrices& ViewMatrices, const std::vector<FMeshBatch>& Batches, bool bWireframe,
		D3D12_GPU_VIRTUAL_ADDRESS LightCBAddress, EMeshPass Pass)
	{
		for (const FMeshBatch& Batch : Batches)
		{
			if (nullptr == Batch.LOD
				|| nullptr == Batch.LOD->IndexBuffer
				|| nullptr == Batch.VertexFactory
				|| nullptr == Batch.Material)
			{
				continue;
			}

			// The PSO depends on the mesh's vertex layout + blend mode, so it is
			// resolved per batch and built on first use.
			CPipelineState* PSO = Batch.Material->GetPipelineState(Batch.VertexFactory, bWireframe, Batch.Material->getCullMode(), Pass);
			if (nullptr == PSO)
			{
				continue;
			}

			// A material whose shaders sample the base-color texture but whose asset
			// is missing is skipped rather than drawn with an undefined descriptor.
			if (Batch.Material->UsesBaseColorTexture() && !Batch.Material->HasBaseColorTexture())
			{
				continue;
			}

			const std::vector<D3D12_VERTEX_BUFFER_VIEW>& VBViews = Batch.VertexFactory->mCachedVerticesViews;
			if (VBViews.empty())
			{
				continue;
			}
			const D3D12_INDEX_BUFFER_VIEW& IndexBufferView = Batch.LOD->IndexBuffer->GetIndexBufferView();
			// Geometry.
			pCmd->IASetVertexBuffers(0, (UINT)VBViews.size(), VBViews.data());
			pCmd->IASetIndexBuffer(&IndexBufferView);

			// Switch PSO / RootSignature (only when the material changes).
			if (PSO != mCurrentPSO)
			{
				mCurrentPSO = PSO;
				pCmd->SetPipelineState(PSO->GetPipelineState());
				pCmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
			}
			ID3D12RootSignature* RS = PSO->GetRootSignature();
			if (RS != mCurrentRS)
			{
				mCurrentRS = RS;
				pCmd->SetGraphicsRootSignature(mCurrentRS);
			}
			const FRootSignatureSlots& Slots = PSO->GetRootSlots();
			//FMatrix44 MVP = Batch.WorldMatrix * ViewMatrices.ViewProjMatrix;
			//pCmd->SetGraphicsRoot32BitConstants(Slots.MVP, 16, &MVP, 0);
			if (Slots.HasPrimitiveCB())
			{
				const CDynamicConstantRing::FAllocation PerDraw = mFrameConstants->Alloc(
					sizeof(FPerDrawConstants), pRHIDevice->GetPendingFrameFenceValue());
				if (!PerDraw.CpuPtr)
				{
					// ring 撞上本帧自己的票（单帧分配量超过容量）→ 跳过这一笔 draw。
					// 不能带着上一次绑定的 root CBV 继续画：那会用别的物体的 MVP
					// 渲染当前批次，表现为画面错乱/物体错位，且极难排查。
					continue;
				}
				FPerDrawConstants* Data = static_cast<FPerDrawConstants*>(PerDraw.CpuPtr);
				Data->MVP = Batch.WorldMatrix * ViewMatrices.ViewProjMatrix;
				Data->World = Batch.WorldMatrix;
				pCmd->SetGraphicsRootConstantBufferView(Slots.PrimitiveCB, PerDraw.GpuVA);
			}
			if (Slots.HasLightCB())
			{
				pCmd->SetGraphicsRootConstantBufferView(Slots.LightCB, LightCBAddress);
			}

			if (Slots.HasSRVTable() && Batch.Material->HasBaseColorTexture())
			{
				const D3D12_GPU_DESCRIPTOR_HANDLE OnlineSRV = pRHIDevice->StageSRV(
					Batch.Material->GetBaseColorTexture()->GetRHITexture()->GetSRVCPUHandle(),
					pRHIDevice->GetPendingFrameFenceValue());

				if (0 == OnlineSRV.ptr)
				{
					continue;   // online 槽满：跳过这笔，避免带着上一张表的 SRV 画错
				}
				ID3D12DescriptorHeap* Heaps[] = { pRHIDevice->GetOnlineSrvHeap() };
				pCmd->SetDescriptorHeaps(_countof(Heaps), Heaps);
				pCmd->SetGraphicsRootDescriptorTable(Slots.SRVTable, OnlineSRV);
			}
			pCmd->DrawIndexedInstanced(Batch.Element.NumIndices, 1, Batch.Element.FirstIndex, Batch.Element.BaseVertex, 0);
		}
	}

	void CRenderer::_GatherAndSortLights(CScene& Scene, const FSceneView& View)
	{
		Scene.GatherLightsForView(View, mSortedLights.SortedLights);
		std::sort(mSortedLights.SortedLights.begin(), mSortedLights.SortedLights.end(),
			[](const CLightSceneInfo* A, const CLightSceneInfo* B)
			{
				const bool bADir = (A && A->Proxy && ELightGPUType::Directional == A->Proxy->GetLightType());
				const bool bBDir = (B && B->Proxy && ELightGPUType::Directional == B->Proxy->GetLightType());
				if (bADir != bBDir)
				{
					return bADir;   // 方向光排最前（UE: 方向光优先独立处理）
				}
				const float BrightnessA = (A && A->Proxy) ? A->Proxy->GetBrightness() : 0.0f;
				const float BrightnessB = (B && B->Proxy) ? B->Proxy->GetBrightness() : 0.0f;
				return BrightnessA > BrightnessB;
			});
	}

	void CRenderer::_SetupLightShaderParameters(CScene& Scene)
	{
		const size_t NumCandidates = std::min<size_t>(mSortedLights.SortedLights.size(), MaxSceneLights);
		uint32 NumLights = 0;
		for (size_t i = 0; i < NumCandidates; ++i)
		{
			const CLightSceneInfo* Info = mSortedLights.SortedLights[i];
			Info->Proxy->PackGPULight(FrameLights.Lights[NumLights++]);
		}
		FrameLights.NumLightsPad.x = (float)NumLights;

		// UE: SkyLighting —— 环境光来自"当前生效的天空光"（FScene::SkyLight）。
		// 天空光还没接 SH/capture（IrradianceSH 为空），暂用其颜色兜底，
		// 无天空光时回落到固定常量。
		FrameLights.Ambient = { 0.15f, 0.15f, 0.2f, 0.0f };
		if (CSkyLightSceneProxy* SkyLight = Scene.GetSkyLight())
		{
			const Vec4F& EffectiveColor = SkyLight->GetEffectiveLightColor();
			FrameLights.Ambient = Vec4F(EffectiveColor.x, EffectiveColor.y, EffectiveColor.z, 0.0f);
		}
	}

}
