#include "DeferredDestroyQueue.h"
#include "DX12Device.h"
#include "MLEngine.h"
#include "GraphicPlug.h"

namespace ML
{
	CFenceDeferredDestroyQueue& CFenceDeferredDestroyQueue::Get()
	{
		static CFenceDeferredDestroyQueue Instance;
		return Instance;
	}

	void CFenceDeferredDestroyQueue::Enqueue(std::function<void()>&& Deleter, uint64 FenceWhenSafe)
	{
		std::lock_guard<std::mutex> Lock(mMutex);
		mPending.emplace_back(FenceWhenSafe, std::move(Deleter));
	}

	void CFenceDeferredDestroyQueue::Flush(uint64 CompletedFenceValue)
	{
		std::vector<std::pair<uint64, std::function<void()>>> Ready;
		{
			std::lock_guard<std::mutex> Lock(mMutex);
			size_t Write = 0;
			for (size_t i = 0; i < mPending.size(); ++i)
			{
				if (mPending[i].first <= CompletedFenceValue)
				{
					Ready.push_back(std::move(mPending[i]));
				}
				else
				{
					mPending[Write++] = std::move(mPending[i]);
				}
			}
			mPending.resize(Write);
		}
		for (auto& Entry : Ready)      // 删除在锁外执行
		{
			Entry.second();
		}
	}

	void CFenceDeferredDestroyQueue::FlushAndWait(CRHIDevice* Device)
	{
		if (Device)
		{
			// 等设备已发出的最大 frame 票 ⇒ 所有已提交命令执行完毕，
			// 同时覆盖销毁队列的全部票据（历史票 ≤ 已发出票，fence 单调）。
			// 注意 GetPendingFrameFenceValue() 返回"下一帧将 Signal 的票"
			// （EndDraw: Signal 后自增）——渲染线程退出循环后无人再 Signal，
			// 直接等它会永久卡死，所以等的是 pending - 1（已发出的最大票）。
			Device->WaitForFrameFenceValue(Device->GetPendingFrameFenceValue() - 1);
		}
		Flush(UINT64_MAX);
	}

	bool CFenceDeferredDestroyQueue::IsEmpty()
	{
		std::lock_guard<std::mutex> Lock(mMutex);
		return mPending.empty();
	}

	void CFenceDeferredDestroyQueue::EnqueueForFrame(std::function<void()>&& Deleter)
	{
		uint64 Fence = 0;
		if (GEngine)
		{
			if (CGraphicPlug* Plug = GEngine->GetPlugs<CGraphicPlug>())
			{
				CRHIDevice* Device = Plug->GetDevice();
				if (Device)
				{
					// pending 是本帧 EndDraw 将 Signal 的票；+1 确保"当前正在录制的帧"
					// 也执行完毕（与 StaticMesh.cpp 的 DeferDestroyLODs 取法一致）。
					Fence = Device->GetPendingFrameFenceValue() + 1;
				}
			}
		}
		Enqueue(std::move(Deleter), Fence);
	}

}
