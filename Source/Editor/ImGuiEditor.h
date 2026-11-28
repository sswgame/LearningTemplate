/**
 * @file ImGuiEditor.h
 * @brief ImGui 에디터 호스트입니다. OS 와 GPU 백엔드, 프레임 루프를 담당합니다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Editor/Common/Backend/DrawSnapshotHandoff.h"
#include "Editor/Common/Backend/EditorDrawDataSnapshot.h"
#include "Editor/Common/GUI/Panel/EditorDockLayout.h"
#include "Editor/Common/GUI/Theme/EditorFontSetup.h"
#include "Editor/IEditor.h"

#include "Engine/Graphics/RHI/RHIMinimal.h"

struct ImDrawData;

namespace sw::editor
{
    struct EditorComponentIconTable;
    struct EditorDefaultAssets;
    struct EditorIconGlyphTable;
    struct EditorToolDefaults;

    class EditorUICaptureSubsystem;
    class IImGuiPlatformBackend;
    class ImGuiRenderer;

    /** @brief ImGui 플랫폼과 렌더러의 호스트입니다. 메뉴, 도크, 폰트는 Common 에 맡깁니다. */
    class ImGuiEditor : public IEditor
    {
    public:
        // ------------------------------------------------------------------------------
        // 1) 수명 주기. 생성자는 플래그만 설정하고, GPU 와 ImGui 는 initialize 와 shutdown 에서 다룬다
        // ------------------------------------------------------------------------------
        /** @brief ImGui 에디터 셸을 만듭니다. */
        ImGuiEditor();
        /** @brief ImGui 에디터 셸을 파괴합니다. */
        virtual ~ImGuiEditor() override;

        // ------------------------------------------------------------------------------
        // 2) IEditor: 초기화, 프레임, 이벤트, 뷰, 플레이 상태
        // ------------------------------------------------------------------------------
        /** @brief 플랫폼 백엔드, 렌더러, 폰트를 초기화합니다. */
        [[nodiscard]] bool initialize( GenericWindow* pWindow, IRHIDevice* pRHIDevice ) override;
        /** @brief 창 · RHI 없이 세웁니다(`IEditor::initializeHeadless`) — 플랫폼 · 렌더러 백엔드 · 창 닫기 처리기만 빠진다. */
        [[nodiscard]] bool initializeHeadless() override;
        /** @brief 에디터 리소스를 해제합니다. */
        void shutdown() override;
        /** @brief 메인 스레드에서 ImGui 프레임을 갱신하고, 패널을 그리고, 플랫폼 창을 갱신합니다. */
        void updateUI() override;
        /** @brief UI 가 보낸 명령을 적용합니다(`EditorUICommandQueueSubsystem::applyDue`). 호스트가 `updateUI` 뒤, 씬 틱 앞에서 부릅니다. */
        void applyUICommands() override;
        /** @brief 에디터 UI 의 DrawData 를 GPU 로 그립니다. */
        void render( IRHIDevice* pRHIDevice ) override;
        /** @brief 메인 스왑체인 Present 뒤에 멀티 뷰포트를 그립니다. */
        void prepareRender( const RHIUploadPhase& phase ) override;
        void postPresent( IRHIDevice* pRHIDevice ) override;
        /** @brief 렌더 대기 중인 draw 스냅샷 표시를 버립니다. 에디터 인스턴스를 없앨 때만 부릅니다(`DrawSnapshotHandoff::abandon`). */
        void abandonPendingDraw() override;
        /** @brief 네이티브 이벤트를 ImGui 플랫폼 레이어에 전달합니다. */
        bool processEvent( const NativeWindowEvent& event ) override;
        /** @brief 이번 프레임 게임 뷰의 렌더 타깃 핸들 · 크기 · 창 안 자리를 씁니다. */
        void getGameViewport( ViewportTarget* pOutTarget ) const override;
        /** @brief 이번 프레임 씬 뷰의 렌더 타깃 핸들 · 크기 · 창 안 자리를 씁니다. */
        void getSceneViewport( ViewportTarget* pOutTarget ) const override;
        /** @brief 이번 프레임 씬 뷰를 그리는 카메라를 반환합니다. */
        CameraComponent* getSceneViewCamera() const override;
        /** @brief 이번 프레임에 보인 미리보기 씬 뷰(툴 창)를 씁니다(`EditorRenderViewSubsystem::collectSceneViews`). */
        uint32 getPreviewSceneViews( PreviewSceneView* pOutView, uint32 capacity ) const override;
        /** @brief 에디터 시뮬레이션(PIE)이 실행 중이면 true 입니다. */
        bool isPlaying() const override;
        /** @brief 에디터 시뮬레이션이 일시정지 상태이면 true 입니다. */
        bool isPaused() const override;
        /** @brief 에디터 시뮬레이션(PIE)을 정지합니다. */
        void stopSimulation() override;
        /** @brief 월드 틱 뒤에 Step 을 소비합니다. */
        void onHostFrameEnd() override;
        /** @brief 에디터 백그라운드 잡에게 종료 신호를 올립니다(`requestEditorBackgroundStop`). */
        void requestBackgroundStop() override;

    private:
        // ------------------------------------------------------------------------------
        // 기동 단계. 단계마다 작은 서브시스템 클래스(아래 중첩 클래스 — 정의는 `ImGuiEditor.cpp`)가 이 함수들을 부르고, 순서는 단계마다 선언한 의존이 정한다.
        // 실패하면 목록이 초기화에 성공한 단계만 역순으로 종료한다. 초기화가 실패하면 그 단계가 만든 것은 그 시점에 해제한다.
        // ------------------------------------------------------------------------------
        /** @brief 환경설정과 에디터 데이터(`EditorToolDefaults`)를 읽습니다. 단계 `EditorData`. */
        SubsystemInitResult initializeEditorData();
        void                shutdownEditorData();
        /** @brief ImGui · ImPlot 컨텍스트, IO, 도킹 저장 경로, 글꼴을 세웁니다. 단계 `ImGuiContext`(글꼴이 에디터 데이터를 읽는다). */
        SubsystemInitResult initializeImGuiContext();
        void                shutdownImGuiContext();
        /** @brief 플랫폼 백엔드. 단계 `PlatformBackend`. */
        SubsystemInitResult initializePlatformBackend();
        void                shutdownPlatformBackend();
        /** @brief 렌더러 백엔드(플랫폼 백엔드 뒤). 단계 `RendererBackend`. */
        SubsystemInitResult initializeRendererBackend();
        void                shutdownRendererBackend();
        /** @brief 에디터 범위(서브시스템), 테마, 기본 패널, 단축키, Undo 편집 리스너, UI 배율, 시작 씬. 단계 `EditorScope`. */
        SubsystemInitResult initializeEditorScope();
        void                shutdownEditorScope();
        /** @brief 창 닫기 질의 처리기(이 DLL 의 메서드를 가리킨다 — 가장 먼저 종료한다). 단계 `WindowCloseQuery`. */
        SubsystemInitResult initializeWindowCloseQuery();
        void                shutdownWindowCloseQuery();
        bool                onWindowCloseQuery();
        /** @brief 기동 단계를 채우고 의존 순서로 세웁니다(`initialize` · `initializeHeadless` 공통). 실패하면 선 단계만 역순으로 내린다. */
        [[nodiscard]] bool startStages();

        class EditorScopeSubsystem;
        class EditorDataSubsystem;
        class ImGuiContextSubsystem;
        class PlatformBackendSubsystem;
        class RendererBackendSubsystem;
        class WindowCloseQuerySubsystem;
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
        SubsystemCollection                  _startup;    ///< 위의 기동 단계들 — 의존 순서로 초기화하고 역순으로 종료한다
        GenericWindow*                       _pWindow;    ///< `initialize` 가 받은 창(기동 단계가 읽는다)
        IRHIDevice*                          _pRHIDevice; ///< `initialize` 가 받은 디바이스(기동 단계가 읽는다)
        unique_ptr<IImGuiPlatformBackend>    _platformBackend;
        unique_ptr<ImGuiRenderer>            _renderer;
        unique_ptr<EditorToolDefaults>       _editorToolDefaults;
        unique_ptr<EditorIconGlyphTable>     _pIconGlyphTable;     ///< 아이콘 이름 → 코드포인트(글꼴과 짝) — 에디터 데이터 단계가 읽어 `EditorIconGlyphTable` 에 게시한다
        EditorFontSetup                      _fontSetup;           ///< ImGui 글꼴 구성 — 이 컨텍스트에 건다(`ImGuiIO::UserData`)
        unique_ptr<EditorDefaultAssets>      _defaultAssets;       ///< 에디터 기본 에셋 표
        unique_ptr<EditorComponentIconTable> _pComponentIconTable; ///< 컴포넌트 아이콘 표(Category → 아이콘 · 색 이름)
        /// @brief 에디터 범위입니다. 에디터 서브시스템(`EditorSubsystem`)을 소유하고 의존 순서로 세우고 역순으로 내린다(언리얼 `UEditorEngine` 의 서브시스템 컬렉션 자리). 단계 `EditorScope` 가 만들고 지운다.
        unique_ptr<SubsystemCollection> _editorScope;
        EditorDockLayout                _dockLayout;
        EditorDrawDataSnapshot          _arrDrawSnapshot[constant::render::kMaxFrameCountInFlight];
        /// @brief `_arrDrawSnapshot` 슬롯을 UI 스레드와 렌더 스레드가 주고받는 약속입니다. 불변식은 `DrawSnapshotHandoff` 에 있습니다.
        DrawSnapshotHandoff _drawSnapshotHandoff;
        /// @brief 마지막으로 낸 draw 스냅샷 번호입니다. UI 스레드 전용이며 1 부터 시작합니다. 해제한 리소스의 해제 순서를 이 번호로 정합니다(`EditorDrawReleaseQueue`).
        uint64 _lastDrawSnapshotSequence;
        /// @brief 에디터 범위의 UI 캡처 서브시스템입니다. 범위와 수명이 같고, 렌더 스레드가 present 훅에서 쓰므로 찾지 않고 들어 둔다.
        EditorUICaptureSubsystem* _pUICapture;
        /// @brief 이번 프레임에 그릴 그리기 목록(메인 · 캡처 · 보조 창)입니다. 렌더 스레드 전용이며 present 훅이 프레임마다 다시 채운다 — 저장소를 남겨 할당하지 않는다.
        vector<ImDrawData*> _listFrameDrawData;
        /// @brief 이번 프레임에 그릴 스냅샷 칸입니다. 렌더 스레드 전용 — `prepareRender` 가 집고(`DrawSnapshotHandoff::beginRender`) `render` 가 그린다. 집지 않았으면 무효입니다.
        uint32 _renderSlot;

        uint8 _bInitialized : 1;
        /// @brief 호스트가 앱 종료를 알렸다(`requestBackgroundStop` — 종료 앞에서만 온다). 리로드 · 백엔드 교체와 편집기 종료를 가른다(자동 저장 세션 폴더는 종료 때만 지운다).
        uint8 _bAppExiting : 1;
        uint8 _bHeadless   : 1; ///< 창 · RHI 없이 섰다(`initializeHeadless`)

        [[maybe_unused]] uint8 _reservedFlags : 5;
    };
} // namespace sw::editor
