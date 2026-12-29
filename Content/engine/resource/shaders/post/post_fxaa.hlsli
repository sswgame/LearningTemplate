/**
 * @file post_fxaa.hlsli
 * @brief FXAA 3.11 Quality(Timothy Lottes, NVIDIA 2011)의 픽셀 함수입니다. 프리셋 12(가장자리 탐색 5 걸음 1 · 1.5 · 2 · 4 · 12)와 기본 문턱을 쓴다.
 * @details SMAA 1x 대신 FXAA 를 고른 까닭: SMAA 는 가장자리 · 섞음 무게 · 이웃 섞기의 세 패스와 면적 · 탐색 LUT 두 장이 들어 중간 타깃 왕복이 둘 늘어난다.
 *          FXAA 는 원본의 이웃만 읽는 함수라 합친 체인(post_chain.hlsl)과 톤맵 패스(tonemap.hlsl) 안에 들어간다. 언리얼 모바일 FXAA · Godot 4 의 tonemap.glsl FXAA 도 같은 자리다.
 *          선형 HDR 원본(포워드 체인 · 디퍼드 톤맵)은 휘도를 노출 · Reinhard 로 눌러 감마 근사(제곱근)로 옮긴 뒤 문턱과 견준다. FXAA 문턱은 감마 공간 휘도 기준이다.
 *          톤맵 뒤 원본(화면 신호)은 휘도를 그대로 쓴다(@p hdrExposure 0).
 *          렌즈 효과(왜곡 · 색수차 · 선명화)는 FXAA 앞이다. 언리얼은 색수차 · 선명화를 톤맵 패스에서 하고 FXAA 를 그 뒤에 건다. 원본을 다시 읽는 두 효과를 한 패스에 합치므로
 *          FXAA 가 표본마다 렌즈를 건 원본을 읽는다(@p bLensSource). 렌즈와 FXAA 를 함께 켠 뷰만 표본 수가 렌즈 표본 수(1 · 3 · 5 · 7)배가 된다.
 */
#ifndef SW_ENGINE_POSTFXAA_HLSLI
#define SW_ENGINE_POSTFXAA_HLSLI

#include "post/post_grade.hlsli"

struct Fxaa
{
    static float  computeLuma( float3 rgb, float hdrExposure );
    static float3 sampleColor( float2 uv, float2 sourceTexel, bool bLensSource );
    static float  sampleLuma( float2 uv, float2 sourceTexel, float hdrExposure, bool bLensSource );
    static float3 apply( float2 uv, float2 sourceTexel, float3 center, float hdrExposure, bool bLensSource );
};

// FXAA 3.11 기본값(fxaaQualitySubpix · fxaaQualityEdgeThreshold · fxaaQualityEdgeThresholdMin).
static const float kFxaaSubpixel         = 0.75f;
static const float kFxaaEdgeThreshold    = 0.166f;
static const float kFxaaEdgeThresholdMin = 0.0833f;
// FXAA_QUALITY__PRESET 12 의 걸음(FXAA_QUALITY__P0 .. P4).
static const uint  kFxaaSearchStepCount                     = 5u;
static const float kArrFxaaSearchStep[kFxaaSearchStepCount] = { 1.0f, 1.5f, 2.0f, 4.0f, 12.0f };

static float Fxaa::computeLuma( float3 rgb, float hdrExposure )
{
    const float luma        = CommonMath::computeLuminance( max( rgb, 0.0f ) );
    const float exposedLuma = luma * hdrExposure;
    return hdrExposure > 0.0f ? sqrt( exposedLuma / ( 1.0f + exposedLuma ) ) : luma;
}

// 밉 0 판이다. 가장자리 탐색은 픽셀마다 걸음 수가 달라 화면 미분 샘플을 쓸 수 없다.
static float3 Fxaa::sampleColor( float2 uv, float2 sourceTexel, bool bLensSource )
{
    float3 color;
    SW_BRANCH if ( bLensSource )
    {
        color = CameraGrade::sampleLensed( uv, sourceTexel );
    }
    else
    {
        color = PassTexture::sampleSourceLevelZero( uv ).rgb;
    }
    return color;
}

static float Fxaa::sampleLuma( float2 uv, float2 sourceTexel, float hdrExposure, bool bLensSource )
{
    return Fxaa::computeLuma( Fxaa::sampleColor( uv, sourceTexel, bLensSource ), hdrExposure );
}

/**
 * @brief 가운데 색 @p center (원본의 @p uv 텍셀, 렌즈를 걸었으면 건 색)의 FXAA 결과입니다. 가장자리가 아니면 @p center 그대로다.
 * @param sourceTexel 원본 한 텍셀의 UV 크기(g_SourceTexel.xy). 자동 렌더 배율이 뷰 사각형을 줄이면 화면 UV 로 옮겨 쓴다.
 * @param bLensSource 이웃도 렌즈를 건 원본으로 읽는다(`CameraGrade::sampleLensed`). 렌즈를 이 패스가 하지 않으면 거짓이다.
 */
static float3 Fxaa::apply( float2 uv, float2 sourceTexel, float3 center, float hdrExposure, bool bLensSource )
{
    const float2 frameTexelSize = sourceTexel / max( g_ViewRectScale.xy, 1e-4f );
    const float  lumaM          = Fxaa::computeLuma( center, hdrExposure );
    const float  lumaS          = Fxaa::sampleLuma( uv + float2( 0.0f, frameTexelSize.y ), sourceTexel, hdrExposure, bLensSource );
    const float  lumaE          = Fxaa::sampleLuma( uv + float2( frameTexelSize.x, 0.0f ), sourceTexel, hdrExposure, bLensSource );
    const float  lumaN          = Fxaa::sampleLuma( uv - float2( 0.0f, frameTexelSize.y ), sourceTexel, hdrExposure, bLensSource );
    const float  lumaW          = Fxaa::sampleLuma( uv - float2( frameTexelSize.x, 0.0f ), sourceTexel, hdrExposure, bLensSource );

    const float rangeMax = max( max( lumaN, lumaW ), max( lumaE, max( lumaS, lumaM ) ) );
    const float rangeMin = min( min( lumaN, lumaW ), min( lumaE, min( lumaS, lumaM ) ) );
    const float range    = rangeMax - rangeMin;
    float3      result   = center;
    SW_BRANCH if ( range >= max( kFxaaEdgeThresholdMin, rangeMax * kFxaaEdgeThreshold ) )
    {
        const float lumaNorthWest = Fxaa::sampleLuma( uv + float2( -frameTexelSize.x, -frameTexelSize.y ), sourceTexel, hdrExposure, bLensSource );
        const float lumaSouthEast = Fxaa::sampleLuma( uv + float2( frameTexelSize.x, frameTexelSize.y ), sourceTexel, hdrExposure, bLensSource );
        const float lumaNorthEast = Fxaa::sampleLuma( uv + float2( frameTexelSize.x, -frameTexelSize.y ), sourceTexel, hdrExposure, bLensSource );
        const float lumaSouthWest = Fxaa::sampleLuma( uv + float2( -frameTexelSize.x, frameTexelSize.y ), sourceTexel, hdrExposure, bLensSource );

        // 가로 · 세로 가장자리 세기(3x3 의 2 차 차분)로 탐색 방향을 고른다.
        const float lumaNorthSouth   = lumaN + lumaS;
        const float lumaWestEast     = lumaW + lumaE;
        const float lumaEastCorners  = lumaNorthEast + lumaSouthEast;
        const float lumaNorthCorners = lumaNorthWest + lumaNorthEast;
        const float lumaWestCorners  = lumaNorthWest + lumaSouthWest;
        const float lumaSouthCorners = lumaSouthWest + lumaSouthEast;
        const float edgeHorizontal   = abs( -2.0f * lumaW + lumaWestCorners ) + abs( -2.0f * lumaM + lumaNorthSouth ) * 2.0f + abs( -2.0f * lumaE + lumaEastCorners );
        const float edgeVertical     = abs( -2.0f * lumaS + lumaSouthCorners ) + abs( -2.0f * lumaM + lumaWestEast ) * 2.0f + abs( -2.0f * lumaN + lumaNorthCorners );
        const bool  bHorizontalSpan  = edgeHorizontal >= edgeVertical;

        // 부분 픽셀 섞음 — 3x3 평균과 가운데의 차이를 범위로 나눈 값(FXAA subpix).
        const float subpixelA = ( lumaNorthSouth + lumaWestEast ) * 2.0f + lumaWestCorners + lumaEastCorners;
        const float subpixelC = saturate( abs( subpixelA * ( 1.0f / 12.0f ) - lumaM ) / range );
        const float subpixelF = ( -2.0f * subpixelC + 3.0f ) * subpixelC * subpixelC;
        const float subpixelH = subpixelF * subpixelF * kFxaaSubpixel;

        // 가장자리에 수직인 두 이웃 중 기울기가 큰 쪽으로 반 텍셀 옮겨 가장자리 위에서 양쪽 끝을 찾는다.
        const float  lumaNear     = bHorizontalSpan ? lumaN : lumaW;
        const float  lumaFar      = bHorizontalSpan ? lumaS : lumaE;
        const float  gradientN    = lumaNear - lumaM;
        const float  gradientS    = lumaFar - lumaM;
        const bool   bPairN       = abs( gradientN ) >= abs( gradientS );
        const float  gradient     = max( abs( gradientN ), abs( gradientS ) );
        const float  lengthSign   = ( bHorizontalSpan ? frameTexelSize.y : frameTexelSize.x ) * ( bPairN ? -1.0f : 1.0f );
        const float  lumaPairMean = ( ( bPairN ? lumaNear : lumaFar ) + lumaM ) * 0.5f;
        const float2 offNP        = bHorizontalSpan ? float2( frameTexelSize.x, 0.0f ) : float2( 0.0f, frameTexelSize.y );
        const float2 positionB    = uv + ( bHorizontalSpan ? float2( 0.0f, lengthSign * 0.5f ) : float2( lengthSign * 0.5f, 0.0f ) );

        const float gradientScaled = gradient * 0.25f;
        float2      positionN      = positionB - offNP * kArrFxaaSearchStep[0];
        float2      positionP      = positionB + offNP * kArrFxaaSearchStep[0];
        float       lumaEndN       = Fxaa::sampleLuma( positionN, sourceTexel, hdrExposure, bLensSource ) - lumaPairMean;
        float       lumaEndP       = Fxaa::sampleLuma( positionP, sourceTexel, hdrExposure, bLensSource ) - lumaPairMean;
        bool        bDoneN         = abs( lumaEndN ) >= gradientScaled;
        bool        bDoneP         = abs( lumaEndP ) >= gradientScaled;
        // 마지막 걸음(12 텍셀)은 옮기기만 하고 읽지 않는다 — 끝을 못 찾은 쪽의 짐작 거리다(FXAA 3.11 의 마지막 단계와 같다).
        [unroll] for ( uint step = 1u; step < kFxaaSearchStepCount; ++step )
        {
            if ( bDoneN && bDoneP )
                break;
            positionN -= bDoneN ? float2( 0.0f, 0.0f ) : offNP * kArrFxaaSearchStep[step];
            positionP += bDoneP ? float2( 0.0f, 0.0f ) : offNP * kArrFxaaSearchStep[step];
            if ( step + 1u == kFxaaSearchStepCount )
                break;
            if ( bDoneN == false )
            {
                lumaEndN = Fxaa::sampleLuma( positionN, sourceTexel, hdrExposure, bLensSource ) - lumaPairMean;
                bDoneN   = abs( lumaEndN ) >= gradientScaled;
            }
            if ( bDoneP == false )
            {
                lumaEndP = Fxaa::sampleLuma( positionP, sourceTexel, hdrExposure, bLensSource ) - lumaPairMean;
                bDoneP   = abs( lumaEndP ) >= gradientScaled;
            }
        }

        // 가까운 끝까지의 거리로 가장자리를 가로지르는 비율을 정한다. 끝의 휘도 부호가 가운데와 같은 쪽이면 그 끝은 이 가장자리가 아니다.
        const float  distanceN   = bHorizontalSpan ? uv.x - positionN.x : uv.y - positionN.y;
        const float  distanceP   = bHorizontalSpan ? positionP.x - uv.x : positionP.y - uv.y;
        const bool   bLumaMBelow = lumaM - lumaPairMean < 0.0f;
        const bool   bDirectionN = distanceN < distanceP;
        const bool   bGoodSpan   = bDirectionN ? ( ( lumaEndN < 0.0f ) != bLumaMBelow ) : ( ( lumaEndP < 0.0f ) != bLumaMBelow );
        const float  pixelOffset = bGoodSpan ? 0.5f - min( distanceN, distanceP ) / ( distanceN + distanceP ) : 0.0f;
        const float  offset      = max( pixelOffset, subpixelH ) * lengthSign;
        const float2 finalUV     = uv + ( bHorizontalSpan ? float2( 0.0f, offset ) : float2( offset, 0.0f ) );
        result                   = Fxaa::sampleColor( finalUV, sourceTexel, bLensSource );
    }
    return result;
}

#endif // SW_ENGINE_POSTFXAA_HLSLI
