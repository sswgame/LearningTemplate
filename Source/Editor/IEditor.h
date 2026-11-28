/**
 * @file IEditor.h
 * @brief App 과 Editor 사이의 런타임 API(EditorAPI)에 대응하는 에디터 핵심 인터페이스입니다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

namespace sw
{
    struct PreviewSceneView;
    struct ViewportTarget;
    struct NativeWindowEvent;

    class CameraComponent;
    class IRHIDevice;
    class RHIUploadPhase;
    class GenericWindow;

    /**
     * @class IEditor
     * @brief EditorAPI 함수 테이블이 호출을 넘기는 최소 인터페이스입니다. 구현은 `sw::editor::ImGuiEditor` 입니다.
     */
    class IEditor
    {
    public:
        // ------------------------------------------------------------------------------
        // 1) 수명 주기. 생성은 App 이 하고, 해제는 파생 구현이 한다
        // ------------------------------------------------------------------------------
        /** @brief 파생 에디터가 리소스를 해제할 수 있도록 소멸을 가상으로 둡니다. */
        virtual ~IEditor() = default;

        /** @brief 플랫폼 백엔드, 렌더러, 폰트를 초기화합니다. */
        [[nodiscard]] virtual bool initialize( GenericWindow* pWindow, IRHIDevice* pRHIDevice ) = 0;
        /**
         * @brief 창 · RHI 없이 에디터 데이터 · ImGui 컨텍스트 · 에디터 범위만 세웁니다(에디터 단위 테스트). 프레임은 돌리지 않는다.
         * @details 유니티 EditMode 테스트의 `-batchmode -nographics` 와 같은 자리다.
         */
        [[nodiscard]] virtual bool initializeHeadless() = 0;
        /** @brief 에디터 리소스를 해제합니다. */
        virtual void shutdown() = 0;

        // ------------------------------------------------------------------------------
        // 2) 프레임. updateUI 는 메인 스레드에서, prepareRender · render · postPresent 는 렌더 스레드에서 실행한다
        // ------------------------------------------------------------------------------
        /** @brief 메인 스레드에서 ImGui 프레임을 갱신하고, 패널을 그리고, 플랫폼 창을 갱신합니다. */
        virtual void updateUI() = 0;
        /**
         * @brief UI 가 보낸 명령(`EditorUICommandQueueSubsystem` — 뷰 크기 · 재생)을 넣은 순서대로 적용합니다. 게임 스레드가 씬 틱 · 틱 여부 질의 앞에서 부릅니다.
         * @details 지금은 UI 프레임이 씬 틱 앞에서 끝나므로 UI 프레임 N 의 명령이 같은 호스트 프레임의 씬 틱에 닿는다(예전 직접 변경과 지연이 같다).
         */
        virtual void applyUICommands() = 0;
        /**
         * @brief 렌더 패스 밖에서 이번 프레임 UI 의 업로드(그리기 목록 버퍼 · 텍스처 연산 · bindless 등록)를 합니다. 렌더 스레드가 백버퍼 패스를 열기 직전에 부릅니다.
         * @details 업로드를 `render`(열린 패스 안)에서 하면 Vulkan 은 패스 안에 복사를 기록할 수 없어 패스를 닫고, 그 뒤의 UI 드로우가 버려졌다(화면에 지우기 색만 남았다).
         */
        virtual void prepareRender( const RHIUploadPhase& phase ) = 0;
        /** @brief 열린 백버퍼 패스 안에서 에디터 UI 를 그립니다. 업로드는 `prepareRender` 가 이미 했습니다. */
        virtual void render( IRHIDevice* pRHIDevice ) = 0;
        /** @brief 메인 스왑체인 Present 뒤에 호출합니다. 멀티 뷰포트의 보조 창을 그립니다. */
        virtual void postPresent( IRHIDevice* pRHIDevice ) = 0;
        /**
         * @brief 렌더 대기 중인 draw 스냅샷 표시를 버립니다. 스냅샷을 읽을 쪽이 더 이상 없을 때 호출합니다.
         * @details `updateUI` 는 스냅샷을 내보내면서 "렌더 대기" 로 표시하고, 그 표시를 푸는 것은 렌더 스레드의 `postPresent`
         *          뿐이다. 모듈 리로드나 RHI 교체처럼 렌더 워커를 먼저 비우는 경로에서는 그 `postPresent` 가 영영 오지 않아, 다음
         *          `updateUI` 나 `shutdown` 이 끝없이 기다린다. 그래서 워커를 비운 쪽이 이 상태 변화를 알려 준다.
         */
        virtual void abandonPendingDraw() = 0;

        // ------------------------------------------------------------------------------
        // 3) 입력, 뷰, 플레이 상태
        // ------------------------------------------------------------------------------
        /** @brief 네이티브 이벤트를 ImGui 플랫폼 레이어에 전달합니다. */
        virtual bool processEvent( const NativeWindowEvent& event ) = 0;
        /** @brief 이번 프레임 게임 뷰의 렌더 타깃 핸들 · 크기 · 창 안 자리를 @p pOutTarget 에 씁니다. 게임 뷰 패널이 보이지 않으면 빈 값입니다. */
        virtual void getGameViewport( ViewportTarget* pOutTarget ) const = 0;
        /** @brief 이번 프레임 씬 뷰의 렌더 타깃 핸들 · 크기 · 창 안 자리를 씁니다. 씬 뷰가 보이지 않으면 빈 값입니다. 두 뷰가 모두 보이지 않으면 씬 뷰 렌더 타깃을 씁니다. */
        virtual void getSceneViewport( ViewportTarget* pOutTarget ) const = 0;
        /** @brief 이번 프레임 씬 뷰를 그리는 카메라(에디터 카메라)를 반환합니다. */
        virtual CameraComponent* getSceneViewCamera() const = 0;
        /** @brief 이번 프레임에 보인 미리보기 씬 뷰(툴 창)를 @p pOutView 에 최대 @p capacity 개 씁니다. 쓴 개수를 반환합니다. */
        virtual uint32 getPreviewSceneViews( PreviewSceneView* pOutView, uint32 capacity ) const = 0;
        /**
         * @brief 플레이어가 조종하는 세션(PIE Play)이 실행 중이면 true 입니다. Step 대기 중일 때도 true 입니다.
         * @details 호스트는 이 값으로 게임 모듈 업데이트와 게임 입력을 켠다. Simulate(월드만)는 false 이고, 씬 틱은 `isPaused` 가 정한다.
         */
        virtual bool isPlaying() const = 0;
        /** @brief 에디터 시뮬레이션이 일시정지 상태이면 true 입니다. */
        virtual bool isPaused() const = 0;
        /** @brief 에디터 시뮬레이션(PIE)을 정지합니다. */
        virtual void stopSimulation() = 0;
        /** @brief 월드 틱 뒤에 한 프레임짜리 Step 을 소비합니다. */
        virtual void onHostFrameEnd() = 0;
        /** @brief 앱이 끝나는 중입니다. 에디터의 백그라운드 잡에게 일찍 끝내라는 협조 신호를 올립니다(종료 대기 앞에서 한 번). */
        virtual void requestBackgroundStop() = 0;
    };
} // namespace sw
