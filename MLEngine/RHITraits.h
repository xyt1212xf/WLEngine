#pragma once
namespace ML
{
	// Platform-agnostic code names the interface; a backend header specialises it.
	// UE: FRHITraitInterface<FRHIShader>::Type -> FD3D12Shader / FVulkanShader.
	template <typename TInterface>
	struct FRHITraitInterface;
}
