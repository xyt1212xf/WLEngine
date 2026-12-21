#include "DynamicConstantRing.h"
namespace ML
{
	// 常量缓冲 256 字节对齐（D3D12/Vulkan 通用，UE 常量分配器同此值）。
	static constexpr uint32 kCBAlignment = 256;

	static uint32 AlignCB(uint32 Bytes)
	{
		return (Bytes + kCBAlignment - 1) & ~(kCBAlignment - 1);
	}

	bool CDynamicConstantRing::Create(CRHIDevice* InDevice, uint32 InPageSize /*= 64u * 1024u*/)
	{
		Release();
		if (!InDevice || InPageSize == 0 || InPageSize % kCBAlignment != 0)
		{
			return false;
		}
		mDevice = InDevice;
		mPageSize = InPageSize;
		mActiveFence = 0;
		return true;
	}

	FRHIConstantAllocation CDynamicConstantRing::Alloc(uint32 InBytes, uint64 FenceOfThisFrame)
	{
		FRHIConstantAllocation Result;
		if (!IsValid() || InBytes == 0)
		{
			return Result;
		}
		const uint32 Size = AlignCB(InBytes);
		if (Size > mPageSize)
		{
			return Result;
		}
		if (FenceOfThisFrame != mActiveFence)
		{
			RetireActivePages();
			mActiveFence = FenceOfThisFrame;
		}
		if (!mCurrentPage || mCurrentPage->Offset + Size > mPageSize)
		{
			mCurrentPage = AcquirePage();
		}
		if (!mCurrentPage)
		{
			return Result;
		}
		const uint32 Offset = mCurrentPage->Offset;
		mCurrentPage->Offset += Size;
		mCurrentPage->FrameFence = FenceOfThisFrame;

		Result.CpuData = static_cast<uint8*>(mCurrentPage->Page.CpuData) + Offset;
		Result.GpuAddress = mCurrentPage->Page.GpuAddress + Offset;
		return Result;
	}

	void CDynamicConstantRing::Release()
	{
		if (mDevice)
		{
			for (FPage& Page : mPages)
			{
				mDevice->DestroyConstantBufferPage(Page.Page);
			}
		}
		mPages.clear();
		mFreePages.clear();
		mActivePages.clear();
		mCurrentPage = nullptr;
		mDevice = nullptr;
		mPageSize = 0;
		mActiveFence = 0;
	}

	CDynamicConstantRing::FPage* CDynamicConstantRing::AcquirePage()
	{
		for (size_t i = 0; i < mFreePages.size(); ++i)
		{
			FPage* Page = mFreePages[i];
			if (mDevice->IsFrameFenceComplete(Page->FrameFence))
			{
				mFreePages.erase(mFreePages.begin() + i);
				Page->Offset = 0;
				mActivePages.push_back(Page);
				return Page;
			}
		}
		FPage* Page = CreatePage();
		if (Page)
		{
			Page->Offset = 0;
			mActivePages.push_back(Page);
		}
		return Page;
	}

	CDynamicConstantRing::FPage* CDynamicConstantRing::CreatePage()
	{
		FPage Page;
		if (!mDevice->CreateConstantBufferPage(mPageSize, Page.Page))
		{
			return nullptr;
		}
		Page.Offset = 0;
		Page.FrameFence = 0;
		mPages.push_back(Page);
		return &mPages.back();
	}

	void CDynamicConstantRing::RetireActivePages()
	{
		for (FPage* Page : mActivePages)
		{
			mFreePages.push_back(Page);
		}
		mActivePages.clear();
		mCurrentPage = nullptr;
	}

}
