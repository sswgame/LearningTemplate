/**
 * post_process_sight_mask.hlsl — 2D 시야 마스크 후처리 머티리얼: 보는 사람 둘레의 원과 보는 방향 원뿔 밖을 어둡게 덮는다(Goose Goose Duck · Among Us · 좀보이드의 시야 원뿔 자리).
 * 머티리얼은 engine/materials/post_process/{sight_circle,sight_cone}.material 이다. 가운데는 화면 UV 라 카메라가 따라가는 캐릭터는 (0.5, 0.5) 다.
 * shortcut: 벽 가림은 여기서 하지 않는다(화면에는 가림 선분이 없다). 벽 그림자는 2D 광원 + ShadowCaster2D 로 함께 쓰고, 마스크 자체의 가림이 필요해지면 CPU 가시 다각형으로 올린다.
 */
#include "lighting/lighting.hlsli"

// *.material 의 프로퍼티 순서 · 타입과 1:1 이다.
SW_MATERIAL_BEGIN
{
    float4 _shadow;        ///< 시야 밖 색(알파 = 덮임)
    float  _centerX;       ///< 보는 사람의 화면 U
    float  _centerY;       ///< 보는 사람의 화면 V(위가 0)
    float  _radius;        ///< 원뿔 반지름(화면 높이 대비)
    float  _nearRadius;    ///< 방향과 무관하게 보이는 둘레 반지름(화면 높이 대비)
    float  _softness;      ///< 경계 부드러움(화면 높이 대비)
    float  _coneHalfAngle; ///< 원뿔 반각(도, 180 이면 원)
    float  _coneDirection; ///< 원뿔 방향(도, 0 = 오른쪽 · 90 = 위)
    SW_MATERIAL_PADDING( 0 );
}
SW_MATERIAL_END

#include "post/post_process_material.hlsli"

float4 computePostProcessMaterial( PixelContext context )
{
    const MaterialData material = context._material;
    const float2       viewSize = max( g_ViewRectSize.xy, float2( 1.0f, 1.0f ) );
    // 화면 높이를 1 로 본 좌표(위가 +y)
    const float2 offset   = float2( ( context._uv.x - material._centerX ) * viewSize.x / viewSize.y, material._centerY - context._uv.y );
    const float  away     = length( offset );
    const float  softness = max( material._softness, 0.001f );

    const float nearVisible = 1.0f - smoothstep( material._nearRadius, material._nearRadius + softness, away );
    float       cone        = 1.0f - smoothstep( material._radius, material._radius + softness, away );
    if ( material._coneHalfAngle < 180.0f && away > 0.0001f )
    {
        const float2 facing = float2( cos( radians( material._coneDirection ) ), sin( radians( material._coneDirection ) ) );
        const float  angle  = degrees( acos( clamp( dot( offset / away, facing ), -1.0f, 1.0f ) ) );
        cone *= 1.0f - smoothstep( material._coneHalfAngle - 4.0f, material._coneHalfAngle + 4.0f, angle );
    }
    const float visibility = max( nearVisible, cone );
    return float4( material._shadow.rgb, ( 1.0f - visibility ) * material._shadow.a );
}

#include "post/post_process_material_main.hlsli"
