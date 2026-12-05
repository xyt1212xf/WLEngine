#include "DX12PipelineState.h"
#include "Shader.h"
#include "DX12Shader.h"
#include "Device.h"
#include "GraphicPlug.h"
#include "MLEngine.h"
#include "Material.h"   // EBlendMode (full definition, used by ApplyBlendMode)

namespace ML
{
	// Builds a root signature in C++ from a descriptor (UE: FRootSignatureDesc ->
		// FD3D12RootSignature). Root parameter order is fixed to match CRenderer's
		// binding calls: [0] MVP 32-bit constants (b0), [1] SRV table (t0),
		// [2] Sampler table (s0). The HLSL only declares register(b0/t0/s0); it never
		// embeds a root signature.
	namespace
	{
		ID3D12RootSignature* BuildRootSignature(ID3D12Device* pDevice, const FRootSignatureDesc& Desc, FRootSignatureSlots& OutSlots)
		{
			D3D12_ROOT_PARAMETER Params[5] = {};
			D3D12_DESCRIPTOR_RANGE SRVRange = {};
			D3D12_DESCRIPTOR_RANGE SamplerRange = {};
			UINT32 NumParams = 0;

			// [0] MVP (or other) as 32-bit root constants bound to b0 (all shader stages).
			if (Desc.RootConstantCount > 0)
			{
				OutSlots.MVP = NumParams;  
				D3D12_ROOT_PARAMETER& MVPParam = Params[NumParams++];
				MVPParam.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
				MVPParam.ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
				MVPParam.Constants.ShaderRegister = 0;  // b0
				MVPParam.Constants.RegisterSpace = 0;
				MVPParam.Constants.Num32BitValues = Desc.RootConstantCount;
			}
			if (Desc.WorldConstantCount > 0)
			{
				OutSlots.World = NumParams; 
				D3D12_ROOT_PARAMETER& WorldParam = Params[NumParams++];
				WorldParam.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
				WorldParam.ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
				WorldParam.Constants.ShaderRegister = 1;   // b1
				WorldParam.Constants.RegisterSpace = 0;
				WorldParam.Constants.Num32BitValues = Desc.WorldConstantCount;
			}
			if (Desc.LightingCount > 0)
			{
				OutSlots.LightCB = NumParams;  
				D3D12_ROOT_PARAMETER& LightParam = Params[NumParams++];
				LightParam.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
				LightParam.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
				LightParam.Descriptor.ShaderRegister = 2;  // b2
				LightParam.Descriptor.RegisterSpace = 0;
			}
			if (Desc.SRVDescriptorCount > 0)
			{
				// [1] One SRV descriptor table covering t0..t(N-1), pixel-visible. N contiguous
				// SRVs let the shader bind Texture2D gTex[N] : register(t0) (or register(t0..t7)).
				OutSlots.SRVTable = NumParams;  
				SRVRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
				SRVRange.NumDescriptors = Desc.SRVDescriptorCount;
				SRVRange.BaseShaderRegister = 0;  // t0
				SRVRange.RegisterSpace = 0;
				SRVRange.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

				D3D12_ROOT_PARAMETER& SRVParam = Params[NumParams++];
				SRVParam.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
				SRVParam.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
				SRVParam.DescriptorTable.NumDescriptorRanges = 1;
				SRVParam.DescriptorTable.pDescriptorRanges = &SRVRange;
			}

			if (Desc.SamplerDescriptorCount > 0)
			{
				OutSlots.SamplerTable = NumParams;		
				// [2] One sampler descriptor table covering s6..s(5+N), pixel-visible.
				SamplerRange.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
				SamplerRange.NumDescriptors = Desc.SamplerDescriptorCount;
				SamplerRange.BaseShaderRegister = FRootSignatureDesc::DynamicSamplerBaseRegister;  // s6（= MaxStaticSamplers，避开静态 s0..s5）
				SamplerRange.RegisterSpace = 0;
				SamplerRange.OffsetInDescriptorsFromTableStart = D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND;

				D3D12_ROOT_PARAMETER& SamplerParam = Params[NumParams++];
				SamplerParam.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
				SamplerParam.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
				SamplerParam.DescriptorTable.NumDescriptorRanges = 1;
				SamplerParam.DescriptorTable.pDescriptorRanges = &SamplerRange;
			}


			D3D12_STATIC_SAMPLER_DESC StaticSamplerArray[FRootSignatureDesc::MaxStaticSamplers] = {};
			for (UINT i = 0; i < Desc.StaticSamplerCount && i < FRootSignatureDesc::MaxStaticSamplers; ++i)
			{
				StaticSamplerArray[i] = Desc.StaticSamplers[i]; // 直接搬运(已在 Material 里填好)
			}

			D3D12_ROOT_SIGNATURE_DESC DescNative = {};
			DescNative.NumParameters = NumParams;
			DescNative.pParameters = Params;
			DescNative.NumStaticSamplers = Desc.StaticSamplerCount;
			DescNative.pStaticSamplers = (Desc.StaticSamplerCount > 0) ? StaticSamplerArray : nullptr;
			DescNative.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

			ID3DBlob* pBlob = nullptr;
			ID3DBlob* pError = nullptr;
			HRESULT hr = D3D12SerializeRootSignature(&DescNative, D3D_ROOT_SIGNATURE_VERSION_1, &pBlob, &pError);
			if (FAILED(hr))
			{
				if (pError)
				{
					OutputDebugStringA(static_cast<const char*>(pError->GetBufferPointer()));
					SafeRelease(pError);
				}
				return nullptr;
			}
			ID3D12RootSignature* pRootSig = nullptr;
			hr = pDevice->CreateRootSignature(0, pBlob->GetBufferPointer(), pBlob->GetBufferSize(), IID_PPV_ARGS(&pRootSig));
			SafeRelease(pBlob);
			return SUCCEEDED(hr) ? pRootSig : nullptr;
		}

		// UE: FBlendState / FDepthStencilState derived from UMaterial::BlendMode.
		// Opaque + Masked: no colour blend, write depth (masked still sorts & writes
		// depth with the opaque pass). Translucent / Additive / Modulate: blend with
		// the framebuffer and do NOT write depth - they are drawn after opaque,
		// back-to-front, by the renderer's translucent pass.
		void ApplyBlendMode(D3D12_BLEND_DESC& Blend, D3D12_DEPTH_STENCIL_DESC& Depth, EBlendMode Mode)
		{
			// Start from opaque defaults.
			Blend.RenderTarget[0].BlendEnable = FALSE;
			Blend.RenderTarget[0].SrcBlend = D3D12_BLEND_ONE;
			Blend.RenderTarget[0].DestBlend = D3D12_BLEND_ZERO;
			Blend.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
			Blend.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ONE;
			Blend.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_ZERO;
			Blend.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
			Blend.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
			Depth.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;

			switch (Mode)
			{
			case EBlendMode::BLEND_Translucent:
				Blend.RenderTarget[0].BlendEnable = TRUE;
				Blend.RenderTarget[0].SrcBlend = D3D12_BLEND_SRC_ALPHA;
				Blend.RenderTarget[0].DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
				Blend.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_SRC_ALPHA;
				Blend.RenderTarget[0].DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
				Depth.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
				break;
			case EBlendMode::BLEND_Additive:
				Blend.RenderTarget[0].BlendEnable = TRUE;
				Blend.RenderTarget[0].SrcBlend = D3D12_BLEND_ONE;
				Blend.RenderTarget[0].DestBlend = D3D12_BLEND_ONE;
				Depth.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
				break;
			case EBlendMode::BLEND_Modulate:
				Blend.RenderTarget[0].BlendEnable = TRUE;
				Blend.RenderTarget[0].SrcBlend = D3D12_BLEND_DEST_COLOR;
				Blend.RenderTarget[0].DestBlend = D3D12_BLEND_ZERO;
				Depth.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
				break;
			case EBlendMode::BLEND_Masked:
			case EBlendMode::BLEND_Opaque:
			default:
				break;  // opaque defaults already applied above
			}
		}
	}

	CDX12PipelineState::~CDX12PipelineState()
	{
		Release();
	}

	
	FRootSignatureCache& FRootSignatureCache::Get()
	{
		static FRootSignatureCache Instance;
		return Instance;
	}

	uint64 FRootSignatureCache::Hash(const FRootSignatureDesc& Desc) const
	{
		auto Combine = [](uint64 Seed, uint32 Val)
			{
				return Seed ^ (static_cast<uint64>(Val) + 0x9E3779B97F4A7C15ULL + (Seed << 6) + (Seed >> 2));
			};
		uint64 Key = 0;
		Key = Combine(Key, Desc.RootConstantCount);
		Key = Combine(Key, Desc.WorldConstantCount);
		Key = Combine(Key, Desc.LightingCount);
		Key = Combine(Key, Desc.SRVDescriptorCount);
		Key = Combine(Key, Desc.SamplerDescriptorCount);
		// 纳入静态采样器,避免不同组合串台
		Key = Combine(Key, Desc.StaticSamplerCount);
		for (UINT i = 0; i < Desc.StaticSamplerCount && i < FRootSignatureDesc::MaxStaticSamplers; ++i)
		{
			const D3D12_STATIC_SAMPLER_DESC& S = Desc.StaticSamplers[i];
			Key = Combine(Key, static_cast<uint32>(S.Filter));
			Key = Combine(Key, static_cast<uint32>(S.AddressU));
			Key = Combine(Key, static_cast<uint32>(S.AddressV));
			Key = Combine(Key, static_cast<uint32>(S.AddressW));
			Key = Combine(Key, S.ShaderRegister);
			Key = Combine(Key, S.MaxAnisotropy);
		}
		return Key;
	}

	const FRootSignatureCache::FCachedRootSignature& FRootSignatureCache::GetOrCreate(ID3D12Device* pDevice, const FRootSignatureDesc& Desc)
	{
		const uint64 Key = Hash(Desc);
		{
			std::lock_guard<std::mutex> Lock(mLock);
			auto It = mCache.find(Key);
			if (It != mCache.end())
			{
				return It->second;
			}
		}
		// Build outside the lock: serializing a root signature only touches the device.
		FCachedRootSignature Entry;
		Entry.pSignature = BuildRootSignature(pDevice, Desc, Entry.Slots);
		if (nullptr == Entry.pSignature)
		{
			static const FCachedRootSignature Empty;   // 失败哨兵
			return Empty;
		}
		std::lock_guard<std::mutex> Lock(mLock);
		// Another thread may have built the same descriptor while we were outside the lock.
		auto Emplaced = mCache.emplace(Key, Entry);
		if (!Emplaced.second)
		{
			Entry.pSignature->Release();               // lost the race; keep the winner's copy
			return Emplaced.first->second;
		}
		return Emplaced.first->second;
	}

	void FRootSignatureCache::ReleaseAll()
	{
		std::unordered_map<uint64, FCachedRootSignature>	TempCache;
		{
			std::lock_guard<std::mutex> Lock(mLock);
			std::swap(TempCache, mCache);
		}
		for (auto& Pair : TempCache)
		{
			SafeRelease((Pair.second).pSignature);
		}
	}

	bool CDX12PipelineState::Create(CShader* pVS, CShader* pPS,
									const std::vector<D3D12_INPUT_ELEMENT_DESC>& InputLayout,
									DXGI_FORMAT DepthFormat,
									const FRootSignatureDesc& RootSigDesc,
									bool bWireframe /*= false*/,
									EBlendMode InBlendMode /*= EBlendMode::BLEND_Opaque*/,
									EMeshPass InPass /*= EMeshPass::BasePass*/,
									bool bTwoSided /*= false*/)
	{
		Release();

		CDX12RHIDevice* pRHIDevice = GEngine->GetPlugs<CGraphicPlug>()->GetDevice();
		ID3D12Device* pDevice = pRHIDevice ? pRHIDevice->GetDevice() : nullptr;
		if (nullptr == pDevice || nullptr == pVS || nullptr == pPS)
		{
			return false;
		}

		// Root signature comes from the cache, keyed by its binding-layout descriptor.
		const FRootSignatureCache::FCachedRootSignature& Cached = FRootSignatureCache::Get().GetOrCreate(pDevice, RootSigDesc);

		mpRootSignature = Cached.pSignature;
		mRootSlots = Cached.Slots;
		assert(nullptr != mpRootSignature && "PSO has no root signature");
		HRESULT hr;
		D3D12_GRAPHICS_PIPELINE_STATE_DESC PSODesc = {};

		PSODesc.pRootSignature	= mpRootSignature;
		PSODesc.VS				= pVS->GetShaderByteCode();
		PSODesc.PS				= pPS->GetShaderByteCode();

		PSODesc.InputLayout = { InputLayout.data(), (UINT)InputLayout.size() };

		// UE: the fill mode is part of the PSO, driven by the view family's
		// EngineShowFlags.Wireframe (a draw-mode override, not a material property).
		PSODesc.RasterizerState.FillMode				= bWireframe ? D3D12_FILL_MODE_WIREFRAME : D3D12_FILL_MODE_SOLID;
		PSODesc.RasterizerState.CullMode				= bTwoSided ? D3D12_CULL_MODE_NONE : D3D12_CULL_MODE_BACK;
		PSODesc.RasterizerState.FrontCounterClockwise	= TRUE;
		PSODesc.RasterizerState.DepthClipEnable			= TRUE;

		PSODesc.DepthStencilState.DepthEnable		= TRUE;
		PSODesc.DepthStencilState.DepthFunc			= D3D12_COMPARISON_FUNC_LESS;
		// Blend factors + depth-write mask come from the material's BlendMode
		// (UE: UMaterial::BlendMode -> FBlendState / FDepthStencilState).
		ApplyBlendMode(PSODesc.BlendState, PSODesc.DepthStencilState, InBlendMode);

		if (EMeshPass::SkyPass == InPass)
		{
			PSODesc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
			PSODesc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
		}

		PSODesc.SampleMask				= UINT_MAX;
		PSODesc.PrimitiveTopologyType	= D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
		PSODesc.NumRenderTargets		= 1;
		PSODesc.RTVFormats[0]			= DXGI_FORMAT_R8G8B8A8_UNORM;
		PSODesc.DSVFormat				= DepthFormat;
		PSODesc.SampleDesc.Count		= 1;
		hr = pDevice->CreateGraphicsPipelineState(&PSODesc, IID_PPV_ARGS(&mpPipelineState));
		return SUCCEEDED(hr);
	}



	void CDX12PipelineState::Release()
	{
		SafeRelease(mpPipelineState);
		// mpRootSignature is owned by FRootSignatureCache (shared across every PSO with
		// the same binding layout), so it is NOT freed here.
		mpRootSignature = nullptr;
	}
}
