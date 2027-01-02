#include "binding/binding.hlsli"
#include "common/fullscreen.hlsli"
#include "post/display_encode.hlsli"
#include "post/post_grade.hlsli"
#if defined( SW_POST_FXAA )
    #include "post/post_fxaa.hlsli"
#endif

float4 PSMain( PSInput input ) SW_RETURN_SEMANTIC( SV_TARGET )
{
    const float3 source = PassTexture::sampleSource( input._uv ).rgb;
    // 표면 값을 보이는 보기 모드(Normals · Depth · Overdraw)는 톤맵하지 않고 화면 신호로 부호화만 한다(post_chain 의 후처리를 끈 뷰와 같은 그림) — 뷰마다라 퍼뮤테이션이 아니라 패스 플래그다.
    // 고르기는 early-return 이 아니라 값 선택이다(post_chain 과 같은 이유).
    const bool bSkipTonemap = ( g_Flags & SW_PASS_FLAG_SKIP_TONEMAP ) != 0u;
    // 뷰의 후처리 값(렌즈 · 노출 · 그레이딩 · LUT · 그레인 · 채도 · 대비 · 비네트 · 레터박스)은 후처리를 끈 뷰(CCTV)에는 걸지 않는다 — 톤맵만 한다.
    const bool bSkipPost = ( g_Flags & SW_PASS_FLAG_SKIP_POST ) != 0u;
    float3     lensed    = bSkipPost ? source : CameraGrade::applyLens( input._uv, g_SourceTexel.xy, source );
#if defined( SW_POST_FXAA )
    // FXAA 는 렌즈 뒤 · 톤맵 앞 HDR 색에 건다(post_chain 과 같은 차례 · 휘도 누르기). 디퍼드는 TAA 를 끈 뷰만 플래그가 켜진다.
    SW_BRANCH if ( ( g_Flags & SW_PASS_FLAG_FXAA ) != 0u && bSkipPost == false && bSkipTonemap == false )
    {
        lensed = Fxaa::apply( input._uv, g_SourceTexel.xy, lensed, CameraGrade::applyExposure( float3( 1.0f, 1.0f, 1.0f ) ).g, CameraGrade::hasLens() );
    }
#endif
    const float3 exposed = bSkipPost ? source : CameraGrade::applyColorGrading( CameraGrade::applyExposure( lensed ) );
    const float3 mapped  = DisplayEncode::applyToneCurve( exposed ); // 출력 휘도를 아는 곡선, 결과는 sRGB 신호(LUT 곡선은 LUT 입력)
    const float3 signal  = DisplayEncode::finishToneCurve( bSkipPost ? mapped : CameraGrade::applyLUT( mapped ) );
    const float3 graded  = bSkipPost ? signal : CameraGrade::apply( input._uv, CameraGrade::applyFilmGrain( input._position.xy, signal ) );
    // 화면 버퍼 보기(AO · 속도 · 톤맵 앞 색 · 노출 False Color)는 톤맵 출력을 그 버퍼로 바꾼다.
    const float3 output = CameraGrade::applyScreenBuffer( input._uv, lensed, DisplayEncode::toViewOutput( graded ) );
    return float4( bSkipTonemap ? DisplayEncode::toViewOutputFromLinear( source ) : output, 1.0f );
}
