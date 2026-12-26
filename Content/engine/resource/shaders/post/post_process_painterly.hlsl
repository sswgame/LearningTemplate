/**
 * post_process_painterly.hlsl — 회화풍 후처리 머티리얼(Kuwahara): 화소 둘레 네 사분면 가운데 밝기 분산이 가장 작은 쪽의 평균을 칠해 붓으로 면을 바른 듯 만든다.
 * 머티리얼은 engine/materials/post_process/painterly.material 이고 카메라 · 볼륨의 블렌더블 목록에 넣어 쓴다. 톤맵 뒤에 둔다(분산을 LDR 로 잰다).
 */
#include "lighting/lighting.hlsli"

// painterly.material 의 프로퍼티 순서 · 타입과 1:1 이다.
SW_MATERIAL_BEGIN
{
    float _brushRadius; ///< 사분면 한 변의 길이(화소). 클수록 붓이 굵다
    float _strength;    ///< 0 이면 원본, 1 이면 칠한 그림
    SW_MATERIAL_PADDING( 0 );
    SW_MATERIAL_PADDING( 1 );
}
SW_MATERIAL_END

#include "post/post_process_material.hlsli"

float4 computePostProcessMaterial( PixelContext context )
{
    const MaterialData material     = context._material;
    const float2       texelStep    = fwidth( context._uv ) * ( material._brushRadius / 3.0f ); // 사분면마다 4 × 4 탭
    float3             bestMean     = context._color.rgb;
    float              bestVariance = 1.0e9f;
    [unroll] for ( uint quadrant = 0u; quadrant < 4u; ++quadrant )
    {
        const float2 direction     = float2( ( quadrant & 1u ) != 0u ? 1.0f : -1.0f, ( quadrant & 2u ) != 0u ? 1.0f : -1.0f );
        float3       sum           = float3( 0.0f, 0.0f, 0.0f );
        float        lumaSum       = 0.0f;
        float        lumaSquareSum = 0.0f;
        [unroll] for ( uint tapIndex = 0u; tapIndex < 16u; ++tapIndex )
        {
            const float2 offset = float2( float( tapIndex % 4u ), float( tapIndex / 4u ) ) * direction * texelStep;
            const float3 color  = PassTexture::sampleSourceLevelZero( context._uv + offset ).rgb;
            const float  luma   = dot( color, float3( 0.2126f, 0.7152f, 0.0722f ) );
            sum += color;
            lumaSum += luma;
            lumaSquareSum += luma * luma;
        }
        const float variance = lumaSquareSum / 16.0f - ( lumaSum / 16.0f ) * ( lumaSum / 16.0f );
        if ( variance < bestVariance )
        {
            bestVariance = variance;
            bestMean     = sum / 16.0f;
        }
    }
    return float4( lerp( context._color.rgb, bestMean, material._strength ), 1.0f );
}

#include "post/post_process_material_main.hlsli"
