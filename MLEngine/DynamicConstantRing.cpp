#include "DynamicConstantRing.h"
namespace ML
{

	bool CDynamicConstantRing::Create(CRHIDevice* InDevice, uint32 InCapacity /*= 1u << 20*/)
	{
		Release();
		if (nullptr == InDevice || nullptr == InDevice->GetDevice() || 0 == InCapacity)
		{
			return false;
		}
		mDevice = InDevice;
		mCapacity = InCapacity;

		D3D12_HEAP_PROPERTIES HeapProps = {};
		HeapProps.Type = D3D12_HEAP_TYPE_UPLOAD;

		D3D12_RESOURCE_DESC Desc = {};
		Desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		Desc.Width = mCapacity;
		Desc.Height = 1;
		Desc.DepthOrArraySize = 1;
		Desc.MipLevels = 1;
		Desc.Format = DXGI_FORMAT_UNKNOWN;
		Desc.SampleDesc.Count = 1;
		Desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		Desc.Flags = D3D12_RESOURCE_FLAG_NONE;

		if (FAILED(InDevice->GetDevice()->CreateCommittedResource(
			&HeapProps, D3D12_HEAP_FLAG_NONE, &Desc,
			D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&mResource))))
		{
			return false;
		}
		if (FAILED(mResource->Map(0, nullptr, &mMappedData)))
		{
			SafeRelease(mResource);
			return false;
		}
		mBaseGpuVA = mResource->GetGPUVirtualAddress();
		return true;
	}

	CDynamicConstantRing::FAllocation CDynamicConstantRing::Alloc(uint32 InBytes, uint64 FenceOfThisFrame)
	{
		FAllocation Result;
		if (nullptr == mMappedData || 0 == InBytes || InBytes > mCapacity)
		{
			return Result;   // 超容量直接失败（UE: 会扩容，暂不实现，见末尾说明）
		}
		const uint32 Size = (InBytes + D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT - 1)
			& ~(D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT - 1);

		const uint64 Begin = mHead;

		if (Begin + Size > mCapacity)
		{
			// 环绕：回到 0 复用最旧区域。旧数据可能还在飞行中 → 等待。
			// 命令队列 FIFO ⇒ fence 单调递增，等"最新一张票"即覆盖全部未决区间，
			// 在飞行帧数 ≤ FrameCount 的前提下等待开销有界。
			if (!mPending.empty())
			{
				mDevice->WaitForFrameFenceValue(mPending.back().FenceWhenSafe);
				mPending.clear();
			}
			mHead = 0;
		}
		mPending.push_back({ mHead + Size, FenceOfThisFrame });

		Result.CpuPtr = static_cast<uint8*>(mMappedData) + mHead;
		Result.GpuVA = mBaseGpuVA + mHead;
		mHead += Size;
		return Result;
	}

	void CDynamicConstantRing::Release()
	{
		if (mMappedData && mResource)
		{
			mResource->Unmap(0, nullptr);
		}
		mMappedData = nullptr;
		SafeRelease(mResource);
		mDevice = nullptr;
		mBaseGpuVA = 0;
		mCapacity = 0;
		mHead = 0;
		mPending.clear();
	}

}
