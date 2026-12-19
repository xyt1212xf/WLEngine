#pragma once
#include "Plug.h"
namespace ML
{
	class CRHIDevice;
	class CDX12RHIDevice;
	class CRenderer;
	class CMaterial;
	class CStaticVertexFactory;
	class CD3D12Adapter;

	class MLENGINE_API CGraphicPlug : public CPlug
	{
	public:
		CGraphicPlug();
		virtual ~CGraphicPlug();

		virtual bool Initialise() override final;
		virtual bool UnInitialise()override final;
		virtual void Process(float DeltaSeconds) const override final;
		virtual void Start() override final;

		CRHIDevice* GetDevice();
		CDX12RHIDevice* GetDX12Device();

		CMaterial* GetDefaultMaterial() const { return mpDefaultMaterial; }

		bool InitialiseDefaultMaterial();
		bool InitRenderer();

	private:
		CRHIDevice*		mpDeviceBase = nullptr;
		CDX12RHIDevice*	mpDX12Device = nullptr;
		CRenderer*		mpRenderer = nullptr;
		CMaterial*		mpDefaultMaterial = nullptr;
		CD3D12Adapter* mpAdapter = nullptr;
	};
}
