#pragma once
#include "Common.h"
#include "RHICommandList.h"   // CRHIConstantBufferRing / FRHIConstantAllocation
#include "RHITypes.h"         // FRHIConstantBufferPage
#include "RHIDevice.h"        // CRHIDevice

namespace ML
{
	// 平台无关的常量分配器，只依赖 CRHIDevice 抽象接口。
	// UE: 对应 FastConstantAllocator，底层 resource 由 RHI 创建。
	class CDynamicConstantRing : public CRHIConstantBufferRing
	{
	public:
		CDynamicConstantRing() = default;
		~CDynamicConstantRing() { Release(); }

		bool Create(CRHIDevice* InDevice, uint32 InCapacity = 64u * 1024u);
		FRHIConstantAllocation Alloc(uint32 InBytes, uint64 FenceOfThisFrame) override;

		bool IsValid() const override
		{
			return mDevice != nullptr && mPageSize != 0;
		}

		uint32 GetNumPages() const
		{
			return static_cast<uint32>(mPages.size());
		}

		void Release() override;

	private:
		struct FPage
		{
			FRHIConstantBufferPage Page;   // 平台无关的资源页
			uint32 Offset = 0;             // 页内 bump 指针
			uint64 FrameFence = 0;         // 最后一次写入的帧 fence（回收判据）
		};
		FPage* AcquirePage();
		FPage* CreatePage();
		void RetireActivePages();

	private:
		CRHIDevice* mDevice = nullptr;

		uint32 mPageSize = 0;

		// deque：push_back 不会使已保存的 FPage* 失效。
		std::deque<FPage>        mPages;
		std::vector<FPage*>      mFreePages;
		std::vector<FPage*>      mActivePages;
		FPage* mCurrentPage = nullptr;

		uint64 mActiveFence = 0;
	};
}
