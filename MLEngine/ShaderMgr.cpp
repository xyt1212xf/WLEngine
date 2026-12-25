#include "ShaderMgr.h"
#include "GlobalShader.h"

namespace ML
{
	static bool TryCompileFromSearchPaths(CShader* pShader, const std::string& SourceFile, const std::string& EntryPoint, const std::string& Target)
	{
		static const char* SearchDirs[] =
		{
			"Shaders/",
			"",
			"../../../MLEngine/Shaders/",
		};
		for (const char* Dir : SearchDirs)
		{
			if (pShader->CompileFromFile(std::string(Dir) + SourceFile, EntryPoint, Target))
			{
				return true;
			}
		}
		return false;
	}
	bool CShaderMgr::Init()
	{
		bool bAllOk = true;
		for (const auto& Pair : CGlobalShaderMap::GetTypes())
		{
			const FGlobalShaderType& Type = Pair.second;

			if (mInstances.find(Type.Name) != mInstances.end())
			{
				continue;
			}
			if (nullptr == Type.CreateFn)
			{
				bAllOk = false;
				continue;
			}

			CGlobalShader* pShader = Type.CreateFn();
			if (!TryCompileFromSearchPaths(pShader, Type.SourceFile, Type.EntryPoint, Type.Target))
			{
				OutputDebugStringA(("GlobalShader compile failed: " + Type.Name + "\n").c_str());
				delete pShader;
				bAllOk = false;
				continue;
			}
			pShader->mShaderName = Type.Name;
			mInstances[Type.Name] = pShader;
		}
		return bAllOk;
	}

	void CShaderMgr::Shutdown()
	{
		for (auto& Pair : mInstances)
		{
			SafeDelete(Pair.second);
		}
		mInstances.clear();
	}

	CGlobalShader* CShaderMgr::GetShader(const std::string& Name) const
	{
		auto It = mInstances.find(Name);
		return (It != mInstances.end()) ? It->second : nullptr;
	}
}
