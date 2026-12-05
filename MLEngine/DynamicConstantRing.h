#pragma once
#include "Common.h"
#include "Device.h"

namespace ML
{
	class MLENGINE_API CDynamicConstantRing
	{
		struct FPendingRange
		{
			uint64 Offset;          // 区间起点（256B 对齐）
			uint64 Size;            // 实际占用（对齐后）
			uint64 FenceWhenSafe;   // fence ≥ 此值 ⇒ GPU 已读完该区间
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

		void Recycle(uint64 CompletedFenceValue);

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
		bool						bWrapped = false;		// 头部环绕过一次后置位（碰撞检测激活）
		std::deque<FPendingRange>	mInFlight;             // GPU 尚未读完的区间

	};
}
