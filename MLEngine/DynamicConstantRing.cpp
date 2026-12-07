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
			mHead = 0;
		}

		// ---- 第二机会（UE: TrySubAllocation）----
		// 撞上最旧在飞区间时非阻塞查它的 fence：已完成 → 释放复用。
		// 分配永远线性推进 ⇒ 队首就是头指针前方唯一的障碍物，查它一个就够。
		//
		// 障碍判定必须是「两段区间相交」：
		// 环绕一圈后队首常常落在 head **身后**（同一次环绕里更早分配的切片），
		// 只写 mHead + Size > Offset 会把身后区间误判成障碍 —— 轻则每笔 Alloc
		// 都去等上一帧（CPU/GPU 串行化），重则等到的正是本帧自己尚未 Signal
		// 的票（EndDraw 在 _Flush 之后才 Signal）→ 死锁。
		const auto IsObstacle = [this, Size](const FPendingRange& Slice)
		{
			// 半开区间相交才算障碍：[mHead, mHead+Size) ∩ [Slice.Offset, Slice.Offset+Slice.Size) ≠ ∅
			// （不相交的判据是 mHead >= Slice.End || mHead + Size <= Slice.Offset，别写成它本身）
			return mHead < Slice.Offset + Slice.Size && Slice.Offset < mHead + Size;
		};

		while (!mInFlight.empty() && IsObstacle(mInFlight.front()))
		{
			if (!mDevice->IsFrameFenceComplete(mInFlight.front().FenceWhenSafe))
			{
				break;
			}
			mInFlight.pop_front();
		}
		// ---- 最后手段：仍撞上 → 阻塞等最旧票（在飞 ≤ FrameCount，等待有界）----
		// 死锁防护：队首障碍的票若属于「本帧自己」（尚未 EndDraw Signal），
		// 等待必然永不返回（Signal 在 _Flush 返回之后才发生，见 Renderer::_End）。
		// 只有单帧分配量绕完一整圈才会走到这里 ⇒ 放弃本次分配并报出来，
		// 而不是把渲染线程挂死。
		while (!mInFlight.empty() && IsObstacle(mInFlight.front()))
		{
			if (mInFlight.front().FenceWhenSafe >= FenceOfThisFrame)
			{
				OutputDebugStringA("[Ring] alloc blocked by own in-flight slice, "
					"capacity too small for one frame's allocations\n");
				return FAllocation();   // 空分配：CpuPtr/GpuVA 均为 0
			}
			mDevice->WaitForFrameFenceValue(mInFlight.front().FenceWhenSafe);
			mInFlight.pop_front();
		}
		

		mInFlight.push_back({ mHead, Size, FenceOfThisFrame });

		Result.CpuPtr = static_cast<uint8*>(mMappedData) + mHead;
		Result.GpuVA = mBaseGpuVA + mHead;
		mHead += Size;
		return Result;
	}

	void CDynamicConstantRing::Recycle(uint64 CompletedFenceValue)
	{
		while (!mInFlight.empty() && mInFlight.front().FenceWhenSafe <= CompletedFenceValue)
		{
			mInFlight.pop_front();
		}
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
		mInFlight.clear();
	}

}
