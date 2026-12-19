#pragma once
#include <d3d12.h>
#include <unordered_map>
#include <mutex>
#include "Common.h"
#include "Refcount.h"
#include "Material.h"   // EBlendMode (full definition). Material.h only forward-declares
					   // CPipelineState, so including it here does NOT create a cycle.

namespace ML
{
	// Describes a root signature's *binding layout* (UE: FRootSignatureDesc).
	// This is orthogonal to PSO raster/depth/blend state: it only says what the
	// shader interface can bind (root constants, SRV/sampler tables). Describing it
	// (instead of enumerating every variant) keeps the set of root signatures
	// open-ended without an ever-growing enum.
	struct FRootSignatureDesc
	{
		static constexpr UINT MaxStaticSamplers = 6;
		static constexpr UINT MaxDynamicSamplers = 4;
		static constexpr UINT DynamicSamplerBaseRegister = MaxStaticSamplers;

		uint32	PrimitiveCBCount        = 0;  // 32-bit root constants at b0 (e.g. 16 for a 4x4 MVP)
		uint32	SRVDescriptorCount      = 0;  // SRVs in ONE descriptor table (t0..tN-1), pixel-visible
		uint32	SamplerDescriptorCount  = 0;  // samplers in ONE descriptor table (s0..sN-1), pixel-visible
		uint32  StaticSamplerCount		= 0;
		uint32  LightingCount			= 0; 

		D3D12_STATIC_SAMPLER_DESC  StaticSamplers[MaxStaticSamplers] = {};

		bool operator==(const FRootSignatureDesc& Other) const
		{
			if (PrimitiveCBCount != Other.PrimitiveCBCount ||
				LightingCount != Other.LightingCount ||
				SRVDescriptorCount != Other.SRVDescriptorCount ||
				SamplerDescriptorCount != Other.SamplerDescriptorCount ||
				StaticSamplerCount != Other.StaticSamplerCount)
			{
				return false;
			}
			for (uint32 i = 0; i < StaticSamplerCount; ++i)
			{
				const D3D12_STATIC_SAMPLER_DESC& A = StaticSamplers[i];
				const D3D12_STATIC_SAMPLER_DESC& B = Other.StaticSamplers[i];
				if (A.Filter != B.Filter || A.AddressU != B.AddressU ||
					A.AddressV != B.AddressV || A.AddressW != B.AddressW ||
					A.ShaderRegister != B.ShaderRegister || A.MaxAnisotropy != B.MaxAnisotropy)
				{
					return false;
				}
			}
			return true;
		}
	};
	struct FRootSignatureSlots
	{
		static constexpr UINT32 Invalid = 0xFFFFFFFFu;

		UINT32 PrimitiveCB = Invalid;   // b0 root constants
		UINT32 LightCB = Invalid;   // b1 root CBV（ring slice VA）
		UINT32 SRVTable = Invalid;   // t0..t(N-1) 表
		UINT32 SamplerTable = Invalid;   // s6..s(N-1) 表（静态采样器占 s0~s5）

		bool HasPrimitiveCB()    const { return Invalid != PrimitiveCB; }
		bool HasLightCB()  const { return Invalid != LightCB; }
		bool HasSRVTable() const { return Invalid != SRVTable; }
		bool HasSampler()  const { return Invalid != SamplerTable; }
	};
	// UE: FRootSignatureCache / FD3D12RootSignatureManager. Maps a descriptor to a
	// compiled ID3D12RootSignature so identical binding layouts share ONE root
	// signature instead of recompiling/duplicating it per PSO.
	class FRootSignatureCache
	{
	public:
		static FRootSignatureCache& Get();
		struct FCachedRootSignature
		{
			ID3D12RootSignature* pSignature = nullptr;
			FRootSignatureSlots		Slots;
		};
		// Returns a root signature matching Desc, creating + caching it on first use.
		const FCachedRootSignature& GetOrCreate(ID3D12Device* pDevice, const FRootSignatureDesc& Desc);

		// Releases every cached root signature. Call on device teardown.
		void ReleaseAll();

	private:
		uint64 Hash(const FRootSignatureDesc& Desc) const;

		std::unordered_map<uint64, FCachedRootSignature>	mCache;
		std::mutex											mLock;
	};

	class CShader;
	class CPipelineState;

	// UE5.6: FGraphicsPipelineStateInitializer (RHIResources.h). One value that fully
	// describes a graphics PSO. GetHash + operator== let it be a cache key BY VALUE,
	// so two callers producing the same state share one PSO - unlike the old
	// per-material mPSOCache. Every field that reaches the PSO desc must be covered
	// by BOTH GetHash and operator== (a field in only one breaks the cache).
	// CullMode stores the FINAL D3D12 value (Material converts CULL_MODE before filling).
	struct FGraphicsPipelineStateInitializer
	{
		CShader* VS = nullptr;
		CShader* PS = nullptr;
		std::vector<D3D12_INPUT_ELEMENT_DESC> InputLayout;
		FRootSignatureDesc RootSigDesc;

		D3D12_FILL_MODE FillMode = D3D12_FILL_MODE_SOLID;
		D3D12_CULL_MODE CullMode = D3D12_CULL_MODE_NONE;
		EBlendMode BlendMode = EBlendMode::BLEND_Opaque;
		EMeshPass Pass = EMeshPass::BasePass;

		DXGI_FORMAT DepthStencilFormat = DXGI_FORMAT_D32_FLOAT;
		DXGI_FORMAT RenderTargetFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
		D3D12_PRIMITIVE_TOPOLOGY_TYPE TopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
		uint32 SampleCount = 1;

		bool operator==(const FGraphicsPipelineStateInitializer& Other) const;
		bool operator!=(const FGraphicsPipelineStateInitializer& Other) const { return !(*this == Other); }
		uint64 GetHash() const;
	};

	// FNV-1a over the layout fields that actually change the compiled vertex stage.
	// SemanticName is included: POSITION@slot0 and TEXCOORD@slot0 are different programs.
	uint64 HashInputLayout(const std::vector<D3D12_INPUT_ELEMENT_DESC>& Layout);

	// UE5.6: PipelineStateCache - one process-wide cache keyed by the initializer VALUE.
	// Hash collisions are resolved with operator==; a matching hash alone is never a hit
	// (same semantics as UE's TSharedPipelineStateCache).
	class FPipelineStateCache
	{
	public:
		static FPipelineStateCache& Get();

		using FCreateFunc = std::function<CPipelineState* (const FGraphicsPipelineStateInitializer&)>;
		// Create runs outside the lock; a racing duplicate is discarded.
		CPipelineState* GetOrCreate(const FGraphicsPipelineStateInitializer& Init, const FCreateFunc& Create);

		void ReleaseAll();
		size_t NumPSOs() const;   // diagnostics

	private:
		struct FEntry
		{
			FGraphicsPipelineStateInitializer Init;
			CPipelineState* PSO = nullptr;
		};
		std::unordered_multimap<uint64, FEntry> mBuckets;  // hash -> collision chain
		mutable std::mutex mLock;
	};

	struct FPipelineStateOptions
	{
		bool        bWireframe = false;                              // view-family draw mode
		EBlendMode  BlendMode = EBlendMode::BLEND_Opaque;
		bool        bDepthTest = true;                               // FALSE: ignore the depth buffer
		bool        bDepthWrite = true;                              // FALSE: never write depth
		bool        bCullNone = false;                               // TRUE: fullscreen passes
		D3D12_PRIMITIVE_TOPOLOGY_TYPE TopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
	};


	class CDX12PipelineState : public CRefcount
	{
	public:
		CDX12PipelineState() = default;
		virtual ~CDX12PipelineState();

		bool Create(const FGraphicsPipelineStateInitializer& Init);
	
		void Release();

		ID3D12RootSignature* GetRootSignature() const
		{
			return mpRootSignature;
		}

		ID3D12PipelineState* GetPipelineState() const
		{
			return mpPipelineState;
		}

		bool IsValid() const
		{
			return mpPipelineState != nullptr;
		}

		const FRootSignatureSlots& GetRootSlots() const
		{
			return mRootSlots;
		}

	private:
		// Owned by FRootSignatureCache, not by this PSO (a root signature is shared
		// across every PSO with the same binding layout). Release() must NOT free it.
		ID3D12RootSignature*	mpRootSignature	= nullptr;
		ID3D12PipelineState*	mpPipelineState	= nullptr;
		FRootSignatureSlots		mRootSlots;
	};
}
