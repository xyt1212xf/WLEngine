#pragma once
#include "Controller.h"
#include "Vector.h"

namespace ML
{
	class CWorld;
	class CActor;
	class CCameraComponent;

	// UE: 对标 WLEngine::CCameraController —— 自由相机（WASD 平移 / QE 升降 /
	// 鼠标右键拖动旋转 / 滚轮前后）。区别在于 ML 的相机是挂在 CActor 上的
	// CCameraComponent，所以这里写入的是 Owner Actor 的 transform，而不是
	// WL 那套独立的 CCameraEntity(mEye/mLookAt)。
	class MLENGINE_API CCameraController : public SController
	{
	public:
		explicit CCameraController(CWorld* pWorld);
		virtual ~CCameraController() = default;

		void bindWorld(CWorld* pWorld) { mpWorld = pWorld; }
		void bindCamera(CActor* pCameraActor) { mpCameraActor = pCameraActor; mpCamera = nullptr; }

		void walk(float units);    // 前后（沿视线水平投影）
		void strafe(float units);  // 左右
		void fly(float units);     // 升降（Up 轴）

	protected:
		virtual bool onEvent(SEvent& e) override;

	private:
		// 关卡可能是异步加载的，首次收到消息时才去场景里找相机组件。
		bool ensureCamera();
		// 把 mEye / mYaw / mPitch 写回相机 Actor 的 root transform。
		void applyTransform();

	private:
		CWorld* mpWorld = nullptr;
		CActor* mpCameraActor = nullptr;      // 显式绑定的相机 Actor（可空，自动查找）
		CCameraComponent* mpCamera = nullptr; // 当前生效的相机组件
		bool bCameraMissingLogged = false;

		Vec3F mEye;
		float mYaw = 0.0f;                    // 弧度，绕 Up 轴
		float mPitch = 0.0f;                  // 弧度，正 = 向下看（与关卡 Euler.x 一致）

		int   mMouseFlag = 0;                 // bit0 = 左键, bit1 = 右键
		INT32 mMouseX = 0;
		INT32 mMouseY = 0;

		float mMoveSpeed = 1.0f;              // 每次按键的平移量
		float mMouseSensitivity = 0.0025f;    // 弧度 / 像素
		float mWheelSpeed = 1.0f;             // 每次滚轮的前后量
	};
}
