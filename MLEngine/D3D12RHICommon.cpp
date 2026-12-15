#include "D3D12RHICommon.h"
#include "DX12Device.h"

namespace ML
{
	CD3D12DeviceChild::CD3D12DeviceChild(CDX12RHIDevice* InParentDevice)
		: CD3D12SingleNodeGPUObject(
			InParentDevice ? InParentDevice->GetParentAdapter() : nullptr,
			InParentDevice ? InParentDevice->GetGPUMask() : FRHIGPUMask::GPU0())
		, mpParentDevice(InParentDevice)
	{
	}
}
