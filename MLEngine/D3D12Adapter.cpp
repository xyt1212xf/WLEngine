#include "D3D12Adapter.h"
namespace ML
{
	void CD3D12Adapter::AddDevice(CDX12RHIDevice* InDevice)
	{
		if (InDevice && mDevices.size() < 32)
		{
			mDevices.push_back(InDevice);
		}
	}

}
