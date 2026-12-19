#include "PipelineStateCache.h"
namespace ML
{
	FPipelineStateCache& FPipelineStateCache::Get()
	{
		static FPipelineStateCache Instance;
		return Instance;
	}

	CRHIGraphicsPipelineState* FPipelineStateCache::GetOrCreate( const FGraphicsPipelineStateInitializer& Init, const FCreateFunc& Create)
	{
		const uint64 Key = Init.GetHash();
		{
			std::lock_guard<std::mutex> Lock(mLock);
			auto Range = mBuckets.equal_range(Key);
			for (auto It = Range.first; It != Range.second; ++It)
				if (It->second.Init == Init) return It->second.PSO;
		}

		CRHIGraphicsPipelineState* PSO = Create(Init);   // outside the lock
		if (nullptr == PSO) return nullptr;

		{
			std::lock_guard<std::mutex> Lock(mLock);
			auto Range = mBuckets.equal_range(Key);
			for (auto It = Range.first; It != Range.second; ++It)
			{
				if (It->second.Init == Init)
				{
					delete PSO;                      // lost the race; FRHIGraphicsPipelineState has virtual dtor
					return It->second.PSO;
				}
			}
			FEntry E; E.Init = Init; E.PSO = PSO;
			mBuckets.emplace(Key, E);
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
		for (auto& Pair : Temp) delete Pair.second.PSO;   // virtual dtor -> ~CDX12PipelineState -> Release()
	}

	size_t FPipelineStateCache::NumPSOs() const
	{
		std::lock_guard<std::mutex> Lock(mLock);
		return mBuckets.size();
	}
}
