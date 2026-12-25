/**
 * @file EditorViewSurface.h
 * @brief 씬 뷰 · 게임 뷰 패널이 자기 렌더 타깃(이미지)을 다루는 창구입니다 — 그릴 텍스처, 크기 맞추기, 그린 자리 알리기, 게임 뷰 초점, 스크린숏.
 * @details 뷰 렌더 타깃은 작업 공간의 `EditorRenderViewSubsystem` 가 소유한다. 패널 View 는 작업 공간 · 커맨드 헤더를 보지 않으므로(`docs/agents/EditorUI.md` MVVM 계약) 여기를 지난다 —
 *          이 헤더는 값 헤더(`EditorViewRect.h`)와 Core 만 include 하고 본문(.cpp)이 작업 공간 · 스크린숏 커맨드를 부른다(언리얼 `SViewport` 가 `FSceneViewport` 를 쥐는 자리).
 *          크기 맞추기는 명령으로 게임 스레드에 보낸다(`EditorUICommandQueueSubsystem` — UI 출력 계약). 그린 자리 · 초점은 이번 UI 프레임의 값 묶음에 쓰고 프레임 끝에 통째로 넘긴다(`EditorUIFrameOutput`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Common/Workspace/View/EditorViewRect.h"

#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"

namespace sw::editor
{
    /**
     * @struct EditorViewSurface
     * @brief 뷰 렌더 타깃 창구입니다(상태 없음 — 에디터 범위가 없으면 아무것도 하지 않고 빈 값을 돌려준다).
     */
    struct SW_EDITOR_API EditorViewSurface
    {
        /** @brief 뷰 @p kind 가 지금 그릴 텍스처 id 입니다(ImGui 이미지). 타깃이 아직 없으면 nullptr 입니다. */
        static void* getTextureID( EditorViewKind kind );
        /** @brief 뷰 @p kind 의 렌더 타깃을 @p width x @p height 로 맞추라고 보냅니다 — 이 UI 프레임 뒤 게임 틱 시작에 적용된다(`EditorUICommandQueueSubsystem`). 1 픽셀 차이는 무시한다(`EditorViewRect::needsResize`). */
        static void fitTargetSize( EditorViewKind kind, uint32 width, uint32 height );
        /** @brief 이번 프레임에 뷰 @p kind 를 그렸고 이미지 왼쪽 위가 주 창 클라이언트 픽셀 @p imageClientPosition 에 놓였다고 알립니다(호스트가 포인터를 뷰 픽셀로 옮긴다). */
        static void markDrawn( EditorViewKind kind, const float2& imageClientPosition );
        /** @brief 이번 UI 프레임에 뷰 @p kind 를 그렸으면 true 입니다(그 패널 탭이 앞에 있다). */
        static bool wasViewDrawn( EditorViewKind kind );
        /** @brief 마지막으로 넘긴 UI 프레임에서 셸이 호스트에 뷰 @p kind 의 렌더 타깃을 알렸으면 true 입니다(`ImGuiEditor::getSceneViewport` · `getGameViewport` 와 같은 판정, 타깃이 있어야 한다). */
        static bool isViewRequested( EditorViewKind kind );
        /** @brief 게임 뷰 패널의 초점 · 마우스 올림을 알립니다(게임 입력이 이 값을 본다). */
        static void setGameViewInput( bool bFocused, bool bHovered );
        /** @brief 게임 뷰 패널에 초점이 있으면 true 입니다. */
        static bool isGameViewFocused();
        /** @brief 초점이 간 뷰를 기록합니다(스크린숏 단축키가 고르는 뷰). */
        static void recordFocusedView( EditorViewKind kind );
        /** @brief 뷰 @p kind 의 스크린숏을 찍습니다(다음 프레임에 저장한다). */
        static void captureScreenshot( EditorViewKind kind );
    };

    /** @brief `EditorViewImageRegistration` 이 등록하는 이미지의 쓰임입니다. 색 공간과 UI 캡처 여부를 정한다. */
    enum class EditorViewImageUse : uint8
    {
        Canvas,      ///< Canvas 가 감마 공간에 그린 신호(UI 미리보기)
        Overlay,     ///< `Canvas` 와 같되 UI 캡처에서 뺀다(게임 뷰 위 개발 겹치기)
        DebugTarget, ///< 색 공간을 모르는 렌더 그래프 첨부(렌더 타깃 창, 담긴 값 그대로)
    };

    /**
     * @class EditorViewImageRegistration
     * @brief 패널 · 뷰모델이 든 ImGui 이미지 등록 하나입니다(RHI 텍스처와 받은 id). 텍스처가 바뀌면 옛 id 를 놓고 다시 등록한다.
     * @details 렌더러가 아직 없거나 렌더 스레드가 텍스처를 아직 만들지 않았으면 id 가 비고, 다음 `sync` 가 다시 등록한다.
     *          사라질 때 놓지 않는다. 주인이 `shutdown` 에서 `release` 를 부른다(에디터 범위가 먼저 내려가면 놓을 상대가 없다).
     */
    class SW_EDITOR_API EditorViewImageRegistration
    {
    public:
        explicit EditorViewImageRegistration( EditorViewImageUse use );

        /** @brief 등록을 @p texture 에 맞춥니다. 0 이면 놓기만 한다. 프레임마다 그리기 앞에서 부른다. */
        void sync( RHITextureHandle texture );
        /** @brief 등록을 놓습니다. 여러 번 불러도 된다. 에디터 범위가 먼저 내려갔으면 id 만 비운다. */
        void release();
        /** @brief ImGui 이미지 id 입니다. 등록하지 못했으면 nullptr 입니다. */
        void* getTextureID() const { return _pTextureID; }

    private:
        void*              _pTextureID;
        RHITextureHandle   _texture; ///< 그 id 의 RHI 텍스처
        EditorViewImageUse _use;
    };
} // namespace sw::editor
