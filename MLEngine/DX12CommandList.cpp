#include "DX12CommandList.h"
#include "DX12Device.h"
#include "DX12PipelineState.h"

namespace ML
{
	void CDX12CommandList::SetVertexBuffers(uint32 StartSlot, uint32 NumViews, const FRHIVertexBufferView* Views)
	{
		ID3D12GraphicsCommandList* Cmd = mDevice ? mDevice->GetNativeCommandList() : nullptr;
		if (nullptr == Cmd || nullptr == Views)
		{
			return;
		}
		std::vector<D3D12_VERTEX_BUFFER_VIEW> Native(NumViews);
		for (uint32 i = 0; i < NumViews; ++i)
		{
			Native[i].BufferLocation = static_cast<D3D12_GPU_VIRTUAL_ADDRESS>(Views[i].BufferLocation);
			Native[i].SizeInBytes = Views[i].SizeInBytes;
			Native[i].StrideInBytes = Views[i].StrideInBytes;
		}
		Cmd->IASetVertexBuffers(StartSlot, NumViews, Native.data());
	}

	void CDX12CommandList::SetIndexBuffer(const FRHIIndexBufferView& View)
	{
		ID3D12GraphicsCommandList* Cmd = mDevice ? mDevice->GetNativeCommandList() : nullptr;
		if (nullptr == Cmd)
		{
			return;
		}
		D3D12_INDEX_BUFFER_VIEW Native = {};
		Native.BufferLocation = static_cast<D3D12_GPU_VIRTUAL_ADDRESS>(View.BufferLocation);
		Native.SizeInBytes = View.SizeInBytes;
		Native.Format = (ERHIIndexFormat::UInt16 == View.Format) ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT;
		Cmd->IASetIndexBuffer(&Native);
	}

	void CDX12CommandList::SetPipelineState(CRHIGraphicsPipelineState* PSO)
	{
		ID3D12GraphicsCommandList* Cmd = mDevice ? mDevice->GetNativeCommandList() : nullptr;
		CDX12PipelineState* DX12PSO = static_cast<CDX12PipelineState*>(PSO);   // confined bridge, inside backend
		if (nullptr == Cmd || nullptr == DX12PSO)
		{
			return;
		}
		if (DX12PSO != mCurrentPSO)
		{
			mCurrentPSO = DX12PSO;
			Cmd->SetPipelineState(DX12PSO->GetNativePipelineState());
			Cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		}
		ID3D12RootSignature* RS = DX12PSO->GetNativeRootSignature();
		if (RS != mCurrentRS)
		{
			mCurrentRS = RS;
			Cmd->SetGraphicsRootSignature(RS);
		}
	}

	void CDX12CommandList::SetConstantBuffer(uint32 Slot, FRHIGpuAddress Address)
	{
		ID3D12GraphicsCommandList* Cmd = mDevice ? mDevice->GetNativeCommandList() : nullptr;
		if (nullptr == Cmd)
		{
			return;
		}
		Cmd->SetGraphicsRootConstantBufferView(Slot, static_cast<D3D12_GPU_VIRTUAL_ADDRESS>(Address));
	}

	bool CDX12CommandList::SetShaderResource(uint32 Slot, FRHIShaderResourceRef SRV)
	{
		ID3D12GraphicsCommandList* Cmd = mDevice ? mDevice->GetNativeCommandList() : nullptr;
		if (nullptr == Cmd || nullptr == mDevice || !SRV.IsValid())
		{
			return false;
		}
		D3D12_CPU_DESCRIPTOR_HANDLE Offline = { SRV.OfflineHandle };
		const D3D12_GPU_DESCRIPTOR_HANDLE Online = mDevice->StageSRV(Offline, mDevice->GetPendingFrameFenceValue());
		if (0 == Online.ptr)
		{
			return false;   // online 槽满，调用方跳过该 draw
		}
		ID3D12DescriptorHeap* Heaps[] = { mDevice->GetOnlineSrvHeap() };
		Cmd->SetDescriptorHeaps(_countof(Heaps), Heaps);
		Cmd->SetGraphicsRootDescriptorTable(Slot, Online);
		return true;
	}

	void CDX12CommandList::DrawIndexed(uint32 NumIndices, uint32 FirstIndex, int32 BaseVertex)
	{
		ID3D12GraphicsCommandList* Cmd = mDevice ? mDevice->GetNativeCommandList() : nullptr;
		if (nullptr == Cmd)
		{
			return;
		}
		Cmd->DrawIndexedInstanced(NumIndices, 1, FirstIndex, BaseVertex, 0);
	}
}
