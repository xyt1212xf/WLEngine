#include "World.h"
#include "LevelStreaming.h"
#include "GameMode.h"
#include "MLEngine.h"
#include "ViewMatrices.h"
#include "MeshBatch.h"
#include "Level.h"
#include "Actor.h"
#include "CameraComponent.h"
#include "MathLib.h"
#include "SceneViewFamily.h"

namespace ML
{
	CWorld::CWorld(const std::string& name)
	{
		mName = name;
		Scene.SetRenderCommandQueue(&RenderCommands);
	}

	CWorld::CWorld(std::string&& name) noexcept
	{
		mName = std::move(name);
		Scene.SetRenderCommandQueue(&RenderCommands);
	}

	CWorld::~CWorld()
	{
		// 只有在确认渲染线程已经停帧之后才会走到这里（见 CEngine::UnInitialise）。
		Scene.Release();
	}


	void CWorld::LoadAsync(const std::string& FilePath, FOnSceneLoaded OnLoaded /*= nullptr*/)
	{
		PendingFilePath = FilePath;
		OnLoadedFunc = OnLoaded;
		LoadState = EWorldLoadState::Parsing;
		GEngine->threadDetach([this]()
			{
				LoadPersistentLevel();
				// GPU 上传必须主线程做，所以这里只标记
				if (LoadState != EWorldLoadState::Failed)
				{
					LoadState = EWorldLoadState::UploadingGPU;
				}
			});
	}

	CActor* CWorld::SpawnActor(const std::string& ClassName, const std::string& Name)
	{
		if (nullptr == mPersistentLevel)
		{
			return nullptr;
		}
		CActor* Actor = CLevel::SpawnActorByClass(ClassName, Name);   
		if (nullptr == Actor)
		{
			return nullptr;
		}
		mPersistentLevel->AddActor(Actor);                      

		
		Actor->BeginPlay();
		for (CComponent* Comp : Actor->GetComponents())
		{
			if (Comp)
			{
				Comp->RegisterComponentWithWorld(this);
			}
		}
		return Actor;
	}

	void CWorld::CleanupWorld()
	{
		// UE: UWorld::CleanupWorld —— streaming levels 先走，persistent level 后走。
		for (CLevelStreaming* Stream : StreamingLevels)
		{
			if (nullptr == Stream)
			{
				continue;
			}
			if (CLevel* Lv = Stream->GetLevel())
			{
				Lv->Unload();
				SafeDelete(Lv);
			}
			SafeDelete(Stream);
		}
		StreamingLevels.clear();

		// UE: PersistentLevel->DestroyLevelActors()
		if (mPersistentLevel)
		{
			mPersistentLevel->Unload();   // delete Actor → ~CPrimitiveComponent 投递 RemovePrimitive
			SafeDelete(mPersistentLevel); // SafeDelete 内部已置 nullptr
		}

		bLoaded = false;
		LoadState = EWorldLoadState::Idle;
		OnLoadedFunc = nullptr;
	}

	// UE counterpart: UWorld loads the map package and takes ownership of the
	// resulting ULevel. Deserializing the actors themselves is CLevel's job
	// (ULevel::Serialize); the world only picks up what belongs to it - here,
	// the streaming level declarations and the world name.
	void CWorld::LoadPersistentLevel()
	{
		if (PendingFilePath.empty())
		{
			OutputDebugStringA("CWorld::LoadPersistentLevel: PendingFilePath is empty\n");
			LoadState = EWorldLoadState::Failed;
			return;
		}

		if (nullptr == mPersistentLevel)
		{
			mPersistentLevel = new CLevel();
		}

		// Streaming levels are UWorld data, but they are declared in the same map
		// package, so CLevel::Load hands them back instead of storing them.
		std::vector<FStreamingLevelDesc> StreamingDescs;
		if (!mPersistentLevel->Load(PendingFilePath, &StreamingDescs))
		{
			OutputDebugStringA(("CWorld::LoadPersistentLevel: failed to load " + PendingFilePath + "\n").c_str());
			LoadState = EWorldLoadState::Failed;
			return;
		}

		// UE: the world is named after the map it was loaded from.
		// Name lives on CObject, so it goes through SetName.
		if (!mPersistentLevel->GetName().empty())
		{
			SetName(mPersistentLevel->GetName());
		}

		LoadState = EWorldLoadState::BuildingActors;

		// UE: UWorld::StreamingLevels (ULevelStreaming) - registered, not loaded here.
		for (const FStreamingLevelDesc& Desc : StreamingDescs)
		{
			CLevelStreaming* Stream = AddStreamingLevel(Desc.Name, Desc.Path);
			if (Stream)
			{
				// UE: bShouldBeLoaded = true；真正加载在 UpdateLevelStreaming 里做
				Stream->RequestLoad();
			}
		}
	}

	void CWorld::CollectVisibleMeshes(const FSceneView& View,
										std::vector<FMeshBatch>& OutSky, 
										std::vector<FMeshBatch>& OutOpaque,
										std::vector<FMeshBatch>& OutTranslucent)
	{
		// 渲染线程。顺序很关键：
		//   1) 先把游戏线程投递过来的更新（Add / SetTransform / SetVisibility）
		//      应用到场景镜像上 —— 对应 UE 渲染线程帧首执行渲染命令队列；
		//   2) 再从镜像里收集批次（并在收集时按透明/不透明直接分流）。
		//
		// 这样渲染线程全程只碰 FScene / FPrimitiveSceneProxy，不再读
		// PersistentLevel 里的 CActor / CComponent（它们归游戏线程所有，
		// 主线程 Tick 会改它们的 Transform、也会增删容器元素）。
		RenderCommands.Drain(Scene);
		Scene.CollectVisibleMeshes(View, OutSky, OutOpaque, OutTranslucent);
	}

	void CWorld::TickLoad()
	{
		if (LoadState == EWorldLoadState::UploadingGPU)
		{
			UploadGPUResources();
			InitActorsForPlay();
			LoadState = EWorldLoadState::Ready;
			if(OnLoadedFunc)
			{
				OnLoadedFunc(this);
			}
		}

	}

	void CWorld::Tick(float deltaSeconds)
	{
		if (mPersistentLevel)
		{
			for (CActor* Actor : mPersistentLevel->GetActors())
			{
				if (Actor && Actor->CanTick())
				{
					Actor->Tick(deltaSeconds);

					// 顺带 Tick 组件
					for (CComponent* Comp : Actor->GetComponents())
					{
						Comp->tick(deltaSeconds);
					}
				}
			}
		}
		UpdateLevelStreaming();
		for (CLevelStreaming* Stream : StreamingLevels)
		{
			if (Stream && Stream->IsLoaded())
			{
				CLevel* Lv = Stream->GetLevel();
				for (CActor* Actor : Lv->GetActors())
				{
					if (Actor && Actor->CanTick())
					{
						Actor->Tick(deltaSeconds);
					}
				}
			}
		}
		{
			std::lock_guard<std::mutex> Lock(ViewFamilyCritical);
			ViewFamily.ClearViews();
			CalcViewFamily(ViewFamily);
		}
	}

	CLevelStreaming* CWorld::AddStreamingLevel(const std::string& LevelName, const std::string& FilePath)
	{
		CLevelStreaming* LevelStreaming = new CLevelStreaming();
        LevelStreaming->Initialise(LevelName, FilePath);
        StreamingLevels.push_back(LevelStreaming);
        return LevelStreaming;
	}

	void CWorld::RemoveStreamingLevel(const std::string& LevelName)
	{
		for (auto iter = StreamingLevels.begin(); iter != StreamingLevels.end(); ++iter)
		{
			CLevelStreaming* Stream = *iter;
			if (nullptr == Stream || Stream->GetLevelName() != LevelName)
			{
				continue;
			}
			if (CLevel* Lv = Stream->GetLevel())
			{
				Lv->Unload();
				SafeDelete(Lv);
			}
			SafeDelete(Stream);
			StreamingLevels.erase(iter);
			break;
		}
	}

	CLevelStreaming* CWorld::GetStreamingLevel(const std::string& LevelName) const
	{
		for (CLevelStreaming* LevelSteam : StreamingLevels)
		{
			if (LevelSteam->GetLevelName() == LevelName)
			{
				return LevelSteam;
			}
		}
		return nullptr;
	}

	void CWorld::CalcViewFamily(FSceneViewFamily& InOutFamily) const
	{
		if (nullptr == mPersistentLevel || EWorldLoadState::Ready != LoadState.load())
		{
			return;
		}
		const SWindowConfig* pCfg = GEngine->GetPlatform().getWindowConfigPtr();
		const float Aspect = (float)pCfg->nWidth / (float)pCfg->nHeight;
		for (CActor* Actor : mPersistentLevel->GetActors())
		{
			if (nullptr == Actor)
			{
				continue;
			}
			for (CComponent* Comp : Actor->GetComponents())
			{
				CCameraComponent* Camera = dynamic_cast<CCameraComponent*>(Comp);
				if (nullptr == Camera)
				{
					continue;
				}

				// UE: CalcSceneView 的值类型快照段 —— 组件 → FMinimalViewInfo，
				// 矩阵在这里生成（渲染线程只拿矩阵，不碰组件）。
				FMinimalViewInfo Info;
				Camera->GetCameraView(Info);

				const float CamAspect = (Info.AspectRatio > 0.0f) ? Info.AspectRatio : Aspect;
				FMatrix44 View, Proj;
				const Vec3F LookAt = Info.Location + Info.Rotation;   // 朝向 +Z（与灯同一约定）
				const Vec3F Up(0.0f, 1.0f, 0.0f);
				Math::buildMatrixLookAtLH(&View, &Info.Location, &LookAt, &Up);
				Math::buildMatrixPerspectiveFovLH(&Proj, Math::angleToRadian(Info.FOV), CamAspect, Info.NearZ, Info.FarZ);

				FSceneView NewView(View, Proj, Info.Location, Info.NearZ, Info.FarZ);
				InOutFamily.AddView(NewView);

				break;   // bring-up：每关卡取第一台相机（UE: 每玩家一台 → 一视图）
			}
		}
	}


	void CWorld::CopyViewFamilyTo(FSceneViewFamily& OutFamily) 
	{
		std::lock_guard<std::mutex> Lock(ViewFamilyCritical);
		OutFamily = ViewFamily;
	}

	void CWorld::InitActorsForPlay()
	{
		if (!mPersistentLevel)
		{
			return;
		}
		for (CActor* Actor : mPersistentLevel->GetActors())
		{
			if (nullptr == Actor)
			{
				continue;
			}

			// BeginPlay 可能改 Transform —— 此时组件还没注册（RenderProxyId == 0），
			// 那些改动会被直接丢弃；紧接着下面创建的 proxy 会带上最终值，不会丢。
			Actor->BeginPlay();

			// UE: AActor::RegisterAllComponents → UActorComponent::RegisterComponentWithWorld。
			// 纯多态分发：CWorld 不认识任何具体组件类型 —— 以后新增可绘制组件
			// 只需覆写 CreateSceneProxy，这里一行不用改。
			for (CComponent* Comp : Actor->GetComponents())
			{
				if (Comp)
				{
					Comp->RegisterComponentWithWorld(this);
				}
			}
		}
	}

	void CWorld::UploadGPUResources()
	{

	}

	void CWorld::UpdateLevelStreaming()
	{
		for (CLevelStreaming* Stream : StreamingLevels)
		{
			if (nullptr == Stream)
			{
				continue;
			}

			const EStreamingState State = Stream->GetState();
			// UE: UWorld::UpdateLevelStreaming —— Loading 状态做真正的加载。
			// 在游戏线程同步加载：CLevel::Load 解析 .me 建出 Actor/Component，
			// 随后必须逐个 BeginPlay + RegisterComponentWithWorld，图元才会进 FScene。
			if (EStreamingState::Loading == State && Stream->ShouldBeLoaded())
			{
				CLevel* Lv = Stream->GetLevel();
				if (nullptr == Lv)
				{
					Lv = new CLevel();
					if (!Lv->Load(Stream->GetFilePath()))
					{
						SafeDelete(Lv);
						Stream->SetShouldBeLoaded(false);
						Stream->SetState(EStreamingState::Unloaded);  // 失败不每帧重试
						continue;
					}
					Stream->SetLevel(Lv);
					// 与 InitActorsForPlay 一致：Actor 进场景的正确姿势
					for (CActor* Actor : Lv->GetActors())
					{
						if (nullptr == Actor)
						{
							continue;
						}
						Actor->BeginPlay();
						for (CComponent* Comp : Actor->GetComponents())
						{
							if (Comp)
							{
								Comp->RegisterComponentWithWorld(this);
							}
						}
					}
					Stream->SetState(EStreamingState::Loaded);
					continue;
				}
				// UE: 对 Unloading 的 level 做卸载
				if (EStreamingState::Unloading == State)
				{
					if (CLevel* UnLoadLv = Stream->GetLevel())
					{
						UnLoadLv->Unload();
						SafeDelete(UnLoadLv);
						Stream->SetLevel(nullptr);   // delete 后必须清，否则悬空
					}
					Stream->SetState(EStreamingState::Unloaded);
				}
			}
		}
	}

}
