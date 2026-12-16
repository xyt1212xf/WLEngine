#pragma once
#include "Common.h"
namespace ML
{
	class CRHIDevice;

	//====================================================================
	// UE: 渲染资产的 fence-aware 延迟释放。显存资源（VB/IB/纹理）不能在
	// GPU 可能还在执行引用它的命令时释放——销毁请求登记一个 fence 票据，
	// 渲染线程每帧 Flush 时只执行已完成票据的删除。
	//====================================================================
	class MLENGINE_API CFenceDeferredDestroyQueue
	{
	public:
		static CFenceDeferredDestroyQueue& Get();

		// Deleter 捕获要删的对象；FenceWhenSafe 传登记时的
		// GetPendingFrameFenceValue()——该票据 Signal 后，录制时引用过
		// 资产的所有帧命令都已执行完毕。
		void Enqueue(std::function<void()>&& Deleter, uint64 FenceWhenSafe);

		// 渲染线程帧首调用（帧 fence 确认之后）。
		void Flush(uint64 CompletedFenceValue);

		// 关停兜底：阻塞等全部票据完成再删。
		void FlushAndWait(CRHIDevice* Device);

		bool IsEmpty();

		// 便利接口：自动用"下一帧 fence 票据"登记删除（资产在当前帧仍可能被引用）。
		// 对标 UE FDeferredCleanupInterface：等所有引用到资产的帧执行完再真正 delete。
		void EnqueueForFrame(std::function<void()>&& Deleter);

	private:
		CFenceDeferredDestroyQueue() = default;
		std::mutex mMutex;
		std::vector<std::pair<uint64, std::function<void()>>> mPending;
	};
}
