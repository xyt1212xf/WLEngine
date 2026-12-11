
#pragma once
#include <d3d12.h>
#include "d3dx12.h"
#include "Common.h"

namespace ML
{
	class CDX12RHIDevice;

	// UE5.6 counterpart: FD3D12OnlineDescriptorManager / FD3D12OnlineDescriptorBlock
	// (D3D12Descriptors.h)。
	//
	// shader-visible CBV_SRV_UAV heap 每次 SetDescriptorHeaps 只能绑一个，所以
	// 不能像常量分配器那样"领新页"。UE 在单一 heap 内切 online block，block
	// 按 fence 回收复用；这里把 block 简化为"帧槽"：heap 均分 NumSlots 段，
	// 每帧独占一段、段内 bump，段复用前等它上一次的帧 fence。

	class MLENGINE_API COnlineDescriptorHeap
	{
	public:
		struct FTable
		{
			D3D12_CPU_DESCRIPTOR_HANDLE CpuHandle = {};   // 拷贝目标
			D3D12_GPU_DESCRIPTOR_HANDLE GpuHandle = {};   // SetGraphicsRootDescriptorTable 用
			bool IsValid() const { return 0 != CpuHandle.ptr; }
		};

	public:
		COnlineDescriptorHeap() = default;
		~COnlineDescriptorHeap() { Release(); }

		// InSlotCapacity = 单帧可分配的描述符数上限（UE block size）。
		// 总容量 = NumSlots * InSlotCapacity。
		bool Create(CDX12RHIDevice* InDevice, uint32 InSlotCapacity);
		void Release();

		FTable Alloc(uint32 Count, UINT64 FenceOfThisFrame);

		ID3D12DescriptorHeap* GetHeap() const { return mHeap; }

	private:
		static constexpr uint32 NumSlots = 4;   // 必须 > CDX12RHIDevice::FrameCount(2)

		CDX12RHIDevice* mDevice = nullptr;
		ID3D12DescriptorHeap* mHeap = nullptr;
		uint32 mSlotCapacity = 0;
		uint32 mDescriptorSize = 0;
		D3D12_CPU_DESCRIPTOR_HANDLE mCpuBase = {};
		D3D12_GPU_DESCRIPTOR_HANDLE mGpuBase = {};

		uint32 mSlot = 0;
		uint32 mSlotHead = 0;
		UINT64 mActiveFence = 0;
		UINT64 mSlotFences[NumSlots] = {};
	};
}
