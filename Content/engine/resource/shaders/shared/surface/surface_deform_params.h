/**
 * surface_deform_params.h: 표면 변형 층의 타일 · 작업 버퍼 배치, 자국 모양 · 디스패치 모드 번호와 결과 텍스처 칸 담기. 시뮬레이션 컴퓨트(surface/surface_deform_simulate.hlsl)와 C++ 가 **같은 파일**을 컴파일한다.
 * 자국 · 물결 식은 surface_deform_math.hlsli 다.
 */

#ifndef SW_ENGINE_SURFACE_DEFORM_PARAMS_H
#define SW_ENGINE_SURFACE_DEFORM_PARAMS_H

#include "shared/common/shader_shared.h"

// 타일 한 변의 칸 수. 컴퓨트의 스레드 그룹(8 x 8)의 배수다.
#define SW_SURFACE_TILE_SIZE 32u
// 상태 버퍼에서 칸 하나가 차지하는 float 수(높이 · 메워지는 속도 · 젖음 · 마르는 속도).
#define SW_SURFACE_TEXEL_FLOATS 4u
// 작업 버퍼(float4)에서 타일 하나 · 자국 하나가 차지하는 원소 수.
#define SW_SURFACE_JOB_TILE_ELEMENTS 2u
#define SW_SURFACE_JOB_MARK_ELEMENTS 4u

// 자국의 모양. 앞 셋은 C++ SurfaceStampShape 와 같은 번호다(SurfaceDeformLayer.cpp 의 static_assert).
#define SW_SURFACE_MARK_PRINT  0u
#define SW_SURFACE_MARK_TRAIL  1u
#define SW_SURFACE_MARK_FUNNEL 2u
#define SW_SURFACE_MARK_WET    3u

// 디스패치 하나가 하는 일(SurfaceDeformRootConstants::_mode).
#define SW_SURFACE_DEFORM_MODE_RIPPLE_PREPARE 0u // 옮긴 창 밖 · 가장자리의 물결을 지우고 이번에 받은 물결을 누른다
#define SW_SURFACE_DEFORM_MODE_RIPPLE_STEP    1u // 물결 한 걸음
#define SW_SURFACE_DEFORM_MODE_TILES          2u // 타일마다 메우기 · 도장 · 젖은 자국을 풀고 텍스처에 쓴다

SW_SHADER_SHARED_BEGIN

/** @brief 결과 텍스처(RGBA8)의 칸 담기입니다. 채널의 뜻은 surface/surface_deform_layer.hlsli 머리말에 있다. */
struct SurfaceDeformPacking
{
    /// 0..1 값을 8 비트 단계에 맞춘다 — 백엔드마다 다른 반올림이 텍스처에 남지 않는다.
    static float quantize( float value );
    static float encodeSink( float height, float depthRange );
    static float encodeRise( float height, float depthRange );
    static float encodeWetness( float wetness );
    static float encodeRipple( float ripple, float depthRange );
};

SW_SHADER_SHARED_DEFINITION float SurfaceDeformPacking::quantize( float value )
{
    return floor( saturate( value ) * 255.0f + 0.5f ) / 255.0f;
}

SW_SHADER_SHARED_DEFINITION float SurfaceDeformPacking::encodeSink( float height, float depthRange )
{
    return SurfaceDeformPacking::quantize( 1.0f - saturate( -height / max( depthRange, 1.0e-6f ) ) );
}

SW_SHADER_SHARED_DEFINITION float SurfaceDeformPacking::encodeRise( float height, float depthRange )
{
    return SurfaceDeformPacking::quantize( 1.0f - saturate( height / max( depthRange, 1.0e-6f ) ) );
}

SW_SHADER_SHARED_DEFINITION float SurfaceDeformPacking::encodeWetness( float wetness )
{
    return SurfaceDeformPacking::quantize( 1.0f - wetness );
}

SW_SHADER_SHARED_DEFINITION float SurfaceDeformPacking::encodeRipple( float ripple, float depthRange )
{
    const float scaled = sqrt( min( abs( ripple ) / max( depthRange, 1.0e-6f ), 1.0f ) );
    return SurfaceDeformPacking::quantize( ripple < 0.0f ? 0.5f - 0.5f * scaled : 0.5f + 0.5f * scaled );
}

SW_SHADER_SHARED_END

#endif // SW_ENGINE_SURFACE_DEFORM_PARAMS_H
