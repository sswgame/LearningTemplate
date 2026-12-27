/**
 * @file display_encode.hlsli
 * @brief 화면 출력 한 벌입니다. 출력 휘도를 아는 톤 곡선과 출력 끝 인코딩(SDR sRGB · HDR10 PQ · scRGB 선형)을 둡니다. C++ 거울은 `DisplayEncoding`(Core/Math)이다.
 * @details 장면 패스(톤맵 · 후처리 체인 · Present · FSR RCAS)는 [0,1] 출력 신호를 낸다. 신호는 sRGB 전달 함수로 부호화한 값이고 1 이 출력 최대 휘도다.
 *          SDR 은 그 신호가 곧 백버퍼 값이다. 백버퍼는 다섯 백엔드 모두 UNORM 이라(WebGPU 캔버스 형식에 sRGB 가 없다) 부호화는 셰이더가 한다.
 *          언리얼 톤매퍼(OutputDevice sRGB) · Godot 톤맵 셰이더(linear_to_srgb)와 같은 자리이고, 결과는 유니티 Linear 색공간 + sRGB 백버퍼와 같다.
 *          HDR 은 프레임 끝의 DisplayEncode 패스가 신호를 nits 로 풀어(감마 2.2, SDR 화면이 신호를 보이는 곡선) 인코딩한다. 그래서 RCAS 는 바꿀 것이 없다.
 *          톤 곡선(Reinhard 기본 · ACES 근사 · AgX)은 입력을 어깨 `최대 휘도 / 종이 흰색` 으로 나눠 쓴다(SDR 은 1).
 *          렌더 텍스처 뷰(`g_DisplayOutput.z` 1)는 머티리얼이 그 텍스처를 선형으로 샘플하므로 신호를 선형으로 되돌려 쓴다(`toViewOutput`).
 *          인코딩은 퍼뮤테이션 `SW_DISPLAY_OUTPUT`(0 SDR · 1 HDR10 · 2 scRGB)이 고른다(언리얼 `r.HDR.Display.OutputDevice`, 유니티 HDROutputSettings, Godot 4.5 HDR 출력과 같은 자리).
 */
#ifndef SW_ENGINE_DISPLAY_ENCODE_HLSLI
#define SW_ENGINE_DISPLAY_ENCODE_HLSLI

#include "binding/binding.hlsli"

#if !defined( SW_DISPLAY_OUTPUT )
    #define SW_DISPLAY_OUTPUT 0
#endif

struct DisplayEncode
{
    static float3 applyToneCurve( float3 exposed );
    static float3 finishToneCurve( float3 mapped );
    static float3 toViewOutput( float3 signal );
    static float3 toViewOutputFromLinear( float3 linearColor );
    static float3 applyACESFit( float3 x );
    static float3 applyAgx( float3 x );
    static float3 toDisplayNits( float3 signal, float peakNits );
    static float  encodePQ( float nits );
    static float3 convertRec709ToRec2020( float3 linearRec709 );
    static float3 encode( float3 nits );
};

/// SDR 화면이 신호를 보이는 감마 — 출력 신호(톤맵 결과)를 디스플레이 기준 선형으로 풀 때 쓴다(C++ FrameDisplayEncode 와 같은 정의).
static const float kDisplaySignalGamma = SW_DISPLAY_SIGNAL_GAMMA;
/// PQ(SMPTE ST 2084)가 나타내는 최대 휘도(nits) — C++ `DisplayEncoding::kPQMaxNits`.
static const float kDisplayPQMaxNits = SW_DISPLAY_PQ_MAX_NITS;
/// scRGB 의 1.0 이 뜻하는 휘도(nits) — C++ `DisplayEncoding::kScRGBReferenceNits`.
static const float kDisplayScRGBReferenceNits = SW_DISPLAY_SCRGB_REFERENCE_NITS;

/// 톤 곡선 번호(PassCB `g_DisplayOutput.y`). 값은 binding_slots.hlsli `SW_TONE_CURVE_*`(C++ `ToneCurve`).
static const uint kToneCurveReinhard = SW_TONE_CURVE_REINHARD;
static const uint kToneCurveACES     = SW_TONE_CURVE_ACES;
static const uint kToneCurveAgx      = SW_TONE_CURVE_AGX;
static const uint kToneCurveLUT      = SW_TONE_CURVE_LUT; // 곡선 단계는 Reinhard 와 같은 x / (x + 어깨) 로 담기만 하고, 뒤의 CameraGrade::applyLUT 가 선형 출력을 준다(Tony McMapface 의 입력 꼴)

/** @brief ACES 필름 곡선 근사입니다(Krzysztof Narkowicz 2015 "ACES Filmic Tone Mapping Curve" 의 공개 피팅). 결과는 선형이라 sRGB 로 부호화해 신호를 만든다. */
static float3 DisplayEncode::applyACESFit( float3 x )
{
    const float3 displayLinear = saturate( ( x * ( 2.51f * x + 0.03f ) ) / ( x * ( 2.43f * x + 0.59f ) + 0.14f ) );
    return CommonMath::encodeSRGB( displayLinear );
}

/**
 * @brief AgX 기본 곡선입니다(Troy Sobotka 의 AgX 기본 행렬과 log2 범위 [-12.47393, 4.026069], 기본 대비 곡선의 6차 다항 근사 — 공개 식).
 * @details 다항식 결과가 이미 sRGB 꼴 신호라 역행렬만 걸고 감마는 걸지 않는다. 행렬은 GLSL 열 차례 그대로라 `mul( 행벡터, 행렬 )` 로 곱한다.
 */
static float3 DisplayEncode::applyAgx( float3 x )
{
    const float3x3 agxInset  = float3x3( 0.842479062253094f, 0.0423282422610123f, 0.0423756549057051f,
                                         0.0784335999999992f, 0.878468636469772f, 0.0784336f,
                                         0.0792237451477643f, 0.0791661274605434f, 0.879142973793104f );
    const float3x3 agxOutset = float3x3( 1.19687900512017f, -0.0528968517574562f, -0.0529716355144438f,
                                         -0.0980208811401368f, 1.15190312990417f, -0.0980434501171241f,
                                         -0.0990297440797205f, -0.0989611768448433f, 1.15107367264116f );
    const float    minEv     = -12.47393f;
    const float    maxEv     = 4.026069f;
    float3         value     = mul( max( x, 0.0f ), agxInset );
    value                    = ( clamp( log2( max( value, 1.0e-10f ) ), minEv, maxEv ) - minEv ) / ( maxEv - minEv );
    const float3 x2          = value * value;
    const float3 x4          = x2 * x2;
    value                    = 15.5f * x4 * x2 - 40.14f * x4 * value + 31.96f * x4 - 6.868f * x2 * value + 0.4298f * x2 + 0.1191f * value - 0.00232f;
    return saturate( mul( value, agxOutset ) );
}

/**
 * @brief 노출을 건 장면 색을 [0,1] 출력 신호(sRGB 부호화)로 옮깁니다. 어깨는 PassCB `g_DisplayOutput.x`(SDR 1, HDR `최대 휘도 / 종이 흰색`), 곡선은 `g_DisplayOutput.y` 다.
 * @details 값을 받지 못한 패스(0)도 어깨 1 · Reinhard 로 읽는다. Reinhard 는 선형 `x / (x + 어깨)` 를 부호화하고, ACES 도 선형 결과를 부호화하며, AgX 다항식은 이미 신호를 낸다.
 *          HDR 은 곡선마다 입력을 어깨로 나눈다(`f(x / 어깨)`). 어두운 쪽은 선형 `x / 어깨` 가 nits 로 `x × 종이 흰색` 이 되어 SDR 과 같은 휘도로 남는다.
 *          LUT 곡선은 선형 `x / (x + 어깨)` 를 부호화하지 않고 넘긴다. 뒤의 CameraGrade::applyLUT 가 그 값을 LUT 입력으로 읽고, finishToneCurve 가 부호화한다(Tony McMapface 의 입력 꼴).
 *          곡선 고르기는 뷰마다 같은 상수의 분기라 웨이브가 갈라지지 않는다.
 */
static float3 DisplayEncode::applyToneCurve( float3 exposed )
{
    const float  shoulder = max( g_DisplayOutput.x, 1.0f );
    const uint   curve    = (uint)g_DisplayOutput.y;
    const float3 reinhard = exposed / ( exposed + shoulder );
    float3       signal   = CommonMath::encodeSRGB( reinhard );
    if ( curve == kToneCurveACES )
        signal = DisplayEncode::applyACESFit( exposed / shoulder );
    else if ( curve == kToneCurveAgx )
        signal = DisplayEncode::applyAgx( exposed / shoulder );
    else if ( curve == kToneCurveLUT )
        signal = reinhard;
    return signal;
}

/**
 * @brief LUT 곡선의 LUT 출력(선형)을 sRGB 신호로 부호화합니다. 다른 곡선은 applyToneCurve 가 이미 신호를 내서 그대로 둡니다. LUT 바로 뒤에 부른다.
 * @details 톤 LUT 는 sRGB 텍스처라(`lut_tone_*`, 원본 `.meta` 의 `kind` LUT · `sRGB` true) GPU 가 풀고 나서 보간한다. Tony McMapface 원본처럼 선형 출력을 선형으로 보간하는 셈이다.
 *          LUT 가 없거나(읽는 중 · 후처리 끈 뷰) 세기가 1 보다 작으면 남는 몫이 선형 `x / (x + 어깨)` 라 Reinhard 로 섞인다.
 */
static float3 DisplayEncode::finishToneCurve( float3 mapped )
{
    return (uint)g_DisplayOutput.y == kToneCurveLUT ? CommonMath::encodeSRGB( mapped ) : mapped;
}

/**
 * @brief 톤맵 패스 끝의 신호를 이 뷰의 출력 값으로 옮깁니다. 화면 뷰는 신호 그대로이고, 렌더 텍스처 뷰(`g_DisplayOutput.z` 1)는 sRGB 를 풀어 선형으로 씁니다.
 * @details 렌더 텍스처는 UNORM 이고 머티리얼이 선형으로 샘플한다(언리얼 SceneCapture 의 sRGB 렌더 타깃 · 유니티 Linear 색공간의 렌더 텍스처와 같은 결과).
 *          sRGB 형식은 렌더 타깃이 되지 못해 풀기를 하드웨어에 맡길 수 없다.
 */
static float3 DisplayEncode::toViewOutput( float3 signal )
{
    return g_DisplayOutput.z > 0.5f ? CommonMath::decodeSRGB( signal ) : signal;
}

/** @brief 톤맵 없는 출력(2D · 툰 파이프라인의 합친 체인)의 선형 색을 이 뷰의 출력 값으로 옮깁니다. 화면 뷰는 sRGB 로 부호화하고, 렌더 텍스처 뷰는 선형 그대로 씁니다. */
static float3 DisplayEncode::toViewOutputFromLinear( float3 linearColor )
{
    return g_DisplayOutput.z > 0.5f ? linearColor : CommonMath::encodeSRGB( linearColor );
}

/** @brief 출력 신호 @p signal(1 = 최대 휘도)을 디스플레이 기준 선형 휘도(nits)로 풉니다. */
static float3 DisplayEncode::toDisplayNits( float3 signal, float peakNits )
{
    return pow( max( signal, 0.0f ), kDisplaySignalGamma ) * peakNits;
}

/** @brief 휘도 @p nits 를 PQ 신호(0 ~ 1)로 인코딩합니다(SMPTE ST 2084 — C++ `DisplayEncoding::encodePQ` 와 같은 상수 · 식). */
static float DisplayEncode::encodePQ( float nits )
{
    const float powered = pow( saturate( nits / kDisplayPQMaxNits ), SW_DISPLAY_PQ_M1 );
    return pow( ( SW_DISPLAY_PQ_C1 + SW_DISPLAY_PQ_C2 * powered ) / ( 1.0f + SW_DISPLAY_PQ_C3 * powered ), SW_DISPLAY_PQ_M2 );
}

/** @brief 선형 Rec.709 원색을 선형 BT.2020 원색으로 옮깁니다(ITU-R BT.2087 — C++ `DisplayEncoding::convertRec709ToRec2020` 과 같은 행렬). */
static float3 DisplayEncode::convertRec709ToRec2020( float3 linearRec709 )
{
    const float3x3 rec709ToRec2020 = float3x3( SW_DISPLAY_REC709_TO_REC2020_00, SW_DISPLAY_REC709_TO_REC2020_01, SW_DISPLAY_REC709_TO_REC2020_02,
                                               SW_DISPLAY_REC709_TO_REC2020_10, SW_DISPLAY_REC709_TO_REC2020_11, SW_DISPLAY_REC709_TO_REC2020_12,
                                               SW_DISPLAY_REC709_TO_REC2020_20, SW_DISPLAY_REC709_TO_REC2020_21, SW_DISPLAY_REC709_TO_REC2020_22 );
    return mul( rec709ToRec2020, linearRec709 );
}

/** @brief 디스플레이 기준 선형 휘도(nits, Rec.709 원색)를 출력 장치의 백버퍼 값으로 인코딩합니다 — `SW_DISPLAY_OUTPUT` 이 고른다. */
static float3 DisplayEncode::encode( float3 nits )
{
#if SW_DISPLAY_OUTPUT == 1
    const float3 rec2020 = max( DisplayEncode::convertRec709ToRec2020( nits ), 0.0f );
    return float3( DisplayEncode::encodePQ( rec2020.r ), DisplayEncode::encodePQ( rec2020.g ), DisplayEncode::encodePQ( rec2020.b ) );
#elif SW_DISPLAY_OUTPUT == 2
    return nits / kDisplayScRGBReferenceNits;
#else
    return nits; // SDR — 출력 신호(sRGB 부호화)가 곧 백버퍼 값이라 이 길을 쓰는 패스가 없다(SDR 은 인코딩 패스가 없다)
#endif
}

#endif // SW_ENGINE_DISPLAY_ENCODE_HLSLI
