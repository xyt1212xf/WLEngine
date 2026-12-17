#include "CameraController.h"
#include "World.h"
#include "Level.h"
#include "Actor.h"
#include "CameraComponent.h"
#include "Quaternion.h"
#include "Message.h"
#include "MathLib.h"
#include "MLEngine.h"

#include <cmath>

namespace ML
{
	CCameraController::CCameraController(CWorld* pWorld)
		: mpWorld(pWorld)
	{
	}

	bool CCameraController::ensureCamera()
	{
		if (nullptr != mpCamera)
		{
			return true;
		}

		CWorld* World = (nullptr != mpWorld) ? mpWorld : GEngine->GetWorld();
		if (nullptr == World || nullptr == World->GetPersistentLevel())
		{
			return false;
		}

		// 1) 优先使用外部显式绑定的相机 Actor
		if (nullptr != mpCameraActor)
		{
			for (CComponent* Comp : mpCameraActor->GetComponents())
			{
				CCameraComponent* Cam = dynamic_cast<CCameraComponent*>(Comp);
				if (nullptr != Cam)
				{
					mpCamera = Cam;
					break;
				}
			}
		}

		// 2) 否则在持久关卡里找第一个相机组件（对标 WL 的 getMainCameraEntity）
		if (nullptr == mpCamera)
		{
			for (CActor* Actor : World->GetPersistentLevel()->GetActors())
			{
				if (nullptr == Actor)
				{
					continue;
				}
				for (CComponent* Comp : Actor->GetComponents())
				{
					CCameraComponent* Cam = dynamic_cast<CCameraComponent*>(Comp);
					if (nullptr != Cam)
					{
						mpCamera = Cam;
						mpCameraActor = Actor;
						break;
					}
				}
				if (nullptr != mpCamera)
				{
					break;
				}
			}
		}

		if (nullptr == mpCamera)
		{
			if (!bCameraMissingLogged)
			{
				OutputDebugStringA("CCameraController: no CCameraComponent found in persistent level\n");
				bCameraMissingLogged = true;
			}
			return false;
		}

		// 同步相机当前状态：GetCameraView 的 Location = 世界位置，Rotation = 前向向量。
		FMinimalViewInfo View;
		mpCamera->GetCameraView(View);
		mEye = View.Location;

		// 前向 = (sinYaw*cosPitch, -sinPitch, cosYaw*cosPitch)，据此反解 yaw/pitch。
		const Vec3F& F = View.Rotation;
		float SinPitch = -F.y;                       // 前向 y = -sin(pitch)
		if (SinPitch > 1.0f) SinPitch = 1.0f;        // windows.h 定义了 max/min 宏，这里手动 clamp
		if (SinPitch < -1.0f) SinPitch = -1.0f;
		mPitch = std::asin(SinPitch);
		mYaw = std::atan2(F.x, F.z);

		return true;
	}

	void CCameraController::applyTransform()
	{
		if (nullptr == mpCamera || nullptr == mpCameraActor)
		{
			return;
		}

		// 关卡里相机组件的 Rotation 用 Euler(x=pitch, y=yaw, z=roll) 转四元数，
		// 这里按同一约定写回，保证 GetCameraView 的前向与 mYaw/mPitch 一致。
		CQuaternion Q;
		Q.set(mPitch, mYaw, 0.0f);
		mpCameraActor->SetActorTransform(mEye, Q, Vec3F(1.0f, 1.0f, 1.0f));
	}

	void CCameraController::walk(float units)
	{
		const float CP = std::cos(mPitch);
		const Vec3F Forward(std::sin(mYaw) * CP, -std::sin(mPitch), std::cos(mYaw) * CP);
		mEye.x += Forward.x * units;
		mEye.y += Forward.y * units;
		mEye.z += Forward.z * units;
		applyTransform();
	}

	void CCameraController::strafe(float units)
	{
		// 右向量 = 前向与 Up(0,1,0) 的叉积在水平面的归一化结果。
		const Vec3F Right(std::cos(mYaw), 0.0f, -std::sin(mYaw));
		mEye.x += Right.x * units;
		mEye.y += Right.y * units;
		mEye.z += Right.z * units;
		applyTransform();
	}

	void CCameraController::fly(float units)
	{
		mEye.y += units;   // 本引擎 Up = +Y
		applyTransform();
	}

	bool CCameraController::onEvent(SEvent& e)
	{
		if (nullptr == GEngine)
		{
			return false;
		}
		if (!ensureCamera())
		{
			return false;
		}

		switch (e.message)
		{
		case MSG_KEYDOWN:
		{
			switch (e.wParam)
			{
			case 'W': case 'w': walk(mMoveSpeed); break;
			case 'S': case 's': walk(-mMoveSpeed); break;
			case 'A': case 'a': strafe(-mMoveSpeed); break;
			case 'D': case 'd': strafe(mMoveSpeed); break;
			case 'Q': case 'q': fly(-mMoveSpeed); break;
			case 'E': case 'e': fly(mMoveSpeed); break;
			default: return false;
			}
			break;
		}
		case MSG_LBUTTONDOWN:
		{
			mMouseX = e.mouseX;
			mMouseY = e.mouseY;
			mMouseFlag |= 1 << 0;
			break;
		}
		case MSG_LBUTTONUP:
		{
			mMouseFlag &= ~(1 << 0);
			break;
		}
		case MSG_RBUTTONDOWN:
		{
			mMouseX = e.mouseX;
			mMouseY = e.mouseY;
			mMouseFlag |= 1 << 1;
			break;
		}
		case MSG_RBUTTONUP:
		{
			mMouseFlag &= ~(1 << 1);
			break;
		}
		case MSG_MOUSEMOVE:
		{
			// 对标 WL 自由相机：按住右键拖动旋转 yaw/pitch。
			if (mMouseFlag & (1 << 1))
			{
				const INT32 dx = e.mouseX - mMouseX;
				const INT32 dy = e.mouseY - mMouseY;
				mMouseX = e.mouseX;
				mMouseY = e.mouseY;

				mYaw += dx * mMouseSensitivity;
				mPitch -= dy * mMouseSensitivity;

				// 限制俯仰，避免翻转（对标 WL 的 yValue clamp）。
				const float kPitchLimit = Math::angleToRadian(85.0f);
				if (mPitch > kPitchLimit) mPitch = kPitchLimit;
				if (mPitch < -kPitchLimit) mPitch = -kPitchLimit;

				applyTransform();
			}
			break;
		}
		case MSG_MOUSEWHEEL:
		{
#ifdef _WIN32
			// 滚轮每格 120；向下滚动 bDown = true。对标 WL::processMouseWheel。
			const bool bDown = (120 != (short)HIWORD(e.wParam));
			walk(bDown ? -mWheelSpeed : mWheelSpeed);
#endif
			break;
		}
		default:
			return false;
		}

		// 相机消费了消息，InputMgr 不再向后传递。
		e.bProcess = true;
		return true;
	}
}
