#include "DynamicConstantRing.h"
namespace ML
{
	static constexpr uint32 kCBAlignment = D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT;

	static uint32 AlignCB(uint32 Bytes)
	{
		return (Bytes + kCBAlignment - 1) & ~(kCBAlignment - 1);
	}

	bool CDynamicConstantRing::Create(CDX12RHIDevice* InDevice, uint32 InPageSize /*= 64u * 1024u*/)
	{
		Release();
		if (!InDevice || !InDevice->GetDevice() || InPageSize == 0)
		{
			return false;
		}
		if (InPageSize % kCBAlignment != 0)
		{
			return false;
		}
		mDevice = InDevice;
		mPageSize = InPageSize;
		mActiveFence = 0;
		return true;
	}

	FRHIConstantAllocation  CDynamicConstantRing::Alloc(uint32 InBytes, uint64 FenceOfThisFrame)
	{
		FRHIConstantAllocation Result;
		if (!IsValid() || InBytes == 0)
		{
			return Result;
		}
		const uint32 Size = AlignCB(InBytes);
		if (Size > mPageSize)
		{
			return Result;   // 单笔超过一页，UE 同样是 check(Bytes <= PageSize)
		}
		// 帧切换：FenceOfThisFrame 只在 EndDraw 里 ++，帧内保持不变。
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

		Result.CpuData = mCurrentPage->CpuBase + Offset;
		Result.GpuAddress = mCurrentPage->GpuBase + Offset;
		return Result;
	}

	void CDynamicConstantRing::Release()
	{
		for (FPage& Page : mPages)
		{
			if (Page.CpuBase && Page.Resource)
			{
				Page.Resource->Unmap(0, nullptr);
			}
			SafeRelease(Page.Resource);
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
		// 优先复用 GPU 已读完的旧页（UE FastAllocatorPagePool 的延迟回收）。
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
		// 没有安全页 → 领新页。一帧内可能领多页，帧末统一归还。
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
		D3D12_HEAP_PROPERTIES HeapProps = {};
		HeapProps.Type = D3D12_HEAP_TYPE_UPLOAD;

		D3D12_RESOURCE_DESC Desc = {};
		Desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		Desc.Width = mPageSize;
		Desc.Height = 1;
		Desc.DepthOrArraySize = 1;
		Desc.MipLevels = 1;
		Desc.Format = DXGI_FORMAT_UNKNOWN;
		Desc.SampleDesc.Count = 1;
		Desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		Desc.Flags = D3D12_RESOURCE_FLAG_NONE;
		ID3D12Resource* Resource = nullptr;
		if (FAILED(mDevice->GetDevice()->CreateCommittedResource(
			&HeapProps, D3D12_HEAP_FLAG_NONE, &Desc,
			D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&Resource))))
		{
			return nullptr;
		}

		void* Mapped = nullptr;
		if (FAILED(Resource->Map(0, nullptr, &Mapped)))
		{
			Resource->Release();
			return nullptr;
		}
		FPage Page;
		Page.Resource = Resource;
		Page.CpuBase = static_cast<uint8*>(Mapped);
		Page.GpuBase = Resource->GetGPUVirtualAddress();
		Page.Offset = 0;
		Page.FrameFence = 0;
		mPages.push_back(Page);
		return &mPages.back();
	}

	void CDynamicConstantRing::RetireActivePages()
	{
		// UE: ReturnFastAllocatorPage。页在本帧用完后归还池子，
		// 但直到 GPU 完成对应 fence 前不会被 AcquirePage 复用。
		for (FPage* Page : mActivePages)
		{
			mFreePages.push_back(Page);
		}
		mActivePages.clear();
		mCurrentPage = nullptr;
	}

}
