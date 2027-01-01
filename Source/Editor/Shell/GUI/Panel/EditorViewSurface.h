/**
 * @file EditorViewSurface.h
 * @brief 씬 뷰 · 게임 뷰 패널이 자기 렌더 타깃(이미지)을 다루는 창구입니다 — 그릴 텍스처, 크기 맞추기, 그린 자리 알리기, 게임 뷰 초점, 스크린숏.
 * @details 뷰 렌더 타깃은 작업 공간의 `EditorRenderViewSubsystem` 가 소유한다. 패널 View 는 작업 공간 · 커맨드 헤더를 보지 않으므로(`docs/agents/EditorUI.md` MVVM 계약) 여기를 지난다 —
 *          이 헤더는 값 헤더(`EditorViewRect.h`) · 텍스처 핸들과 Core 만 include 하고 본문(.cpp)이 작업 공간 · 스크린숏 커맨드를 부른다(언리얼 `SViewport` 가 `FSceneViewport` 를 쥐는 자리).
 *          크기 맞추기는 명령으로 게임 스레드에 보낸다(`EditorUICommandQueueSubsystem` — UI 출력 계약). 그린 자리 · 초점은 이번 UI 프레임의 값 묶음에 쓰고 프레임 끝에 통째로 넘긴다(`EditorRenderViewSubsystem::UIFrameOutput`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Base/Workspace/View/EditorViewRect.h"

#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw::editor
{
    /**
     * @struct EditorViewSurface
     * @brief 뷰 렌더 타깃 창구입니다(상태 없음 — 에디터 범위가 없으면 아무것도 하지 않고 빈 값을 돌려준다).
     */
    struct SW_EDITOR_API EditorViewSurface
    {
        /** @brief 뷰 @p type 가 지금 그릴 텍스처 id 입니다(ImGui 이미지). 타깃이 아직 없으면 nullptr 입니다. */
        static void* getTextureID( EditorViewType type );
        /** @brief 뷰 @p type 의 렌더 타깃을 @p width x @p height 로 맞추라고 보냅니다 — 이 UI 프레임 뒤 게임 틱 시작에 적용된다(`EditorUICommandQueueSubsystem`). 1 픽셀 차이는 무시한다(`EditorViewRect::needsResize`). */
        static void fitTargetSize( EditorViewType type, uint32 width, uint32 height );
        /**
         * @brief 미리보기 타깃 @p targetID(`EditorRenderViewSubsystem::allocatePreviewTarget`)를 그 크기로 맞추라고 보내고, 지금 그릴 텍스처 id 를 돌려줍니다. 아직 없으면 nullptr 입니다.
         * @details 타깃은 게임 스레드가 만든다. 크기가 다르거나 없으면 명령을 보내고 다음 UI 프레임부터 받은 값을 읽는다(같은 크기를 두 번 보내도 적용 쪽이 견준다).
         */
        [[nodiscard]] static void* fitPreviewTarget( uint32 targetID, uint32 width, uint32 height );
        /** @brief 이번 프레임에 뷰 @p type 를 그렸고 이미지 왼쪽 위가 주 창 클라이언트 픽셀 @p imageClientPosition 에 놓였다고 알립니다(호스트가 포인터를 뷰 픽셀로 옮긴다). */
        static void markDrawn( EditorViewType type, const float2& imageClientPosition );
        /** @brief 이번 UI 프레임에 뷰 @p type 를 그렸으면 true 입니다(그 패널 탭이 앞에 있다). */
        static bool wasViewDrawn( EditorViewType type );
        /** @brief 마지막으로 넘긴 UI 프레임에서 셸이 호스트에 뷰 @p type 의 렌더 타깃을 알렸으면 true 입니다(`ImGuiEditor::getSceneViewport` · `getGameViewport` 와 같은 판정, 타깃이 있어야 한다). */
        static bool isViewRequested( EditorViewType type );
        /** @brief 씬 뷰가 주 시점이면(게임 뷰의 렌더 타깃을 알리지 않았으면) true 입니다. `FrameViewports::isSceneViewMain` 의 UI 쪽 판정이다 — 가림 타일 · 패스 사본은 주 시점 것이다. */
        static bool isSceneViewMain() { return isViewRequested( EditorViewType::Game ) == false; }
        /** @brief 게임 뷰 패널의 초점 · 마우스 올림을 알립니다(게임 입력이 이 값을 본다). */
        static void setGameViewInput( bool bFocused, bool bHovered );
        /** @brief 게임 뷰 패널에 초점이 있으면 true 입니다. */
        static bool isGameViewFocused();
        /** @brief 초점이 간 뷰를 기록합니다(스크린숏 단축키가 고르는 뷰). */
        static void recordFocusedView( EditorViewType type );
        /** @brief 뷰 @p type 의 스크린숏을 찍습니다(다음 프레임에 저장한다). */
        static void captureScreenshot( EditorViewType type );
    };

    /** @brief `EditorViewImageRegistration` 이 등록하는 이미지의 쓰임입니다. 색 공간과 UI 캡처 여부를 정한다. */
    ENUM()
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

    /**
     * @class EditorViewCPUImage
     * @brief CPU 가 만든 RGBA8 이미지 하나를 ImGui 이미지로 보입니다(렌더 타깃 스냅샷 · 텍스처 미리보기). 뷰모델이 값으로 든다.
     * @details 엔진 CPU 텍스처(`cpu/editor/…`)로 만들고 GPU 자원은 엔진이 렌더 쪽에서 올린다. 에디터는 RHI 를 부르지 않는다(유니티 `Texture2D.SetPixels` · `Apply` 와 같은 자리).
     *          이미지를 바꿀 때마다 새 경로다. 쓰던 것에 다시 올리면 아직 그것을 그리는 프레임과 겹친다.
     *          사라질 때 놓지 않는다. 주인이 `shutdown` 에서 `release` 를 부른다(`EditorViewImageRegistration` 과 같다).
     */
    class SW_EDITOR_API EditorViewCPUImage
    {
    public:
        /** @param pPathStem CPU 텍스처 경로의 줄기입니다(정적 글, 예: `editor/texturepreview`). 뒤에 캐시가 번호를 붙인다. */
        explicit EditorViewCPUImage( const utf8* pPathStem );

        /** @brief 보일 이미지를 RGBA8 @p rgbaBytes (행 사이 빈틈 없음)로 바꿉니다. 렌더러가 없으면(테스트) 앞 이미지만 놓는다. */
        void setImage( uint32 width, uint32 height, vector<uint8> rgbaBytes );
        /** @brief 엔진이 텍스처를 올렸으면 ImGui 에 등록합니다. 프레임마다 그리기 앞에서 부른다. */
        void sync();
        /** @brief 이미지와 등록을 놓습니다. 여러 번 불러도 된다. 텍스처는 이미 낸 그리기가 끝난 뒤에 사라진다. */
        void release();
        /** @brief ImGui 이미지 id 입니다. 이미지가 없거나 아직 올라가지 않았으면 nullptr 입니다. */
        void* getTextureID() const { return _pTextureID; }

    private:
        const utf8*   _pPathStem;
        string        _path; ///< 엔진 CPU 텍스처 경로(이미지가 없으면 빈 글)
        TextureHandle _handle;
        void*         _pTextureID;
    };
} // namespace sw::editor
