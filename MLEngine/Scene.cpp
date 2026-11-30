#include "Scene.h"
#include "StaticMeshComponent.h"
#include "StaticMesh.h"
#include "StaticMeshResources.h"
#include "ViewMatrices.h"
#include "Material.h"
#include "LightSceneProxy.h"
#include "LightSceneInfo.h"
#include "SkyLightSceneProxy.h"  
#include "LightComponent.h"
#include "SkyLightComponent.h"

namespace ML
{
	static std::atomic<uint32> GNextSceneProxyId{ 1 };
	static std::atomic<uint32> GNextLightProxyId{ 1 };
	uint32 AllocateSceneProxyId()
	{
		return GNextSceneProxyId.fetch_add(1);
	}

	uint32 AllocateLightSceneProxyId()
	{
		return GNextLightProxyId.fetch_add(1);
	}

	CPrimitiveSceneProxy::CPrimitiveSceneProxy(uint32 InId, CMesh* InMesh, CMeshLODResources* InLOD, CVertexStreamFactory* InVF, CMaterial* InMaterial, const FMatrix44& InWorldMatrix, uint32 InSectionIndex /*= 0*/, bool bInVisible /*= true*/)
	: Id(InId)
	{
		Mesh = InMesh;
		LOD = InLOD;
		VertexFactory = InVF;
		Material = InMaterial;
		WorldMatrix = InWorldMatrix;
		SectionIndex = InSectionIndex;
		bVisible = bInVisible;
		if (LOD)
		{
			Element.FirstIndex = 0;
			Element.NumIndices = LOD->NumIndices;
			Element.BaseVertex = 0;
			Element.InstanceCount = 1;
		}
		LocalBounds.Origin = LOD ? LOD->GetBoundsOrigin() : Vec3F(0.0f, 0.0f, 0.0f);
		LocalBounds.SphereRadius = LOD ? LOD->GetBoundsRadius() : 0.0f;

		WorldBounds = FBoxSphereBounds::TransformBy(LocalBounds, WorldMatrix);
	}

	const FBoxSphereBounds& CPrimitiveSceneProxy::GetWorldBounds() const
	{
		return WorldBounds;
	}

	void CPrimitiveSceneProxy::SetWorldMatrix(const FMatrix44& InWorldMatrix)
	{
		WorldMatrix = InWorldMatrix;
		WorldBounds = FBoxSphereBounds::TransformBy(LocalBounds, InWorldMatrix);
	}

	bool CPrimitiveSceneProxy::GetMeshBatch(FMeshBatch& OutBatch) const
	{
		// LOD / VertexFactory 为空说明网格没烘好，直接跳过。
		if (!bVisible || nullptr == LOD || nullptr == VertexFactory)
		{
			return false;
		}

		OutBatch.Mesh = Mesh;
		OutBatch.LOD = LOD;
		OutBatch.VertexFactory = VertexFactory;
		OutBatch.Material = Material;
		OutBatch.WorldMatrix = WorldMatrix;
		OutBatch.SectionIndex = SectionIndex;
		OutBatch.Element = Element;
		return true;
	}

	//-----------------------------------------------------------------
	// FScene
	//-----------------------------------------------------------------
	CScene::~CScene()
	{
		Release();
	}

	CPrimitiveSceneProxy* CScene::Find(uint32 ProxyId) const
	{
		auto It = IndexById.find(ProxyId);
		if (It == IndexById.end())
		{
			return nullptr;
		}
		const std::vector<CPrimitiveSceneProxy*>& Vec = Bucket(It->second.first);
		return Vec[It->second.second];
	}

	CScene::EProxyBucket CScene::Classify(const CMaterial* Material)
	{
		if (Material && Material->IsSky())
		{
			return EProxyBucket::Sky;
		}
		if (Material && Material->IsTranslucent())
		{
			return EProxyBucket::Translucent;
		}
		return EProxyBucket::Opaque;
	}

	std::vector<ML::CPrimitiveSceneProxy*>& CScene::Bucket(EProxyBucket Tag)
	{
		switch (Tag)
		{
		case EProxyBucket::Sky:         return SkyProxies;
		case EProxyBucket::Translucent: return TranslucentProxies;
		default:                        return OpaqueProxies;
		}
	}

	const std::vector<ML::CPrimitiveSceneProxy*>& CScene::Bucket(EProxyBucket Tag) const
	{
		switch (Tag)
		{
		case EProxyBucket::Sky:         return SkyProxies;
		case EProxyBucket::Translucent: return TranslucentProxies;
		default:                        return OpaqueProxies;
		}
	}

	void CScene::RebuildIndex()
	{
		IndexById.clear();
		for (size_t i = 0; i < OpaqueProxies.size(); ++i)
		{
			IndexById[OpaqueProxies[i]->GetId()] = { EProxyBucket::Opaque, i };
		}
		for (size_t i = 0; i < TranslucentProxies.size(); ++i)
		{
			IndexById[TranslucentProxies[i]->GetId()] = { EProxyBucket::Translucent, i };
		}
		for (size_t i = 0; i < SkyProxies.size(); ++i)
		{
			IndexById[SkyProxies[i]->GetId()] = { EProxyBucket::Sky, i };
		}
	}

	void CScene::AddPrimitive(CPrimitiveSceneProxy* Proxy)
	{
		if (nullptr == Proxy)
		{
			return;
		}
		// 幂等：同 id 重复注册先移除旧的，否则旧的那份会泄漏。
		RemovePrimitive(Proxy->GetId());

		// 分类在注册这一刻完成：材质是否透明只判断一次，之后两桶各自存放，
		// 渲染时直接按桶取，不再每帧判断（UE: 图元注册时即决定进哪个 mesh-pass 列表）。
		// 无材质的 proxy 归入不透明桶，由 CollectVisibleMeshes 在展开时跳过。
		const EProxyBucket BucketTag = Classify(Proxy->Material);
		IndexById[Proxy->GetId()] = { BucketTag, Bucket(BucketTag).size() };
		Bucket(BucketTag).push_back(Proxy);
	}

	void CScene::RemovePrimitive(uint32 ProxyId)
	{
		auto It = IndexById.find(ProxyId);
		if (It == IndexById.end())
		{
			return;
		}

		std::vector<CPrimitiveSceneProxy*>& Vec = Bucket(It->second.first);
		const size_t Index = It->second.second;

		// 防御：下标越界或槽位 id 不符时，三桶按 id 线性找回（逻辑同原版）。
		if (Index >= Vec.size() || nullptr == Vec[Index] || Vec[Index]->GetId() != ProxyId)
		{
			bool bFound = false;
			for (EProxyBucket Tag : { EProxyBucket::Opaque, EProxyBucket::Translucent, EProxyBucket::Sky })
			{
				std::vector<CPrimitiveSceneProxy*>& pBucket = Bucket(Tag);
				for (size_t i = 0; i < pBucket.size(); ++i)
				{
					if (pBucket[i] && pBucket[i]->GetId() == ProxyId)
					{
						SafeDelete(pBucket[i]);
						pBucket.erase(pBucket.begin() + i);
						bFound = true;
						break;
					}
				}
				if (bFound)
				{
					break;
				}
			}
			IndexById.erase(It);
			if (bFound)
			{
				RebuildIndex();
			}
			return;
		}

		SafeDelete(Vec[Index]);
		Vec.erase(Vec.begin() + Index);
		IndexById.erase(It);
		RebuildIndex();
	}


	void CScene::RemovePrimitives(const std::vector<uint32>& ProxyIds)
	{
		bool bAnyRemoved = false;
		for (uint32 Id : ProxyIds)
		{
			auto It = IndexById.find(Id);
			if (It == IndexById.end())
			{
				continue;
			}
			std::vector<CPrimitiveSceneProxy*>& Vec = Bucket(It->second.first);
			SafeDelete(Vec[It->second.second]);
			Vec[It->second.second] = nullptr;
			IndexById.erase(It);
			bAnyRemoved = true;
		}

		if (bAnyRemoved)
		{
			for (EProxyBucket Tag : { EProxyBucket::Opaque, EProxyBucket::Translucent, EProxyBucket::Sky })
			{
				std::vector<CPrimitiveSceneProxy*>& pBucket = Bucket(Tag);
				pBucket.erase(std::remove(pBucket.begin(), pBucket.end(), nullptr), pBucket.end());
			}
			RebuildIndex();
		}
	}

	void CScene::ReclassifyPrimitive(uint32 ProxyId)
	{
		auto It = IndexById.find(ProxyId);
		if (It == IndexById.end())
		{
			return;
		}

		const EProxyBucket OldTag = It->second.first;
		std::vector<CPrimitiveSceneProxy*>& OldVec = Bucket(OldTag);

		CPrimitiveSceneProxy* Proxy = nullptr;
		if (It->second.second < OldVec.size() && OldVec[It->second.second] &&
			OldVec[It->second.second]->GetId() == ProxyId)
		{
			Proxy = OldVec[It->second.second];
		}
		else
		{
			for (EProxyBucket Tag : { EProxyBucket::Opaque, EProxyBucket::Translucent, EProxyBucket::Sky })
			{
				for (CPrimitiveSceneProxy* P : Bucket(Tag))
				{
					if (P && P->GetId() == ProxyId)
					{
						Proxy = P;
						break;
					}
				}
				if (Proxy)
				{
					break;
				}
			}
		}
		if (nullptr == Proxy)
		{
			return;
		}

		const EProxyBucket NewTag = Classify(Proxy->Material);
		if (NewTag == OldTag)
		{
			return;
		}

		auto Pos = std::find(OldVec.begin(), OldVec.end(), Proxy);
		if (Pos == OldVec.end())
		{
			return;
		}
		OldVec.erase(Pos);
		Bucket(NewTag).push_back(Proxy);
		RebuildIndex();
	}

	void CScene::ReclassifyPrimitives(const std::vector<uint32>& ProxyIds)
	{
		if (ProxyIds.empty())
		{
			return;
		}

		struct FMove
		{
			CPrimitiveSceneProxy* Proxy;
			EProxyBucket NewTag;
		};

		std::vector<FMove> Moves;
		Moves.reserve(ProxyIds.size());

		for (uint32 Id : ProxyIds)
		{
			auto It = IndexById.find(Id);
			if (It == IndexById.end())
			{
				continue;
			}

			const EProxyBucket OldBucket = It->second.first;
			std::vector<CPrimitiveSceneProxy*>& pOldVec = Bucket(OldBucket);

			CPrimitiveSceneProxy* Proxy = nullptr;
			if (It->second.second < pOldVec.size() && pOldVec[It->second.second] &&
				pOldVec[It->second.second]->GetId() == Id)
			{
				Proxy = pOldVec[It->second.second];
			}
			else
			{
				for (EProxyBucket Tag : { EProxyBucket::Opaque, EProxyBucket::Translucent, EProxyBucket::Sky })
				{
					for (CPrimitiveSceneProxy* P : Bucket(Tag))
					{
						if (P && P->GetId() == Id) { Proxy = P; break; }
					}
					if (Proxy) break;
				}
			}
			if (nullptr == Proxy)
			{
				continue;
			}

			const EProxyBucket NewBucket = Classify(Proxy->Material);
			if (NewBucket == OldBucket)
			{
				continue;
			}

			IndexById.erase(It);
			Moves.push_back({ Proxy, NewBucket });
		}

		if (Moves.empty())
		{
			return;
		}

		for (const FMove& M : Moves)
		{
			for (EProxyBucket Tag : { EProxyBucket::Opaque, EProxyBucket::Translucent, EProxyBucket::Sky })
			{
				auto Pos = std::find(Bucket(Tag).begin(), Bucket(Tag).end(), M.Proxy);
				if (Pos != Bucket(Tag).end())
				{
					*Pos = nullptr;
					break;
				}
			}
		}
		for (EProxyBucket Tag : { EProxyBucket::Opaque, EProxyBucket::Translucent, EProxyBucket::Sky })
		{
			std::vector<CPrimitiveSceneProxy*>& pBucket = Bucket(Tag);
			pBucket.erase(std::remove(pBucket.begin(), pBucket.end(), nullptr), pBucket.end());
		}
		for (const FMove& M : Moves)
		{
			Bucket(M.NewTag).push_back(M.Proxy);
		}
		RebuildIndex();
	}

	void CScene::SetTransform(uint32 ProxyId, const FMatrix44& InWorldMatrix)
	{
		if (CPrimitiveSceneProxy* Proxy = Find(ProxyId))
		{
			Proxy->SetWorldMatrix(InWorldMatrix);
		}
	}

	void CScene::SetVisibility(uint32 ProxyId, bool bInVisible)
	{
		if (CPrimitiveSceneProxy* Proxy = Find(ProxyId))
		{
			Proxy->SetVisible(bInVisible);
		}
	}

	void CScene::CollectVisibleMeshes(const FSceneView& View,
										std::vector<FMeshBatch>& OutSky,
										std::vector<FMeshBatch>& OutOpaque,
										std::vector<FMeshBatch>& OutTranslucent) const
	{
		// P1: 这里放视锥/距离剔除（FViewMatrices 已备好，Bounds 在 LOD 上）。
		const FConvexVolume Frustum = FConvexVolume::FromViewProj(View.ViewMatrices.ViewProjMatrix);

		const auto bInView = [&Frustum, &View](const CPrimitiveSceneProxy* Proxy) -> bool
			{
				// 距离剔除（UE: FViewInfo 的 MaxViewCullDistance）
				const Vec3F D = Proxy->GetWorldBounds().Origin - View.ViewMatrices.ViewOrigin;
				if (D.x * D.x + D.y * D.y + D.z * D.z >
					(View.FarZ + Proxy->GetWorldBounds().SphereRadius) * (View.FarZ + Proxy->GetWorldBounds().SphereRadius))
				{
					return false;
				}
				// 视锥剔除（UE: FConvexVolume::IntersectSphere）
				return Frustum.IntersectSphere(Proxy->GetWorldBounds().Origin,
					Proxy->GetWorldBounds().SphereRadius);
			};

		for (const CPrimitiveSceneProxy* Proxy : SkyProxies)
		{
			if (nullptr == Proxy || !Proxy->IsVisible())
			{
				continue;
			}
			FMeshBatch Batch;
			if (Proxy->GetMeshBatch(Batch) && nullptr != Batch.Material)
			{
				OutSky.push_back(Batch);
			}
		}

		for (const CPrimitiveSceneProxy* Proxy : OpaqueProxies)
		{
			if (nullptr == Proxy || !Proxy->IsVisible() || !bInView(Proxy))
			{
				continue;
			}
			FMeshBatch Batch;
			if (Proxy->GetMeshBatch(Batch) && nullptr != Batch.Material)
			{
				OutOpaque.push_back(Batch);
			}
		}
		for (const CPrimitiveSceneProxy* Proxy : TranslucentProxies)
		{
			if (nullptr == Proxy || !Proxy->IsVisible() || !bInView(Proxy))
			{
				continue;
			}
			FMeshBatch Batch;
			if (Proxy->GetMeshBatch(Batch) && nullptr != Batch.Material)
			{
				OutTranslucent.push_back(Batch);
			}
		}
	}

	int32 CScene::GetNumPrimitives() const
	{
		return (int32)(OpaqueProxies.size() + TranslucentProxies.size() + SkyProxies.size());
	}

	void CScene::AddLight(CLightComponent* Light)
	{
		if (nullptr == Light)
		{
			return;
		}

		// UE: FScene::AddLight —— proxy 由组件虚函数工厂现场创建，场景从不
		// 认识具体 proxy 类型（Point/Spot 各自返回自己的子类）。
		CLightSceneProxy* LightProxy = Light->CreateSceneProxy();
		if (nullptr == LightProxy)
		{
			return;
		}

		CLightSceneInfo* LightSceneInfo = new CLightSceneInfo();
		LightSceneInfo->Proxy = LightProxy;
		LightProxy->SetLightSceneInfo(LightSceneInfo);   // UE: FLightSceneProxy::SetLightSceneInfo
		Light->SetSceneProxy(LightProxy);                // UE: 组件持有 proxy 回指（OnUnregister 用）

		std::unique_lock<std::shared_mutex> Lock(LightsLock);
		LightsArray.push_back(LightSceneInfo);
		if (ELightGPUType::Directional == LightProxy->GetLightType())
		{
			DirectionalLightsArray.push_back(LightSceneInfo);
		}
	}

	void CScene::RemoveLight(CLightComponent* Light)
	{
		if (nullptr == Light)
		{
			return;
		}

		CLightSceneProxy* Proxy = Light->GetSceneProxy();
		if (nullptr == Proxy)
		{
			return;
		}
		Light->SetSceneProxy(nullptr);   // UE: 注销后组件不再持有，对象归场景延迟删
		CLightSceneInfo* Info = Proxy->GetLightSceneInfo();

		{
			std::unique_lock<std::shared_mutex> Lock(LightsLock);
			for (size_t i = 0; i < LightsArray.size(); ++i)
			{
				if (LightsArray[i] && LightsArray[i]->Proxy == Proxy)
				{
					LightsArray.erase(LightsArray.begin() + i);
					break;
				}
			}
			for (size_t i = 0; i < DirectionalLightsArray.size(); ++i)
			{
				if (DirectionalLightsArray[i] && DirectionalLightsArray[i]->Proxy == Proxy)
				{
					DirectionalLightsArray.erase(DirectionalLightsArray.begin() + i);
					break;
				}
			}
		}
		if (nullptr == Info)
		{
			// 从未登记：渲染线程从未见过它，直接删安全
			SafeDelete(Proxy);
			return;
		}
		if (RenderCommands)
		{
			// 删除命令在渲染线程的 Drain（帧首）执行：此时上一帧的
			// Gather/Pack 已全部结束，解引用安全。
			RenderCommands->Enqueue([Info, Proxy](CScene&) mutable
				{
					SafeDelete(Info);
					SafeDelete(Proxy);
				});
		}
	}

	void CScene::SetSkyLight(CSkyLightSceneProxy* Light)
	{
		if (nullptr == Light)
		{
			return;
		}
		std::unique_lock<std::shared_mutex> Lock(LightsLock);
		SkyLight = Light;
		if (std::find(SkyLightsArray.begin(), SkyLightsArray.end(), Light) == SkyLightsArray.end())
		{
			SkyLightsArray.push_back(Light);
		}
	}

	void CScene::DisableSkyLight(CSkyLightSceneProxy* Light)
	{
		if (nullptr == Light)
		{
			return;
		}
		std::unique_lock<std::shared_mutex> Lock(LightsLock);
		if (SkyLight == Light)
		{
			SkyLight = nullptr;
		}
		auto It = std::find(SkyLightsArray.begin(), SkyLightsArray.end(), Light);
		if (It != SkyLightsArray.end())
		{
			SkyLightsArray.erase(It);
		}
	}

	void CScene::GatherLightsForView(const FSceneView& View, std::vector<CLightSceneInfo*>& OutLights) const
	{
		std::shared_lock<std::shared_mutex> Lock(LightsLock);

		const FConvexVolume Frustum = FConvexVolume::FromViewProj(View.ViewMatrices.ViewProjMatrix);
		const Vec3F& Eye = View.ViewMatrices.ViewOrigin;

		OutLights.clear();
		OutLights.reserve(LightsArray.size());   // 少一次扩容

		for (CLightSceneInfo* Info : LightsArray)
		{
			if (nullptr == Info || nullptr == Info->Proxy || !Info->Proxy->IsVisible())
			{
				continue;   // 可见性在此过滤，保证后续 Min 截断只作用于有效候选
			}
			Vec3F Center;
			float Radius = 0.0f;
			if (Info->Proxy->GetBoundingSphere(Center, Radius))
			{
				// 距离剔除（与 CollectVisibleMeshes 的图元剔除同式）
				const Vec3F D = Center - Eye;
				const float Reach = View.FarZ + Radius;
				if (D.x * D.x + D.y * D.y + D.z * D.z > Reach * Reach)
				{
					continue;
				}
				// 视锥剔除（UE: ViewFrustum.IntersectSphere）
				if (!Frustum.IntersectSphere(Center, Radius))
				{
					continue;
				}
			}
			OutLights.push_back(Info);
		}
	}

	CSkyLightSceneProxy* CScene::GetSkyLight() const
	{
		std::shared_lock<std::shared_mutex> Lock(LightsLock);
		return SkyLight;
	}

	void CScene::Release()
	{
		for (CPrimitiveSceneProxy* Proxy : OpaqueProxies)
		{
			SafeDelete(Proxy);
		}
		for (CPrimitiveSceneProxy* Proxy : TranslucentProxies)
		{
			SafeDelete(Proxy);
		}
		for (CPrimitiveSceneProxy* Proxy : SkyProxies)
		{
			SafeDelete(Proxy);
		}
		for (CLightSceneInfo* Info : LightsArray)
		{
			if (Info)
			{
				SafeDelete(Info->Proxy);
				SafeDelete(Info);
			}
		}
		SkyLightsArray.clear();
		SkyLight = nullptr;
		LightsArray.clear();
		DirectionalLightsArray.clear();
		SkyProxies.clear();
		OpaqueProxies.clear();
		TranslucentProxies.clear();
		IndexById.clear();
	}

	//-----------------------------------------------------------------
	// FRenderCommandQueue
	//-----------------------------------------------------------------
	void FRenderCommandQueue::Enqueue(FCommand InCommand)
	{
		if (!InCommand)
		{
			return;
		}
		std::lock_guard<std::mutex> Lock(mMutex);
		mPending.push_back(std::move(InCommand));
	}

	void FRenderCommandQueue::Drain(CScene& Scene)
	{
		std::vector<FCommand> Local;
		{
			// 只在交换缓冲区的瞬间持锁
			std::lock_guard<std::mutex> Lock(mMutex);
			Local.swap(mPending);
		}

		// 执行在锁外：游戏线程不会因为我们跑命令而被阻塞
		for (FCommand& Cmd : Local)
		{
			Cmd(Scene);
		}
	}
}
