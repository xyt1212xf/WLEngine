#include "RHIResources.h"
namespace ML
{
	namespace
	{
		inline uint64 CombineHash64(uint64 Seed, uint64 Val)
		{
			return Seed ^ (Val + 0x9E3779B97F4A7C15ULL + (Seed << 6) + (Seed >> 2));
		}



	}

	uint64 HashInputLayout(const std::vector<FVertexElement>& Layout)
	{
		uint64 Hash = 0xcbf29ce484222325ull;
		auto Mix = [&Hash](const void* Data, size_t Size)
			{
				const uint8* B = reinterpret_cast<const uint8*>(Data);
				for (size_t i = 0; i < Size; ++i) { Hash ^= B[i]; Hash *= 0x100000001b3ull; }
			};
		for (const FVertexElement& E : Layout)
		{
			Mix(E.SemanticName, strlen(E.SemanticName));
			Mix(&E.SemanticIndex, sizeof(E.SemanticIndex));
			Mix(&E.Format, sizeof(E.Format));
			Mix(&E.StreamIndex, sizeof(E.StreamIndex));
			Mix(&E.Offset, sizeof(E.Offset));
			Mix(&E.bUseInstanceIndex, sizeof(E.bUseInstanceIndex));
		}
		return Hash;
	}

	bool FGraphicsPipelineStateInitializer::operator==(const FGraphicsPipelineStateInitializer& Other) const
	{
		if (VS != Other.VS || PS != Other.PS || FillMode != Other.FillMode || CullMode != Other.CullMode ||
			BlendMode != Other.BlendMode || Pass != Other.Pass ||
			DepthStencilFormat != Other.DepthStencilFormat || RenderTargetFormat != Other.RenderTargetFormat ||
			TopologyType != Other.TopologyType || SampleCount != Other.SampleCount ||
			!(RootBinding == Other.RootBinding) || InputLayout.size() != Other.InputLayout.size()) return false;
		for (size_t i = 0; i < InputLayout.size(); ++i)
		{
			if (!(InputLayout[i] == Other.InputLayout[i]))
			{
				return false;
			}
		}
		return true;
	}

	uint64 FRHIRootBindingLayout::GetHash() const
	{
		uint64 Key = 0xcbf29ce484222325ull;
		Key = CombineHash64(Key, PrimitiveCBCount);
		Key = CombineHash64(Key, LightingCount);
		Key = CombineHash64(Key, SRVDescriptorCount);
		Key = CombineHash64(Key, SamplerDescriptorCount);
		Key = CombineHash64(Key, StaticSamplerCount);
		for (uint32 i = 0; i < StaticSamplerCount && i < MaxStaticSamplers; ++i)
		{
			const FStaticSampler& S = StaticSamplers[i];
			Key = CombineHash64(Key, static_cast<uint64>(S.Filter));
			Key = CombineHash64(Key, static_cast<uint64>(S.AddressU));
			Key = CombineHash64(Key, static_cast<uint64>(S.AddressV));
			Key = CombineHash64(Key, static_cast<uint64>(S.AddressW));
			Key = CombineHash64(Key, S.ShaderRegister);
			Key = CombineHash64(Key, S.MaxAnisotropy);
		}
		return Key;
	}

	uint64 FGraphicsPipelineStateInitializer::GetHash() const
	{
		uint64 Key = 0xcbf29ce484222325ull;
		Key = CombineHash64(Key, reinterpret_cast<uint64>(VS));
		Key = CombineHash64(Key, reinterpret_cast<uint64>(PS));
		Key = CombineHash64(Key, HashInputLayout(InputLayout));
		Key = CombineHash64(Key, static_cast<uint64>(FillMode));
		Key = CombineHash64(Key, static_cast<uint64>(CullMode));
		Key = CombineHash64(Key, static_cast<uint64>(BlendMode));
		Key = CombineHash64(Key, static_cast<uint64>(Pass));
		Key = CombineHash64(Key, static_cast<uint64>(DepthStencilFormat));
		Key = CombineHash64(Key, static_cast<uint64>(RenderTargetFormat));
		Key = CombineHash64(Key, static_cast<uint64>(TopologyType));
		Key = CombineHash64(Key, SampleCount);
		Key = CombineHash64(Key, RootBinding.GetHash());
		return Key;
	}


}
