#pragma once
#include <d3d12.h>
#include "Common.h"
#include "Refcount.h"
#include "Material.h"
#include "RHIResources.h"
#include "RHITraits.h"

// EBlendMode (full definition). Material.h only forward-declares
// CPipelineState, so including it here does NOT create a cycle.

namespace ML
{
	// ---------- D3D12-only binding layout (internal to the backend) ----------
	struct FRootSignatureDesc
	{
		static constexpr UINT MaxStaticSamplers = 6;
		static constexpr UINT MaxDynamicSamplers = 4;
		static constexpr UINT DynamicSamplerBaseRegister = MaxStaticSamplers;
		uint32 PrimitiveCBCount = 0;
		uint32 LightingCount = 0;
		uint32 SRVDescriptorCount = 0;
		uint32 SamplerDescriptorCount = 0;
		uint32 StaticSamplerCount = 0;
		D3D12_STATIC_SAMPLER_DESC StaticSamplers[MaxStaticSamplers] = {};
	};


	using FRootSignatureSlots = FRHIBindingSlots;

	class FRootSignatureCache
	{
	public:
		struct FCachedRootSignature
		{
			ID3D12RootSignature* pSignature = nullptr;
			FRootSignatureSlots Slots;
			FRHIRootBindingLayout Layout; 
		};

		static FRootSignatureCache& Get();
		const FCachedRootSignature& GetOrCreate(ID3D12Device* pDevice, const FRHIRootBindingLayout& Layout);
		void ReleaseAll();

	private:
		uint64 Hash(const FRHIRootBindingLayout& Layout) const;
		std::unordered_multimap<uint64, FCachedRootSignature> mCache;
		std::mutex mLock;
	};

	// ---------- The ONLY PSO class. Arrow is now: concrete derives from abstract. ----------
	class CDX12PipelineState : public CRHIGraphicsPipelineState
	{
	public:
		CDX12PipelineState() = default;
		virtual ~CDX12PipelineState();

		bool Create(const FGraphicsPipelineStateInitializer& Init);
		virtual bool IsValid() const override
		{
			return mpPipelineState != nullptr;
		}

		const FRHIBindingSlots& GetBindingSlots() const final
		{
			return mRootSlots;
		}


		void Release();

		// Native access lives on the backend class - FRHICommandList (or the confined
		// bridge in Renderer) consumes these; the abstract interface stays clean.
		ID3D12PipelineState* GetNativePipelineState() const
		{
			return mpPipelineState;
		}

		ID3D12RootSignature* GetNativeRootSignature() const
		{
			return mpRootSignature;
		}

		const FRootSignatureSlots& GetRootSlots() const
		{
			return mRootSlots;
		}

	private:
		ID3D12RootSignature* mpRootSignature = nullptr;   // owned by FRootSignatureCache
		ID3D12PipelineState* mpPipelineState = nullptr;
		FRootSignatureSlots  mRootSlots;
	};

	// Backend selection (UE: specialisation lives in the platform module).
	template <>
	struct FRHITraitInterface<CRHIGraphicsPipelineState> { using Type = CDX12PipelineState; };
}
