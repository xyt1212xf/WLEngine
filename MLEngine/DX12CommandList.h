#pragma once
#include <d3d12.h>
#include "RHICommandList.h"

namespace ML
{
	class CDX12RHIDevice;
	class CDX12PipelineState;

	// UE: FD3D12CommandContext —— 把 CRHICommandList 调用翻译成 D3D12 API，
	// 并持有 PSO / RootSignature 状态缓存（原 Renderer 的 mCurrentPSO/mCurrentRS）。
	class CDX12CommandList : public CRHICommandList
	{
	public:
		explicit CDX12CommandList(CDX12RHIDevice* InDevice) : mDevice(InDevice) {}

		virtual void SetVertexBuffers(uint32 StartSlot, uint32 NumViews, const FRHIVertexBufferView* Views) final;
		virtual void SetIndexBuffer(const FRHIIndexBufferView& View) final;
		virtual void SetPipelineState(CRHIGraphicsPipelineState* PSO) final;
		virtual void SetConstantBuffer(uint32 Slot, FRHIGpuAddress Address) final;
		virtual bool SetShaderResource(uint32 Slot, FRHIShaderResourceRef SRV) final;
		virtual void DrawIndexed(uint32 NumIndices, uint32 FirstIndex, int32 BaseVertex) final;

		void InvalidateState()
		{
			mCurrentPSO = nullptr;
			mCurrentRS = nullptr;
		}

	private:
		CDX12RHIDevice* mDevice = nullptr;
		CDX12PipelineState* mCurrentPSO = nullptr;
		ID3D12RootSignature* mCurrentRS = nullptr;
	};
}
