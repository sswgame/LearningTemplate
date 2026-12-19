/**
 * @file post_grade.hlsli
 * @brief 뷰의 후처리 값(PostProcessValues)을 톤맵 앞뒤에서 적용합니다 — 원본을 읽는 자리에서 렌즈(왜곡 · 색수차 · 선명화), 톤맵 앞 노출 · 컬러 그레이딩,
 *        뒤에 LUT · 필름 그레인 · 채도 · 대비 · 비네트 · 레터박스.
 * @details 값은 PassCB 의 g_CameraGrade · g_CameraFrame 이고 엔진이 뷰마다 채운다(FrameRecorder::applyViewEngineConstants).
 *          중립 값(노출 배율 1, 채도 1, 대비 1, 비네트 0, 레터박스 0)이면 두 함수가 색을 바꾸지 않는다 — 카메라 값을 쓰지 않는 게임의 화면이 그대로다.
 *          톤맵을 하는 두 셰이더(tonemap.hlsl, post_chain.hlsl 의 SW_POST_TONEMAP)가 같은 함수를 부른다.
 */
#ifndef SW_ENGINE_POSTGRADE_HLSLI
#define SW_ENGINE_POSTGRADE_HLSLI

#include "color_vision.hlsli"
#include "display_encode.hlsli" // applyScreenBuffer 가 DisplayEncode 를 부른다 — include 하는 쪽(post_fxaa.hlsli 등)이 먼저 넣어 주기를 기대하지 않는다
#include "hash.hlsli"

struct CameraGrade
{
    static float3 applyExposure( float3 hdrColor );
    static float3 correctRange( float3 color, float4 saturation, float4 contrast, float4 gamma, float4 gain, float4 offset );
    static float3 applyColorGrading( float3 hdrColor );
    static float2 computeLUTUV( float3 color, float size, float slice );
    static float3 applyLUT( float3 color );
    static float  computeLensRadius( float2 uv );
    static bool   hasLens();
    static float3 sampleLensed( float2 uv, float2 texel );
    static float3 applyLens( float2 uv, float2 texel, float3 sourceColor );
    static float3 applyFilmGrain( float2 pixelPosition, float3 color );
    static float3 apply( float2 uv, float3 color );
    static float3 computeExposureFalseColor( float3 hdrColor );
    static float3 applyScreenBuffer( float2 uv, float3 hdrColor, float3 viewOutput );
};

/// 보기 모드가 고른 화면 버퍼(PassCB `g_DisplayOutput.w`). 값은 binding_slots.hlsli `SW_SCREEN_BUFFER_*`(C++ `RenderViewScreenBuffer`).
static const uint kScreenBufferNone               = SW_SCREEN_BUFFER_NONE;
static const uint kScreenBufferAmbientOcclusion   = SW_SCREEN_BUFFER_AMBIENT_OCCLUSION;
static const uint kScreenBufferVelocity           = SW_SCREEN_BUFFER_VELOCITY;
static const uint kScreenBufferPreTonemapHDRColor = SW_SCREEN_BUFFER_PRE_TONEMAP_HDR_COLOR;
static const uint kScreenBufferExposureFalseColor = SW_SCREEN_BUFFER_EXPOSURE_FALSE_COLOR;
/// Velocity 보기: UV 속도에 곱하는 배율. 한 프레임에 화면 1/16 을 움직이면 축의 색이 다 찬다.
static const float kScreenBufferVelocityScale = 8.0f;
/// Exposure False Color 띠: -6 EV 부터 2 EV 간격의 일곱 색(보라 · 파랑 · 청록 · 회색 · 초록 · 노랑 · 빨강).
static const float3 kExposureFalseColorBand[7] = { float3( 0.45f, 0.10f, 0.60f ), float3( 0.10f, 0.25f, 0.90f ), float3( 0.10f, 0.75f, 0.85f ), float3( 0.50f, 0.50f, 0.50f ),
                                                   float3( 0.15f, 0.80f, 0.20f ), float3( 0.95f, 0.90f, 0.10f ), float3( 0.90f, 0.10f, 0.10f ) };

/**
 * @brief 톤맵 앞의 HDR 색에 카메라 노출 배율과 자동 노출을 곱합니다.
 * @details 자동 노출은 이번 EV(auto_exposure.hlsl 이 쓴 1x1)의 2^-EV 다. 재지 않는 뷰는 g_AutoExposureIndex 가 무효라 EV 0(배율 1)이다 —
 *          Bindless::sampleIndexWith 가 무효 번호에 0 을 돌려준다. 고정 노출(카메라 범위가 한 점)은 C++ 가 g_CameraGrade.x 에 이미 곱했다.
 *          점 샘플로 읽는다 — R32 실수의 선형 필터는 Vulkan 에서 선택 기능이다(텍셀 하나라 값은 같다).
 */
static float3 CameraGrade::applyExposure( float3 hdrColor )
{
    const float autoExposureEv = Bindless::sampleIndexWith( SW_ENGINE_ROLE( AutoExposure ), SW_SAMPLER_POINT_CLAMP, float2( 0.5f, 0.5f ) ).r;
    return hdrColor * ( g_CameraGrade.x * exp2( -autoExposureEv ) );
}

/**
 * @brief 범위 하나의 보정입니다(언리얼 PostProcessCombineLUTs 의 ColorCorrect 와 같은 순서) — 채도, 중간 회색 0.18 을 축으로 한 대비, 감마, 게인, 오프셋.
 * @details 인자는 C++ 가 전역 · 범위 값과 w 를 미리 합친 rgb 다(`PostGradeConstants::make`). 모두 중립(1 · 1 · 1 · 1 · 0)이면 색이 그대로다.
 */
static float3 CameraGrade::correctRange( float3 color, float4 saturation, float4 contrast, float4 gamma, float4 gain, float4 offset )
{
    const float luminance = CommonMath::computeLuminance( color );
    color                 = max( 0.0f, lerp( luminance.xxx, color, saturation.rgb ) );
    color                 = pow( color * ( 1.0f / 0.18f ), contrast.rgb ) * 0.18f;
    color                 = pow( color, 1.0f / max( gamma.rgb, 1e-4f ) );
    return color * gain.rgb + offset.rgb;
}

/**
 * @brief 노출 뒤 · 톤맵 앞의 선형 HDR 색에 화이트 밸런스와 범위별 보정(그림자 · 중간 · 밝은 부분)을 겁니다.
 * @details 범위 무게는 화이트 밸런스 뒤 휘도로 정한다 — 그림자 1 - smoothstep( 0, 그림자 끝 ), 밝은 부분 smoothstep( 시작, 1 ), 중간은 나머지(언리얼 ColorCorrectAll).
 *          값이 모두 중립이면 C++ 가 g_GradeParams.z 를 0 으로 두어 계산하지 않는다(뷰마다 같은 값이라 분기가 흩어지지 않는다).
 */
static float3 CameraGrade::applyColorGrading( float3 hdrColor )
{
    float3 graded = hdrColor;
    SW_BRANCH if ( g_GradeParams.z > 0.5f )
    {
        const float3 balanced         = max( 0.0f, float3( dot( g_GradeWhiteBalance0.xyz, hdrColor ), dot( g_GradeWhiteBalance1.xyz, hdrColor ), dot( g_GradeWhiteBalance2.xyz, hdrColor ) ) );
        const float  luminance        = CommonMath::computeLuminance( balanced );
        const float  shadowsWeight    = 1.0f - smoothstep( 0.0f, max( g_GradeParams.x, 1e-4f ), luminance );
        const float  highlightsWeight = smoothstep( min( g_GradeParams.y, 0.9999f ), 1.0f, luminance );
        const float  midtonesWeight   = 1.0f - shadowsWeight - highlightsWeight;
        const float3 shadows          = CameraGrade::correctRange( balanced, g_GradeShadowsSaturation, g_GradeShadowsContrast, g_GradeShadowsGamma, g_GradeShadowsGain, g_GradeShadowsOffset );
        const float3 midtones         = CameraGrade::correctRange( balanced, g_GradeMidtonesSaturation, g_GradeMidtonesContrast, g_GradeMidtonesGamma, g_GradeMidtonesGain, g_GradeMidtonesOffset );
        const float3 highlights       = CameraGrade::correctRange( balanced, g_GradeHighlightsSaturation, g_GradeHighlightsContrast, g_GradeHighlightsGamma, g_GradeHighlightsGain, g_GradeHighlightsOffset );
        graded                        = shadows * shadowsWeight + midtones * midtonesWeight + highlights * highlightsWeight;
    }
    return graded;
}

/** @brief LUT 띠(가로 N² × 세로 N)에서 색의 파랑 조각 @p slice 안 텍셀 중심 UV 입니다. 조각 하나가 가로 N 칸이고 빨강이 그 안의 가로, 초록이 세로다(끝 텍셀의 반 칸 안쪽을 짚어 이웃 조각과 섞이지 않는다). CPU 기준 구현은 TestPostGradeConstants 에 있다. */
static float2 CameraGrade::computeLUTUV( float3 color, float size, float slice )
{
    const float red   = saturate( color.r ) * ( size - 1.0f );
    const float green = saturate( color.g ) * ( size - 1.0f );
    return float2( ( slice * size + red + 0.5f ) / ( size * size ), ( green + 0.5f ) / size );
}

/**
 * @brief 톤맵한 [0,1] 색을 컬러 그레이딩 LUT(g_ColorGradingLUTIndex)로 바꿔 세기만큼 섞습니다. 파랑은 이웃 두 조각을 읽어 섞는다(조각 사이는 필터가 섞지 않는다).
 * @details LUT 가 없거나(읽는 중 · 경로 없음) 세기 0 이면 g_GradeLUT.x 가 0 이라 읽지 않는다. 겹친 볼륨이면 둘째 LUT(g_ColorGradingLUTBlendIndex, 한 변 g_GradeLUT.w)를
 *          무게 g_GradeLUT.z 로 섞는다 — 언리얼 CombineLUTs 가 무게 붙은 LUT 를 한 장으로 굽는 것과 같은 색이다(LUT 읽기가 선형이다).
 *          LUT 곡선이면 LUT 가 sRGB 텍스처라 결과가 선형 출력이고, 부른 쪽이 DisplayEncode::finishToneCurve 로 부호화한다(엔진이 곡선과 LUT 텍스처의 sRGB 여부를 맞춰 묶는다).
 */
static float3 CameraGrade::applyLUT( float3 color )
{
    float3 result = color;
    SW_BRANCH if ( g_GradeLUT.x > 0.5f )
    {
        const float3 clamped = saturate( color );
        const float  size    = g_GradeLUT.x;
        const float  blue    = clamped.b * ( size - 1.0f );
        const float  slice0  = floor( blue );
        const float  slice1  = min( slice0 + 1.0f, size - 1.0f );
        const float3 lower   = Bindless::sampleIndex( SW_ENGINE_ROLE( ColorGradingLUT ), CameraGrade::computeLUTUV( clamped, size, slice0 ) ).rgb;
        const float3 upper   = Bindless::sampleIndex( SW_ENGINE_ROLE( ColorGradingLUT ), CameraGrade::computeLUTUV( clamped, size, slice1 ) ).rgb;
        float3       graded  = lerp( lower, upper, blue - slice0 );
        SW_BRANCH if ( g_GradeLUT.z > 0.0f )
        {
            const float  blendSize   = g_GradeLUT.w;
            const float  blendBlue   = clamped.b * ( blendSize - 1.0f );
            const float  blendSlice0 = floor( blendBlue );
            const float  blendSlice1 = min( blendSlice0 + 1.0f, blendSize - 1.0f );
            const float3 blendLower  = Bindless::sampleIndex( SW_ENGINE_ROLE( ColorGradingLUTBlend ), CameraGrade::computeLUTUV( clamped, blendSize, blendSlice0 ) ).rgb;
            const float3 blendUpper  = Bindless::sampleIndex( SW_ENGINE_ROLE( ColorGradingLUTBlend ), CameraGrade::computeLUTUV( clamped, blendSize, blendSlice1 ) ).rgb;
            graded                   = lerp( graded, lerp( blendLower, blendUpper, blendBlue - blendSlice0 ), g_GradeLUT.z );
        }
        result = lerp( color, graded, g_GradeLUT.y );
    }
    return result;
}

/** @brief 화면 가운데에서 @p uv 까지의 거리 제곱입니다 — 가로/세로 비율을 보정해 원이고, 모서리가 1 이다. */
static float CameraGrade::computeLensRadius( float2 uv )
{
    const float  aspect   = max( g_CameraFrame.y, 1e-4f );
    const float2 centered = ( uv - 0.5f ) * float2( aspect, 1.0f );
    return dot( centered, centered ) / ( 0.25f * ( aspect * aspect + 1.0f ) );
}

/** @brief 렌즈 효과(왜곡 · 색수차 · 선명화) 중 하나라도 켠 뷰면 true 입니다. 뷰마다 같은 값이라 분기가 고르다. */
static bool CameraGrade::hasLens()
{
    return any( g_LensParams != 0.0f );
}

/**
 * @brief 렌즈 효과를 건 원본 색을 @p uv 에서 읽습니다: 렌즈 왜곡(UV 를 반경으로 옮긴다), 색수차(빨강 · 파랑을 반경 방향으로 비켜 읽는다), 선명화(이웃 넷과의 차이를 더한다).
 * @details 언리얼은 색수차(SceneColorFringe) · 그레인 · 선명화를 톤맵 패스 안에서 한다(같은 자리). 왜곡은 양수가 술통형이고, 모서리가 모서리를 짚도록 줄여 화면 밖을 읽지 않는다.
 *          FXAA 가 탐색 걸음마다 이 함수로 읽어(post_fxaa.hlsli) 밉 0 판으로 읽는다. 원본은 밉이 하나라 값은 화면 미분 샘플과 같다.
 */
static float3 CameraGrade::sampleLensed( float2 uv, float2 texel )
{
    const float  radius2     = CameraGrade::computeLensRadius( uv );
    const float  distortion  = g_LensParams.z;
    const float2 centered    = ( uv - 0.5f ) * ( 1.0f + distortion * radius2 ) / ( 1.0f + max( distortion, 0.0f ) );
    const float2 lensUv      = 0.5f + centered;
    const float3 center      = PassTexture::sampleSourceLevelZero( lensUv ).rgb;
    float3       color       = center;
    const float  startRadius = g_LensParams.y;
    const float  fringe      = g_LensParams.x * 0.01f * saturate( ( sqrt( radius2 ) - startRadius ) / max( 1.0f - startRadius, 1e-4f ) );
    SW_BRANCH if ( fringe > 0.0f )
    {
        color.r = PassTexture::sampleSourceLevelZero( 0.5f + centered * ( 1.0f - fringe ) ).r;
        color.b = PassTexture::sampleSourceLevelZero( 0.5f + centered * ( 1.0f + fringe ) ).b;
    }
    SW_BRANCH if ( g_LensParams.w > 0.0f )
    {
        const float3 neighbors = ( PassTexture::sampleSourceLevelZero( lensUv + float2( texel.x, 0.0f ) ).rgb + PassTexture::sampleSourceLevelZero( lensUv - float2( texel.x, 0.0f ) ).rgb +
                                   PassTexture::sampleSourceLevelZero( lensUv + float2( 0.0f, texel.y ) ).rgb + PassTexture::sampleSourceLevelZero( lensUv - float2( 0.0f, texel.y ) ).rgb ) *
                                 0.25f;
        color = max( 0.0f, color + ( center - neighbors ) * g_LensParams.w );
    }
    return color;
}

/**
 * @brief 원본을 읽는 자리의 렌즈 효과입니다(`sampleLensed`).
 * @param sourceColor 부르는 쪽이 @p uv 에서 이미 읽은 원본 색. 세 효과가 모두 0 이면 그대로 돌려준다(원본을 다시 읽지 않는다).
 */
static float3 CameraGrade::applyLens( float2 uv, float2 texel, float3 sourceColor )
{
    float3 color = sourceColor;
    SW_BRANCH if ( CameraGrade::hasLens() )
    {
        color = CameraGrade::sampleLensed( uv, texel );
    }
    return color;
}

/**
 * @brief 톤맵한 [0,1] 색에 필름 그레인을 더합니다. 그레인은 `g_GrainParams.y` 픽셀 칸마다 하나이고 프레임마다 바뀐다(머티리얼 시계 — 고정 프레임 시간이면 같은 프레임이 같은 그레인).
 * @details 정수 해시라 백엔드마다 같은 값이다(sin 해시는 GPU 마다 정밀도가 달라 골든이 갈린다). 중간 밝기에서 가장 세고 검정 · 흰색에서 사라진다(언리얼 그레인의 범위 응답).
 */
static float3 CameraGrade::applyFilmGrain( float2 pixelPosition, float3 color )
{
    float3 result = color;
    SW_BRANCH if ( g_GrainParams.x > 0.0f )
    {
        const uint2 cell      = uint2( max( pixelPosition / max( g_GrainParams.y, 1.0f ), 0.0f ) );
        const uint  frame     = uint( max( g_SwMaterialTime, 0.0f ) * 60.0f );
        const uint  hash      = HashMix::mix32( cell.x * 1973u + cell.y * 9277u + frame * 26699u );
        const float noise     = HashMix::toUnit( hash ) - 0.5f;
        const float luminance = CommonMath::computeLuminance( saturate( color ) );
        const float response  = 4.0f * luminance * ( 1.0f - luminance );
        result                = saturate( color + noise * g_GrainParams.x * response );
    }
    return result;
}

/** @brief 톤맵 뒤의 [0,1] 색에 채도 · 대비 · 비네트 · 색각 보정 · 레터박스를 적용합니다. */
static float3 CameraGrade::apply( float2 uv, float3 color )
{
    // 채도: 휘도(Rec.709)에서 멀어지는 정도를 곱한다. 대비: 화면 중간 회색(0.5)을 축으로 늘린다.
    const float luminance = CommonMath::computeLuminance( color );
    color                 = lerp( luminance.xxx, color, g_CameraGrade.y );
    color                 = saturate( ( color - 0.5f ) * g_CameraGrade.z + 0.5f );

    // 비네트: 화면 가운데에서 모서리로 갈수록 어둡게 한다(가로/세로 비율을 보정해 원으로 만든다). 세기 0 이면 1 을 곱한다.
    const float  aspect   = max( g_CameraFrame.y, 1e-4f );
    const float2 centered = ( uv - 0.5f ) * float2( aspect, 1.0f ) / max( aspect, 1.0f );
    const float  falloff  = saturate( dot( centered, centered ) * 2.0f );
    color *= 1.0f - g_CameraGrade.w * falloff;

    // 색각 보정(gv_colorVisionMode) — 화면 · 호스트 출력 뷰만 z 에 방식이 실리고 렌더 텍스처 뷰는 0 이다(주 화면에서 그 텍스처가 다시 보정되므로).
    color = ColorVision::applyCorrection( color, (uint)g_CameraFrame.z );

    // 레터박스: 남길 비율이 화면보다 넓으면 위아래, 좁으면 좌우를 검게 지운다. 0 이면 끈다. 고르기는 early-return 이 아니라 값 선택이다.
    const float targetAspect = g_CameraFrame.x;
    const bool  bLetterbox   = targetAspect > 0.0f && g_CameraFrame.y > 0.0f;
    const float visibleY     = bLetterbox ? saturate( g_CameraFrame.y / targetAspect ) : 1.0f;
    const float visibleX     = bLetterbox ? saturate( targetAspect / g_CameraFrame.y ) : 1.0f;
    const bool  bInsideY     = abs( uv.y - 0.5f ) <= visibleY * 0.5f;
    const bool  bInsideX     = abs( uv.x - 0.5f ) <= visibleX * 0.5f;
    return ( bInsideY && bInsideX ) ? color : float3( 0.0f, 0.0f, 0.0f );
}

/** @brief 노출을 건 휘도의 EV(중간 회색 0.18 기준)를 띠 색으로 바꿉니다. 띠 사이는 섞어 경계가 등고선처럼 보이게 한다. */
static float3 CameraGrade::computeExposureFalseColor( float3 hdrColor )
{
    const float luminance = CommonMath::computeLuminance( max( CameraGrade::applyExposure( hdrColor ), 0.0f ) );
    const float ev        = log2( max( luminance, 1e-6f ) / 0.18f );
    const float position  = clamp( ( ev + 6.0f ) * 0.5f, 0.0f, 6.0f );
    const uint  lower     = min( (uint)position, 5u );
    return lerp( kExposureFalseColorBand[lower], kExposureFalseColorBand[lower + 1u], position - (float)lower );
}

/**
 * @brief 보기 모드가 화면 버퍼를 골랐으면(`g_DisplayOutput.w`) 톤맵 출력 @p viewOutput 대신 그 버퍼를 냅니다. 고르지 않았으면 @p viewOutput 그대로입니다.
 * @details 톤맵하는 두 셰이더(tonemap.hlsl, post_chain.hlsl 의 SW_POST_TONEMAP)와 톤맵 없는 체인(post_chain.hlsl 의 SW_POST_DISPLAY_ENCODE)이 끝에서 부른다. @p hdrColor 는 노출 · 톤맵 앞의 장면 색이다.
 *          어느 패스가 어느 버퍼를 보일 수 있는지는 C++ 보기 모드 표가 정한다(`RenderPipelineAsset::supportsViewMode`).
 *          값은 뷰마다 같은 상수라 분기가 웨이브 안에서 갈라지지 않는다. 가림 · 속도 입력이 걸리지 않은 패스는 가림 없음(흰색) · 속도 0(회색)을 보인다.
 */
static float3 CameraGrade::applyScreenBuffer( float2 uv, float3 hdrColor, float3 viewOutput )
{
    const uint mode   = (uint)( g_DisplayOutput.w + 0.5f );
    float3     result = viewOutput;
    SW_BRANCH if ( mode == kScreenBufferAmbientOcclusion )
        result = DisplayEncode::toViewOutput( PassTexture::sampleAmbientOcclusionTexel( uv ).rrr );
    else if ( mode == kScreenBufferVelocity )
        result = DisplayEncode::toViewOutput( float3( saturate( 0.5f + PassTexture::sampleVelocityPoint( uv ) * kScreenBufferVelocityScale ), 0.5f ) );
    else if ( mode == kScreenBufferPreTonemapHDRColor )
        result = DisplayEncode::toViewOutputFromLinear( saturate( hdrColor ) );
    else if ( mode == kScreenBufferExposureFalseColor )
        result = DisplayEncode::toViewOutput( CameraGrade::computeExposureFalseColor( hdrColor ) );
    return result;
}

#endif // SW_ENGINE_POSTGRADE_HLSLI
