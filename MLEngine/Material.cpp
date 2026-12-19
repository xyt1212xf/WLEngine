#include "Material.h"
#include "Texture2D.h"
#include "Shader.h"
#include "GlobalShader.h"
#include "ShaderMgr.h"
#include "MLEngine.h"
#include "PipelineState.h"
#include "Refcount.h"
#include "VertexStreamFactory.h"



namespace ML
{
	// CULL_MODE (DeviceHeader.h) -> D3D12_CULL_MODE (d3d12.h): both NONE=1/FRONT=2/BACK=3.
	// Map by symbol rather than static_cast so the two enums stay decoupled if either changes.
	D3D12_CULL_MODE ToD3D12CullMode(CULL_MODE InMode) 
	{
		switch (InMode)
		{
		case CULL_MODE_FRONT: return D3D12_CULL_MODE_FRONT;
		case CULL_MODE_BACK:  return D3D12_CULL_MODE_BACK;
		case CULL_MODE_NONE:
		default:              return D3D12_CULL_MODE_NONE;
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

	CPipelineState* CMaterial::GetPipelineState(const CVertexStreamFactory* InVertexFactory, bool bWireframe/*=false*/, CULL_MODE cullmode/*=CULL_MODE_NONE*/, EMeshPass Pass /*= EMeshPass::BasePass*/)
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
		Init.InputLayout = *LayoutPtr;
		Init.RootSigDesc = BuildRootSignatureDesc();
		Init.FillMode = bWireframe ? D3D12_FILL_MODE_WIREFRAME : D3D12_FILL_MODE_SOLID;
		Init.CullMode = ToD3D12CullMode(cullmode);
		Init.BlendMode = BlendMode;
		Init.Pass = Pass;
		// DepthStencilFormat / RenderTargetFormat / TopologyType / SampleCount keep defaults.

		return FPipelineStateCache::Get().GetOrCreate(Init,
			[this](const FGraphicsPipelineStateInitializer& InInit) -> CPipelineState*
			{
				return CreatePipelineState(InInit);
			});
	}

	CPipelineState* CMaterial::CreatePipelineState(const FGraphicsPipelineStateInitializer& Init)
	{
		CPipelineState* PSO = new CPipelineState();
		if (!PSO->Create(Init))
		{
			OutputDebugStringA("CMaterial::CreatePipelineState: PSO creation failed\n");
			SafeDelete(PSO);
			return nullptr;
		}
		return PSO;
	}

	FRootSignatureDesc CMaterial::BuildRootSignatureDesc() const
	{
		FRootSignatureDesc Desc;
		Desc.PrimitiveCBCount = 1;
		Desc.LightingCount = 16;
		Desc.SRVDescriptorCount = bUsesBaseColorTexture ? 1u : 0u;
		Desc.SamplerDescriptorCount = 0;

		auto FillStaticSampler = [&](UINT Slot, D3D12_FILTER Filter,
			D3D12_TEXTURE_ADDRESS_MODE Addr, UINT ShaderReg)
			{
				D3D12_STATIC_SAMPLER_DESC& S = Desc.StaticSamplers[Slot];
				S.Filter = Filter;
				S.AddressU = S.AddressV = S.AddressW = Addr;
				S.MipLODBias = 0.0f;
				S.MaxAnisotropy = (Filter == D3D12_FILTER_ANISOTROPIC) ? 4u : 1u;
				S.ComparisonFunc = D3D12_COMPARISON_FUNC_LESS;
				S.BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_BLACK;
				S.MinLOD = 0.0f; S.MaxLOD = D3D12_FLOAT32_MAX;
				S.ShaderRegister = ShaderReg;
				S.RegisterSpace = 0;
				S.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
				S.BorderColor = (Slot == FRootSignatureDesc::MaxStaticSamplers)
					? D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE : D3D12_STATIC_BORDER_COLOR_OPAQUE_BLACK;
			};

		FillStaticSampler(0, D3D12_FILTER_MIN_MAG_MIP_POINT, D3D12_TEXTURE_ADDRESS_MODE_WRAP, 0);
		FillStaticSampler(1, D3D12_FILTER_MIN_MAG_MIP_POINT, D3D12_TEXTURE_ADDRESS_MODE_CLAMP, 1);
		FillStaticSampler(2, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_WRAP, 2);
		FillStaticSampler(3, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_CLAMP, 3);
		FillStaticSampler(4, D3D12_FILTER_ANISOTROPIC, D3D12_TEXTURE_ADDRESS_MODE_WRAP, 4);
		FillStaticSampler(5, D3D12_FILTER_ANISOTROPIC, D3D12_TEXTURE_ADDRESS_MODE_CLAMP, 5);
		Desc.StaticSamplerCount = FRootSignatureDesc::MaxStaticSamplers;
		return Desc;
	}

	void CMaterial::ReleasePipelineStates()
	{
		mVertexShader = nullptr;
		mPixelShader  = nullptr;
	}
}
