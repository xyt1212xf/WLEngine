#pragma once
#include "Common.h"
#include "Device.h"

namespace ML
{
	class MLENGINE_API CDynamicConstantRing
	{
		struct FPendingRange
		{
			uint64 EndOffset;        // 该分配占 ring 的 [Begin, End)
			uint64 FenceWhenSafe;    // fence ≥ 此值后该区域可复用
		};

	public:
		struct FAllocation
		{
			void* CpuPtr = nullptr;
			D3D12_GPU_VIRTUAL_ADDRESS	GpuVA = 0;
		};

		CDynamicConstantRing() = default;
		~CDynamicConstantRing() { Release(); }
		bool Create(CRHIDevice* InDevice, uint32 InCapacity = 1u << 20);   // 默认 1MB
		FAllocation Alloc(uint32 InBytes, uint64 FenceOfThisFrame);

		bool IsValid() const { return nullptr != mMappedData; }
	private:
		void Release();

	private:
		CRHIDevice* mDevice = nullptr;
		ID3D12Resource* mResource = nullptr;
		void* mMappedData = nullptr;
		D3D12_GPU_VIRTUAL_ADDRESS	mBaseGpuVA = 0;
		uint32						mCapacity = 0;
		uint64						mHead = 0;            // 下次分配起始偏移
		std::deque<FPendingRange>	mPending;             // GPU 尚未读完的区间

	};
}
