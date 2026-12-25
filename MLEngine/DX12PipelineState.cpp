#include "DX12PipelineState.h"
#include "Shader.h"
#include "DX12Shader.h"
#include "DX12Device.h"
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
			UINT32 NumParams = 0;

			// [0] MVP (or other) as 32-bit root constants bound to b0 (all shader stages).
			if (Desc.PrimitiveCBCount > 0)
			{
				OutSlots.PrimitiveCB = NumParams;
				D3D12_ROOT_PARAMETER& PrimParam = Params[NumParams++];
				PrimParam.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
				PrimParam.ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;
				PrimParam.Descriptor.ShaderRegister = 0;  // b0
				PrimParam.Descriptor.RegisterSpace = 0;
			}
			if (Desc.LightingCount > 0)
			{
				OutSlots.LightCB = NumParams;  
				D3D12_ROOT_PARAMETER& LightParam = Params[NumParams++];
				LightParam.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
				LightParam.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
				LightParam.Descriptor.ShaderRegister = 1;  // b1
				LightParam.Descriptor.RegisterSpace = 0;
			}
			if (Desc.SRVDescriptorCount > 0)
			{
				// [1] One SRV descriptor table covering t0..t(N-1), pixel-visible. N contiguous
				// SRVs let the shader bind Texture2D gTex[N] : register(t0) (or register(t0..t7)).
				D3D12_DESCRIPTOR_RANGE SRVRange = {};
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
				D3D12_DESCRIPTOR_RANGE SamplerRange = {};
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

		// CULL_MODE (DeviceHeader.h) -> D3D12_CULL_MODE (d3d12.h): both NONE=1/FRONT=2/BACK=3.
		// Map by symbol rather than static_cast so the two enums stay decoupled if either changes.
		D3D12_CULL_MODE ToD3D12CullMode(CULL_MODE InMode)
		{
			switch (InMode)
			{
			case CULL_MODE_FRONT:
				return D3D12_CULL_MODE_FRONT;
			case CULL_MODE_BACK:
				return D3D12_CULL_MODE_BACK;
			case CULL_MODE_NONE:
				return D3D12_CULL_MODE_NONE;
			}
			return D3D12_CULL_MODE_NONE;
		}

		bool SameInputLayout(const std::vector<D3D12_INPUT_ELEMENT_DESC>& A, const std::vector<D3D12_INPUT_ELEMENT_DESC>& B)
		{
			if (A.size() != B.size()) return false;
			for (size_t i = 0; i < A.size(); ++i)
			{
				const D3D12_INPUT_ELEMENT_DESC& a = A[i];
				const D3D12_INPUT_ELEMENT_DESC& b = B[i];
				if (0 != strcmp(a.SemanticName, b.SemanticName)) return false;
				if (a.SemanticIndex != b.SemanticIndex || a.Format != b.Format ||
					a.InputSlot != b.InputSlot || a.AlignedByteOffset != b.AlignedByteOffset ||
					a.InputSlotClass != b.InputSlotClass || a.InstanceDataStepRate != b.InstanceDataStepRate)
				{
					return false;
				}
			}
			return true;
		}

		inline uint64 CombineHash64(uint64 Seed, uint64 Val)
		{
			return Seed ^ (Val + 0x9E3779B97F4A7C15ULL + (Seed << 6) + (Seed >> 2));
		}

		D3D12_FILTER ToD3D12Filter(EFilter F)
		{
			switch (F)
			{
			case EFilter::Point:       return D3D12_FILTER_MIN_MAG_MIP_POINT;
			case EFilter::Anisotropic: return D3D12_FILTER_ANISOTROPIC;
			case EFilter::Linear:
			default:                   return D3D12_FILTER_MIN_MAG_MIP_LINEAR;
			}
		}

		D3D12_TEXTURE_ADDRESS_MODE ToD3D12Address(ETextureAddressMode A)
		{
			switch (A)
			{
			case ETextureAddressMode::Clamp:  return D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
			case ETextureAddressMode::Mirror: return D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
			case ETextureAddressMode::Wrap:
			default:                          return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
			}
		}

		FRootSignatureDesc TranslateRootBinding(const FRHIRootBindingLayout& L)
		{
			FRootSignatureDesc D;
			D.PrimitiveCBCount = L.PrimitiveCBCount;
			D.LightingCount = L.LightingCount;
			D.SRVDescriptorCount = L.SRVDescriptorCount;
			D.SamplerDescriptorCount = L.SamplerDescriptorCount;
			D.StaticSamplerCount = L.StaticSamplerCount;
			for (uint32 i = 0; i < L.StaticSamplerCount && i < FRootSignatureDesc::MaxStaticSamplers; ++i)
			{
				const FRHIRootBindingLayout::FStaticSampler& S = L.StaticSamplers[i];
				D3D12_STATIC_SAMPLER_DESC& Sampler = D.StaticSamplers[i];
				Sampler.Filter = ToD3D12Filter(S.Filter);
				Sampler.AddressU = Sampler.AddressV = Sampler.AddressW = ToD3D12Address(S.AddressU);
				Sampler.MipLODBias = 0.0f;
				Sampler.MaxAnisotropy = S.MaxAnisotropy;
				Sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_LESS;
				Sampler.BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_BLACK;
				Sampler.MinLOD = 0.0f;
				Sampler.MaxLOD = D3D12_FLOAT32_MAX;
				Sampler.ShaderRegister = S.ShaderRegister;
				Sampler.RegisterSpace = 0;
				Sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
			}
			return D;
		}

		DXGI_FORMAT ToDXGIFormat(EPixelFormat F)
		{
			switch (F)
			{
			case EPixelFormat::R32_FLOAT:            return DXGI_FORMAT_R32_FLOAT;
			case EPixelFormat::R32G32_FLOAT:         return DXGI_FORMAT_R32G32_FLOAT;
			case EPixelFormat::R32G32B32_FLOAT:      return DXGI_FORMAT_R32G32B32_FLOAT;
			case EPixelFormat::R32G32B32A32_FLOAT:   return DXGI_FORMAT_R32G32B32A32_FLOAT;
			case EPixelFormat::R16G16B16A16_UNORM:   return DXGI_FORMAT_R16G16B16A16_UNORM;
			case EPixelFormat::R8G8B8A8_UNORM:       return DXGI_FORMAT_R8G8B8A8_UNORM;
			case EPixelFormat::D32_FLOAT:
			default:                                 return DXGI_FORMAT_D32_FLOAT;
			}
		}

		std::vector<D3D12_INPUT_ELEMENT_DESC> TranslateInputLayout(const std::vector<FVertexElement>& L)
		{
			std::vector<D3D12_INPUT_ELEMENT_DESC> Result;
			Result.reserve(L.size());
			for (const FVertexElement& E : L)
			{
				D3D12_INPUT_ELEMENT_DESC D = {};
				D.SemanticName = E.SemanticName;
				D.SemanticIndex = E.SemanticIndex;
				D.Format = ToDXGIFormat(E.Format);
				D.InputSlot = E.StreamIndex;
				D.AlignedByteOffset = E.Offset;
				D.InputSlotClass = E.bUseInstanceIndex
					? D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA : D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA;
				D.InstanceDataStepRate = E.bUseInstanceIndex ? 1u : 0u;
				Result.push_back(D);
			}
			return Result;
		}

	}

	CRHIGraphicsPipelineState* RHICreateGraphicsPipelineState(const FGraphicsPipelineStateInitializer& Init)
	{
		using FPSOType = FRHITraitInterface<CRHIGraphicsPipelineState>::Type;
		FPSOType* PSO = new FPSOType();
		if (!PSO->Create(Init))
		{
			delete PSO;
			return nullptr;
		}
		return PSO;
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

	uint64 FRootSignatureCache::Hash(const FRHIRootBindingLayout& Layout) const
	{
		return Layout.GetHash();
	}

	const FRootSignatureCache::FCachedRootSignature& FRootSignatureCache::GetOrCreate(ID3D12Device* pDevice, const FRHIRootBindingLayout& Layout)
	{
		const uint64 Key = Hash(Layout);
		{
			std::lock_guard<std::mutex> Lock(mLock);
			auto Range = mCache.equal_range(Key);
			for (auto It = Range.first; It != Range.second; ++It)
			{
				if (It->second.Layout == Layout)
				{
					return It->second;
				}
			}
		}

		FCachedRootSignature Entry;
		Entry.Layout = Layout;
		Entry.pSignature = BuildRootSignature(pDevice, TranslateRootBinding(Layout), Entry.Slots);
		if (nullptr == Entry.pSignature)
		{
			static const FCachedRootSignature Empty;
			return Empty;
		}

		std::lock_guard<std::mutex> Lock(mLock);
		auto Range = mCache.equal_range(Key);
		for (auto It = Range.first; It != Range.second; ++It)
		{
			if (It->second.Layout == Layout)
			{
				Entry.pSignature->Release();
				return It->second;
			}
		}
		auto It = mCache.emplace(Key, Entry);
		return It->second;
	}

	void FRootSignatureCache::ReleaseAll()
	{
		std::unordered_multimap<uint64, FCachedRootSignature> TempCache;
		{
			std::lock_guard<std::mutex> Lock(mLock);
			std::swap(TempCache, mCache);
		}
		for (auto& Pair : TempCache)
		{
			SafeRelease((Pair.second).pSignature);
		}
	}

	bool CDX12PipelineState::Create(const FGraphicsPipelineStateInitializer& Init)
	{
		Release();
		CDX12RHIDevice* pRHIDevice = GEngine->GetPlugs<CGraphicPlug>()->GetDX12Device();
		ID3D12Device* pDevice = pRHIDevice ? pRHIDevice->GetDevice() : nullptr;
		if (nullptr == pDevice || nullptr == Init.VS || nullptr == Init.PS) return false;

		const FRootSignatureCache::FCachedRootSignature& Cached = FRootSignatureCache::Get().GetOrCreate(pDevice, Init.RootBinding);
		mpRootSignature = Cached.pSignature;
		mRootSlots = Cached.Slots;
		assert(nullptr != mpRootSignature && "PSO has no root signature");

		const std::vector<D3D12_INPUT_ELEMENT_DESC> Layout = TranslateInputLayout(Init.InputLayout);

		D3D12_GRAPHICS_PIPELINE_STATE_DESC Desc = {};
		Desc.pRootSignature = mpRootSignature;
		Desc.VS = Init.VS->GetShaderByteCode();
		Desc.PS = Init.PS->GetShaderByteCode();
		Desc.InputLayout = { Layout.data(), (UINT)Layout.size() };
		Desc.RasterizerState.FillMode = (Init.FillMode == ERasterizerFillMode::Wireframe) ? D3D12_FILL_MODE_WIREFRAME : D3D12_FILL_MODE_SOLID;
		Desc.RasterizerState.CullMode = ToD3D12CullMode(Init.CullMode);  // move this helper here from Material.cpp
		Desc.RasterizerState.FrontCounterClockwise = TRUE;
		Desc.RasterizerState.DepthClipEnable = TRUE;
		Desc.DepthStencilState.DepthEnable = TRUE;
		Desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
		ApplyBlendMode(Desc.BlendState, Desc.DepthStencilState, Init.BlendMode);
		if (EMeshPass::SkyPass == Init.Pass)
		{
			Desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
			Desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
		}
		Desc.SampleMask = UINT_MAX;
		Desc.PrimitiveTopologyType = (Init.TopologyType == EPrimitiveTopologyType::Triangle)
									? D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE : D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
		Desc.NumRenderTargets = 1;
		Desc.RTVFormats[0] = ToDXGIFormat(Init.RenderTargetFormat);
		Desc.DSVFormat = ToDXGIFormat(Init.DepthStencilFormat);
		Desc.SampleDesc.Count = Init.SampleCount;
		return SUCCEEDED(pDevice->CreateGraphicsPipelineState(&Desc, IID_PPV_ARGS(&mpPipelineState)));
	}

	void CDX12PipelineState::Release()
	{
		SafeRelease(mpPipelineState);
		// mpRootSignature is owned by FRootSignatureCache (shared across every PSO with
		// the same binding layout), so it is NOT freed here.
		mpRootSignature = nullptr;
	}
}
