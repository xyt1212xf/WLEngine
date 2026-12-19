#pragma once
#include "RHITypes.h"
#include "RHIResources.h"

namespace ML
{
	// UE: FastConstantAllocator 的 RHI 抽象。
	class CRHIConstantBufferRing
	{
	public:
		virtual ~CRHIConstantBufferRing() = default;
		virtual FRHIConstantAllocation Alloc(uint32 NumBytes, uint64 FenceOfThisFrame) = 0;
		virtual bool IsValid() const = 0;
		virtual void Release() = 0;
	};

	// UE: FRHICommandList —— Renderer 只依赖这个接口，ID3D12* 全封在后端。
	class CRHICommandList
	{
	public:
		virtual ~CRHICommandList() = default;

		virtual void SetVertexBuffers(uint32 StartSlot, uint32 NumViews, const FRHIVertexBufferView* Views) = 0;
		virtual void SetIndexBuffer(const FRHIIndexBufferView& View) = 0;
		virtual void SetPipelineState(CRHIGraphicsPipelineState* PSO) = 0;
		virtual void SetConstantBuffer(uint32 Slot, FRHIGpuAddress Address) = 0;
		virtual bool SetShaderResource(uint32 Slot, FRHIShaderResourceRef SRV) = 0;
		virtual void DrawIndexed(uint32 NumIndices, uint32 FirstIndex, int32 BaseVertex) = 0;
	};
}
