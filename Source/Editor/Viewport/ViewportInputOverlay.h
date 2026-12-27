/**
 * @file ViewportInputOverlay.h
 * @brief 게임 뷰포트 위에 입력에 따라 움직이는 가상 컨트롤러와 커맨드 기록 HUD 를 그리는 에디터 위젯입니다. 설정과 입력 값은 `Model/ViewportInputOverlayState.h` 다.
 */
#pragma once

struct ImDrawList;
struct ImVec2;

namespace sw::editor
{
    struct ViewportInputOverlayConfig;
    struct ViewportInputOverlayState;

    /**
     * @struct ViewportInputOverlay
     * @brief 뷰포트 렌더 타깃 위에 ImDrawList 로 컨트롤러 HUD 를 그립니다(상태 없음).
     */
    struct ViewportInputOverlay
    {
        /** @brief 뷰포트 영역 위에 설정 @p config 대로 @p state(입력 값)를 그립니다. 꺼져 있으면 그리지 않는다. */
        static void draw( ImDrawList* pDrawList, const ViewportInputOverlayConfig& config, const ImVec2& viewportScreenPosition, const ImVec2& viewportSize, const ViewportInputOverlayState& state );
    };
} // namespace sw::editor
