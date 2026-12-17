#include "InputMgr.h"

namespace ML
{
	bool CInputMgr::reviceMsg(SEvent& e)
	{
		mMouseX = e.mouseX;
		mMouseY = e.mouseY;

		// std::map 按 nOrder 升序：order 小的先收到，可置 bProcess 截断。
		for (auto& Pair : mControllerMap)
		{
			if (nullptr == Pair.second)
			{
				continue;
			}
			Pair.second->onEvent(e);
			if (e.bProcess)
			{
				break;
			}
		}
		return e.bProcess;
	}

	void CInputMgr::registerController(SController* pController, INT32 nOrder)
	{
		if (nullptr == pController)
		{
			return;
		}

		// nOrder == -1 表示追加到末尾（对标 WL 的地形编辑器 order -1）。
		INT32 Order = nOrder;
		if (-1 == nOrder)
		{
			Order = static_cast<INT32>(mControllerMap.size());
			while (mControllerMap.find(Order) != mControllerMap.end())
			{
				++Order;
			}
		}

		auto Found = mControllerMap.find(Order);
		if (Found != mControllerMap.end())
		{
			// 只替换裸指针，不重新构造 unique_ptr（避免触发 pair 的拷贝删除）
			if (Found->second.get() != pController)
			{
				Found->second.reset(pController);
			}
		}
		else
		{
			// emplace 就地构造 pair，不经过拷贝
			mControllerMap.emplace(Order, std::unique_ptr<SController>(pController));
		}
	}

	void CInputMgr::unRegisterController(SController* pController)
	{
		for (auto Iter = mControllerMap.begin(); Iter != mControllerMap.end(); ++Iter)
		{
			if (Iter->second.get() == pController)
			{
				mControllerMap.erase(Iter);
				return;
			}
		}
	}

	void CInputMgr::unRegisterController(INT32 nOrder)
	{
		auto Iter = mControllerMap.find(nOrder);
		if (Iter != mControllerMap.end())
		{
			mControllerMap.erase(Iter);
		}
	}

	void CInputMgr::unInitialize()
	{
		mControllerMap.clear();
	}
}
