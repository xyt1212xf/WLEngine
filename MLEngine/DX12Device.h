#pragma once 
#include <d3d12.h>
#include "d3dx12.h"
#include <dxgi1_6.h>
#include "Common.h"
#include "OnlineDescriptorHeap.h"
#include "D3D12RHICommon.h"
#include "RHIDevice.h"
#include "RHICommandList.h"

namespace ML
{
	class CDX12CommandList;   // namespace 内前置声明即可，成员用指针
	class CDX12RHIDevice : public CRHIDevice
	{
		friend class CGraphicPlug;
	public:
		// Number of back buffers == number of frames that may be in flight.
		static constexpr UINT32 FrameCount = 2;

		 
		// MaxSRVDescriptors 注释更新为 offline heap 语义，值从 1024 提到 4096：
		static constexpr UINT32 MaxSRVDescriptors = 16384;   // offline(CPU-only) 纹理 SRV 槽数

		// 新增：单帧 online 描述符槽容量（UE block size）
		static constexpr UINT32 OnlineSRVSlotCapacity = 4096;

		CDX12RHIDevice();
		virtual ~CDX12RHIDevice();
		virtual void BeginDraw() final;
		virtual void EndDraw() final;

		virtual CRHICommandList* GetCommandList() final;
		virtual CRHIConstantBufferRing* GetConstantRing() const final;

		virtual bool CreateConstantBufferPage(uint32 SizeInBytes, FRHIConstantBufferPage& OutPage) final;
		virtual void DestroyConstantBufferPage(FRHIConstantBufferPage& Page) final;

		ID3D12Device* GetDevice() const;
		ID3D12GraphicsCommandList* GetNativeCommandList() const;
		void ExecuteUploadAndWait(ID3D12GraphicsCommandList* UploadList);
		bool initDevice(HWND hWnd);

		CD3D12Adapter* GetParentAdapter() const
		{
			return mpParentAdapter;
		}

		FRHIGPUMask GetGPUMask() const
		{
			return mGPUMask;
		}

		// -------------------------------------------------------------------
		// Shader-visible descriptors.
		//
		// A texture reaches the pixel shader as a GPU handle into these heaps,
		// not as a resource pointer - which is why the device owns them: every
		// SetGraphicsRootDescriptorTable in a frame indexes the same heap pair.
		// UE solves this with FD3D12DescriptorCache + its online descriptor
		// manager; P0 keeps the whole thing here as a free-list over one heap.
		// -------------------------------------------------------------------

		// Allocates one descriptor in the CBV/SRV/UAV heap and writes the view.
		// Returns false once the heap is full. Thread-safe: level loading may
		// upload textures from a worker thread while the renderer draws.
		bool AllocSRV(ID3D12Resource* InResource, const D3D12_SHADER_RESOURCE_VIEW_DESC& Desc, UINT32& OutSlot);
		void FreeSRV(UINT32 Slot);

		static constexpr UINT32 InvalidSRVSlot = 0xFFFFFFFFu;
		bool AllocSRVContiguous(UINT32 Count, UINT32& OutBaseSlot);
		void FreeSRVContiguous(UINT32 BaseSlot, UINT32 Count);
		void WriteSRV(ID3D12Resource* InResource, const D3D12_SHADER_RESOURCE_VIEW_DESC& Desc, UINT32 Slot);

		D3D12_CPU_DESCRIPTOR_HANDLE GetSRVCPUHandle(UINT32 Slot) const;

		D3D12_CPU_DESCRIPTOR_HANDLE GetSamplerCPUHandle(UINT32 Slot) const;
		D3D12_GPU_DESCRIPTOR_HANDLE GetSamplerGPUHandle(UINT32 Slot) const;

		// The heaps themselves, for SetDescriptorHeaps before a draw.
		ID3D12DescriptorHeap* GetOnlineSrvHeap() const { return mOnlineSrvHeap.GetHeap(); }
		D3D12_GPU_DESCRIPTOR_HANDLE StageSRV(D3D12_CPU_DESCRIPTOR_HANDLE OfflineSRV, UINT64 FenceOfThisFrame);

		ID3D12DescriptorHeap* GetSamplerHeap() const { return mSamplerHeap; }

		// The engine's single static sampler: linear filtering, wrap addressing.
		// D3D12 cannot place samplers in a root signature by value the way UE's
		// static sampler states do, so one immutable sampler serves every
		// base-color fetch until per-material sampler states arrive.
		D3D12_GPU_DESCRIPTOR_HANDLE GetStaticSamplerGPUHandle() const;

		virtual UINT64 GetPendingFrameFenceValue() const final
		{
			return mFenceValue;
		}

		void SetParentAdapter(CD3D12Adapter* InAdapter)
		{
			mpParentAdapter = InAdapter;
		}


		virtual bool IsFrameFenceComplete(uint64 Value) const final
		{
			return mFence && mFence->GetCompletedValue() >= Value;
		}

		// GPU 已实际完成的票据值（UE: fence GetCompletedValue）。
		virtual UINT64 GetCompletedFrameFenceValue() const final
		{
			return mFence ? mFence->GetCompletedValue() : 0;
		}

		// CPU 阻塞等待帧 fence 达到指定值（复用现有 mFenceEvent）。
		virtual void WaitForFrameFenceValue(uint64 Value) final;

	private:
		void _GetHardwareAdapter(_In_ IDXGIFactory1* pFactory, _Outptr_result_maybenull_ IDXGIAdapter1** ppAdapter, bool requestHighPerformanceAdapter = true);
		void _WaitCommandQueue();
		bool _InitRTV();
		bool _InitDepthBuffer();
		bool _InitShaderVisibleHeaps();

	private:
		CDX12CommandList* mRHICommandList = nullptr;
		CRHIConstantBufferRing* mConstantRing = nullptr;
		CD3D12Adapter* mpParentAdapter = nullptr;
		FRHIGPUMask mGPUMask = FRHIGPUMask::GPU0();
		UINT32 mRtvDescriptorSize = 0;
		ID3D12Device* mpDevice = nullptr;

		IDXGISwapChain3* mSwapChain = nullptr;
		ID3D12DescriptorHeap* mRtvHeap = nullptr;
		// Depth buffer for 3D rendering (D32).
		ID3D12DescriptorHeap* mDsvHeap = nullptr;
		ID3D12Resource* mDepthStencil = nullptr;

		// Shader-visible CBV/SRV/UAV heap + the free list that hands out slots.
		ID3D12DescriptorHeap* mSrvOfflineHeap = nullptr;
		COnlineDescriptorHeap mOnlineSrvHeap;   // 新增

		UINT32 mCbvSrvDescriptorSize = 0;
		UINT32 mSamplerDescriptorSize  = 0;
		UINT32 mNextSRVSlot = 0;
		std::vector<UINT32> mFreeSRVSlots;
		std::mutex mSRVMutex;

		// Shader-visible sampler heap holding the one static sampler.
		ID3D12DescriptorHeap* mSamplerHeap = nullptr;
		// One command allocator per frame in flight: an allocator may only be Reset
		// once the GPU finished executing everything recorded with it. With a single
		// allocator the CPU is forced to wait for the previous frame; one per frame
		// lets the CPU record ahead while the GPU is still busy.
		ID3D12CommandQueue* mCommandQueue = nullptr;
		std::vector<ID3D12CommandAllocator*> mCommandAllocators;
		ID3D12GraphicsCommandList* mGraphicCommandList = nullptr;
		std::vector<ID3D12Resource*> mRenderTargets;

		D3D12_VIEWPORT mScreenViewport;
		D3D12_RECT mScissorRect;

		// Synchronization objects (frame loop, render thread).
		std::vector<UINT64> mFenceValues; 
		UINT32 mFrameIndex = 0;
		HANDLE mFenceEvent = nullptr;
		ID3D12Fence* mFence = nullptr;
		UINT64 mFenceValue = 0;

		// Synchronization objects (resource upload path).
		// Must be separate from the frame-loop fence: uploads are issued from the
		// world-loading thread while the render thread signals the frame fence on
		// the same queue. Sharing one event handle lets a waiter wake on the wrong
		// thread's signal.
		HANDLE mUploadFenceEvent = nullptr;
		ID3D12Fence* mUploadFence = nullptr;
		std::atomic<UINT64> mUploadFenceValue{ 0 };
	};
}
