#include "OnlineDescriptorHeap.h"
#include "DX12Device.h"

namespace ML
{

	bool COnlineDescriptorHeap::Create(CDX12RHIDevice* InDevice, uint32 InSlotCapacity)
	{
		Release();
		if (!InDevice || !InDevice->GetDevice() || 0 == InSlotCapacity)
		{
			return false;
		}

		D3D12_DESCRIPTOR_HEAP_DESC Desc = {};
		Desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
		Desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
		Desc.NumDescriptors = NumSlots * InSlotCapacity;
		if (FAILED(InDevice->GetDevice()->CreateDescriptorHeap(&Desc, IID_PPV_ARGS(&mHeap))))
		{
			return false;
		}
		mDevice = InDevice;
		mSlotCapacity = InSlotCapacity;
		mDescriptorSize = InDevice->GetDevice()->GetDescriptorHandleIncrementSize(
			D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
		mCpuBase = mHeap->GetCPUDescriptorHandleForHeapStart();
		mGpuBase = mHeap->GetGPUDescriptorHandleForHeapStart();
		return true;
	}

	void COnlineDescriptorHeap::Release()
	{
		SafeRelease(mHeap);
		mDevice = nullptr;
		mSlotCapacity = 0;
		mDescriptorSize = 0;
		mCpuBase = {};
		mGpuBase = {};
		mSlot = 0;
		mSlotHead = 0;
		mActiveFence = 0;
		for (uint32 i = 0; i < NumSlots; ++i)
		{
			mSlotFences[i] = 0;
		}
	}

	COnlineDescriptorHeap::FTable COnlineDescriptorHeap::Alloc(uint32 Count, UINT64 FenceOfThisFrame)
	{
		FTable Result;
		if (nullptr == mHeap || 0 == Count || Count > mSlotCapacity)
		{
			return Result;
		}

		if (FenceOfThisFrame != mActiveFence)
		{
			// 帧切换：推进到下一槽，覆盖前等该槽上一次的帧 fence。
			// NumSlots(4) > FrameCount(2)，且 _Flush 在 BeginDraw（已等 2 帧前
			// fence）之后执行，所以这里等的是 4 帧前的 fence，必然已完成 → 立即返回。
			mActiveFence = FenceOfThisFrame;
			//mSlot = (mSlot + 1) % NumSlots;
			static_assert((NumSlots & (NumSlots - 1)) == 0, "NumSlots 必须是 2 的幂才能用位掩码取模");
			mSlot = (mSlot + 1) & (NumSlots - 1);
			mSlotHead = 0;
			mDevice->WaitForFrameFenceValue(mSlotFences[mSlot]);
		}

		if (mSlotHead + Count > mSlotCapacity)
		{
			return Result;   // 单帧超过槽容量：调大 InSlotCapacity
		}

		const uint32 Base = mSlot * mSlotCapacity + mSlotHead;
		mSlotHead += Count;
		mSlotFences[mSlot] = FenceOfThisFrame;

		Result.CpuHandle = CD3DX12_CPU_DESCRIPTOR_HANDLE(mCpuBase, (INT32)Base, mDescriptorSize);
		Result.GpuHandle = CD3DX12_GPU_DESCRIPTOR_HANDLE(mGpuBase, (INT32)Base, mDescriptorSize);
		return Result;
	}

}
