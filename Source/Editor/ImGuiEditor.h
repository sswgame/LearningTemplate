/**
 * @file ImGuiEditor.h
 * @brief ImGui 에디터 호스트입니다. OS 와 GPU 백엔드, 프레임 루프를 담당합니다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Editor/Base/ScopedEditorProfile.h"
#include "Editor/Base/Workspace/View/EditorFrameStepRegistration.h"
#include "Editor/Shell/Backend/DrawSnapshotHandoff.h"
#include "Editor/Shell/Backend/EditorDrawDataSnapshot.h"
#include "Editor/Shell/GUI/Panel/EditorDockLayout.h"
#include "Editor/Shell/GUI/Panel/EditorPanelDump.h"
#include "Editor/Shell/GUI/Theme/EditorFontSetup.h"

struct ImDrawData;

namespace sw
{
    struct PreviewSceneView;
    struct ViewportTarget;
    struct NativeWindowEvent;

    class CameraComponent;
    class GenericWindow;
    class IRHIDevice;
    class RHIUploadPhase;
} // namespace sw

namespace sw::editor
{
    class EditorDrawReleaseQueue;
    class EditorUICaptureSubsystem;
    class IImGuiPlatformBackend;
    class ImGuiRenderer;

    /**
     * @brief ImGui 플랫폼과 렌더러의 호스트입니다. 메뉴, 도크, 폰트는 Common 에 맡깁니다.
     * @details App 은 EditorAPI 함수 표(C-ABI)만 부르고 이 형식을 모른다. 구현이 하나라 가상 인터페이스를 두지 않는다. 헤드리스(`initializeHeadless`)는 창이 없는 채(`_pWindow == nullptr`)로 선다.
     */
    class ImGuiEditor
    {
    public:
        // ------------------------------------------------------------------------------
        // 1) 수명 주기. 생성자는 플래그만 설정하고, GPU 와 ImGui 는 initialize 와 shutdown 에서 다룬다
        // ------------------------------------------------------------------------------
        /** @brief ImGui 에디터 셸을 만듭니다. */
        ImGuiEditor();
        /** @brief ImGui 에디터 셸을 파괴합니다. */
        ~ImGuiEditor();
        ImGuiEditor( const ImGuiEditor& )            = delete;
        ImGuiEditor& operator=( const ImGuiEditor& ) = delete;

        // ------------------------------------------------------------------------------
        // 2) EditorAPI 함수 표가 부르는 것(`SW_IMPLEMENT_EDITOR_MODULE`): 초기화, 프레임, 이벤트, 뷰, 플레이 상태.
        //    updateUI 는 메인 스레드에서, prepareRender · render · postPresent 는 렌더 스레드에서 돈다
        // ------------------------------------------------------------------------------
        /** @brief 플랫폼 백엔드, 렌더러, 폰트를 초기화합니다. */
        [[nodiscard]] bool initialize( GenericWindow* pWindow, IRHIDevice* pRHIDevice );
        /**
         * @brief 창 · RHI 없이 에디터 데이터 · ImGui 컨텍스트 · 에디터 범위만 세웁니다(에디터 단위 테스트). 프레임은 돌리지 않는다.
         * @details 플랫폼 · 렌더러 백엔드 · 창 닫기 처리기만 빠진다. 유니티 EditMode 테스트의 `-batchmode -nographics` 와 같은 자리다.
         */
        [[nodiscard]] bool initializeHeadless();
        /** @brief 에디터 리소스를 해제합니다. */
        void shutdown();
        /** @brief 메인 스레드에서 ImGui 프레임을 갱신하고, 패널을 그리고, 플랫폼 창을 갱신합니다. */
        void updateUI();
        /** @brief UI 가 보낸 명령(`EditorUICommandQueueSubsystem` — 뷰 크기 · 재생)을 넣은 순서대로 적용합니다. 호스트가 `updateUI` 뒤, 씬 틱 앞에서 부릅니다. */
        void applyUICommands();
        /** @brief 열린 백버퍼 패스 안에서 에디터 UI 를 그립니다. 업로드는 `prepareRender` 가 이미 했습니다. */
        void render( IRHIDevice* pRHIDevice );
        /**
         * @brief 렌더 패스 밖에서 이번 프레임 UI 의 업로드(그리기 목록 버퍼 · 텍스처 연산 · bindless 등록)를 합니다. 렌더 스레드가 백버퍼 패스를 열기 직전에 부릅니다.
         * @details 업로드를 `render`(열린 패스 안)에서 하면 Vulkan 은 패스 안에 복사를 기록할 수 없어 패스를 닫고, 그 뒤의 UI 드로우가 버려졌다(화면에 지우기 색만 남았다).
         */
        void prepareRender( const RHIUploadPhase& phase );
        /** @brief 메인 스왑체인 Present 뒤에 UI 캡처를 마치고 그린 스냅샷 칸을 UI 스레드에 돌려줍니다. */
        void postPresent( IRHIDevice* pRHIDevice );
        /**
         * @brief 렌더 대기 중인 draw 스냅샷 표시를 버립니다. 에디터 인스턴스를 없앨 때만 부릅니다(`DrawSnapshotHandoff::abandon`).
         * @details 그 표시를 푸는 것은 렌더 스레드의 `postPresent` 뿐이다. 모듈 리로드나 RHI 교체처럼 렌더 워커를 먼저 비우는 경로에서는 그 `postPresent` 가 오지 않아,
         *          다음 `updateUI` 나 `shutdown` 이 끝없이 기다린다. 그래서 워커를 비운 쪽이 알려 준다.
         */
        void abandonPendingDraw();
        /** @brief 네이티브 이벤트를 ImGui 플랫폼 레이어에 전달합니다. */
        bool processEvent( const NativeWindowEvent& event );
        /** @brief 이번 프레임 게임 뷰의 렌더 타깃 핸들 · 크기 · 창 안 자리를 씁니다. 게임 뷰 패널이 보이지 않으면 빈 값입니다. */
        void getGameViewport( ViewportTarget* pOutTarget ) const;
        /** @brief 이번 프레임 씬 뷰의 렌더 타깃 핸들 · 크기 · 창 안 자리를 씁니다. 씬 뷰가 보이지 않으면 빈 값이고, 두 뷰가 모두 보이지 않으면 씬 뷰 렌더 타깃을 씁니다. */
        void getSceneViewport( ViewportTarget* pOutTarget ) const;
        /** @brief 이번 프레임 씬 뷰를 그리는 카메라(에디터 카메라)를 반환합니다. */
        CameraComponent* getSceneViewCamera() const;
        /** @brief 이번 프레임에 보인 미리보기 씬 뷰(툴 창)를 최대 @p capacity 개 씁니다(`EditorRenderViewSubsystem::collectSceneViews`). 쓴 개수를 반환합니다. */
        uint32 getPreviewSceneViews( PreviewSceneView* pOutView, uint32 capacity ) const;
        /**
         * @brief 플레이어가 조종하는 세션(PIE Play)이 실행 중이면 true 입니다. Step 대기 중일 때도 true 입니다.
         * @details 호스트는 이 값으로 게임 모듈 업데이트와 게임 입력을 켠다. Simulate(월드만)는 false 이고, 씬 틱은 `isPaused` 가 정한다.
         */
        bool isPlaying() const;
        /** @brief 에디터 시뮬레이션이 일시정지 상태이면 true 입니다. */
        bool isPaused() const;
        /** @brief 에디터 시뮬레이션(PIE)을 정지합니다. */
        void stopSimulation();
        /** @brief 월드 틱 뒤에 Step 을 소비합니다. */
        void onHostFrameEnd();
        /** @brief 앱이 끝나는 중입니다. 에디터 백그라운드 잡에게 종료 신호를 올립니다(`EditorBackgroundJobSubsystem::requestStop`, 종료 대기 앞에서 한 번). */
        void requestBackgroundStop();

    private:
        /**
         * @class EditorData
         * @brief 셸이 든 에디터 데이터 다섯(환경설정 · 도구 기본값 · 기본 에셋 표 · 아이콘 표 둘)입니다. 읽기 · 범위에 걸기 · 내리기를 한 번에 합니다. 정의는 `ImGuiEditor.cpp` 에 있습니다.
         */
        class EditorData;

        /**
         * @class DrawFrames
         * @brief UI 스레드가 낸 draw 스냅샷 칸들과 렌더 스레드가 그 가운데 하나를 집어 그리는 상태입니다. 칸을 주고받는 약속과 불변식은 `DrawSnapshotHandoff` 에 있습니다.
         */
        class DrawFrames
        {
        public:
            DrawFrames();

            /** @brief 렌더러가 보조 창을 바꾸기 전에 낸 스냅샷이 다 그려지기를 기다리는 약속입니다(`ImGuiRenderer::initialize`). */
            const DrawSnapshotHandoff& getHandoff() const { return _handoff; }

            /**
             * @brief 이 UI 프레임의 그리기 목록을 빈 칸에 복사해 렌더 스레드에 냅니다. UI 스레드가 `ImGui::Render` 뒤에 부릅니다.
             * @param pUICapture 요청이 있으면 이 프레임의 모든 뷰포트 합본도 싣는다. 없으면 nullptr
             * @param pReleaseQueue 이 스냅샷의 번호를 알릴 해제 대기열. 렌더러가 없으면 nullptr
             */
            void publish( EditorUICaptureSubsystem* pUICapture, EditorDrawReleaseQueue* pReleaseQueue );

            /** @brief 렌더 스레드가 이번 프레임에 그릴 칸을 집습니다. 집었으면 true 입니다. */
            [[nodiscard]] bool beginRender();
            /** @brief 집은 칸의 스냅샷입니다. 집지 않았으면 nullptr 입니다. 렌더 스레드 전용입니다. */
            EditorDrawDataSnapshot* findRenderSnapshot();
            /** @brief 집은 칸의 그리기 목록 전부(메인 · 캡처 · 보조 창)입니다. 저장소를 남겨 프레임마다 할당하지 않는다. `beginRender` 가 true 일 때만 부릅니다. */
            const vector<ImDrawData*>& collectRenderDrawData();
            /** @brief 렌더 프레임이 끝났습니다. 집은 칸을 UI 스레드에 돌려줍니다. */
            void endRender();

            /** @brief 렌더 스레드 없이 집은 칸과 낸 칸을 풉니다. 렌더 워커를 비운 뒤 인스턴스를 없앨 때만 부릅니다(`DrawSnapshotHandoff::abandon`). */
            void abandon();
            /** @brief 모든 칸의 복사본을 지웁니다. 종료가 `abandon` 뒤에 부릅니다. */
            void clear();

        private:
            EditorDrawDataSnapshot _arrSnapshot[constant::render::kMaxFrameCountInFlight];
            DrawSnapshotHandoff    _handoff;
            uint64                 _lastSequence; ///< 마지막으로 낸 스냅샷 번호(UI 스레드 전용, 1 부터). 해제한 리소스의 해제 순서를 이 번호로 정한다(`EditorDrawReleaseQueue`)
            vector<ImDrawData*>    _listDrawData; ///< `collectRenderDrawData` 의 결과(렌더 스레드 전용)
            uint32                 _renderSlot;   ///< 이번 프레임에 그릴 칸(렌더 스레드 전용). 집지 않았으면 무효다
        };

    private:
        // ------------------------------------------------------------------------------
        // 기동 단계. 단계마다 작은 서브시스템 클래스(아래 중첩 클래스 — 정의는 `ImGuiEditor.cpp`)가 이 함수들을 부르고, 순서는 단계마다 선언한 의존이 정한다.
        // 실패하면 목록이 초기화에 성공한 단계만 역순으로 종료한다. 초기화가 실패하면 그 단계가 만든 것은 그 시점에 해제한다.
        // ------------------------------------------------------------------------------
        /** @brief 환경설정과 에디터 데이터(`EditorToolDefaults`)를 읽습니다. 단계 `EditorData`. */
        [[nodiscard]] bool initializeEditorData();
        void               shutdownEditorData();
        /** @brief ImGui · ImPlot 컨텍스트, IO, 도킹 저장 경로, 글꼴을 세웁니다. 단계 `ImGuiContext`(글꼴이 에디터 데이터를 읽는다). */
        [[nodiscard]] bool initializeImGuiContext();
        void               shutdownImGuiContext();
        /** @brief 플랫폼 백엔드. 단계 `PlatformBackend`. */
        [[nodiscard]] bool initializePlatformBackend();
        void               shutdownPlatformBackend();
        /** @brief 렌더러 백엔드(플랫폼 백엔드 뒤). 단계 `RendererBackend`. */
        [[nodiscard]] bool initializeRendererBackend();
        void               shutdownRendererBackend();
        /** @brief 에디터 범위(서브시스템), 테마, 기본 패널, 단축키, Undo 편집 리스너, UI 배율, 시작 씬. 단계 `EditorScope`. */
        [[nodiscard]] bool initializeEditorScope();
        void               shutdownEditorScope();
        /** @brief 창 닫기 질의 · OS 파일 끌어 놓기 처리기를 겁니다(이 DLL 의 메서드를 가리킨다 — 가장 먼저 종료한다). 종료는 처리기를 놓고 창 제목을 팩 설정으로 되돌린다. 단계 `WindowCloseQuery`. */
        [[nodiscard]] bool initializeWindowCloseQuery();
        void               shutdownWindowCloseQuery();
        bool               onWindowCloseQuery();
        /** @brief 기동 단계를 채우고 의존 순서로 세웁니다(`initialize` · `initializeHeadless` 공통). 실패하면 선 단계만 역순으로 내린다. */
        [[nodiscard]] bool startStages();

        // ------------------------------------------------------------------------------
        // 3) ImGui 프레임과 백엔드 렌더
        // ------------------------------------------------------------------------------
        /** @brief ImGui 프레임을 시작합니다. */
        void beginFrame();
        /** @brief ImGui 프레임을 종료합니다. */
        void endFrame();
        /** @brief ImGui 렌더러 백엔드로 주어진 DrawData 를 그립니다. */
        void renderBackend( IRHIDevice* pRHIDevice, ImDrawData* pDrawData );
        /** @brief 프레임을 열기 전의 상태 정리입니다 — 확장 등록 맞추기, 테마 토큰 다시 읽기, 새 환경설정 섹션, 뷰 표시 지우기. 메뉴 · 패널이 이번 프레임에 읽을 값이라 프레임 앞이어야 한다. */
        void prepareFrameState();
        /** @brief ImGui 프레임을 열고 메뉴 · 툴바를 그린 뒤 도크스페이스를 엽니다(순서는 ImGui 가 정한다). */
        void openFrame();
        /** @brief ImGui 프레임을 닫고(Render) 플랫폼 창을 갱신해 draw 스냅샷을 렌더 스레드에 게시합니다. */
        void closeAndPublishFrame();

    private:
        SubsystemCollection               _startup;    ///< 위의 기동 단계들 — 의존 순서로 초기화하고 역순으로 종료한다
        GenericWindow*                    _pWindow;    ///< `initialize` 가 받은 창(기동 단계가 읽는다)
        IRHIDevice*                       _pRHIDevice; ///< `initialize` 가 받은 디바이스(기동 단계가 읽는다)
        unique_ptr<IImGuiPlatformBackend> _platformBackend;
        unique_ptr<ImGuiRenderer>         _renderer;
        unique_ptr<EditorData>            _editorData; ///< 에디터 데이터 — 에디터 데이터 단계가 읽고, 범위에 빌려 건다
        EditorFontSetup                   _fontSetup;  ///< ImGui 글꼴 구성 — 에디터 범위에 빌려 건다
        /// @brief 에디터 범위입니다. 에디터 서브시스템(`EditorSubsystem`)을 소유하고 의존 순서로 세우고 역순으로 내린다(언리얼 `UEditorEngine` 의 서브시스템 컬렉션 자리). 단계 `EditorScope` 가 만들고 지운다.
        unique_ptr<SubsystemCollection> _editorScope;
        EditorDockLayout                _dockLayout;
        DrawFrames                      _drawFrames; ///< UI 스레드가 내고 렌더 스레드가 그리는 draw 스냅샷
        EditorPanelDump                 _panelDump;
        uint8                           _bInitialized : 1;
        /// @brief 호스트가 앱 종료를 알렸다(`requestBackgroundStop` — 종료 앞에서만 온다). 리로드 · 백엔드 교체와 편집기 종료를 가른다(자동 저장 세션 폴더는 종료 때만 지운다).
        uint8 _bAppExiting : 1;

        [[maybe_unused]] uint8 _reservedFlags : 6;

        /// @brief 에디터 범위의 UI 캡처 서브시스템입니다. 범위와 수명이 같고, 렌더 스레드가 present 훅에서 쓰므로 찾지 않고 들어 둔다.
        EditorUICaptureSubsystem* _pUICapture;

        EditorRegistrationScopes<EditorGameStepRegistration>  _gameStepScopes;  ///< 게임 단계 줄별 계측 구간(게임 스레드)
        EditorRegistrationScopes<EditorFrameStepRegistration> _frameStepScopes; ///< UI 단계 줄별 계측 구간(UI 스레드)
    };
} // namespace sw::editor
