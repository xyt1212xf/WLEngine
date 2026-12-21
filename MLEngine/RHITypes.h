#pragma once
#include "Common.h"

namespace ML
{
	// Opaque GPU 地址。D3D12: D3D12_GPU_VIRTUAL_ADDRESS。
	using FRHIGpuAddress = uint64;

	// 平台无关的资源绑定点（UE: shader parameter binding slots）。
	struct FRHIBindingSlots
	{
		static constexpr uint32 Invalid = 0xFFFFFFFFu;
		uint32 PrimitiveCB = Invalid;
		uint32 LightCB = Invalid;
		uint32 SRVTable = Invalid;
		uint32 SamplerTable = Invalid;

		bool HasPrimitiveCB() const
		{
			return Invalid != PrimitiveCB;
		}

		bool HasLightCB()     const
		{
			return Invalid != LightCB;
		}

		bool HasSRVTable()    const
		{
			return Invalid != SRVTable;
		}

		bool HasSampler()     const
		{
			return Invalid != SamplerTable;
		}
	};

	// 一次常量分配：CPU 写 CpuData，GPU 侧绑定 GpuAddress。
	struct FRHIConstantAllocation
	{
		void* CpuData = nullptr;
		FRHIGpuAddress GpuAddress = 0;
		bool IsValid() const
		{
			return CpuData != nullptr;
		}
	};

	// 离线 SRV 的 opaque 引用（D3D12: CPU descriptor handle.ptr）。
	struct FRHIShaderResourceRef
	{
		FRHIGpuAddress OfflineHandle = 0;
		bool IsValid() const
		{
			return OfflineHandle != 0;
		}
	};

	enum class ERHIIndexFormat : uint8
	{
		UInt16,
		UInt32
	};

	struct FRHIVertexBufferView
	{
		FRHIGpuAddress BufferLocation = 0;
		uint32 SizeInBytes = 0;
		uint32 StrideInBytes = 0;
	};

	struct FRHIIndexBufferView
	{
		FRHIGpuAddress BufferLocation = 0;
		uint32 SizeInBytes = 0;
		ERHIIndexFormat Format = ERHIIndexFormat::UInt32;
	};

	// 一块可被常量分配器持有的底层 buffer（UE: RHI 创建的 resource）。
	// NativeHandle 是不透明句柄，只有后端解释它（D3D12 下是 ID3D12Resource*）。
	struct FRHIConstantBufferPage
	{
		void* CpuData = nullptr;
		FRHIGpuAddress GpuAddress = 0;
		uint64 NativeHandle = 0;
		bool IsValid() const
		{
			return CpuData != nullptr;
		}
	};
}
