/**
 * light_data.h — 라이트 목록 원소 하나(LightData)의 정의. 그래픽스(lighting.hlsli 의 g_SwLights)와 컴퓨트(light_grid.hlsl 의 g_LightGridLights)가 이 파일 하나를 쓴다.
 *
 * C++ 도 이 선언을 컴파일한다(`sw::shadermath::LightData`, C++ `GPULight` 가 물려받는다 — GPULight.h). 굽기 크기 표(shaderslot::kArrGPUStructSize)는 이 sizeof 로 채운다.
 * 칸은 float4 다섯(80 바이트)이다. float3 을 섞으면 std430 과 DX 의 오프셋이 갈린다(GPULight.h). 두 언어 갈래는 shader_shared.h 가 고른다.
 */

#ifndef SW_ENGINE_LIGHT_DATA_H
#define SW_ENGINE_LIGHT_DATA_H

#include "shared/common/shader_shared.h"

SW_SHADER_SHARED_BEGIN

struct LightData
{
    float4 _positionRadius SW_SHADER_SHARED_VALUE_INIT; // xyz 월드 위치(점광·스폿), w 반경 — 방향광은 0
    float4 _colorIntensity SW_SHADER_SHARED_VALUE_INIT; // rgb 빛 색, a 세기
    float4 _directionType  SW_SHADER_SHARED_VALUE_INIT; // xyz 빛이 나아가는 방향(방향광·스폿), w 타입 (SW_LIGHT_TYPE_*)
    float4 _params         SW_SHADER_SHARED_VALUE_INIT; // x 그림자를 받는가(0/1), y cos(바깥 원뿔각), z cos(안쪽 원뿔각), w 점광 · 스폿 그림자의 첫 타일 원소(g_SwLightCount 기준 상대 번호). 면광원 배치는 binding_slots.h 8 절
    float4 _extra          SW_SHADER_SHARED_VALUE_INIT; // 종류마다의 덧칸 — 2D 빛은 x 그림자 원천 반경, y 섞는 방식, z 뒤 원소 수, w 쿠키 아틀라스 칸. 3D 빛은 x 원천 크기(PCSS), y 접촉 그림자 길이, z 접촉 그림자 채널 + 1, w 확장 원소 번호(0 = 없음, lighting.hlsli LightExtension). 프로브 볼륨은 x 가시성 모먼트의 첫 원소, y 모먼트가 있으면 1(binding_slots.h 8 절)

#if !defined( __cplusplus )
    // 멤버 함수는 원소 레이아웃을 바꾸지 않는다. 정의는 3D 빛이 lighting.hlsli, 2D 빛이 lighting_2d.hlsli 다(이 원소만 쓰는 컴퓨트는 부르지 않는다).
    bool   computeIncidence( float3 worldPosition, out float3 outToLight, out float outAttenuation );
    float3 computeRadiance( float3 worldPosition, float attenuation );
    bool   affectsReceiver( uint receiverChannels );
    float  sampleLocalShadow( float3 worldPosition, float3 worldNormal );
    float  computeShadow( float3 worldPosition, float3 worldNormal, float directionalShadow );
    float4 sampleProbeVolume( float3 worldPosition, float3 normal, float3 irradianceNormal, float3 toView, out float outSkyVisibility );
    float4 sampleReflectionProbe( float3 worldPosition, float3 reflectDirection, float roughness );
    float3 evaluateRectLight( float3 worldPosition, float3 normal, float3 toView, float3 diffuseColor, float3 specularColor, float roughness );
    float  computeLight2dAttenuation( float2 pixel );
    float  computeFreeformLight2dAttenuation( uint lightIndex, uint lightCount, float2 pixel );
    float3 sampleLight2dCookie( float2 pixel );
#endif
};

/** @brief 빛 종류 마스크(종류 값마다 한 비트)입니다. */
struct LightTypeMask
{
    /// 종류 값 @p lightType 이 마스크 @p mask 에 들면 true. 빛 종류가 아닌 원소(프로브 · 2D 그림자 토막)는 마스크 비트가 없어 false 다.
    static bool has( uint mask, uint lightType ) { return lightType < 32u && ( ( mask >> lightType ) & 1u ) != 0u; }
};

/** @brief 그림자 아틀라스에서 캐스케이드 타일의 자리입니다(2 × 2 배치, 캐스케이드가 둘 이상일 때). 그리기(C++ FrameShadowData)와 읽기(lighting.hlsli)가 함께 부른다. */
struct ShadowCascadeTile
{
    static uint getColumn( uint cascadeIndex ) { return cascadeIndex & 1u; }
    static uint getRow( uint cascadeIndex ) { return cascadeIndex >> 1u; }
};

SW_SHADER_SHARED_END

#if !defined( __cplusplus )
    // 빛 종류마다의 처리 마스크(1 << SW_LIGHT_TYPE_*) — 정본은 C++ 표 LightTypeTable(GPULight.h)이고 엔진이 모든 컴파일에 define 으로 넣는다(ShaderCompiler::appendEngineDefines).
    // 종류로 거르는 곳은 종류를 손으로 적지 않고 이 마스크를 읽는다. 손으로 적으면 새 종류(면광원)가 그 자리에서 조용히 빠진다.
    #if !defined( SW_LIGHT_TYPE_LIT_MASK ) || !defined( SW_LIGHT_TYPE_PUNCTUAL_MASK ) || !defined( SW_LIGHT_TYPE_REALTIME_PROBE_MASK ) || !defined( SW_LIGHT_TYPE_VOLUMETRIC_FOG_MASK ) || \
        !defined( SW_LIGHT_TYPE_CONTACT_SHADOW_MASK ) || !defined( SW_LIGHT_TYPE_EXTENSION_MASK ) || !defined( SW_LIGHT_TYPE_LIGHT_PROFILE_MASK )
        #error "SW_LIGHT_TYPE_*_MASK is not defined - the engine injects it from the C++ light kind table (LightTypeTable, GPULight.h)"
    #endif
#endif // !__cplusplus

#endif // SW_ENGINE_LIGHT_DATA_H
