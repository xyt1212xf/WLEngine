#pragma once
#include "Common.h"

namespace ML
{
	class CD3D12Adapter;
	class CDX12RHIDevice;

	// 对标 UE5 的 FRHIGPUMask（RHI.h）：GPU 节点位掩码。
	// 这里给最小等价实现；若以后迁移 UE 的完整版本，接口保持一致即可。
	class FRHIGPUMask
	{
	public:
		using MaskType = uint32;
		constexpr FRHIGPUMask() = default;
		constexpr explicit FRHIGPUMask(MaskType InMask) : mMask(InMask)
		{
		}

		static constexpr FRHIGPUMask None()
		{
			return FRHIGPUMask(0u);
		}
		static constexpr FRHIGPUMask All()
		{
			return FRHIGPUMask(~0u);
		}
		static constexpr FRHIGPUMask GPU0()
		{
			return FRHIGPUMask(1u);
		}

		static constexpr FRHIGPUMask FromIndex(uint32 InIndex)
		{
			assert(InIndex < 32);
			return FRHIGPUMask(1u << InIndex);
		}

		constexpr bool Overlaps(FRHIGPUMask Other) const { return (mMask & Other.mMask) != 0u; }
		constexpr bool Contains(FRHIGPUMask Other) const { return (mMask & Other.mMask) == Other.mMask; }
		constexpr bool IsEmpty() const { return mMask == 0u; }

		constexpr uint32 GetFirstIndex() const
		{
			for (uint32 Index = 0; Index < 32; ++Index)
			{
				if (mMask & (MaskType(1u) << Index))
				{
					return Index;
				}
			}
			return 0u;
		}
		constexpr MaskType ToMask() const
		{
			return mMask;
		}	

	private:
		MaskType mMask = 0u;
	};

	// 对标 UE5 的 FD3D12AdapterChild：
	// 所有 D3D12 RHI 对象的根基类，只回答"属于哪个 Adapter"。
	class CD3D12GPUObject
	{
	public:
		explicit CD3D12GPUObject(CD3D12Adapter* InParentAdapter)
			: mpParentAdapter(InParentAdapter) {}

		CD3D12Adapter* GetParentAdapter() const
		{
			assert(mpParentAdapter != nullptr);
			return mpParentAdapter;
		}

	private:
		CD3D12Adapter* mpParentAdapter = nullptr;
	};


	class CD3D12SingleNodeGPUObject : public CD3D12GPUObject
	{
	public:
		CD3D12SingleNodeGPUObject(CD3D12Adapter* InParentAdapter,
			const FRHIGPUMask& InGPUMask = FRHIGPUMask::GPU0())
		: CD3D12GPUObject(InParentAdapter)
		, mGPUMask(InGPUMask)
		{
		}

		const FRHIGPUMask& GetGPUMask() const
		{
			return mGPUMask;
		}

		void SetGPUMask(const FRHIGPUMask& InGPUMask)
		{
			mGPUMask = InGPUMask;
		}

		bool IsInGPUMask(const FRHIGPUMask& InGPUMask) const
		{
			return mGPUMask.Overlaps(InGPUMask);
		}

	private:
		FRHIGPUMask mGPUMask;
	};

	// 对标 UE5 的 FD3D12DeviceChild：
	// 再加 ParentDevice，回答"由哪个 Device（节点）创建"。
	class CD3D12DeviceChild : public CD3D12SingleNodeGPUObject
	{
	public:
		explicit CD3D12DeviceChild(CDX12RHIDevice* InParentDevice);

		CDX12RHIDevice* GetParentDevice() const
		{
			assert(mpParentDevice != nullptr);
			return mpParentDevice;
		}

	private:
		CDX12RHIDevice* mpParentDevice = nullptr;
	};
}
