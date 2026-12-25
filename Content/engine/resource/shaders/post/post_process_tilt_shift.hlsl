/**
 * post_process_tilt_shift.hlsl — 틸트 시프트(미니어처 효과) 후처리 머티리얼: 화면 높이의 초점 띠 밖을 멀어질수록 흐린다.
 * 머티리얼은 engine/materials/post_process/tilt_shift.material 이고 카메라 · 볼륨의 블렌더블 목록에 넣어 쓴다.
 * 깊이를 보는 피사계 심도(DOF)와 달리 화면 자리만 본다 — 내려다보는 카메라의 장면이 모형처럼 보인다.
 */
#include "lighting/lighting.hlsli"

// tilt_shift.material 의 프로퍼티 순서 · 타입과 1:1 이다.
SW_MATERIAL_BEGIN
{
    float _focusCenter; ///< 초점 띠 중심(화면 v, 0 위 · 1 아래)
    float _focusWidth;  ///< 띠 반폭 — 이 안은 흐리지 않는다
    float _falloff;     ///< 띠 밖에서 흐림이 다 될 때까지의 거리
    float _blurRadius;  ///< 가장 흐린 곳의 원판 반지름(화면 높이의 비율)
}
SW_MATERIAL_END

#include "post/post_process_material.hlsli"

float4 computePostProcessMaterial( PixelContext context )
{
    const MaterialData material = context._material;
    const float        outside  = abs( context._uv.y - material._focusCenter ) - material._focusWidth;
    const float        amount   = saturate( outside / max( material._falloff, 1e-4f ) );
    const float2       texel    = fwidth( context._uv );
    const float2       radius   = float2( texel.x / max( texel.y, 1e-6f ), 1.0f ) * ( material._blurRadius * amount );
    float3             sum      = context._color.rgb;
    [unroll] for ( uint tapIndex = 0u; tapIndex < 16u; ++tapIndex )
    {
        // 황금각 나선: 원판에 고르게 퍼진다
        const float distanceRatio = sqrt( ( float( tapIndex ) + 0.5f ) / 16.0f );
        const float angle         = float( tapIndex ) * 2.3999632f;
        sum += PassTexture::sampleSourceLevelZero( context._uv + float2( cos( angle ), sin( angle ) ) * distanceRatio * radius ).rgb;
    }
    return float4( sum / 17.0f, 1.0f );
}

#include "post/post_process_material_main.hlsli"
