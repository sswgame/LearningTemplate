/**
 * decal_data.hlsli — DBuffer 데칼 원소 하나(DecalData, decal.hlsl 의 g_SwDecals). 셰이더와 C++ 가 이 선언 하나를 컴파일한다.
 *
 * C++ 는 `sw::shadermath::DecalData` 를 `FrameRenderState::GPUDecal` 이 물려받는다. 굽기 크기 표(shaderslot::kGPUStructSizes)는 이 sizeof 로 채운다.
 * 칸은 행렬 둘과 float4 둘, uint 넷(176 바이트, 행렬은 행 우선 -Zpr)이다. 두 언어 갈래는 shader_shared.hlsli 가 고른다.
 */

#ifndef SW_ENGINE_DECALDATA_HLSLI
#define SW_ENGINE_DECALDATA_HLSLI

#include "shader_shared.hlsli"

#if defined( __cplusplus )
    #include "Core/Foundation/Constants.h"
    #include "Core/Math/MatrixMath.h"
    #include "Core/Math/VectorMath.h"
#endif

SW_SHADER_SHARED_BEGIN

/** 데칼 하나. 텍스처 번호의 뜻은 MaterialTexture::sampleIndex 와 같다(네이티브 bindless 의 SRV · 에뮬의 머티리얼 칸 0 · 1). */
struct DecalData
{
    float4x4 _world        SW_SHADER_SHARED_VALUE_INIT; // 상자 월드 행렬(행 = 축)
    float4x4 _worldToLocal SW_SHADER_SHARED_VALUE_INIT; // 월드 → 상자 공간
    float4 _color          SW_SHADER_SHARED_VALUE_INIT; // rgb 알베도 곱, a 불투명도
    float4 _surface        SW_SHADER_SHARED_VALUE_INIT; // x 거칠기, y 금속도, z 노멀 세기, w 각도 페이드 시작(cos)
    uint _channels         SW_SHADER_SHARED_VALUE_INIT; // 1 알베도 · 2 노멀 · 4 머티리얼(C++ DecalChannels)
    // 알베도 · 노멀 텍스처 번호(없으면 kInvalidIndex — 흰색, C++ kInvalidDescriptorIndex)
    uint _albedoTexture SW_SHADER_SHARED_DEFAULT( constant::invalid_index::kUint32 );
    uint _normalTexture SW_SHADER_SHARED_DEFAULT( constant::invalid_index::kUint32 );
    uint _padding       SW_SHADER_SHARED_VALUE_INIT;
};

SW_SHADER_SHARED_END

#endif // SW_ENGINE_DECALDATA_HLSLI
