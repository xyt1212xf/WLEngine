#pragma once
#include "D3D12RHICommon.h"
namespace ML
{
	class CDX12RHIDevice;

	class CD3D12StateCache : public CD3D12DeviceChild
	{
	public:
		explicit CD3D12StateCache(CDX12RHIDevice* InParentDevice)
			: CD3D12DeviceChild(InParentDevice)
		{
		}
	};
}

