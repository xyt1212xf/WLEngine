#pragma once
#include "Message.h"

namespace ML
{
	// UE: 输入控制器的最小接口（对标 WL 的 SController / UE 的 IInputProcessor）。
	// onEvent 返回 true 并置 e.bProcess = true 表示该消息已被消费，
	// CInputMgr 会停止向后面的控制器传递。
	struct MLENGINE_API SController
	{
		virtual ~SController() = default;
		virtual bool onEvent(SEvent& e) { return false; }
	};
}
