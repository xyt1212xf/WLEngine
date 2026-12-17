#pragma once
#include <map>
#include <memory>
#include "Message.h"
#include "Controller.h"

namespace ML
{
	// UE: 对标 WLEngine::CInputMgr —— 按 order 把 SEvent 依次派发给各控制器，
	// 任一控制器把 e.bProcess 置 true 即停止传递（UI 优先、游戏最后）。
	class MLENGINE_API CInputMgr
	{
	public:
		CInputMgr() = default;
		virtual ~CInputMgr() = default;

		// map<unique_ptr<...>> 不可拷贝；显式删除避免 MSVC 为导出类隐式生成
		// 拷贝赋值时实例化 map::operator= 触发的 C2280。
		CInputMgr(const CInputMgr&) = delete;
		CInputMgr& operator=(const CInputMgr&) = delete;

		bool reviceMsg(SEvent& e);

		void registerController(SController* pController, INT32 nOrder);
		void unRegisterController(SController* pController);
		void unRegisterController(INT32 nOrder);
		void unInitialize();

	private:
		INT32 mMouseX = 0;
		INT32 mMouseY = 0;
		std::map<INT32, std::unique_ptr<SController>> mControllerMap;
	};
}
