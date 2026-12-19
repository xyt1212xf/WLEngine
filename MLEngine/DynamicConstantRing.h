#pragma once
#include "Common.h"
#include "DX12Device.h"

namespace ML
{
	class CDX12RHIDevice;

	class CDynamicConstantRing : public CRHIConstantBufferRing
	{
	public:
		CDynamicConstantRing() = default;
		~CDynamicConstantRing() { Release(); }

		bool Create(CDX12RHIDevice* InDevice, uint32 InCapacity = 64u * 1024u);
		FRHIConstantAllocation Alloc(uint32 InBytes, uint64 FenceOfThisFrame) override;
		bool IsValid() const override { return mDevice != nullptr && mPageSize != 0; }
		uint32 GetNumPages() const { return static_cast<uint32>(mPages.size()); }
		void Release() override;

	private:
		struct FPage
		{
			ID3D12Resource* Resource = nullptr;
			uint8* CpuBase = nullptr;
			D3D12_GPU_VIRTUAL_ADDRESS GpuBase = 0;
			uint32 Offset = 0;
			uint64 FrameFence = 0;
		};
		FPage* AcquirePage();
		FPage* CreatePage();
		void RetireActivePages();

	private:
		CDX12RHIDevice* mDevice = nullptr;
		uint32 mPageSize = 0;
		std::deque<FPage>        mPages;
		std::vector<FPage*>      mFreePages;
		std::vector<FPage*>      mActivePages;
		FPage* mCurrentPage = nullptr;
		uint64 mActiveFence = 0;
	};
}
