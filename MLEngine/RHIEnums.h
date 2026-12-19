#pragma once
#include "Common.h"

namespace ML
{
	enum CULL_MODE : int8
	{
		CULL_MODE_NONE = 1,
		CULL_MODE_FRONT = 2,
		CULL_MODE_BACK = 3
	};

	enum class EMeshPass : uint8
	{
		BasePass = 0,   // 不透明（含 Masked）
		SkyPass,        // 天空 mesh（材质 IsSky）
		Translucent,    // 半透明
	};

	// UE: UMaterial::BlendMode (EMaterialBlendMode).
	// Drives the PSO blend state + depth-write mask, and (later) which render
	// list the primitive lands in (opaque vs translucent). A bool could not
	// express BLEND_Masked: masked reads alpha like a transparent material but
	// still writes depth and sorts with the opaque pass, so it is NOT "translucent".
	enum class EBlendMode : uint8
	{
		BLEND_Opaque = 0,   // no blending, writes depth
		BLEND_Masked,       // alpha-test cutout, no blending, writes depth
		BLEND_Translucent,  // alpha blending, no depth write
		BLEND_Additive,     // src + dst, no depth write
		BLEND_Modulate,     // src * dst, no depth write
	};

}
