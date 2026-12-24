/**
 * local_fog_volume_data.hlsli — 지역 안개 볼륨 원소 하나(LocalFogVolumeData, volumetric_fog.hlsl 의 g_SwLocalFogVolumes). 셰이더와 C++ 가 이 선언 하나를 컴파일한다.
 *
 * C++ 이름은 `FrameRenderState::GPULocalFogVolume`(`sw::shadermath::LocalFogVolumeData` 의 별칭)이다. 굽기 크기 표(shaderslot::kGPUStructSizes)는 이 sizeof 로 채운다.
 * 칸은 행렬 하나와 float4 셋(112 바이트, 행렬은 행 우선)이다. 두 언어 갈래는 shader_shared.hlsli 가 고른다.
 *
 * 볼륨 원소(g_FogVolumeTemporal.z 개) 뒤에 연막 구멍 원소(.w 개)를 같은 버퍼로 잇는다. 구멍은 캡슐 하나라 _colorDensity = (시작 xyz, 반지름), _heightParams = (끝 xyz, 걷는 세기)이고 나머지 칸은 읽지 않는다.
 */

#ifndef SW_ENGINE_LOCALFOGVOLUMEDATA_HLSLI
#define SW_ENGINE_LOCALFOGVOLUMEDATA_HLSLI

#include "shader_shared.hlsli"

#if defined( __cplusplus )
    #include "Core/Math/MatrixMath.h"
    #include "Core/Math/VectorMath.h"
#endif

SW_SHADER_SHARED_BEGIN

/**
 * 지역 안개 볼륨 하나(언리얼 Local Fog Volume 자리). 상자(-0.5..0.5) 안에서 바닥부터 높이 감쇠한 밀도를 더한다.
 * 셋업이 상자를 주 시점에 투영한 화면 사각형(_screenRect)을 실었다. froxel 이 그 밖이면 상자를 보지 않는다(라이트 그리드 대신 쓰는 간단한 화면 거르기).
 */
struct LocalFogVolumeData
{
    float4x4 _worldToLocal SW_SHADER_SHARED_VALUE_INIT; // 월드 → 상자 공간(-0.5..0.5)
    float4 _colorDensity   SW_SHADER_SHARED_VALUE_INIT; // rgb 산란 색, a 바닥의 소멸 계수(1/m)
    float4 _heightParams   SW_SHADER_SHARED_VALUE_INIT; // x 높이 감쇠(1/m), y 상자 월드 높이(m), z 1 이면 연막(타원체 · 구멍), w 0
    float4 _screenRect     SW_SHADER_SHARED_VALUE_INIT; // 주 시점 화면 uv 사각형(최소 xy, 최대 zw)
};

SW_SHADER_SHARED_END

#endif // SW_ENGINE_LOCALFOGVOLUMEDATA_HLSLI
