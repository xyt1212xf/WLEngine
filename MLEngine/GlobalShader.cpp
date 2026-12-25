#include "GlobalShader.h"
namespace ML
{
	static std::unordered_map<std::string, FGlobalShaderType>& GetGlobalShaderTypeRegistry()
	{
		// 函数内静态：首次 RegisterType 时构造（静态初始化期），进程退出时销毁。
		// 只存不可变元数据，无编译产物、无销毁顺序问题。
		static std::unordered_map<std::string, FGlobalShaderType> Registry;
		return Registry;
	}

	bool CGlobalShaderMap::RegisterType(const FGlobalShaderType& InType)
	{
		std::unordered_map<std::string, FGlobalShaderType>& Registry = GetGlobalShaderTypeRegistry();
		if (Registry.find(InType.Name) != Registry.end())
		{
			return false;
		}
		Registry[InType.Name] = InType;
		return true;
	}

	const std::unordered_map<std::string, FGlobalShaderType>& CGlobalShaderMap::GetTypes()
	{
		return GetGlobalShaderTypeRegistry();
	}
}
