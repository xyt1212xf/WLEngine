#pragma once

#include <cstdint>
#include <vector>
#include "D3D12RHICommon.h"
namespace ML
{
	class CDX12RHIDevice;
    class CD3D12Adapter 
    {
    public:
        CD3D12Adapter() = default;
		virtual ~CD3D12Adapter() = default;
		CDX12RHIDevice* GetDevice(uint32_t GPUIndex = 0) const
		{
			return GPUIndex < mDevices.size() ? mDevices[GPUIndex] : nullptr;
		}

		void AddDevice(CDX12RHIDevice* InDevice);


	private:
		std::vector<CDX12RHIDevice*> mDevices;
	};
}
