/**
 * @file post_bloom.hlsli
 * @brief 블룸을 **함수 하나**로 내놓는다 — 전용 패스(post_bloom.hlsl)와 합친 체인(post_chain.hlsl)이 같은 코드를 쓴다.
 * @details 효과를 패스가 아니라 함수로 두는 것이 합치기의 전제다. 전체화면 패스는 픽셀마다
 *          "읽고 · 계산하고 · 쓴다" 인데, 쓰고 다시 읽는 왕복이 계산보다 비싸다(720p 한 왕복이
 *          약 57 us). 함수로 두면 파이프라인 XML 이 퍼뮤테이션으로 켜고 끄면서도 왕복은 한 번이다.
 *          피라미드를 쓰는 파이프라인(forward · forwardmobile · deferred)은 BloomDownsample 패스가 첫 단계(computeBrightDownsampled)와 다운 단계(computePyramidDown)를,
 *          BloomUpsample 패스가 업 단계(computePyramidUp)를, 합성(Bloom 패스 · Present 체인)이 Bloom::applyBright 를 쓴다(언리얼 블룸 셋업 → 다운 → 업 → 합성과 같은 순서).
 *          단계 수는 파이프라인 XML 의 패스 수다. 모바일은 1/4 부터 넷, 데스크톱은 1/2 부터 여섯이다.
 *          다운 · 업 단계는 Present 에 합치지 않는다. 이웃 해상도를 읽어야 해 한 패스가 될 수 없고, 단계 크기 합이 원본 픽셀의 약 1/3 이라
 *          다운과 업을 더한 쓰기가 720p 전체 해상도 왕복(약 57 us)의 2/3 아래다. 전체 해상도 왕복은 늘지 않는다(합성은 그대로 Present 안).
 */
#ifndef SW_ENGINE_POSTBLOOM_HLSLI
#define SW_ENGINE_POSTBLOOM_HLSLI

struct Bloom
{
    static float3 computeBrightFromBlur( float3 blur );
    static float3 computeBrightFromBlurWith( float3 blur, float3 params ); // 값을 인자로 받는다 — PassCB 가 없는 컴퓨트 구현(post_bloom.hlsl)이 루트 상수로 넘긴다
    static float3 computeBright( float2 uv, float2 texel );
    static float3 computeBrightDownsampled( float2 uv, float2 sourceTexel );
    static float3 samplePyramidSource( float2 uv );
    static float3 computePyramidDown( float2 uv );
    static float4 computePyramidUp( float2 uv );
    static float3 apply( float2 uv, float2 texel, float3 color );
    static float3 applyBright( float2 uv, float3 color );
    static float3 sampleBright( float2 uv, float2 texel, bool bDownsampled );
    static float3 sampleFlareBright( float2 uv, float2 texel, bool bDownsampled );
    static float computeLensWeight( float2 uv, float sharpness );
    static float3 computeLensFlare( float2 uv, float2 texel, bool bDownsampled );
    static float3 applyDirt( float2 uv, float3 bloom );
};

/// @brief 플레어 고스트 수입니다(언리얼 기본 렌즈 플레어의 보케 여덟 개보다 적다 — 블룸 한 장에서 다시 읽는 수가 비용이다).
static const int kLensFlareGhostCount = 4;

/**
 * @brief 흐린 색에서 문턱(g_BloomParams.x)을 넘는 밝은 부분을 부드러운 무릎(z)과 세기(y)로 냅니다.
 */
static float3 Bloom::computeBrightFromBlur( float3 blur )
{
    return Bloom::computeBrightFromBlurWith( blur, g_BloomParams.xyz );
}

/** @brief 문턱(x) · 세기(y) · 무릎(z)을 인자로 받는 같은 식입니다. 픽셀 · 컴퓨트 구현이 한 식을 쓴다. */
static float3 Bloom::computeBrightFromBlurWith( float3 blur, float3 params )
{
    float peakChannel = max( max( blur.r, blur.g ), blur.b );
    float soft        = saturate( ( peakChannel - params.x + params.z ) / max( params.z, 1e-4 ) );
    return blur * soft * soft * params.y;
}

/**
 * @brief 원본과 같은 해상도에서 밝은 부분을 구합니다(블러 두 탭).
 */
static float3 Bloom::computeBright( float2 uv, float2 texel )
{
    // 블러는 **바이리니어 두 번**으로 끝낸다. 텍셀 중심에서 반 칸 비낀 곳을 찍으면 샘플러가 이웃 네
    // 텍셀을 공짜로 평균해 준다 — 두 번이면 여덟 텍셀이다. 여기만은 `PassTexture::sampleSource`(선형)여야 한다:
    // 점 샘플러로 바꾸면 섞이지 않아 블러가 아니게 된다.
    float2 halfTexel = texel * 0.5f;
    float3 blur      = PassTexture::sampleSource( uv - halfTexel ).rgb;
    blur += PassTexture::sampleSource( uv + halfTexel ).rgb;
    blur *= 0.5f;
    return Bloom::computeBrightFromBlur( blur );
}

/**
 * @brief 반해상도 출력 픽셀 하나의 밝은 부분을 구합니다(원본 4x4 텍셀을 바이리니어 네 탭으로 평균).
 * @param sourceTexel 원본(SourceColor) 텍셀 크기 — `g_SourceTexel.xy`.
 * @details 반해상도 픽셀의 중심은 원본 2x2 의 모서리다. 거기서 대각으로 한 텍셀 비킨 네 곳은 각각 다른 2x2 의 모서리라
 *          바이리니어 한 번이 2x2 를 고르게 섞는다 — 네 탭이 원본 4x4 를 덮는다.
 */
static float3 Bloom::computeBrightDownsampled( float2 uv, float2 sourceTexel )
{
    float3 blur = PassTexture::sampleSource( uv + float2( -sourceTexel.x, -sourceTexel.y ) ).rgb;
    blur += PassTexture::sampleSource( uv + float2( sourceTexel.x, -sourceTexel.y ) ).rgb;
    blur += PassTexture::sampleSource( uv + float2( -sourceTexel.x, sourceTexel.y ) ).rgb;
    blur += PassTexture::sampleSource( uv + float2( sourceTexel.x, sourceTexel.y ) ).rgb;
    blur *= 0.25f;
    return Bloom::computeBrightFromBlur( blur );
}

/** @brief 피라미드 단계의 원본을 읽습니다. 둘째 다운 단계는 BloomBright(첫 단계)를, 나머지는 원본 역할(앞 단계)을 읽는다. 인덱스는 패스 상수라 분기가 고르다. */
static float3 Bloom::samplePyramidSource( float2 uv )
{
    const bool bFromBright = g_BloomBrightIndex != kInvalidIndex;
    return bFromBright ? Bindless::sampleIndex( SW_ENGINE_ROLE( BloomBright ), uv ).rgb : PassTexture::sampleSource( uv ).rgb;
}

/**
 * @brief 피라미드 다운 단계입니다. 앞 단계를 13 탭으로 반씩 줄인다(Jimenez 2014 "Next Generation Post Processing in Call of Duty: AW", 언리얼 · 유니티 URP 블룸과 같은 필터).
 * @details 바이리니어 탭 13 개가 원본 6x6 을 덮는다. 가운데 2x2 네 묶음(무게 0.5)과 모서리 2x2 묶음 넷(0.125 씩)이 겹쳐 박스 필터의 계단 무늬가 생기지 않는다.
 */
static float3 Bloom::computePyramidDown( float2 uv )
{
    const bool   bFromBright = g_BloomBrightIndex != kInvalidIndex;
    const float2 t           = bFromBright ? g_BloomBrightTexel.xy : g_SourceTexel.xy;
    const float3 a           = Bloom::samplePyramidSource( uv + t * float2( -2.0f, -2.0f ) );
    const float3 b           = Bloom::samplePyramidSource( uv + t * float2( 0.0f, -2.0f ) );
    const float3 c           = Bloom::samplePyramidSource( uv + t * float2( 2.0f, -2.0f ) );
    const float3 d           = Bloom::samplePyramidSource( uv + t * float2( -2.0f, 0.0f ) );
    const float3 e           = Bloom::samplePyramidSource( uv );
    const float3 f           = Bloom::samplePyramidSource( uv + t * float2( 2.0f, 0.0f ) );
    const float3 g           = Bloom::samplePyramidSource( uv + t * float2( -2.0f, 2.0f ) );
    const float3 h           = Bloom::samplePyramidSource( uv + t * float2( 0.0f, 2.0f ) );
    const float3 i           = Bloom::samplePyramidSource( uv + t * float2( 2.0f, 2.0f ) );
    const float3 j           = Bloom::samplePyramidSource( uv + t * float2( -1.0f, -1.0f ) );
    const float3 k           = Bloom::samplePyramidSource( uv + t * float2( 1.0f, -1.0f ) );
    const float3 l           = Bloom::samplePyramidSource( uv + t * float2( -1.0f, 1.0f ) );
    const float3 m           = Bloom::samplePyramidSource( uv + t * float2( 1.0f, 1.0f ) );
    return e * 0.125f + ( a + c + g + i ) * 0.03125f + ( b + d + f + h ) * 0.0625f + ( j + k + l + m ) * 0.125f;
}

/**
 * @brief 피라미드 업 단계입니다. 아래 단계(원본 역할)를 3x3 텐트(1 2 1)로 키우고 (텐트 × 산란, 산란)을 낸다.
 * @details 출력 블렌드 Premultiplied 가 이 단계의 다운 결과와 lerp 한다(RenderGraphPassDesc.h BloomUpsample). 텐트는 바이리니어 위의 3x3 이라 키운 블록 경계가 보이지 않는다.
 */
static float4 Bloom::computePyramidUp( float2 uv )
{
    const float2 t    = g_SourceTexel.xy;
    float3       tent = PassTexture::sampleSource( uv ).rgb * 4.0f;
    tent += ( PassTexture::sampleSource( uv + float2( -t.x, 0.0f ) ).rgb + PassTexture::sampleSource( uv + float2( t.x, 0.0f ) ).rgb ) * 2.0f;
    tent += ( PassTexture::sampleSource( uv + float2( 0.0f, -t.y ) ).rgb + PassTexture::sampleSource( uv + float2( 0.0f, t.y ) ).rgb ) * 2.0f;
    tent += PassTexture::sampleSource( uv + float2( -t.x, -t.y ) ).rgb + PassTexture::sampleSource( uv + float2( t.x, -t.y ) ).rgb;
    tent += PassTexture::sampleSource( uv + float2( -t.x, t.y ) ).rgb + PassTexture::sampleSource( uv + float2( t.x, t.y ) ).rgb;
    const float scatter = saturate( g_BloomParams.w );
    return float4( tent * ( scatter / 16.0f ), scatter );
}

/** @brief 블룸의 밝은 부분을 @p uv 에서 읽습니다 — 반해상도 밝은 부분이 있으면 그것을, 아니면 원본에서 구한다. */
static float3 Bloom::sampleBright( float2 uv, float2 texel, bool bDownsampled )
{
    float3 bright;
    if ( bDownsampled )
        bright = Bindless::sampleIndex( SW_ENGINE_ROLE( BloomBright ), uv ).rgb;
    else
        bright = Bloom::computeBright( uv, texel );
    return bright;
}

/** @brief 플레어가 다시 읽는 밝은 부분입니다 — 블룸의 밝은 부분에서 플레어 문턱(g_FlareTint.w)을 넘는 몫만 남긴다(언리얼 LensFlareThreshold). */
static float3 Bloom::sampleFlareBright( float2 uv, float2 texel, bool bDownsampled )
{
    const float3 bright = Bloom::sampleBright( uv, texel, bDownsampled );
    const float  peak   = max( max( bright.r, bright.g ), bright.b );
    return bright * ( max( peak - g_FlareTint.w, 0.0f ) / max( peak, 1e-4f ) );
}

/** @brief 화면 가운데에서 멀수록 줄어드는 무게입니다(가운데 1, 모서리 0) — 화면 밖을 읽는 고스트가 가장자리에서 사라지게 한다. */
static float Bloom::computeLensWeight( float2 uv, float sharpness )
{
    return pow( 1.0f - saturate( length( uv - 0.5f ) * 1.41421356f ), sharpness );
}

/**
 * @brief 렌즈 플레어입니다 — 밝은 부분을 화면 가운데에 대해 뒤집은 선 위의 고스트 넷과, 그 방향으로 일정 반지름의 고리(헤일로)에서 다시 읽는다(John Chapman 식 · 언리얼 렌즈 플레어의 자리).
 * @details 세기(g_BloomLens.y)가 0 이면 읽지 않는다. 헤일로 방향은 가로/세로 비율을 보정해 원이다. 가운데 픽셀은 방향이 없어 헤일로를 더하지 않는다.
 */
static float3 Bloom::computeLensFlare( float2 uv, float2 texel, bool bDownsampled )
{
    float3 flare = float3( 0.0f, 0.0f, 0.0f );
    SW_BRANCH if ( g_BloomLens.y > 0.0f )
    {
        const float2 flipped   = 1.0f - uv;
        const float2 ghostStep = ( 0.5f - flipped ) * g_BloomLens.z;
        SW_UNROLL for ( int ghost = 0; ghost < kLensFlareGhostCount; ++ghost )
        {
            const float2 ghostUv = flipped + ghostStep * float( ghost );
            flare += Bloom::sampleFlareBright( ghostUv, texel, bDownsampled ) * Bloom::computeLensWeight( ghostUv, 4.0f );
        }
        const float  aspect     = max( g_CameraFrame.y, 1e-4f );
        const float2 toCenter   = ( 0.5f - flipped ) * float2( aspect, 1.0f );
        const float  distance   = length( toCenter );
        const float2 haloOffset = distance > 1e-5f ? ( toCenter / distance ) * g_BloomLens.w / float2( aspect, 1.0f ) : float2( 0.0f, 0.0f );
        const float2 haloUv     = flipped + haloOffset;
        flare += distance > 1e-5f ? Bloom::sampleFlareBright( haloUv, texel, bDownsampled ) * Bloom::computeLensWeight( haloUv, 5.0f ) : float3( 0.0f, 0.0f, 0.0f );
        flare *= g_FlareTint.rgb * g_BloomLens.y;
    }
    return flare;
}

/** @brief 블룸(밝은 부분 + 플레어)에 먼지 마스크(g_BloomDirtMaskIndex)를 곱해 더 밝힙니다. 마스크가 없거나 세기 0 이면 C++ 가 g_BloomLens.x 를 0 으로 두어 읽지 않는다. */
static float3 Bloom::applyDirt( float2 uv, float3 bloom )
{
    float3 result = bloom;
    SW_BRANCH if ( g_BloomLens.x > 0.0f )
    {
        result = bloom * ( 1.0f + g_BloomLens.x * Bindless::sampleIndex( SW_ENGINE_ROLE( BloomDirtMask ), uv ).rgb );
    }
    return result;
}

/**
 * @brief 원본 색에 블룸을 더해 돌려줍니다.
 * @param color 이미 읽어 둔 이 픽셀의 원본 색 — 부르는 쪽이 한 번만 읽게 하려고 인자로 받는다.
 */
static float3 Bloom::apply( float2 uv, float2 texel, float3 color )
{
    // AO 는 여기서 곱하지 않는다 — 조명 패스가 앰비언트 · 프로브 빛에만 곱했다(deferred_lighting.hlsl).
    return color + Bloom::applyDirt( uv, Bloom::computeBright( uv, texel ) + Bloom::computeLensFlare( uv, texel, false ) );
}

/**
 * @brief 원본 색에 반해상도로 구해 둔 밝은 부분(g_BloomBrightIndex)을 업샘플해 더합니다. 바이리니어 한 번이 업샘플이다.
 */
static float3 Bloom::applyBright( float2 uv, float3 color )
{
    const float3 bright = Bindless::sampleIndex( SW_ENGINE_ROLE( BloomBright ), uv ).rgb;
    return color + Bloom::applyDirt( uv, bright + Bloom::computeLensFlare( uv, float2( 0.0f, 0.0f ), true ) );
}

#endif // SW_ENGINE_POSTBLOOM_HLSLI
