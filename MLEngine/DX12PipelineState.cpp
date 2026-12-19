#include "DX12PipelineState.h"
#include "PipelineState.h"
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



	}

	FPipelineStateCache& FPipelineStateCache::Get()
	{
		static FPipelineStateCache Instance;
		return Instance;
	}

	CPipelineState* FPipelineStateCache::GetOrCreate(const FGraphicsPipelineStateInitializer& Init, const FCreateFunc& Create)
	{
		const uint64 Key = Init.GetHash();
		{
			std::lock_guard<std::mutex> Lock(mLock);
			auto Range = mBuckets.equal_range(Key);
			for (auto It = Range.first; It != Range.second; ++It)
			{
				if (It->second.Init == Init) return It->second.PSO;
			}
		}

		// Build outside the lock; compiling a PSO touches the device and can be slow.
		CPipelineState* PSO = Create(Init);
		if (nullptr == PSO) return nullptr;

		{
			std::lock_guard<std::mutex> Lock(mLock);
			auto Range = mBuckets.equal_range(Key);
			for (auto It = Range.first; It != Range.second; ++It)
			{
				if (It->second.Init == Init)
				{
					SafeDelete(PSO);   // lost the race; keep the winner's copy
					return It->second.PSO;
				}
			}
			FEntry Entry;
			Entry.Init = Init;
			Entry.PSO = PSO;
			mBuckets.emplace(Key, Entry);
		}
		return PSO;
	}

	void FPipelineStateCache::ReleaseAll()
	{
		std::unordered_multimap<uint64, FEntry> Temp;
		{
			std::lock_guard<std::mutex> Lock(mLock);
			std::swap(Temp, mBuckets);
		}
		for (auto& Pair : Temp)
		{
			SafeDelete(Pair.second.PSO);
		}
	}

	size_t FPipelineStateCache::NumPSOs() const
	{
		std::lock_guard<std::mutex> Lock(mLock);
		return mBuckets.size();
	}

	bool FGraphicsPipelineStateInitializer::operator==(const FGraphicsPipelineStateInitializer& Other) const
	{
		return VS == Other.VS && PS == Other.PS
			&& SameInputLayout(InputLayout, Other.InputLayout)
			&& RootSigDesc == Other.RootSigDesc
			&& FillMode == Other.FillMode && CullMode == Other.CullMode
			&& BlendMode == Other.BlendMode && Pass == Other.Pass
			&& DepthStencilFormat == Other.DepthStencilFormat
			&& RenderTargetFormat == Other.RenderTargetFormat
			&& TopologyType == Other.TopologyType && SampleCount == Other.SampleCount;
	}

	uint64 HashInputLayout(const std::vector<D3D12_INPUT_ELEMENT_DESC>& Layout)
	{
		uint64 Hash = 0xcbf29ce484222325ull;
		auto MixBytes = [&Hash](const void* Data, size_t Size)
			{
				const uint8* Bytes = reinterpret_cast<const uint8*>(Data);
				for (size_t i = 0; i < Size; ++i)
				{
					Hash ^= Bytes[i];
					Hash *= 0x100000001b3ull;
				}
			};
		for (const D3D12_INPUT_ELEMENT_DESC& E : Layout)
		{
			MixBytes(E.SemanticName, strlen(E.SemanticName));
			MixBytes(&E.SemanticIndex, sizeof(E.SemanticIndex));
			MixBytes(&E.Format, sizeof(E.Format));
			MixBytes(&E.InputSlot, sizeof(E.InputSlot));
			MixBytes(&E.AlignedByteOffset, sizeof(E.AlignedByteOffset));
			MixBytes(&E.InputSlotClass, sizeof(E.InputSlotClass));
			MixBytes(&E.InstanceDataStepRate, sizeof(E.InstanceDataStepRate));
		}
		return Hash;
	}

	uint64 FGraphicsPipelineStateInitializer::GetHash() const
	{
		uint64 Key = 0xcbf29ce484222325ull;
		Key = CombineHash64(Key, reinterpret_cast<uint64>(VS));
		Key = CombineHash64(Key, reinterpret_cast<uint64>(PS));
		Key = CombineHash64(Key, HashInputLayout(InputLayout));
		Key = CombineHash64(Key, static_cast<uint64>(FillMode));
		Key = CombineHash64(Key, static_cast<uint64>(CullMode));
		Key = CombineHash64(Key, static_cast<uint64>(BlendMode));
		Key = CombineHash64(Key, static_cast<uint64>(Pass));
		Key = CombineHash64(Key, static_cast<uint64>(DepthStencilFormat));
		Key = CombineHash64(Key, static_cast<uint64>(RenderTargetFormat));
		Key = CombineHash64(Key, static_cast<uint64>(TopologyType));
		Key = CombineHash64(Key, static_cast<uint64>(SampleCount));

		// Root signature binding layout (fields mirrored from FRootSignatureCache::Hash).
		const FRootSignatureDesc& R = RootSigDesc;
		Key = CombineHash64(Key, R.PrimitiveCBCount);
		Key = CombineHash64(Key, R.LightingCount);
		Key = CombineHash64(Key, R.SRVDescriptorCount);
		Key = CombineHash64(Key, R.SamplerDescriptorCount);
		Key = CombineHash64(Key, R.StaticSamplerCount);
		for (UINT i = 0; i < R.StaticSamplerCount && i < FRootSignatureDesc::MaxStaticSamplers; ++i)
		{
			const D3D12_STATIC_SAMPLER_DESC& S = R.StaticSamplers[i];
			Key = CombineHash64(Key, static_cast<uint64>(S.Filter));
			Key = CombineHash64(Key, static_cast<uint64>(S.AddressU));
			Key = CombineHash64(Key, static_cast<uint64>(S.AddressV));
			Key = CombineHash64(Key, static_cast<uint64>(S.AddressW));
			Key = CombineHash64(Key, static_cast<uint64>(S.ShaderRegister));
			Key = CombineHash64(Key, static_cast<uint64>(S.MaxAnisotropy));
		}
		return Key;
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
		Key = Combine(Key, Desc.PrimitiveCBCount);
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

	bool CDX12PipelineState::Create(const FGraphicsPipelineStateInitializer& Init)
	{
		Release();

		CDX12RHIDevice* pRHIDevice = GEngine->GetPlugs<CGraphicPlug>()->GetDevice();
		ID3D12Device* pDevice = pRHIDevice ? pRHIDevice->GetDevice() : nullptr;
		if (nullptr == pDevice || nullptr == Init.VS || nullptr == Init.PS)
		{
			return false;
		}

		// Root signature comes from the cache, keyed by its binding-layout descriptor.
		const FRootSignatureCache::FCachedRootSignature& Cached = FRootSignatureCache::Get().GetOrCreate(pDevice, Init.RootSigDesc);
		mpRootSignature = Cached.pSignature;
		mRootSlots = Cached.Slots;
		assert(nullptr != mpRootSignature && "PSO has no root signature");

		D3D12_GRAPHICS_PIPELINE_STATE_DESC PSODesc = {};
		PSODesc.pRootSignature = mpRootSignature;
		PSODesc.VS = Init.VS->GetShaderByteCode();
		PSODesc.PS = Init.PS->GetShaderByteCode();
		PSODesc.InputLayout = { Init.InputLayout.data(), (UINT)Init.InputLayout.size() };

		PSODesc.RasterizerState.FillMode = Init.FillMode;
		PSODesc.RasterizerState.CullMode = Init.CullMode;
		PSODesc.RasterizerState.FrontCounterClockwise = TRUE;
		PSODesc.RasterizerState.DepthClipEnable = TRUE;

		PSODesc.DepthStencilState.DepthEnable = TRUE;
		PSODesc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
		ApplyBlendMode(PSODesc.BlendState, PSODesc.DepthStencilState, Init.BlendMode);

		if (EMeshPass::SkyPass == Init.Pass)
		{
			PSODesc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
			PSODesc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
		}

		PSODesc.SampleMask = UINT_MAX;
		PSODesc.PrimitiveTopologyType = Init.TopologyType;
		PSODesc.NumRenderTargets = 1;
		PSODesc.RTVFormats[0] = Init.RenderTargetFormat;
		PSODesc.DSVFormat = Init.DepthStencilFormat;
		PSODesc.SampleDesc.Count = Init.SampleCount;

		return SUCCEEDED(pDevice->CreateGraphicsPipelineState(&PSODesc, IID_PPV_ARGS(&mpPipelineState)));
	}


	void CDX12PipelineState::Release()
	{
		SafeRelease(mpPipelineState);
		// mpRootSignature is owned by FRootSignatureCache (shared across every PSO with
		// the same binding layout), so it is NOT freed here.
		mpRootSignature = nullptr;
	}
}
