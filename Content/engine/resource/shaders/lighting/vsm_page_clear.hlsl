#include "binding/binding.hlsli"
#include "common/fullscreen.hlsli"

/**
 * vsm_page_clear.hlsl — 가상 그림자 페이지 칸 지우기(RenderPassKind::VirtualShadowPageClear).
 *
 * 페이지 풀은 캐시라 통째로 지우지 않는다. 새로 그리는 페이지의 칸을 뷰포트로 잡고 이 풀스크린 삼각형이 깊이 1 을 비교 없이(Always) 덮어쓴 뒤,
 * 그 위에 그 페이지의 정적 메시를 그린다(C++ FrameRecorder::drawVirtualShadowPages).
 */
float PSMain( PSInput input ) SW_RETURN_SEMANTIC( SV_Depth )
{
    return 1.0f;
}
