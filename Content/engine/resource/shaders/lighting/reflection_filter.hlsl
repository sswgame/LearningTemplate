#include "common/common.hlsli"
#include "common/octahedral.hlsli"
#include "shared/binding/binding_slots.hlsli"
#include "shared/lighting/reflection_filter_math.hlsli"

/**
 * reflection_filter.hlsl — 스카이 라이트와 실시간 반사 프로브를 거칠기 단계마다 거르는 컴퓨트(ReflectionFilter). 언리얼 Sky Light Real Time Capture 의 큐브맵 거르기 자리다.
 *
 * CPU 는 단계 0(거르지 않은 빛)과 원본 밉 사슬만 프로브 버퍼(t13)에 올리고, 단계 1 부터의 텍셀을 여기서 채운다. 원본과 결과가 같은 버퍼의 다른 구간이라 UAV 하나로 읽고 쓴다.
 * 스레드 하나가 텍셀 하나다: x = 열, y = (단계 - 1) × 한 변 + 행, z = 거르기 일 번호. 일마다 크기가 다르면 디스패치는 가장 큰 일의 크기이고 밖의 스레드는 바로 끝난다.
 * 묶음이 새로 올라간 프레임에만 돈다(GPULightBuffer::hasPendingReflectionFilter).
 *
 * 식은 shared/lighting/reflection_filter_math.hlsli 하나를 에디터 베이크(C++ ReflectionProbeAsset::filterRoughnessLevels)와 나눠 쓴다. SkyLightElementsTest.GPUFilterMatchesTheBakeFilter 가 견준다.
 * 바인딩 계약: 읽기 t0 일 목록(일마다 float4 SW_REFLECTION_FILTER_JOB_FLOAT4_COUNT 개, C++ ReflectionFilterJob), 쓰기 u0 프로브 버퍼.
 */

SW_DECLARE_STRUCTURED_BUFFER( float4, g_ReflectionFilterJobs, 0 );
SW_DECLARE_RW_STRUCTURED_BUFFER( float4, g_ReflectionFilterRW, 0 );

static const float kNearVerticalNormal = 0.999f; // 노멀이 이보다 수직이면 접선 바탕을 +X 로 세운다

/// 원본 밉 사슬 — asuint( 프로브 버퍼 안의 첫 원소, 밉 0 한 변, 밉 수, 0 )
struct FilterSource
{
    uint _first;
    uint _resolution;
    uint _mipCount;
};

/// 원본의 밉 하나를 옥타헤드럴 UV 로 쌍선형 샘플한다. 가장자리는 자른다(C++ OctahedralRadianceMap::sample 과 같다).
float3 sampleSourceMip( FilterSource source, uint mip, float2 uv )
{
    const uint   resolution = source._resolution >> mip;
    const uint   first      = source._first + ReflectionFilterMath::computeMipFirstTexel( source._resolution, resolution );
    const float2 texel      = clamp( uv * (float)resolution - 0.5f, 0.0f, (float)( resolution - 1u ) );
    const uint2  low        = uint2( floor( texel ) );
    const uint2  high       = min( low + 1u, uint2( resolution - 1u, resolution - 1u ) );
    const float2 blend      = texel - float2( low );
    const float3 topLeft    = g_ReflectionFilterRW[first + low.y * resolution + low.x].rgb;
    const float3 topRight   = g_ReflectionFilterRW[first + low.y * resolution + high.x].rgb;
    const float3 lowLeft    = g_ReflectionFilterRW[first + high.y * resolution + low.x].rgb;
    const float3 lowRight   = g_ReflectionFilterRW[first + high.y * resolution + high.x].rgb;
    return lerp( lerp( topLeft, topRight, blend.x ), lerp( lowLeft, lowRight, blend.x ), blend.y );
}

/// 원본을 방향 @p direction(길이 1)과 소수 밉 @p lod 로 샘플한다.
float3 sampleSource( FilterSource source, float3 direction, float lod )
{
    const float2 uv       = Octahedral::encodeTexture( direction.xzy ); // 반사 프로브는 +Y 가 가운데다(lighting.hlsli ReflectionProbe::encodeOctahedral)
    const float  clamped  = clamp( lod, 0.0f, (float)( source._mipCount - 1u ) );
    const uint   lowerMip = (uint)floor( clamped );
    const uint   upperMip = min( lowerMip + 1u, source._mipCount - 1u );
    return lerp( sampleSourceMip( source, lowerMip, uv ), sampleSourceMip( source, upperMip, uv ), clamped - (float)lowerMip );
}

/// 방향 @p normal 의 텍셀 하나(N = V = R). C++ prefilterTexel 과 같은 차례다.
float3 filterTexel( FilterSource source, float3 normal, float roughness, uint sampleCount )
{
    const float  alphaSquared = ReflectionFilterMath::computeAlphaSquared( roughness );
    const float3 up           = abs( normal.y ) < kNearVerticalNormal ? float3( 0.0f, 1.0f, 0.0f ) : float3( 1.0f, 0.0f, 0.0f );
    const float3 tangent      = normalize( cross( up, normal ) );
    const float3 bitangent    = cross( normal, tangent );
    float3       sum          = float3( 0.0f, 0.0f, 0.0f );
    float        weight       = 0.0f;
    SW_LOOP for ( uint sampleIndex = 0u; sampleIndex < sampleCount; ++sampleIndex )
    {
        const float  phi            = kTwoPi * ( (float)sampleIndex + 0.5f ) / (float)sampleCount;
        const float  cosTheta       = ReflectionFilterMath::computeCosTheta( alphaSquared, ReflectionFilterMath::computeRadicalInverse( sampleIndex ) );
        const float  sinTheta       = sqrt( max( 1.0f - cosTheta * cosTheta, 0.0f ) );
        const float3 halfway        = tangent * ( sinTheta * cos( phi ) ) + bitangent * ( sinTheta * sin( phi ) ) + normal * cosTheta;
        const float3 toLight        = halfway * ( 2.0f * dot( normal, halfway ) ) - normal;
        const float  normalDotLight = dot( normal, toLight );
        if ( normalDotLight > 0.0f )
        {
            const float lod = ReflectionFilterMath::computeSampleLOD( cosTheta, alphaSquared, (float)sampleCount, (float)source._resolution );
            sum += sampleSource( source, normalize( toLight ), lod ) * normalDotLight;
            weight += normalDotLight;
        }
    }
    return weight > 0.0f ? sum / weight : sampleSource( source, normal, 0.0f );
}

SW_NUMTHREADS( 8, 8, 1 )
void CSMain( uint3 threadID : SV_DispatchThreadID )
{
    const uint  row        = threadID.z * SW_REFLECTION_FILTER_JOB_FLOAT4_COUNT;
    const uint4 target     = asuint( g_ReflectionFilterJobs[row] ); // ( 단계 0 의 첫 원소, 한 변, 단계 수, 표본 수 )
    const uint4 sourceWord = asuint( g_ReflectionFilterJobs[row + 1u] );
    const uint  resolution = max( target.y, 1u );
    const uint  level      = 1u + threadID.y / resolution;
    if ( threadID.x >= resolution || level >= target.z )
        return;

    FilterSource source;
    source._first      = sourceWord.x;
    source._resolution = sourceWord.y;
    source._mipCount   = sourceWord.z;

    const uint2  texel     = uint2( threadID.x, threadID.y % resolution );
    const float2 uv        = ( float2( texel ) + 0.5f ) / (float)resolution;
    const float3 normal    = Octahedral::decode( uv * 2.0f - 1.0f ).xzy;
    const float  roughness = (float)level / (float)( target.z - 1u );
    const uint   element   = target.x + ( level * resolution + texel.y ) * resolution + texel.x;

    g_ReflectionFilterRW[element] = float4( filterTexel( source, normal, roughness, target.w ), 0.0f );
}
