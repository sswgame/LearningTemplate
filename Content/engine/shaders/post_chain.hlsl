/**
 * @file post_chain.hlsl
 * @brief 전체화면 후처리를 **한 패스**로 합친다 — 무엇을 적용할지는 파이프라인 XML 의 퍼뮤테이션이 정한다.
 * @details 전체화면 패스는 픽셀당 비용이 지배적이고(해상도를 1/4 로 줄이면 비용도 1/4), 그 비용의
 *          대부분은 계산이 아니라 **중간 타깃에 쓰고 다시 읽는 왕복**이다. 720p 왕복 하나가 약
 *          57 us 다 — 블룸·외곽선·톤맵을 따로 두면 그 왕복을 두 번 더 낸다.
 *
 *          그렇다고 셰이더 하나에 효과를 박아 넣으면 파이프라인 XML 로 패스를 끼우고 빼는 조립이
 *          깨진다. 그래서 효과는 각자 `.hlsli` 의 **함수**로 두고, 이 셰이더는 퍼뮤테이션으로 부를
 *          것만 부른다 — 끄고 켜는 일은 여전히 XML 의 `_listPermutation` 한 줄이다.
 *
 *          `SW_POST_*` 를 하나도 안 켜면 이 셰이더는 `fullscreen_blit.hlsl` 과 같다(원본을 그대로 낸다).
 */
#include "binding.hlsli"
#include "fullscreen.hlsli"
#include "present_output.hlsli"

#if defined( SW_POST_FXAA )
    #include "post_fxaa.hlsli"
#endif
#if defined( SW_POST_BLOOM )
    #include "post_bloom.hlsli"
#endif
#if defined( SW_POST_OUTLINE )
    #include "post_outline.hlsli"
#endif
#if defined( SW_POST_TONEMAP )
    #include "display_encode.hlsli"
    #include "post_grade.hlsli"
#elif defined( SW_POST_DISPLAY_ENCODE )
    #include "display_encode.hlsli"
    #include "post_grade.hlsli" // 보기 모드의 화면 버퍼 합성(CameraGrade::applyScreenBuffer)만 쓴다
#endif

// 단계마다 정의 하나 — 이 변형이 켠 단계만 일하고, 끈 단계는 색을 그대로 돌려준다(PSMain 본문에는 `#if` 가 없다).
#if defined( SW_POST_BLOOM )
float3 applyBloom( float2 uv, float2 sourceTexel, float3 color )
{
    // 자르지 않는다 — 장면 색 · 단계 파이프라인의 중간 타깃이 모두 `R16G16B16A16_FLOAT` 라 1.0 을 넘는 값이 톤맵까지 간다.
    // 여기서 [0,1] 로 자르면 톤맵 `x / (x + 1)` 의 최대가 0.5 가 되어 밝은 바닥 위의 더하기 블렌드(입자)가 보이지 않는다.
    // 파이프라인이 낮춘 해상도의 밝은 부분(BloomBright)을 Present 입력으로 걸면 그것을 업샘플한다(post_bloom.hlsl 의 Bloom 패스와 같은 고르기). 인덱스는 패스 상수라 분기가 고르다.
    const bool bHasDownsampledBright = g_BloomBrightIndex != kInvalidIndex;
    return bHasDownsampledBright ? Bloom::applyBright( uv, color ) : Bloom::apply( uv, sourceTexel, color );
}
#else
float3 applyBloom( float2 uv, float2 sourceTexel, float3 color )
{
    return color;
}
#endif

#if defined( SW_POST_OUTLINE )
float3 applyOutline( float2 uv, float2 depthTexel, float3 color )
{
    return Outline::apply( uv, depthTexel, color );
}
#else
float3 applyOutline( float2 uv, float2 depthTexel, float3 color )
{
    return color;
}
#endif

#if defined( SW_POST_TONEMAP )
// 렌즈(왜곡 · 색수차 · 선명화)는 원본을 다시 읽어야 해서 원본을 읽는 자리에 둔다 — 톤맵과 함께 켜진다(톤맵 없는 체인은 뒤의 Tonemap 패스가 한다).
bool hasLensSource()
{
    return CameraGrade::hasLens();
}

float3 applyLensSource( float2 uv, float2 sourceTexel, float3 source )
{
    return CameraGrade::applyLens( uv, sourceTexel, source );
}

float3 applyTonemap( float2 uv, float2 pixelPosition, float3 color )
{
    // 뷰의 후처리 값은 톤맵과 함께 간다 — 노출 · 컬러 그레이딩은 톤맵 앞, LUT · 색 보정 · 비네트 · 레터박스는 뒤(post_grade.hlsli). 후처리를 끈 뷰는 PSMain 에서 원본을 고른다.
    const float3 hdrColor = color;
    color                 = CameraGrade::applyColorGrading( CameraGrade::applyExposure( color ) );
    color                 = DisplayEncode::applyToneCurve( color ); // 출력 휘도를 아는 곡선, 결과는 sRGB 신호
    // 화면 버퍼 보기(AO · 속도 · 톤맵 앞 색 · 노출 False Color)는 톤맵 출력을 그 버퍼로 바꾼다(tonemap.hlsl 과 같은 자리).
    return CameraGrade::applyScreenBuffer( uv, hdrColor, DisplayEncode::toViewOutput( CameraGrade::apply( uv, CameraGrade::applyFilmGrain( pixelPosition, CameraGrade::applyLUT( color ) ) ) ) );
}

// 후처리를 끈 뷰는 선형 원본을 낸다. 화면 뷰에 낼 때는 부호화한다.
float3 applySkippedPost( float3 source )
{
    return DisplayEncode::toViewOutputFromLinear( source );
}
#elif defined( SW_POST_DISPLAY_ENCODE )
bool hasLensSource()
{
    return false;
}

float3 applyLensSource( float2 uv, float2 sourceTexel, float3 source )
{
    return source;
}

// 톤맵 없는 파이프라인(2D · 툰)의 Present. 선형 장면 색을 화면 신호로 부호화만 한다(유니티 2D URP 의 톤맵 없음 + sRGB 백버퍼와 같은 결과).
float3 applyTonemap( float2 uv, float2 pixelPosition, float3 color )
{
    // 화면 버퍼 보기 중 이 패스가 가진 것(톤맵 앞 색, 선언한 속도)도 여기서 합성한다. 노출 False Color 는 노출을 걸지 않는 패스라 보기 모드 표가 막는다(RenderViewModePass::Tonemap).
    return CameraGrade::applyScreenBuffer( uv, color, DisplayEncode::toViewOutputFromLinear( color ) );
}

float3 applySkippedPost( float3 source )
{
    return DisplayEncode::toViewOutputFromLinear( source );
}
#else
bool hasLensSource()
{
    return false;
}

float3 applyLensSource( float2 uv, float2 sourceTexel, float3 source )
{
    return source;
}

// 톤맵 패스 뒤의 Present(디퍼드 · 단계 파이프라인). 원본이 이미 신호다.
float3 applyTonemap( float2 uv, float2 pixelPosition, float3 color )
{
    return color;
}

float3 applySkippedPost( float3 source )
{
    return source;
}
#endif

#if defined( SW_POST_FXAA )
// 원본을 읽는 단계다. FXAA 는 이웃 픽셀을 읽어야 해서 블룸 · 외곽선 · 톤맵 뒤의 색에는 걸 수 없다(합친 체인에는 그 색이 이 픽셀 하나뿐이다).
// 렌즈 뒤다(언리얼 차례 — 색수차 · 선명화는 톤맵 패스, FXAA 는 그 뒤). 렌즈를 켠 뷰는 FXAA 가 이웃도 렌즈를 건 원본으로 읽는다(post_fxaa.hlsli).
// 톤맵 앞이면 선형 HDR 이라 노출을 곱해 휘도를 누른다(Godot 4 tonemap.glsl 의 FXAA 와 같은 자리). 켤지는 뷰마다라 패스 플래그다.
float3 applyAntiAliasing( float2 uv, float2 sourceTexel, float3 lensed )
{
    float3 color = lensed;
    SW_BRANCH if ( ( g_Flags & SW_PASS_FLAG_FXAA ) != 0u )
    {
    #if defined( SW_POST_TONEMAP )
        const float hdrExposure = CameraGrade::applyExposure( float3( 1.0f, 1.0f, 1.0f ) ).g;
    #elif defined( SW_POST_DISPLAY_ENCODE )
        const float hdrExposure = 1.0f; // 톤맵 없는 선형 장면 색(툰)
    #else
        const float hdrExposure = 0.0f; // 앞 패스가 톤맵을 끝낸 화면 신호
    #endif
        color = Fxaa::apply( uv, sourceTexel, lensed, hdrExposure, hasLensSource() );
    }
    return color;
}
#else
float3 applyAntiAliasing( float2 uv, float2 sourceTexel, float3 lensed )
{
    return lensed;
}
#endif

float4 PSMain( PSInput input ) SW_RETURN_SEMANTIC( SV_TARGET )
{
    const float2 sourceTexel = g_SourceTexel.xy;   // 원본을 비켜 읽는 블룸 — 원본(반해상도일 수 있다)의 텍셀
    const float2 depthTexel  = g_OutlineParams.yz; // 깊이를 비켜 읽는 외곽선 — 깊이는 나누지 않으므로 프레임 텍셀
    // 화면과 1:1 이라 UV 가 텍셀 중심에 정확히 떨어진다 — 섞을 것이 없으니 점 샘플러로 읽는다.
    float3 source = PassTexture::sampleSourcePoint( input._uv ).rgb;
    float3 color  = applyAntiAliasing( input._uv, sourceTexel, applyLensSource( input._uv, sourceTexel, source ) );

    color = applyBloom( input._uv, sourceTexel, color );
    color = applyOutline( input._uv, depthTexel, color );
    color = applyTonemap( input._uv, input._position.xy, color );
    // 후처리를 끈 뷰(CCTV · 미니맵)는 원본을 낸다 — 뷰마다 달라서 퍼뮤테이션이 아니라 패스 플래그다. 고르기는 early-return 이 아니라
    // 값 선택이다(GL 드라이버가 early-return 모양을 잘못 컴파일한 적이 있다 — binding.hlsli MorphPool::computeElement).
    const bool bSkipPost = ( g_Flags & SW_PASS_FLAG_SKIP_POST ) != 0u;
    return PresentOutput::write( input._position, bSkipPost ? applySkippedPost( source ) : color ); // `gpu.inspect` 가 고른 픽셀이면 화면 색을 적는다
}
