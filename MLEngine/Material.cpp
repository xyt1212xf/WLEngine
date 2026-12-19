#include "Material.h"
#include "Texture2D.h"
#include "Shader.h"
#include "GlobalShader.h"
#include "ShaderMgr.h"
#include "MLEngine.h"
#include "Refcount.h"
#include "VertexStreamFactory.h"
#include "PipelineStateCache.h"
#include "RHIResources.h"


namespace ML
{
	namespace
	{
		EPixelFormat FromDXGIFormat(DXGI_FORMAT F)
		{
			switch (F)
			{
			case DXGI_FORMAT_R32_FLOAT:          return EPixelFormat::R32_FLOAT;
			case DXGI_FORMAT_R32G32_FLOAT:       return EPixelFormat::R32G32_FLOAT;
			case DXGI_FORMAT_R32G32B32_FLOAT:    return EPixelFormat::R32G32B32_FLOAT;
			case DXGI_FORMAT_R32G32B32A32_FLOAT: return EPixelFormat::R32G32B32A32_FLOAT;
			case DXGI_FORMAT_R16G16B16A16_UNORM: return EPixelFormat::R16G16B16A16_UNORM;
			case DXGI_FORMAT_R8G8B8A8_UNORM:     return EPixelFormat::R8G8B8A8_UNORM;
			case DXGI_FORMAT_D32_FLOAT:
			default:                              return EPixelFormat::D32_FLOAT;
			}
		}

		std::vector<FVertexElement> ToVertexElements(const std::vector<D3D12_INPUT_ELEMENT_DESC>& Input)
		{
			std::vector<FVertexElement> Result;
			Result.reserve(Input.size());
			for (const D3D12_INPUT_ELEMENT_DESC& E : Input)
			{
				FVertexElement V;
				V.SemanticName = E.SemanticName;
				V.SemanticIndex = static_cast<uint8>(E.SemanticIndex);
				V.Format = FromDXGIFormat(E.Format);
				V.StreamIndex = static_cast<uint8>(E.InputSlot);
				V.Offset = E.AlignedByteOffset;
				V.bUseInstanceIndex = (E.InputSlotClass == D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA);
				Result.push_back(V);
			}
			return Result;
		}
	}

	CMaterial::CMaterial()
	{
	}

	CMaterial::~CMaterial()
	{
		ReleasePipelineStates();
	}

	bool CMaterial::initialise()
	{
		// Asset-level initialise stays empty: real GPU resources are created when
		// a draw first asks for the pipeline state.
		return true;
	}

	void CMaterial::SetShaders(const std::string& InVSName, const std::string& InPSName)
	{
		mVSName = InVSName;
		mPSName = InPSName;
	}

	void CMaterial::SetDefaultInputLayout(std::initializer_list<D3D12_INPUT_ELEMENT_DESC> Elements)
	{
		mDefaultInputLayout.assign(Elements.begin(), Elements.end());
	}

	void CMaterial::SetDefaultInputLayout(std::vector<D3D12_INPUT_ELEMENT_DESC>&& Elements)
	{
		mDefaultInputLayout = std::move(Elements);
	}

	void CMaterial::SetBaseColorTexture(CTexture2D* InTexture)
	{
		BaseColorTexture = InTexture;
	}

	bool CMaterial::HasBaseColorTexture() const
	{
		return nullptr != BaseColorTexture && BaseColorTexture->HasValidRHI();
	}

	const std::vector<D3D12_INPUT_ELEMENT_DESC>* CMaterial::SelectInputLayout(const CVertexStreamFactory* InVertexFactory) const
	{
		// Layout resolution order (see Material.h):
		//   priority 1: VertexFactory's layout (mesh-driven path)
		//   priority 2: material's own mDefaultInputLayout (fallback for Default Material at boot)
		// UE counterpart: FGraphicsPipelineStateInitializer merges layout at assembly time.
		if (InVertexFactory && InVertexFactory->HasInputLayout())
		{
			return &InVertexFactory->GetInputLayout();
		}
		if (!mDefaultInputLayout.empty())
		{
			return &mDefaultInputLayout;
		}
		return nullptr;
	}

	CRHIGraphicsPipelineState* CMaterial::GetPipelineState(const CVertexStreamFactory* InVertexFactory, bool bWireframe/*=false*/, CULL_MODE cullmode/*=CULL_MODE_NONE*/, EMeshPass Pass /*= EMeshPass::BasePass*/)
	{
		const std::vector<D3D12_INPUT_ELEMENT_DESC>* LayoutPtr = SelectInputLayout(InVertexFactory);
		if (nullptr == LayoutPtr)
		{
			return nullptr;
		}

		CShaderMgr* ShaderMgr = GEngine ? GEngine->GetMgr<CShaderMgr>() : nullptr;
		if (nullptr == ShaderMgr)
		{
			OutputDebugStringA("CMaterial::GetPipelineState: CShaderMgr is null. Engine not initialised?\n");
			return nullptr;
		}

		mVertexShader = ShaderMgr->GetShader(mVSName);
		mPixelShader = ShaderMgr->GetShader(mPSName);
		if (nullptr == mVertexShader || nullptr == mPixelShader)
		{
			OutputDebugStringA(("CMaterial::GetPipelineState: missing shader " + mVSName + " / " + mPSName + "\n").c_str());
			return nullptr;
		}

		FGraphicsPipelineStateInitializer Init;
		Init.VS = mVertexShader;
		Init.PS = mPixelShader;
		Init.InputLayout = ToVertexElements(*LayoutPtr);
		Init.RootBinding = BuildRootSignatureDesc();
		Init.FillMode = bWireframe ? ERasterizerFillMode::Wireframe : ERasterizerFillMode::Solid;
		Init.CullMode = cullmode;
		Init.BlendMode = BlendMode;
		Init.Pass = Pass;
		// DepthStencilFormat / RenderTargetFormat / TopologyType / SampleCount keep defaults.

		CRHIGraphicsPipelineState* Cached = FPipelineStateCache::Get().GetOrCreate(Init,
			[this](const FGraphicsPipelineStateInitializer& InInit) -> CRHIGraphicsPipelineState*
			{
				return CreatePipelineState(InInit);
			});
		return Cached;
	}

	CRHIGraphicsPipelineState* CMaterial::CreatePipelineState(const FGraphicsPipelineStateInitializer& Init)
	{
		CRHIGraphicsPipelineState* PSO = RHICreateGraphicsPipelineState(Init);
		if (nullptr == PSO)
		{
			OutputDebugStringA("CMaterial::CreatePipelineState: PSO creation failed\n");
		}
		return PSO;
	}

	FRHIRootBindingLayout CMaterial::BuildRootSignatureDesc() const
	{
		FRHIRootBindingLayout Desc;
		Desc.PrimitiveCBCount = 1;
		Desc.LightingCount = 16;
		Desc.SRVDescriptorCount = bUsesBaseColorTexture ? 1u : 0u;
		Desc.SamplerDescriptorCount = 0;

		auto FillStaticSampler = [&](uint32 Slot, EFilter Filter, ETextureAddressMode Addr, uint8 ShaderReg)
		{
			FRHIRootBindingLayout::FStaticSampler& S = Desc.StaticSamplers[Slot];
			S.Filter = Filter;
			S.AddressU = S.AddressV = S.AddressW = Addr;
			S.ShaderRegister = ShaderReg;
			S.MaxAnisotropy = (Filter == EFilter::Anisotropic) ? 4u : 1u;
		};
		FillStaticSampler(0, EFilter::Point,       ETextureAddressMode::Wrap,  0);
		FillStaticSampler(1, EFilter::Point,       ETextureAddressMode::Clamp, 1);
		FillStaticSampler(2, EFilter::Linear,      ETextureAddressMode::Wrap,  2);
		FillStaticSampler(3, EFilter::Linear,      ETextureAddressMode::Clamp, 3);
		FillStaticSampler(4, EFilter::Anisotropic, ETextureAddressMode::Wrap,  4);
		FillStaticSampler(5, EFilter::Anisotropic, ETextureAddressMode::Clamp, 5);
		Desc.StaticSamplerCount = FRHIRootBindingLayout::MaxStaticSamplers;
		return Desc;
	}

	void CMaterial::ReleasePipelineStates()
	{
		mVertexShader = nullptr;
		mPixelShader  = nullptr;
	}
}
