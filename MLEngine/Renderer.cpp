#include "Renderer.h"
#include "MLEngine.h"
#include "TimerClock.h"
#include "GraphicPlug.h"
#include "World.h"
#include "MeshBatch.h"
#include "MathLib.h"
#include "Material.h"
#include "MaterialMgr.h"
#include "RHIResources.h"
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
#include "DX12PipelineState.h"
#include "DeferredDestroyQueue.h"
#include "RHICommandList.h"
#include "RHIDevice.h"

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

	}

	bool CRenderer::Initialise()
	{
		mFrameConstants = mpGraphicPlug->GetDevice()->GetConstantRing();
		return mFrameConstants != nullptr;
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
		mpGraphicPlug->GetDevice()->BeginDraw();
		return true;
	}

	void CRenderer::_Flush()
	{
		CRHIDevice* Device = mpGraphicPlug->GetDevice();
		const uint64 CompletedFence = Device->GetCompletedFrameFenceValue();
		CFenceDeferredDestroyQueue::Get().Flush(CompletedFence);

		FRHIConstantAllocation LightCB = mFrameConstants->Alloc( sizeof(FLightFrameConstants), Device->GetPendingFrameFenceValue());
		if (!LightCB.IsValid())
		{
			return;
		}
		memcpy(LightCB.CpuData, &FrameLights, sizeof(FLightFrameConstants));

		const std::vector<FSceneView>& Views = mViewFamily.GetViews();
		if (Views.empty())
		{
			return;
		}
		const FSceneView& SceneView = Views[0];
		const FViewMatrices& ViewMatrices = SceneView.ViewMatrices;
		const bool bWireframe = mViewFamily.IsWireframe();
		CRHICommandList* CmdList = Device->GetCommandList();
		const FRHIGpuAddress LightCBAddress = LightCB.GpuAddress;
		_DrawBatches(CmdList, Device, ViewMatrices, mOpaqueBatches, bWireframe, LightCBAddress, EMeshPass::BasePass);
		_DrawBatches(CmdList, Device, ViewMatrices, mSkyBatches, bWireframe, LightCBAddress, EMeshPass::SkyPass);
		_DrawBatches(CmdList, Device, ViewMatrices, mTranslucentBatches, bWireframe, LightCBAddress, EMeshPass::Translucent);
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

	void CRenderer::_DrawBatches(CRHICommandList* CmdList, CRHIDevice* pRHIDevice,
		const FViewMatrices& ViewMatrices, const std::vector<FMeshBatch>& Batches, bool bWireframe,
		FRHIGpuAddress  LightCBAddress, EMeshPass Pass)
	{
		for (const FMeshBatch& Batch : Batches)
		{
			if (nullptr == Batch.LOD || nullptr == Batch.LOD->IndexBuffer
				|| nullptr == Batch.VertexFactory || nullptr == Batch.Material)
			{
				continue;
			}

			CRHIGraphicsPipelineState* PSO = Batch.Material->GetPipelineState(
				Batch.VertexFactory, bWireframe, Batch.Material->getCullMode(), Pass);
			if (nullptr == PSO)
			{
				continue;
			}
			if (Batch.Material->UsesBaseColorTexture() && !Batch.Material->HasBaseColorTexture())
			{
				continue;
			}

			const std::vector<FRHIVertexBufferView>& VBViews = Batch.VertexFactory->mCachedVerticesViews;
			if (VBViews.empty())
			{
				continue;
			}
			const FRHIIndexBufferView IBView = Batch.LOD->IndexBuffer->GetRHIIndexBufferView();

			CmdList->SetVertexBuffers(0, static_cast<uint32>(VBViews.size()), VBViews.data());
			CmdList->SetIndexBuffer(IBView);
			CmdList->SetPipelineState(PSO);   // 内部做 PSO/RS/topology cache

			const FRHIBindingSlots& Slots = PSO->GetBindingSlots();
			if (Slots.HasPrimitiveCB())
			{
				const FRHIConstantAllocation PerDraw = mFrameConstants->Alloc(sizeof(FPerDrawConstants), pRHIDevice->GetPendingFrameFenceValue());

				if (!PerDraw.IsValid())
				{
					continue;
				}
				FPerDrawConstants* Data = static_cast<FPerDrawConstants*>(PerDraw.CpuData);
				Data->MVP = Batch.WorldMatrix * ViewMatrices.ViewProjMatrix;
				Data->World = Batch.WorldMatrix;
				CmdList->SetConstantBuffer(Slots.PrimitiveCB, PerDraw.GpuAddress);
			}
			if (Slots.HasLightCB())
			{
				CmdList->SetConstantBuffer(Slots.LightCB, LightCBAddress);
			}
			if (Slots.HasSRVTable() && Batch.Material->HasBaseColorTexture())
			{
				const FRHIShaderResourceRef SRV =
					Batch.Material->GetBaseColorTexture()->GetRHITexture()->GetRHIShaderResource();
				if (!CmdList->SetShaderResource(Slots.SRVTable, SRV))  // bool 版本
				{
					continue;
				}
			}
			CmdList->DrawIndexed(Batch.Element.NumIndices, Batch.Element.FirstIndex, Batch.Element.BaseVertex);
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
