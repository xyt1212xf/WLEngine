#pragma once
#include <unordered_map>
#include "RHIResources.h"

namespace ML
{
	// UE: TSharedPipelineStateCache<FGraphicsPipelineStateInitializer, FRHIGraphicsPipelineState*>.
	// Lives in the RHI layer: it never sees a D3D12 type.
	class FPipelineStateCache
	{
	public:
		static FPipelineStateCache& Get();

		using FCreateFunc = std::function<CRHIGraphicsPipelineState* (const FGraphicsPipelineStateInitializer&)>;
		CRHIGraphicsPipelineState* GetOrCreate(const FGraphicsPipelineStateInitializer& Init, const FCreateFunc& Create);

		void ReleaseAll();
		size_t NumPSOs() const;

	private:
		struct FEntry
		{
			FGraphicsPipelineStateInitializer Init;
			CRHIGraphicsPipelineState* PSO = nullptr;
		};
		std::unordered_multimap<uint64, FEntry> mBuckets;
		mutable std::mutex mLock;
	};
}
