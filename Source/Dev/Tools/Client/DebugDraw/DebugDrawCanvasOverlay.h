/**
 * @file DebugDrawCanvasOverlay.h
 * @brief 디버그 드로우 큐(`DebugDrawQueueSubsystem`)의 선 · 구 · 글자를 게임 화면 위에 겹쳐 그립니다(캔버스 — 화면 2D 그리기 목록).
 * @details 에디터 씬 뷰는 큐를 ImGui 오버레이로 그리지만 그 그림은 게임 화면(App 창 · 에디터 게임 뷰)에 담기지 않는다.
 *          새 렌더 패스 · 셰이더를 두지 않고, 디버그 HUD 와 같은 개발 겹치기 층(사진 캡처 뒤에 화면에만 합치는 캔버스 목록)에 얇은 사각형으로 싣는다 —
 *          스크린샷 · `<ExpectImage>` 골든에는 들지 않는다. 선분은 게임 스레드에서
 *          주 시점 행렬로 투영하고(근평면에서 자른다), 글자는 캔버스 글리프로 칠한다. 가려진 선도 보이고, 가려지게 한 카테고리만 CPU 에서 뺀다(`DebugDrawOcclusion`).
 *          켜는 것은 `-gv_debugDrawGameView=1`(에디터 게임 뷰 툴바의 단추)이다. 화면 고정 메시지는 띄운 쪽이 보라고 띄운 글이라 이 스위치와 무관하게 보인다. 개발 도구의 캔버스 겹치기(`CanvasOverlayRegistration`)로 붙는다 — 엔진의 패킷 채우기는 이 기능을 모르고,
 *          배포본에는 이 단위가 없다.
 *          언리얼 `DrawDebugLine` 이 게임 뷰포트에 그려지는 자리와 같다(그쪽은 배치 선 렌더러로 깊이를 쓴다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Graphics/Canvas/CanvasPainter.h"

namespace sw
{
    class DebugDrawOcclusion;
    class DebugDrawQueueSubsystem;
    class FontSubsystem;

    /** @brief 게임 화면 겹치기 스위치입니다. 일반 참조 매크로를 쓰는 까닭은 `Dev/Tools/DevToolsVariables.h` 에 있다. */
    SW_DEV_TOOLS_API SW_EXTERN_GLOBAL_VARIABLE( bool, gv_debugDrawGameView );

    /**
     * @struct DebugDrawCanvasOverlay
     * @brief 큐가 확정한 도형을 그리기 목록 뒤에 칠합니다(물리 픽셀 = UI 단위).
     */
    struct SW_DEV_TOOLS_API DebugDrawCanvasOverlay
    {
        /** @brief 선 두께(픽셀)입니다. 에디터 씬 뷰의 선과 같은 두께입니다. */
        static constexpr float32 kLineWidthPixels = 1.5f;
        /** @brief 글자 크기(픽셀)입니다. */
        static constexpr float32 kTextFontSize = 14.0f;
        /** @brief 화면 고정 메시지의 줄 사이(픽셀)입니다. */
        static constexpr float32 kScreenMessageLineHeight = 18.0f;

        /** @brief 게임 화면 겹치기가 켜져 있는가입니다(`-gv_debugDrawGameView`). */
        static bool isGameViewOverlayEnabled();
        /** @brief 게임 화면 겹치기를 켜고 끕니다(에디터 게임 뷰 툴바의 단추). 자식 프로세스는 개발 콘솔 줄 `gv_debugDrawGameView 1` 로 같은 값을 받는다. */
        static void setGameViewOverlayEnabled( bool bEnabled );

        /**
         * @brief 보이는 선분(구는 대원으로 펼친다)과 글자를 @p viewProj 로 투영해 @p outCanvas 뒤에 칠합니다. 반환값은 칠한 선분 수 + 글자 수입니다.
         * @param occlusion 이 큐의 가려진 도형을 거른다.
         * @param targetSize 주 출력의 픽셀 크기입니다(`outCanvas._targetSize` 와 같아야 가위가 맞는다).
         * @param pFontSubsystem 없거나 초기화 전이면 글자는 칠하지 않는다(선만).
         */
        static uint32 paint( const DebugDrawQueueSubsystem& queue, const DebugDrawOcclusion& occlusion, const float4x4& viewProj, const float2& targetSize, FontSubsystem* pFontSubsystem, uint64 frameIndex,
                             CanvasDrawList& outCanvas );

        /** @brief 화면 고정 메시지(`DebugDrawQueueSubsystem::showScreenMessage`)를 화면 왼쪽에 위에서 아래로 칠합니다. 반환값은 칠한 줄 수입니다. 카메라가 필요 없고 `gv_debugDrawGameView` 를 보지 않는다. */
        static uint32 paintScreenMessages( const DebugDrawQueueSubsystem& queue, const float2& targetSize, FontSubsystem& fontService, uint64 frameIndex, CanvasDrawList& outCanvas );

        /**
         * @brief 위젯 배치 없이 글 한 줄을 @p origin(기준선 위의 첫 글리프 원점, UI 단위)부터 왼쪽에서 오른쪽으로 칠합니다. 글꼴에 없는 글자는 건너뜁니다.
         * @details 기본 글꼴 가족과 문화권 대체 체인을 쓰고 셰이핑 · 커닝은 없다. 디버그 드로우 겹치기와 캔버스 테스트 이미지가 쓴다.
         */
        static void drawTextLine( CanvasPainter& painter, FontSubsystem& fontService, string_view text, const float2& origin, const CanvasPainter::GlyphStyle& style, uint64 frameIndex );
    };
} // namespace sw
