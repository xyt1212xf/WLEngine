#pragma once
#include "Common.h"
#include "Refcount.h"
#include "RHITypes.h"

namespace ML
{
	class CRHICommandList;
	class CRHIConstantBufferRing;
	// UE: FRHIDevice / FDynamicRHI —— 平台无关的设备接口。
	// 只暴露不依赖任何图形 API 的能力；ID3D12* 句柄、CommandList、
	// 描述符堆等全部留在 CDX12RHIDevice 后端实现里。
	class CRHIDevice : public CRefcount
	{
	public:
		virtual ~CRHIDevice() = default;

		virtual void BeginDraw() = 0;
		virtual void EndDraw() = 0;

		virtual CRHICommandList* GetCommandList() = 0;
		virtual CRHIConstantBufferRing* GetConstantRing() const = 0;

		virtual uint64 GetPendingFrameFenceValue() const = 0;
		virtual uint64 GetCompletedFrameFenceValue() const = 0;
		// 平台无关的常量页资源创建/销毁（UE: RHICreateBuffer 的收窄版）。
		// D3D12 下内部是 CreateCommittedResource + Map。
		virtual bool CreateConstantBufferPage(uint32 SizeInBytes, FRHIConstantBufferPage& OutPage) = 0;
		virtual void DestroyConstantBufferPage(FRHIConstantBufferPage& Page) = 0;

		virtual void   WaitForFrameFenceValue(uint64 Value) = 0;
		virtual bool   IsFrameFenceComplete(uint64 Value) const = 0;
	};
}

