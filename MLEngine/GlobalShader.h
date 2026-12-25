#pragma once
#include "Shader.h"
#include "Mgr.h"
namespace ML
{
	class CGlobalShader;
	class CShaderMgr;

	using FGlobalShaderCreateFn = CGlobalShader * (*)();

	struct FGlobalShaderType
	{
		std::string				Name;
		std::string				SourceFile;
		std::string				EntryPoint;
		std::string				Target;
		FGlobalShaderCreateFn	CreateFn = nullptr;
	};

	class CGlobalShader : public CShader
	{
		friend class CShaderMgr;
	public:
		const std::string& GetShaderName() const { return mShaderName; }

	private:
		std::string mShaderName;
	};

	// Compile-time type registry only: IMPLEMENT_GLOBAL_SHADER registers immutable
		// FGlobalShaderType metadata during static initialization. All runtime state
		// (compiled shader instances) is owned by CShaderMgr.
	class CGlobalShaderMap
	{
	public:
		static bool RegisterType(const FGlobalShaderType& InType);
		static const std::unordered_map<std::string, FGlobalShaderType>& GetTypes();
	};

#define DECLARE_GLOBAL_SHADER(ClassName) \
	public: static const char* StaticShaderName() { return #ClassName; }

#define IMPLEMENT_GLOBAL_SHADER(ClassName, sourceFile, entryPoint, shaderTarget) \
	static CGlobalShader* _CreateGlobalShader_##ClassName() { return new ClassName(); } \
	static const bool _RegisteredGlobalShader_##ClassName = []() { \
		ML::FGlobalShaderType _Type; \
		_Type.Name		= #ClassName; \
		_Type.SourceFile= sourceFile; \
		_Type.EntryPoint= entryPoint; \
		_Type.Target	= shaderTarget; \
		_Type.CreateFn	= &_CreateGlobalShader_##ClassName; \
		return CGlobalShaderMap::RegisterType(_Type); \
	}();

}

