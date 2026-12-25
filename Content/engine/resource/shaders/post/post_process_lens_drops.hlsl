/**
 * post_process_lens_drops.hlsl — 렌즈에 튄 피 · 물방울 · 흘러내리는 물줄기 후처리 머티리얼(BioShock · Silent Hill 의 카메라 물방울 자리).
 * 머티리얼은 engine/materials/post_process/{lens_blood,lens_water,lens_leak}.material 이다. 블렌더블 무게가 양을 정해 게임이 0 → 1 로 켜고 시간에 따라 줄인다.
 * 방울은 화면 격자 칸마다 해시로 하나씩 만든다(텍스처 없음). 굴절은 방울 안에서 장면 색 UV 를 방울 가운데 너머로 당긴다.
 */
#include "lighting/lighting.hlsli"
#include "shared/common/hash.hlsli"

// *.material 의 프로퍼티 순서 · 타입과 1:1 이다.
SW_MATERIAL_BEGIN
{
    float4 _tint;         ///< 방울 색(알파 = 색 덮임. 물은 낮게, 피는 높게)
    float  _cells;        ///< 화면 세로의 격자 칸 수(방울 크기의 역수)
    float  _density;      ///< 칸에 방울이 생길 비율(0..1)
    float  _refraction;   ///< 굴절 세기(칸 대비)
    float  _flowSpeed;    ///< 흘러내리는 속도(칸/초, 0 = 붙어 있다)
    float  _trail;        ///< 흘러내린 자국 길이(칸, 0 = 없음)
    float  _edgeBias;     ///< 0 화면 전체 · 1 가장자리에만
    float  _rainResponse; ///< 1 이면 전역 비 세기(g_MaterialGlobalRain.x)를 덮임에 곱한다(맑으면 안 보인다)
    SW_MATERIAL_PADDING( 1 );
}
SW_MATERIAL_END

#include "post/post_process_material.hlsli"

struct LensDrops
{
    static float random( int2 cell, uint seed );
    static float computeCoverage( float2 grid, MaterialData material, float time, out float2 outPull );
};

static float LensDrops::random( int2 cell, uint seed )
{
    return HashMix::toUnit( HashMix::hashTile( cell.x, cell.y, seed ) );
}

/** @brief 격자 좌표 @p grid 의 방울 덮임(0..1)과 방울 가운데 쪽 당김(반지름 단위)입니다. 이웃 3x3 칸을 본다(방울이 칸을 넘는다). */
static float LensDrops::computeCoverage( float2 grid, MaterialData material, float time, out float2 outPull )
{
    outPull           = float2( 0.0f, 0.0f );
    float      result = 0.0f;
    const int2 base   = int2( floor( grid ) );
    for ( int y = -1; y <= 1; ++y )
    {
        for ( int x = -1; x <= 1; ++x )
        {
            // 열마다 다른 속도로 흘러내린다(격자 자체를 아래로 민다)
            const int   column = base.x + x;
            const float scroll = time * material._flowSpeed * ( 0.3f + LensDrops::random( int2( column, 17 ), 5u ) );
            const int2  cell   = int2( column, (int)floor( grid.y - scroll ) + y );
            if ( LensDrops::random( cell, 1u ) >= material._density )
                continue;
            const float2 center = float2( (float)cell.x + LensDrops::random( cell, 2u ), (float)cell.y + LensDrops::random( cell, 3u ) + scroll );
            const float  radius = 0.15f + 0.3f * LensDrops::random( cell, 4u );
            const float2 offset = grid - center;
            // 가장자리를 해시로 흔들어 튄 모양을 만든다
            const int   sector = (int)floor( atan2( offset.y, offset.x ) * 3.0f );
            const float shape  = radius * ( 0.8f + 0.4f * LensDrops::random( int2( cell.x * 31 + sector, cell.y ), 6u ) );
            // 흘러내린 자국: 가운데 위쪽(화면 y 가 작은 쪽)의 가는 띠
            const float above = -offset.y;
            const bool  bTail = material._trail > 0.0f && above > 0.0f && above < material._trail && abs( offset.x ) < radius * 0.35f * ( 1.0f - above / material._trail );
            const float drop  = max( 1.0f - smoothstep( shape * 0.8f, shape, length( offset ) ), bTail ? 0.7f : 0.0f );
            if ( drop > result )
            {
                result  = drop;
                outPull = -offset / radius;
            }
        }
    }
    return result;
}

float4 computePostProcessMaterial( PixelContext context )
{
    const MaterialData material = context._material;
    const float2       viewSize = max( g_ViewRectSize.xy, float2( 1.0f, 1.0f ) );
    const float        aspect   = viewSize.x / viewSize.y;
    const float        cells    = max( material._cells, 1.0f );
    float2             pull     = float2( 0.0f, 0.0f );
    float              coverage = LensDrops::computeCoverage( float2( context._uv.x * aspect, context._uv.y ) * cells, material, g_MaterialGlobalEnvironment.w, pull );

    coverage *= lerp( 1.0f, smoothstep( 0.4f, 1.1f, length( context._uv * 2.0f - 1.0f ) ), saturate( material._edgeBias ) );

    coverage *= lerp( 1.0f, saturate( g_MaterialGlobalRain.x ), saturate( material._rainResponse ) );

    const float2 refracted = context._uv + pull * material._refraction / cells;
    float3       color     = PostProcessInput::sampleSceneColor( saturate( refracted ) );
    color                  = lerp( color, material._tint.rgb, saturate( material._tint.a ) );
    // 위쪽 반사광 한 점(방울의 볼록함)
    const float2 bulge = normalize( float2( 0.001f, 0.001f ) - pull );
    color += pow( saturate( dot( bulge, float2( -0.6f, -0.8f ) ) ), 12.0f ) * 0.25f * ( 1.0f - material._tint.a );
    return float4( color, coverage );
}

#include "post/post_process_material_main.hlsli"
