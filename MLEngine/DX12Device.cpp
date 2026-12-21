#include "DX12Device.h"
#include "DX12PipelineState.h"
#include "PipelineStateCache.h"
#include "MLEngine.h"
#include "DX12CommandList.h"
#include "DynamicConstantRing.h"

#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "d3dcompiler.lib")

namespace ML
{
	CDX12RHIDevice::CDX12RHIDevice()
	: mFenceValues(FrameCount, 0)
	{
		mRHICommandList = new CDX12CommandList(this);
	}

	CDX12RHIDevice::~CDX12RHIDevice()
	{
		// first so every cached ID3D12RootSignature is gone before the device itself.
		// PSOs reference root signatures: release them first (reverse creation order).
		SafeDelete(mRHICommandList);
		SafeDelete(mConstantRing);

		FPipelineStateCache::Get().ReleaseAll();
		FRootSignatureCache::Get().ReleaseAll();
		SafeRelease(mSamplerHeap);
		SafeRelease(mSrvOfflineHeap);
		SafeRelease(mDepthStencil);
		SafeRelease(mDsvHeap);
		SafeRelease(mGraphicCommandList);
		mOnlineSrvHeap.Release();
		for (ID3D12CommandAllocator*& Allocator : mCommandAllocators)
		{
			SafeRelease(Allocator);
		}
		mCommandAllocators.clear();
		for (ID3D12Resource*& RenderTarget : mRenderTargets)
		{
			SafeRelease(RenderTarget);
		}
		mRenderTargets.clear();
		SafeRelease(mRtvHeap);
		SafeRelease(mSwapChain);
		SafeRelease(mCommandQueue);

		if (mFenceEvent != nullptr)
		{
			CloseHandle(mFenceEvent);
			mFenceEvent = nullptr;
		}
		SafeRelease(mFence);

		if (mUploadFenceEvent != nullptr)
		{
			CloseHandle(mUploadFenceEvent);
			mUploadFenceEvent = nullptr;
		}
		SafeRelease(mUploadFence);

		SafeRelease(mpDevice);
	}

	bool CDX12RHIDevice::initDevice(HWND hWnd)
	{
		do 
		{
			UINT32 dxgiFactoryFlags = 0;
	#if defined(_DEBUG)
			// Enable the debug layer (requires the Graphics Tools "optional feature").
			// NOTE: Enabling the debug layer after device creation will invalidate the active device.
			{
				ID3D12Debug* debugController = nullptr;
				if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debugController))))
				{
					debugController->EnableDebugLayer();

					// Enable additional debug layers.
					dxgiFactoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
				}
			}
	#endif	
			const SWindowConfig* winConfig = GEngine->GetPlatform().getWindowConfigPtr();
			IDXGIFactory4* factory = nullptr;
			HRESULT hr = CreateDXGIFactory2(dxgiFactoryFlags, IID_PPV_ARGS(&factory));
			if (hr == S_OK)
			{
				D3D_FEATURE_LEVEL levels[] =
				{
					D3D_FEATURE_LEVEL_12_1,
					D3D_FEATURE_LEVEL_12_0,
					D3D_FEATURE_LEVEL_11_1,
					D3D_FEATURE_LEVEL_11_0
				};
				IDXGIAdapter1* hardwareAdapter = nullptr;
				_GetHardwareAdapter(factory, &hardwareAdapter);
				for (auto level : levels)
				{
					if (SUCCEEDED(D3D12CreateDevice(hardwareAdapter, level,IID_PPV_ARGS(&mpDevice))))
					{
						// 成功创建，device 支持该 Feature Level
						break;
					}
				}
				SafeRelease(hardwareAdapter);
				if (nullptr == mpDevice)
				{
					break;
				}

				// Describe and create the command queue.
				D3D12_COMMAND_QUEUE_DESC queueDesc = {};
				queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
				queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;

				hr = mpDevice->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&mCommandQueue));
				if (hr != S_OK)
				{	
					break;
				}
				// Describe and create the swap chain.
				DXGI_SWAP_CHAIN_DESC1 swapChainDesc = {};
				swapChainDesc.BufferCount = FrameCount;
				swapChainDesc.Width = winConfig->nWidth;
				swapChainDesc.Height = winConfig->nHeight;

				swapChainDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
				swapChainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
				swapChainDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
				swapChainDesc.SampleDesc.Count = 1;

				IDXGISwapChain1* swapChain = nullptr;
				hr = factory->CreateSwapChainForHwnd(
					mCommandQueue,        // Swap chain needs the queue so that it can force a flush on it.
					hWnd,
					&swapChainDesc,
					nullptr,
					nullptr,
					&swapChain);
				if (hr != S_OK)
				{
					break;
				}
				// This sample does not support fullscreen transitions.
				factory->MakeWindowAssociation(hWnd, DXGI_MWA_NO_ALT_ENTER);
				factory->Release();

				hr = swapChain->QueryInterface(IID_PPV_ARGS(&mSwapChain));
				swapChain->Release();

				mFrameIndex = mSwapChain->GetCurrentBackBufferIndex();
				// One allocator per frame in flight (see mCommandAllocators in the header).
				mCommandAllocators.assign(FrameCount, nullptr);
				for (UINT32 i = 0; i < FrameCount; ++i)
				{
					if (FAILED(mpDevice->CreateCommandAllocator(
						D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&mCommandAllocators[i]))))
					{
						// Any single failure aborts device creation: BeginDraw would
						// otherwise Reset() a nullptr allocator.
						return false;
					}
				}
				if (!_InitRTV())
				{
					break;
				}

				// Depth buffer (needed by the 3D pipeline PSO).
				if (!_InitDepthBuffer())
				{
					break;
				}

				// Shader-visible CBV/SRV/UAV + sampler heaps (needed by any draw
				// that samples a texture).
				if (!_InitShaderVisibleHeaps())
				{
					break;
				}
			}
			// Everything below assumes a live device and a full allocator set. If the
			// factory block above bailed out early, mpDevice is still null - fail cleanly
			// instead of dereferencing it.
			if (nullptr == mpDevice || mCommandAllocators.size() != FrameCount)
			{
				break;
			}

			// Create the command list, bound to the current frame's allocator.
			if (FAILED(mpDevice->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
				mCommandAllocators[mFrameIndex], nullptr, IID_PPV_ARGS(&mGraphicCommandList))))
			{
				break;
			}

			// Command lists are created in the recording state, but there is nothing
			// to record yet. The main loop expects it to be closed, so close it now.
			mGraphicCommandList->Close();

			CDynamicConstantRing* Ring = new CDynamicConstantRing();
			if (!Ring->Create(this, 1u << 20))
			{
				SafeDelete(Ring);
				break;
			}
			mConstantRing = Ring;

			// Create synchronization objects.
			{
				mpDevice->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&mFence));
				mFenceValue = 1;

				// Create an event handle to use for frame synchronization.
				mFenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
				if (mFenceEvent == nullptr)
				{
					HRESULT_FROM_WIN32(GetLastError());
					break;
				}

				// Upload path gets its own fence + event (see header comment).
				if (FAILED(mpDevice->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&mUploadFence))))
				{
					CloseHandle(mFenceEvent);
					mFenceEvent = nullptr;
					break;
				}
				mUploadFenceEvent = CreateEvent(nullptr, FALSE, FALSE, nullptr);
				if (mUploadFenceEvent == nullptr)
				{
					HRESULT_FROM_WIN32(GetLastError());
					CloseHandle(mFenceEvent);
					mFenceEvent = nullptr;
					break;
				}
			}

			mScreenViewport.TopLeftX = 0;
			mScreenViewport.TopLeftY = 0;
			mScreenViewport.Width = static_cast<float>(winConfig->nWidth);
			mScreenViewport.Height = static_cast<float>(winConfig->nHeight);
			mScreenViewport.MinDepth = 0.0f;
			mScreenViewport.MaxDepth = 1.0f;

			mScissorRect = { 0, 0, winConfig->nWidth, winConfig->nHeight};

			return true;
		} while (false);
		return false;
	}

	void CDX12RHIDevice::_GetHardwareAdapter(_In_ IDXGIFactory1* pFactory, _Outptr_result_maybenull_ IDXGIAdapter1** ppAdapter,
		bool requestHighPerformanceAdapter /*= true*/)
	{
		*ppAdapter = nullptr;
		IDXGIAdapter1* adapter = nullptr;
		IDXGIFactory6* factory6 = nullptr;
		if (SUCCEEDED(pFactory->QueryInterface(IID_PPV_ARGS(&factory6))))
		{
			for (UINT adapterIndex = 0;
				   SUCCEEDED(factory6->EnumAdapterByGpuPreference(
					adapterIndex,
					requestHighPerformanceAdapter == true ? DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE : DXGI_GPU_PREFERENCE_UNSPECIFIED,
					IID_PPV_ARGS(&adapter)));
					++adapterIndex)
			{
				DXGI_ADAPTER_DESC1 desc;
				adapter->GetDesc1(&desc);

				if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
				{
					// Don't select the Basic Render Driver adapter.
					// If you want a software adapter, pass in "/warp" on the command line.
					continue;
				}

				// Check to see whether the adapter supports Direct3D 12, but don't create the
				// actual device yet.
				if (SUCCEEDED(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, _uuidof(ID3D12Device), nullptr)))
				{
					SafeRelease(factory6);
					break;
				}
			}
		}

		if (adapter == nullptr)
		{
			for (UINT adapterIndex = 0; SUCCEEDED(pFactory->EnumAdapters1(adapterIndex, &adapter)); ++adapterIndex)
			{
				DXGI_ADAPTER_DESC1 desc;
				adapter->GetDesc1(&desc);

				if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
				{
					// Don't select the Basic Render Driver adapter.
					// If you want a software adapter, pass in "/warp" on the command line.
					continue;
				}

				// Check to see whether the adapter supports Direct3D 12, but don't create the
				// actual device yet.
				if (SUCCEEDED(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, _uuidof(ID3D12Device), nullptr)))
				{
					break;
				}
			}
		}
		*ppAdapter = adapter;
	}


	void CDX12RHIDevice::BeginDraw()
	{
		// Flip-model: ask the swap chain which back buffer is ours this frame
		// instead of tracking the index by hand.
		mFrameIndex = mSwapChain->GetCurrentBackBufferIndex();

		// Wait only for the frame slot we are about to overwrite - NOT for the
		// previous frame. With one allocator per frame the GPU may stay a frame
		// behind while the CPU records ahead, so this rarely blocks.
		_WaitCommandQueue();

		// Reuse the memory associated with command recording.
		// We can only reset when the associated command lists have finished execution on the GPU.
		ID3D12CommandAllocator* Allocator = mCommandAllocators[mFrameIndex];
		Allocator->Reset();

		// A command list can be reset after it has been added to the command queue via ExecuteCommandList.
		// Reusing the command list reuses memory.
		mGraphicCommandList->Reset(Allocator, nullptr);
		static_cast<CDX12CommandList*>(mRHICommandList)->InvalidateState();

		CD3DX12_RESOURCE_BARRIER barrier = CD3DX12_RESOURCE_BARRIER::Transition(
			mRenderTargets[mFrameIndex],
			D3D12_RESOURCE_STATE_PRESENT,
			D3D12_RESOURCE_STATE_RENDER_TARGET);

		// Indicate a state transition on the resource usage.
		mGraphicCommandList->ResourceBarrier(1, &barrier);

		CD3DX12_CPU_DESCRIPTOR_HANDLE rtv(
			mRtvHeap->GetCPUDescriptorHandleForHeapStart(),
			mFrameIndex,
			mRtvDescriptorSize);

		// Bind RTV + DSV, clear both.
		CD3DX12_CPU_DESCRIPTOR_HANDLE dsv(mDsvHeap->GetCPUDescriptorHandleForHeapStart());
		mGraphicCommandList->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
		static const float clearColor[] = { 0.0f, 0.0f, 1.0f, 1.0f };
		mGraphicCommandList->ClearRenderTargetView(rtv, clearColor, 0, nullptr);
		mGraphicCommandList->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);


		// Set the viewport and scissor rect.  This needs to be reset whenever the command list is reset.
		mGraphicCommandList->RSSetViewports(1, &mScreenViewport);
		mGraphicCommandList->RSSetScissorRects(1, &mScissorRect);

	}

	void CDX12RHIDevice::EndDraw()
	{
		CD3DX12_RESOURCE_BARRIER barrier = CD3DX12_RESOURCE_BARRIER::Transition(
			mRenderTargets[mFrameIndex],
			D3D12_RESOURCE_STATE_RENDER_TARGET,
			D3D12_RESOURCE_STATE_PRESENT);
		mGraphicCommandList->ResourceBarrier(1, &barrier);

		mGraphicCommandList->Close();
		// Add the command list to the queue for execution.
		ID3D12CommandList* cmdsLists[] = { mGraphicCommandList };
		mCommandQueue->ExecuteCommandLists(_countof(cmdsLists), cmdsLists);

		// swap the back and front buffers
		mSwapChain->Present(0, 0);
		// Stamp this frame slot with the fence value the GPU will reach when it is
		// done. BeginDraw waits on it when this slot comes round again.
		const UINT64 FenceForThisFrame = mFenceValue++;
		mCommandQueue->Signal(mFence, FenceForThisFrame);
		mFenceValues[mFrameIndex] = FenceForThisFrame;
	}


	CRHICommandList* CDX12RHIDevice::GetCommandList()
	{
		return mRHICommandList;
	}

	CRHIConstantBufferRing* CDX12RHIDevice::GetConstantRing() const
	{
		return mConstantRing;
	}

	bool CDX12RHIDevice::CreateConstantBufferPage(uint32 SizeInBytes, FRHIConstantBufferPage& OutPage)
	{
		D3D12_HEAP_PROPERTIES HeapProps = {};
		HeapProps.Type = D3D12_HEAP_TYPE_UPLOAD;

		D3D12_RESOURCE_DESC Desc = {};
		Desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		Desc.Width = SizeInBytes;
		Desc.Height = 1;
		Desc.DepthOrArraySize = 1;
		Desc.MipLevels = 1;
		Desc.Format = DXGI_FORMAT_UNKNOWN;
		Desc.SampleDesc.Count = 1;
		Desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		Desc.Flags = D3D12_RESOURCE_FLAG_NONE;

		ID3D12Resource* Resource = nullptr;
		if (FAILED(mpDevice->CreateCommittedResource(
			&HeapProps, D3D12_HEAP_FLAG_NONE, &Desc,
			D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&Resource))))
		{
			return false;
		}
		void* Mapped = nullptr;
		if (FAILED(Resource->Map(0, nullptr, &Mapped)))
		{
			Resource->Release();
			return false;
		}
		OutPage.CpuData = Mapped;
		OutPage.GpuAddress = Resource->GetGPUVirtualAddress();
		OutPage.NativeHandle = reinterpret_cast<uint64>(Resource);   // opaque，仅本后端解释
		return true;
	}

	void CDX12RHIDevice::DestroyConstantBufferPage(FRHIConstantBufferPage& Page)
	{
		if (Page.NativeHandle)
		{
			ID3D12Resource* Resource = reinterpret_cast<ID3D12Resource*>(Page.NativeHandle);
			Resource->Unmap(0, nullptr);
			Resource->Release();
		}
		Page = {};
	}

	ID3D12Device* CDX12RHIDevice::GetDevice() const
	{
		return mpDevice;
	}

	ID3D12GraphicsCommandList* CDX12RHIDevice::GetNativeCommandList() const
	{
		return mGraphicCommandList;
	}

	void CDX12RHIDevice::ExecuteUploadAndWait(ID3D12GraphicsCommandList* UploadList)
	{
		UploadList->Close();
		ID3D12CommandList* lists[] = { UploadList };
		mCommandQueue->ExecuteCommandLists(1, lists);   // the queue is free-threaded

		// Own fence + own event: several loading threads may upload at once, and the
		// render thread is signalling the frame fence on the same queue concurrently.
		const UINT64 FenceToWait = mUploadFenceValue.fetch_add(1) + 1;
		mCommandQueue->Signal(mUploadFence, FenceToWait);
		mUploadFence->SetEventOnCompletion(FenceToWait, mUploadFenceEvent);  // CPU 阻塞等拷贝完成
		WaitForSingleObject(mUploadFenceEvent, INFINITE);

		UploadList->Release();      // 用完即弃（或做成成员复用）
	}

	bool CDX12RHIDevice::_InitDepthBuffer()
	{
		const SWindowConfig* winConfig = GEngine->GetPlatform().getWindowConfigPtr();

		// DSV descriptor heap (single depth target).
		D3D12_DESCRIPTOR_HEAP_DESC dsvHeapDesc = {};
		dsvHeapDesc.NumDescriptors = 1;
		dsvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
		dsvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
		if (FAILED(mpDevice->CreateDescriptorHeap(&dsvHeapDesc, IID_PPV_ARGS(&mDsvHeap))))
		{
			return false;
		}

		D3D12_CLEAR_VALUE clearValue = {};
		clearValue.Format = DXGI_FORMAT_D32_FLOAT;
		clearValue.DepthStencil.Depth = 1.0f;

		D3D12_HEAP_PROPERTIES heapProps = {};
		heapProps.Type = D3D12_HEAP_TYPE_DEFAULT;

		D3D12_RESOURCE_DESC depthDesc = {};
		depthDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
		depthDesc.Alignment = 0;
		depthDesc.Width = winConfig->nWidth;
		depthDesc.Height = winConfig->nHeight;
		depthDesc.DepthOrArraySize = 1;
		depthDesc.MipLevels = 1;
		depthDesc.Format = DXGI_FORMAT_D32_FLOAT;
		depthDesc.SampleDesc.Count = 1;
		depthDesc.SampleDesc.Quality = 0;
		depthDesc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
		depthDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

		HRESULT hr = mpDevice->CreateCommittedResource(
			&heapProps,
			D3D12_HEAP_FLAG_NONE,
			&depthDesc,
			D3D12_RESOURCE_STATE_DEPTH_WRITE,
			&clearValue,
			IID_PPV_ARGS(&mDepthStencil));
		if (FAILED(hr))
		{
			return false;
		}

		mpDevice->CreateDepthStencilView(mDepthStencil, nullptr, mDsvHeap->GetCPUDescriptorHandleForHeapStart());
		return true;
	}

	bool CDX12RHIDevice::_InitShaderVisibleHeaps()
	{
		D3D12_DESCRIPTOR_HEAP_DESC SrvHeapDesc = {};
		SrvHeapDesc.NumDescriptors = MaxSRVDescriptors;
		SrvHeapDesc.Type  = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
		SrvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
		if (FAILED(mpDevice->CreateDescriptorHeap(&SrvHeapDesc, IID_PPV_ARGS(&mSrvOfflineHeap))))
		{
			return false;
		}
		mCbvSrvDescriptorSize = mpDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
		if (!mOnlineSrvHeap.Create(this, OnlineSRVSlotCapacity))
		{
			return false;
		}
		D3D12_DESCRIPTOR_HEAP_DESC SamplerHeapDesc = {};
		SamplerHeapDesc.NumDescriptors = FRootSignatureDesc::MaxDynamicSamplers;
		SamplerHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER;
		SamplerHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
		if (FAILED(mpDevice->CreateDescriptorHeap(&SamplerHeapDesc, IID_PPV_ARGS(&mSamplerHeap))))
		{
			return false;
		}
		mSamplerDescriptorSize = mpDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);

		struct FSamplerPreset
		{
			D3D12_FILTER Filter;
			D3D12_TEXTURE_ADDRESS_MODE Address;

		};
		const FSamplerPreset Presets[FRootSignatureDesc::MaxDynamicSamplers] =
		{
			{ D3D12_FILTER_MIN_MAG_MIP_POINT,  D3D12_TEXTURE_ADDRESS_MODE_MIRROR },		// 槽0 → s6
			{ D3D12_FILTER_MIN_MAG_MIP_POINT,  D3D12_TEXTURE_ADDRESS_MODE_BORDER  },	// 槽1 → s7
			{ D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_MIRROR  },	// 槽2 → s8
			{ D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_BORDER },		// 槽3 → s9
		};

		for (UINT32 i = 0; i < FRootSignatureDesc::MaxDynamicSamplers; ++i)
		{
			D3D12_SAMPLER_DESC S = {};
			S.Filter = Presets[i].Filter;
			S.AddressU = S.AddressV = S.AddressW = Presets[i].Address;
			S.MipLODBias = 0.0f;
			S.MaxAnisotropy = (S.Filter == D3D12_FILTER_ANISOTROPIC) ? 4u : 1u;
			S.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
			S.MinLOD = 0.0f;
			S.MaxLOD = D3D12_FLOAT32_MAX;
			mpDevice->CreateSampler(&S, GetSamplerCPUHandle(i));
		}
		return true;
	}

	bool CDX12RHIDevice::AllocSRV(ID3D12Resource* InResource, const D3D12_SHADER_RESOURCE_VIEW_DESC& Desc, UINT32& OutSlot)
	{
		if (nullptr == InResource || nullptr == mSrvOfflineHeap)
		{
			return false;
		}
		UINT32 Slot = 0;
		
		std::lock_guard<std::mutex> Lock(mSRVMutex);
		if (!mFreeSRVSlots.empty())
		{
			Slot = mFreeSRVSlots.back();
			mFreeSRVSlots.pop_back();
		}
		else if (mNextSRVSlot < MaxSRVDescriptors)
		{
			Slot = mNextSRVSlot++;
		}
		else
		{
			return false;
		}
		
		// Writing the view allocates nothing - the GPU reads it straight out of
		// this heap at draw time, so the slot is the whole "resource" here.
		mpDevice->CreateShaderResourceView(InResource, &Desc, GetSRVCPUHandle(Slot));
		OutSlot = Slot;
		return true;
	}

	void CDX12RHIDevice::FreeSRV(UINT32 Slot)
	{
		std::lock_guard<std::mutex> Lock(mSRVMutex);
		if (Slot < MaxSRVDescriptors)
		{
			mFreeSRVSlots.push_back(Slot);
		}
	}

	bool CDX12RHIDevice::AllocSRVContiguous(UINT32 Count, UINT32& OutBaseSlot)
	{
		OutBaseSlot = InvalidSRVSlot;
		// Count 上限即整个堆：既挡住无意义请求，也挡住下面加法在 UINT32 上的回绕。
		if (0 == Count || Count > MaxSRVDescriptors || nullptr == mSrvOfflineHeap)
		{
			return false;
		}
		std::lock_guard<std::mutex> Lock(mSRVMutex);
		// 只从线性区切：空闲链回收的槽是散的，保证不了连续。
		// 线性区不够时直接失败，即使空闲链还有散槽——块分配器的已知代价。
		if (mNextSRVSlot + Count > MaxSRVDescriptors)
		{
			return false;
		}
		OutBaseSlot = mNextSRVSlot;
		mNextSRVSlot += Count;
		return true;
	}

	void CDX12RHIDevice::FreeSRVContiguous(UINT32 BaseSlot, UINT32 Count)
	{
		if (InvalidSRVSlot == BaseSlot || 0 == Count)
		{
			return;
		}
		std::lock_guard<std::mutex> Lock(mSRVMutex);
		// 逐槽归还：这些槽以后能被 1 槽 AllocSRV 复用，但不会再被块复用
		// （块只从线性区切）。碎片化了再上按尺寸分桶（UE: block allocator）。
		for (UINT32 i = 0; i < Count; ++i)
		{
			const UINT32 Slot = BaseSlot + i;
			if (Slot < MaxSRVDescriptors)
			{
				mFreeSRVSlots.push_back(Slot);
			}
		}
	}

	void CDX12RHIDevice::WriteSRV(ID3D12Resource* InResource, const D3D12_SHADER_RESOURCE_VIEW_DESC& Desc, UINT32 Slot)
	{
		if (nullptr == InResource || nullptr == mSrvOfflineHeap || Slot >= MaxSRVDescriptors)
		{
			return;
		}
		std::lock_guard<std::mutex> Lock(mSRVMutex);
		mpDevice->CreateShaderResourceView(InResource, &Desc, GetSRVCPUHandle(Slot));
	}

	D3D12_CPU_DESCRIPTOR_HANDLE CDX12RHIDevice::GetSRVCPUHandle(UINT32 Slot) const
	{
		return CD3DX12_CPU_DESCRIPTOR_HANDLE(mSrvOfflineHeap->GetCPUDescriptorHandleForHeapStart(),
			(INT32)Slot, mCbvSrvDescriptorSize);
	}

	D3D12_CPU_DESCRIPTOR_HANDLE CDX12RHIDevice::GetSamplerCPUHandle(UINT32 Slot) const
	{
		return CD3DX12_CPU_DESCRIPTOR_HANDLE(mSamplerHeap->GetCPUDescriptorHandleForHeapStart(),
			(INT32)Slot, mSamplerDescriptorSize);
	}

	D3D12_GPU_DESCRIPTOR_HANDLE CDX12RHIDevice::GetSamplerGPUHandle(UINT32 Slot) const
	{
		return CD3DX12_GPU_DESCRIPTOR_HANDLE(mSamplerHeap->GetGPUDescriptorHandleForHeapStart(),
			(INT32)Slot, mSamplerDescriptorSize);

	}

	D3D12_GPU_DESCRIPTOR_HANDLE CDX12RHIDevice::StageSRV(D3D12_CPU_DESCRIPTOR_HANDLE OfflineSRV, UINT64 FenceOfThisFrame)
	{
		D3D12_GPU_DESCRIPTOR_HANDLE Null = {};
		if (0 == OfflineSRV.ptr || nullptr == mpDevice)
		{
			return Null;
		}
		COnlineDescriptorHeap::FTable Table = mOnlineSrvHeap.Alloc(1, FenceOfThisFrame);
		if (!Table.IsValid())
		{
			return Null;
		}
		// UE DescriptorCache::CopyDescriptors —— CPU-only → shader-visible。
		mpDevice->CopyDescriptorsSimple(1, Table.CpuHandle, OfflineSRV, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
		return Table.GpuHandle;
	}

	D3D12_GPU_DESCRIPTOR_HANDLE CDX12RHIDevice::GetStaticSamplerGPUHandle() const
	{
		return mSamplerHeap->GetGPUDescriptorHandleForHeapStart();
	}

	void CDX12RHIDevice::WaitForFrameFenceValue(uint64 Value)
	{
		if (mFence->GetCompletedValue() < Value)
		{
			mFence->SetEventOnCompletion(Value, mFenceEvent);
			WaitForSingleObject(mFenceEvent, INFINITE);
		}
	}

	void CDX12RHIDevice::_WaitCommandQueue()
	{
		// Wait for the frame slot we are about to record into (not the previous frame).
		// No hardcoded & 0x01 - works for any FrameCount.
		const uint64 fenceToWait = mFenceValues[mFrameIndex];

		WaitForFrameFenceValue(fenceToWait);
	}

	bool CDX12RHIDevice::_InitRTV()
	{
		// Create descriptor heaps.
		{
			// Describe and create a render target view (RTV) descriptor heap.
			D3D12_DESCRIPTOR_HEAP_DESC rtvHeapDesc = {};
			rtvHeapDesc.NumDescriptors = FrameCount;
			rtvHeapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
			rtvHeapDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
			HRESULT hr = mpDevice->CreateDescriptorHeap(&rtvHeapDesc, IID_PPV_ARGS(&mRtvHeap));
			if (hr != S_OK)
			{
				return false;
			}

			mRtvDescriptorSize = mpDevice->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
		}
		// Create frame resources.
		{
			CD3DX12_CPU_DESCRIPTOR_HANDLE rtvHandle(mRtvHeap->GetCPUDescriptorHandleForHeapStart());

			// Create a RTV for each frame.
			mRenderTargets.resize(FrameCount);
			for (UINT n = 0; n < FrameCount; n++)
			{
				mSwapChain->GetBuffer(n, IID_PPV_ARGS(&mRenderTargets[n]));
				mpDevice->CreateRenderTargetView(mRenderTargets[n], nullptr, rtvHandle);
				rtvHandle.Offset(1, mRtvDescriptorSize);
			}
		}
		return true;
	}

}
