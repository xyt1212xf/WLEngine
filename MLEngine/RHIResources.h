#pragma once
#include "Common.h"
#include "Refcount.h"
#include "RHIEnums.h"
#include "RHITypes.h"

namespace ML
{
	enum class EPixelFormat : uint8
	{
		R32_FLOAT, R32G32_FLOAT, R32G32B32_FLOAT, R32G32B32A32_FLOAT,
		R16G16B16A16_UNORM, R8G8B8A8_UNORM, D32_FLOAT,
	};

	enum class ERasterizerFillMode : uint8
	{
		Solid,
		Wireframe
	};

	enum class EPrimitiveTopologyType : uint8
	{
		Triangle,
		Line,
		Point
	};

	enum class EFilter : uint8
	{
		Point,
		Linear,
		Anisotropic
	};

	enum class ETextureAddressMode : uint8
	{
		Wrap,
		Clamp,
		Mirror
	};

	// UE: FVertexElement. Replaces D3D12_INPUT_ELEMENT_DESC in RHI-facing code.
	struct FVertexElement
	{
		const char*		SemanticName = nullptr;
		uint8			SemanticIndex = 0;
		EPixelFormat	Format = EPixelFormat::R32G32B32_FLOAT;
		uint8			StreamIndex = 0;
		uint32			Offset = 0;
		bool			bUseInstanceIndex = false;

		bool operator==(const FVertexElement& Other) const
		{
			if (SemanticName != Other.SemanticName && nullptr != SemanticName && nullptr != Other.SemanticName)
			{
				if (0 != strcmp(SemanticName, Other.SemanticName))
				{
					return false;
				}
			}
			else if (SemanticName != Other.SemanticName)
			{
				return false;
			}
			return	SemanticIndex == Other.SemanticIndex && Format == Other.Format &&
					StreamIndex == Other.StreamIndex && Offset == Other.Offset &&
					bUseInstanceIndex == Other.bUseInstanceIndex;
		}
	};
	class CShader;   // forward only: RHIResources.h does NOT include d3d12.h

	// API-agnostic binding layout. Root signature itself stays a D3D12 detail;
	// only the *layout* crosses the boundary (UE derives this from shaders).
	struct FRHIRootBindingLayout
	{
		static constexpr uint32 MaxStaticSamplers = 6;
		struct FStaticSampler
		{
			EFilter Filter = EFilter::Linear;
			ETextureAddressMode AddressU = ETextureAddressMode::Wrap;
			ETextureAddressMode AddressV = ETextureAddressMode::Wrap;
			ETextureAddressMode AddressW = ETextureAddressMode::Wrap;
			uint8 ShaderRegister = 0;
			uint8 MaxAnisotropy = 1;
		};
		uint32 PrimitiveCBCount = 0;
		uint32 LightingCount = 0;
		uint32 SRVDescriptorCount = 0;
		uint32 SamplerDescriptorCount = 0;
		uint32 StaticSamplerCount = 0;
		FStaticSampler StaticSamplers[MaxStaticSamplers] = {};

		bool operator==(const FRHIRootBindingLayout& Other) const
		{
			if (PrimitiveCBCount != Other.PrimitiveCBCount || LightingCount != Other.LightingCount ||
				SRVDescriptorCount != Other.SRVDescriptorCount ||
				SamplerDescriptorCount != Other.SamplerDescriptorCount ||
				StaticSamplerCount != Other.StaticSamplerCount)
			{
				return false;
			}
			for (uint32 i = 0; i < StaticSamplerCount; ++i)
			{
				const FStaticSampler& A = StaticSamplers[i];
				const FStaticSampler& B = Other.StaticSamplers[i];
				if (A.Filter != B.Filter || A.AddressU != B.AddressU || A.AddressV != B.AddressV ||
					A.AddressW != B.AddressW || A.ShaderRegister != B.ShaderRegister ||
					A.MaxAnisotropy != B.MaxAnisotropy)
				{
					return false;
				}
			}
			return true;
		}
		uint64 GetHash() const;
	};

	// UE5.6: FGraphicsPipelineStateInitializer - all fields API-agnostic.
	struct FGraphicsPipelineStateInitializer
	{
		CShader* VS = nullptr;
		CShader* PS = nullptr;
		std::vector<FVertexElement> InputLayout;
		FRHIRootBindingLayout RootBinding;

		ERasterizerFillMode FillMode = ERasterizerFillMode::Solid;
		CULL_MODE CullMode = CULL_MODE_NONE;          // DeviceHeader.h is already API-agnostic
		EBlendMode BlendMode = EBlendMode::BLEND_Opaque;
		EMeshPass Pass = EMeshPass::BasePass;

		EPixelFormat DepthStencilFormat = EPixelFormat::D32_FLOAT;
		EPixelFormat RenderTargetFormat = EPixelFormat::R8G8B8A8_UNORM;
		EPrimitiveTopologyType TopologyType = EPrimitiveTopologyType::Triangle;
		uint32 SampleCount = 1;

		bool operator==(const FGraphicsPipelineStateInitializer& O) const;
		bool operator!=(const FGraphicsPipelineStateInitializer& O) const { return !(*this == O); }
		uint64 GetHash() const;
	};


	// ---------- The abstract PSO (UE: FRHIGraphicsPipelineState : FRHIResource) ----------
	// No D3D12 types here. Binding / native-handle access lives on the D3D12 subclass
	// and is reached through FRHICommandList (or a confined bridge) in the backend.
	class CRHIGraphicsPipelineState : public CRefcount
	{
	public:
		virtual ~CRHIGraphicsPipelineState() = default;
		virtual bool IsValid() const = 0;
		virtual const FRHIBindingSlots& GetBindingSlots() const = 0;
	};

	CRHIGraphicsPipelineState* RHICreateGraphicsPipelineState(const FGraphicsPipelineStateInitializer& Init);

	uint64 HashInputLayout(const std::vector<FVertexElement>& Layout);

}
