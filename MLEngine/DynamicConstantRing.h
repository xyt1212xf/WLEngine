#pragma once
#include "Common.h"
#include "Device.h"

namespace ML
{
	class MLENGINE_API CDynamicConstantRing
	{
	public:
		struct FAllocation
		{
			void* CpuPtr = nullptr;
			D3D12_GPU_VIRTUAL_ADDRESS	GpuVA = 0;
		};

		CDynamicConstantRing() = default;
		~CDynamicConstantRing() { Release(); }

		// PageSize 默认 64KB = UE 的 GD3D12FastConstantAllocatorPageSize。
		// 单帧分配量超过一页时自动领新页，无需预设大容量。
		bool Create(CRHIDevice* InDevice, uint32 InCapacity = 64u * 1024u);   // 默认 1MB

		// FenceOfThisFrame 仍传 GetPendingFrameFenceValue()，用于标记页的安全
		// 回收点；帧内所有分配传同一个值即可（该值只在 EndDraw 里 ++）。
		FAllocation Alloc(uint32 InBytes, uint64 FenceOfThisFrame);

		bool IsValid() const { return mDevice != nullptr && mPageSize != 0; }

		uint32 GetNumPages() const { return static_cast<uint32>(mPages.size()); }

		void Release();

	private:
		struct FPage
		{
			ID3D12Resource* Resource = nullptr;
			uint8* CpuBase = nullptr;
			D3D12_GPU_VIRTUAL_ADDRESS GpuBase = 0;
			uint32 Offset = 0;       // 页内 bump 指针
			uint64 FrameFence = 0;   // 最后一次写入的帧 fence（回收判据）
		};
		FPage* AcquirePage();
		FPage* CreatePage();
		void RetireActivePages();    // 帧切换：本帧用过的页归还池子

	private:
		CRHIDevice* mDevice = nullptr;

		uint32 mPageSize = 0;

		// deque 而非 vector：push_back 不会使已保存的 FPage* 失效。
		std::deque<FPage>        mPages;        // 所有页，拥有资源
		std::vector<FPage*>      mFreePages;    // 已归还、等待 GPU 完成的页
		std::vector<FPage*>      mActivePages;  // 本帧正在写的页
		FPage* mCurrentPage = nullptr;          // 当前 bump 的页

		uint64 mActiveFence = 0;                // 检测帧切换

	};
}
