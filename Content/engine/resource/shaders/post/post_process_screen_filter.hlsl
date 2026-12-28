/**
 * post_process_screen_filter.hlsl — 화면 필터 후처리 머티리얼: CRT(곡면 · 주사선 · 형광체 줄), VHS(색 번짐 · 테이프 흔들림 · 잡음), 저해상도 · 디더 · 단색(Inscryption · Obra Dinn 식).
 * 머티리얼은 engine/materials/post_process/{crt,vhs,low_res,dither_mono}.material 이고 0 인 칸은 그 효과를 끈다.
 * 그레인 · 색수차 · 렌즈 왜곡은 `PostProcessSettings` 칸이 이미 하므로 여기 두지 않는다. 시간은 환경 시간이라 gv_timeScale 0 이면 멈춘다(시나리오 결정성).
 */
#include "lighting/lighting.hlsli"
#include "shared/common/hash.hlsli"

// *.material 의 프로퍼티 순서 · 타입과 1:1 이다.
SW_MATERIAL_BEGIN
{
    float _pixelHeight; ///< 가상 세로 해상도(0 = 끔)
    float _colorLevels; ///< 채널마다 색 단계 수(0 = 끔)
    float _dither;      ///< 4x4 Bayer 디더 세기(0..1, 색 단계가 있을 때)
    float _monochrome;  ///< 0 원색 · 1 흑백
    float _curvature;   ///< CRT 곡면(0 = 평면)
    float _scanline;    ///< 주사선 어둡기(0..1)
    float _phosphor;    ///< 형광체 세로줄 세기(0..1)
    float _chromaShift; ///< 색 차이 가로 번짐(픽셀)
    float _wobble;      ///< 테이프 가로 흔들림(픽셀)
    float _noise;       ///< 잡음 세기(0..1)
    SW_MATERIAL_PADDING( 0 );
    SW_MATERIAL_PADDING( 1 );
}
SW_MATERIAL_END

#include "post/post_process_material.hlsli"

static const float kBayer4x4[16] = { 0.0f, 8.0f, 2.0f, 10.0f, 12.0f, 4.0f, 14.0f, 6.0f, 3.0f, 11.0f, 1.0f, 9.0f, 15.0f, 7.0f, 13.0f, 5.0f };

struct ScreenFilter
{
    static float2 curve( float2 uv, float curvature );
    static float3 sampleAt( float2 uv, float2 cells, bool bPixelate );
    static float  noiseAt( int2 cell, uint seed );
};

/** @brief CRT 곡면 — 화면 가장자리로 갈수록 UV 가 밖으로 휜다. */
static float2 ScreenFilter::curve( float2 uv, float curvature )
{
    const float2 centered = uv * 2.0f - 1.0f;
    const float2 bent     = centered * ( 1.0f + curvature * centered.yx * centered.yx );
    return bent * 0.5f + 0.5f;
}

/** @brief 저해상도면 가상 화소 가운데를 점으로, 아니면 선형으로 읽는다. */
static float3 ScreenFilter::sampleAt( float2 uv, float2 cells, bool bPixelate )
{
    float3 color;
    if ( bPixelate )
        color = PassTexture::sampleSourcePoint( ( floor( uv * cells ) + 0.5f ) / cells ).rgb;
    else
        color = PostProcessInput::sampleSceneColor( uv );
    return color;
}

static float ScreenFilter::noiseAt( int2 cell, uint seed )
{
    return HashMix::toUnit( HashMix::hashTile( cell.x, cell.y, seed ) );
}

float4 computePostProcessMaterial( PixelContext context )
{
    const MaterialData material  = context._material;
    const float2       viewSize  = max( g_ViewRectSize.xy, float2( 1.0f, 1.0f ) );
    const float        time      = g_MaterialGlobalEnvironment.w;
    const bool         bPixelate = material._pixelHeight > 0.0f;
    const float2       cells     = bPixelate ? floor( float2( material._pixelHeight * viewSize.x / viewSize.y, material._pixelHeight ) ) : viewSize;

    float2 uv = context._uv;
    if ( material._curvature > 0.0f )
        uv = ScreenFilter::curve( uv, material._curvature );
    const bool bOutside = any( uv < 0.0f ) || any( uv > 1.0f );

    // 테이프 흔들림: 주사 줄마다 다른 가로 어긋남 + 천천히 올라가는 끊김 띠
    const uint  frameSeed = (uint)floor( time * 24.0f );
    const int   lineIndex = (int)floor( uv.y * viewSize.y / 2.0f );
    const float tear      = smoothstep( 0.96f, 1.0f, frac( uv.y * 1.3f - time * 0.17f ) );
    const float jitter    = ScreenFilter::noiseAt( int2( lineIndex, 3 ), frameSeed ) - 0.5f;
    uv.x += material._wobble * ( jitter + tear * 6.0f ) / viewSize.x;

    float3 color = ScreenFilter::sampleAt( uv, cells, bPixelate );

    // 색 번짐: 밝기는 그대로 두고 색 차이만 옆 화소에서 가져온다(VHS 는 색 대역폭이 밝기보다 좁다)
    if ( material._chromaShift > 0.0f )
    {
        const float  shift     = material._chromaShift / viewSize.x;
        const float3 left      = ScreenFilter::sampleAt( uv - float2( shift, 0.0f ), cells, bPixelate );
        const float3 right     = ScreenFilter::sampleAt( uv + float2( shift, 0.0f ), cells, bPixelate );
        const float  luminance = CommonMath::computeLuminance( color );
        const float  redDiff   = left.r - CommonMath::computeLuminance( left );
        const float  blueDiff  = right.b - CommonMath::computeLuminance( right );
        color                  = max( float3( luminance + redDiff, color.g, luminance + blueDiff ), 0.0f );
    }

    if ( material._noise > 0.0f )
    {
        const int2  noiseCell = int2( floor( uv * viewSize / 2.0f ) );
        const float grain     = ScreenFilter::noiseAt( noiseCell, frameSeed ) - 0.5f;
        const float streak    = step( 0.985f, ScreenFilter::noiseAt( int2( floor( float( noiseCell.x ) / 24.0f ), noiseCell.y ), frameSeed + 7u ) ) * tear;
        color                 = max( color + ( grain * material._noise + streak ), 0.0f );
    }

    const float grey = CommonMath::computeLuminance( color );
    color            = lerp( color, float3( grey, grey, grey ), saturate( material._monochrome ) );

    if ( material._colorLevels >= 2.0f )
    {
        const uint2 pixel     = uint2( floor( saturate( uv ) * cells ) ) & uint2( 3u, 3u );
        const float threshold = ( kBayer4x4[pixel.y * 4u + pixel.x] + 0.5f ) / 16.0f - 0.5f;
        const float steps     = floor( material._colorLevels ) - 1.0f;
        // 지각적으로 고른 단계를 위해 제곱근 공간에서 자른다. 위는 자르지 않는다 — 톤맵 앞 자리의 원본은 HDR 이고 1 이하 값은 1 을 넘지 않는다.
        const float3 perceptual = sqrt( max( color, 0.0f ) );
        const float3 stepped    = max( floor( perceptual * steps + 0.5f + threshold * material._dither ) / steps, 0.0f );
        color                   = stepped * stepped;
    }

    if ( material._scanline > 0.0f )
    {
        const float phase = frac( uv.y * ( bPixelate ? cells.y : viewSize.y / 3.0f ) );
        color *= 1.0f - material._scanline * ( 0.5f + 0.5f * cos( phase * 6.2831853f ) );
    }
    if ( material._phosphor > 0.0f )
    {
        const uint   column = (uint)context._position.x % 3u;
        const float3 stripe = column == 0u ? float3( 1.0f, 0.0f, 0.0f ) : ( column == 1u ? float3( 0.0f, 1.0f, 0.0f ) : float3( 0.0f, 0.0f, 1.0f ) );
        color               = lerp( color, color * stripe * 2.5f, material._phosphor );
    }
    if ( bOutside )
        color = float3( 0.0f, 0.0f, 0.0f );
    return float4( color, 1.0f );
}

#include "post/post_process_material_main.hlsli"
