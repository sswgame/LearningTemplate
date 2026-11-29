/**
 * lens_flare_sprite.hlsli: 렌즈 플레어 스프라이트 원소(lens_flare.hlsl 의 g_LensFlareSprites). 셰이더와 C++ `LensFlareSpriteBuffer` 가 이 선언 하나를 컴파일한다.
 * 굽기 크기 표(shaderslot::kGPUStructSizes)는 C++ sizeof 로 채운다. 두 언어 갈래는 shader_shared.hlsli 가 고른다.
 */

#ifndef SW_ENGINE_LENSFLARESPRITE_HLSLI
#define SW_ENGINE_LENSFLARESPRITE_HLSLI

#include "shader_shared.hlsli"

#if defined( __cplusplus )
    #include "Core/Math/VectorMath.h"
#endif

SW_SHADER_SHARED_BEGIN

/** 빛 하나의 플레어 원소 하나. 렌더 스레드가 빛을 주 시점에 투영하고 가장자리 감쇠를 곱해 채운다. */
struct LensFlareSprite
{
    float4 _centerHalfSize; // xy NDC 가운데, zw NDC 반 크기
    float4 _colorShape;     // rgb 색, a 모양(LensFlareShape)
    float4 _lightUVKernel;  // xy 빛의 화면 UV, zw 가림 표본 반지름(UV)
    float4 _depthFade;      // x 빛의 장치 깊이(방향광 1), y 가장자리 감쇠, zw 0
};

SW_SHADER_SHARED_END

#endif // SW_ENGINE_LENSFLARESPRITE_HLSLI
