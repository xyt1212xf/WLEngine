#include "StaticMesh.h"
#include "MeshAttributes.h"
#include "VertexStreamFactory.h"
#include "Material.h"
#include "MaterialMgr.h"
#include "MLEngine.h"
#include "DeferredDestroyQueue.h"
#include "GraphicPlug.h"

namespace ML
{
	static void DeferDestroyLODs(std::vector<CStaticMeshLODResources*>&& InLODs)
	{
		if (InLODs.empty())
		{
			return;
		}
		CGraphicPlug* pPlug = GEngine ? GEngine->GetPlugs<CGraphicPlug>() : nullptr;
		CRHIDevice* Device = pPlug ? pPlug->GetDevice() : nullptr;
		const uint64 Fence = Device ? Device->GetPendingFrameFenceValue() + 1 : 0;
		CFenceDeferredDestroyQueue::Get().Enqueue(
			[LODs = std::move(InLODs)]() mutable
			{
				for (CStaticMeshLODResources* LOD : LODs)
				{
					SafeDelete(LOD);   // 析构里释放 VB/IB，GPU 读完后才真正还显存
				}
			}, Fence);
	}

	CStaticMesh::CStaticMesh()
	{
		// UE: no type tag - the class IS the type (UClass*). See
		// CStreamableRenderAsset header for why the old tag/UUID fields
		// were removed.
	}

	CStaticMesh::~CStaticMesh()
	{
		for (int32 i = 0; i < SourceModels.size(); ++i)
		{
			SafeDelete(SourceModels[i]);
		}
		SourceModels.clear();
		DeferDestroyLODs(std::move(RenderData)); 
		RenderData.clear();
	}

	int32 CStaticMesh::AddSourceModel()
	{
		CStaticMeshDescription* Model = new CStaticMeshDescription();
		SourceModels.push_back(Model);
		return (int32)SourceModels.size()-1;
	}

	CStaticMeshDescription* CStaticMesh::GetSourceModel(int32 LODIndex)
	{
		if (LODIndex < 0 || LODIndex >= SourceModels.size())
		{
			return nullptr;
		}
		return SourceModels[LODIndex];
	}

	void CStaticMesh::Build()
	{
		DeferDestroyLODs(std::move(RenderData));   // 旧 LOD 显存等 GPU 读完再释放
		RenderData.clear();

		for (int32 i = 0; i < SourceModels.size(); ++i)
		{
			CStaticMeshDescription* SrcModel = SourceModels[i];
			if (nullptr == SrcModel)
			{
				continue;
			}

			CMeshAttributes Attrs;
			Attrs.BakeFromDescription(SrcModel->GetMeshDescription());
			if (!Attrs.IsValid())
			{
				continue;
			}

			CStaticMeshLODResources* LOD = new CStaticMeshLODResources();
			LOD->InitResources(Attrs);
			RenderData.push_back(LOD);
		}
	}

	CStaticVertexFactory* CStaticMesh::GetVertexFactory(int32 LODIndex) const
	{
		if (LODIndex < 0 || LODIndex >= RenderData.size())
		{
			return nullptr;
		}
		return RenderData[LODIndex]->VertexFactory;
	}

	CStaticMeshLODResources* CStaticMesh::GetRenderData(int32 LODIndex) const
	{
		if (LODIndex < 0 || LODIndex >= RenderData.size())
		{
			return nullptr;
		}
		return RenderData[LODIndex];
	}

	int32 CStaticMesh::AddMaterialSlot(const std::string& InName)
	{
		FStaticMaterialSlot Slot;
		Slot.Name = InName;
		Slot.Material = GEngine ? GEngine->GetMgr<CMaterialMgr>()->GetDefaultMaterial() : nullptr;
		MaterialSlots.push_back(Slot);
		return (int32)MaterialSlots.size() - 1;
	}

	CMaterial* CStaticMesh::GetMaterialForSection(int32 SectionIndex) const
	{
		CMaterialMgr* MatMgr = GEngine ? GEngine->GetMgr<CMaterialMgr>() : nullptr;
		CMaterial* Fallback = MatMgr ? MatMgr->GetDefaultMaterial() : nullptr;
		if (SectionIndex < 0 || SectionIndex >= MaterialSlots.size())
		{
			return Fallback;
		}
		CMaterial* M = MaterialSlots[SectionIndex].Material;
		return M ? M : Fallback;
	}
}
