#include "binding/binding.hlsli"
#include "common/fullscreen.hlsli"
#include "shared/surface/shading_math.hlsli"

/**
 * shadow_moment.hlsl — 그림자 모멘트 패스(RenderPassKind::ShadowMoment). 방향광 그림자 맵을 미리 흐릴 수 있는 값으로 바꾸고 가우스로 흐린다(지수 · 분산 그림자, gv_shadowFilter 2 · 3).
 *
 * 같은 셰이더를 두 번 돌린다. 첫 패스는 깊이(ShadowMap)를 읽어 값으로 바꾸며 가로로, 둘째는 그 출력을 세로로 흐린다. 어느 쪽인지는 걸린 것이 깊이인지 모멘트인지(SW_PASS_FLAG_SHADOW_MOMENT)가 정한다.
 * 저장값은 볼륨 가운데 기준 미터 깊이 d 로, 지수는 (ln 평균 exp( k d ) / k, 0), 분산은 (평균 d, 평균 d²)이다. 지수를 로그로 담아 k 가 커도 넘치지 않는다.
 * 읽는 쪽은 lighting.hlsli Shadow::sampleMomentMap 이고 식은 shared/surface/shading_math.hlsli 하나다.
 */

static const int   kShadowMomentRadius = 3;
static const float kShadowMomentSigma  = 1.5f; // 텍셀

/** @brief 그림자 모멘트의 한 방향 블러. */
struct ShadowMoment
{
    static float2 loadTap( uint2 texel, bool bFromDepth, bool bExponential );
};

/** @brief 텍셀 하나의 모멘트. 깊이가 걸렸으면 여기서 바꾸고, 이미 모멘트면 그대로 읽는다. */
static float2 ShadowMoment::loadTap( uint2 texel, bool bFromDepth, bool bExponential )
{
    const float2 stored = Bindless::loadEngineTexel( SW_ENGINE_ROLE( ShadowMap ), int2( texel ) ).rg;
    const float  depth  = ShadingMath::computeShadowMomentDepth( stored.x, g_ShadowFilter.y );
    return bFromDepth ? float2( depth, bExponential ? 0.0f : depth * depth ) : stored;
}

float2 PSMain( PSInput input ) SW_RETURN_SEMANTIC( SV_TARGET )
{
    const bool bFromDepth   = ( g_Flags & SW_PASS_FLAG_SHADOW_MOMENT ) == 0u;
    const bool bExponential = (uint)( g_ShadowFilter.x + 0.5f ) == SW_SHADOW_FILTER_EXPONENTIAL;
    // 탭은 캐스케이드 칸 안으로 자른다. 옆 칸은 다른 캐스케이드의 깊이다(lighting.hlsli Shadow::sampleCascade 와 같은 칸).
    const uint2 atlasSize = Bindless::getEngineTextureSize( SW_ENGINE_ROLE( ShadowMap ) );
    const uint  cellSize  = max( (uint)( (float)atlasSize.x * g_ShadowCascadeLayout.y + 0.5f ), 1u );
    const uint2 texel     = uint2( input._uv * float2( atlasSize ) );
    const uint2 cellMin   = ( texel / cellSize ) * cellSize;
    const int2  tapMin    = int2( cellMin );
    const int2  tapMax    = int2( cellMin + cellSize - 1u );
    const int2  direction = bFromDepth ? int2( 1, 0 ) : int2( 0, 1 );

    float2 arrTap[2 * kShadowMomentRadius + 1];
    float  farthest = -1e30f;
    int    index    = 0;
    SW_UNROLL for ( index = 0; index <= 2 * kShadowMomentRadius; ++index )
    {
        const int2 tapTexel = clamp( int2( texel ) + direction * ( index - kShadowMomentRadius ), tapMin, tapMax );
        arrTap[index]       = ShadowMoment::loadTap( uint2( tapTexel ), bFromDepth, bExponential );
        farthest            = max( farthest, arrTap[index].x );
    }
    float2 moment      = float2( 0.0f, 0.0f );
    float  exponential = 0.0f;
    float  weightSum   = 0.0f;
    SW_UNROLL for ( index = 0; index <= 2 * kShadowMomentRadius; ++index )
    {
        const float offset = (float)( index - kShadowMomentRadius ) / kShadowMomentSigma;
        const float weight = exp( -0.5f * offset * offset );
        moment += arrTap[index] * weight;
        exponential += exp( g_ShadowFilter.z * ( arrTap[index].x - farthest ) ) * weight; // 가장 먼 깊이를 빼 지수가 0 이하다
        weightSum += weight;
    }
    return bExponential ? float2( farthest + log( exponential / weightSum ) / g_ShadowFilter.z, 0.0f ) : moment / weightSum;
}
