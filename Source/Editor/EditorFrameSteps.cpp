#include "pch.h"

#include "Dev/Tools/Automation/Interface/AutomationStepRegistry.h"

#include "Editor/Base/Commands/Play/EditorScreenshotCommands.h"
#include "Editor/Base/EditorSubsystem.h"
#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/SourceControl/EditorSourceControlSubsystem.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/HotReload/AssetHotReloadSubsystem.h"
#include "Editor/Base/Workspace/Notification/EditorNotificationSubsystem.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Scene/EditorSceneSessionSubsystem.h"
#include "Editor/Base/Workspace/View/EditorFrameStepRegistration.h"
#include "Editor/Shell/Backend/Model/FileDialog.h"
#include "Editor/Shell/GUI/EditorMenuBar.h"
#include "Editor/Shell/GUI/Panel/EditorDockLayout.h"
#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"
#include "Editor/Shell/GUI/Popup/EditorPopupSubsystem.h"
#include "Editor/Shell/GUI/Status/EditorNotificationView.h"
#include "Editor/Shell/GUI/Status/Model/EditorStatusViewModel.h"
#include "Editor/Shell/Input/EditorInputActionSubsystem.h"

#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/MainWindowSubsystem.h"
#include "Engine/System/Config/Pack/PackEngineSettings.h"
#include "Engine/World/Scene/Scene.h"

#include <imgui.h>

// 셸이 아는 UI 프레임 단계입니다. 순서 값과 그 뜻은 `EditorFrameStepOrder`(EditorFrameStepRegistration.h)에 있습니다.
// 단계마다의 계측 구간(`GT.Editor.step.<id>`)은 도는 쪽(`ImGuiEditorInternal::runSteps`)이 연다.
namespace sw::editor
{
    namespace
    {
        /**
         * @class EditorWindowTitleSubsystem
         * @brief 창 제목을 마지막으로 지은 입력과 결과입니다(`update` 가 입력을 모아 바뀐 프레임에만 다시 짓는다).
         * @details 에디터 서브시스템이라 에디터 범위와 함께 생기고 사라진다 — 정적 칸에 두면 모듈을 다시 올리거나 컨텍스트를 새로 만들 때 지난 값이 남는다.
         */
        class EditorWindowTitleSubsystem final : public EditorSubsystem
        {
        public:
            SW_SUBSYSTEM_NAME( "EditorWindowTitleSubsystem", MemoryTag::Editor );

            EditorWindowTitleSubsystem()
                : _scenePath{}
                , _gameTitle{}
                , _title{}
                , _pPlayState{ nullptr }
                , _bDirty{ SW_FALSE }
                , _bBuilt{ SW_FALSE }
            {
            }

            /**
             * @brief 창 제목의 입력(게임, 씬, 미저장, 플레이 상태)을 모아 바뀌었으면 창 호스트의 평소 제목을 다시 겁니다.
             * @details 창에 거는 일은 엔진이 프레임 끝에 한다 — 시나리오 실행 정보를 이 제목 뒤에 붙여 건다(AutomationRunTitleTracker).
             */
            void update()
            {
                // 선택(②): 창 호스트 · 창은 헤드리스 실행에 없다. 없으면 제목을 쓸 곳이 없다.
                MainWindowSubsystem* pWindowHost = editor::EditorSubsystem::findSubsystem<MainWindowSubsystem>();
                GenericWindow*       pWindow     = pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr;
                if ( pWindow == nullptr )
                    return;
                const PackEngineSettings& packEngineSettings = editor::EditorSubsystem::getSubsystem<const PackEngineSettings>(); // 필수 - 창이 있으면 팩 설정도 있다
                const bool                bDirty             = editor::EditorSubsystem::getSubsystem<EditorSceneSessionSubsystem>().isSceneUnsaved() || editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().countDirtyDocuments() > 0;
                if ( rebuildIfChanged( packEngineSettings._windowTitle, findScenePath(), bDirty, findPlayState(), pWindowHost->getBaseTitle() ) )
                    pWindowHost->setBaseTitle( _title );
            }

            void resetToFreshEditor() override {} // 입력이 바뀐 프레임에 다시 짓는 값이다

        private:
            /** @brief 활성 씬의 원본 경로(없으면 씬 이름)입니다. 활성 씬이 없으면 빈 문자열이다. */
            static const string& findScenePath()
            {
                static const string s_emptyPath{}; // 불변 — 매 프레임 빈 문자열을 짓지 않으려고 둔다
                const Scene*        pScene = editor::EditorSceneUtil::getActiveScene();
                if ( pScene == nullptr )
                    return s_emptyPath;
                return pScene->getSourcePath().empty() ? pScene->getName() : pScene->getSourcePath();
            }

            /** @brief 플레이 세션 상태 이름입니다. 멈춰 있으면 nullptr(제목에 붙이지 않는다). */
            static const utf8* findPlayState()
            {
                const EditorPlaySessionSubsystem::StateSnapshot play = EditorPlaySessionSubsystem::getUIState(); // UI 프레임 단계 — 넘긴 상태를 읽는다
                if ( play.isStopped() )
                    return nullptr;
                return play.isSimulating() ? "Simulating" : ( play.isPaused() ? "Paused" : "Playing" );
            }

            /**
             * @brief 입력이 지난번과 다르거나 창의 평소 제목(@p currentBaseTitle)이 이 제목에서 벗어났으면(셸 종료가 되돌렸다) 제목을 다시 짓습니다.
             * @return 다시 지었으면 true. 같으면 문자열을 짓지 않고 false 다.
             */
            bool rebuildIfChanged( const string& gameTitle, const string& scenePath, bool bDirty, const utf8* pPlayState, const string& currentBaseTitle )
            {
                const bool bUnchanged = _bBuilt == SW_TRUE && _pPlayState == pPlayState && ( _bDirty == SW_TRUE ) == bDirty && _scenePath == scenePath &&
                                        _gameTitle == gameTitle && currentBaseTitle == _title;
                if ( bUnchanged )
                    return false;
                _scenePath  = scenePath;
                _gameTitle  = gameTitle;
                _pPlayState = pPlayState;
                _bDirty     = bDirty ? SW_TRUE : SW_FALSE;
                _bBuilt     = SW_TRUE;
                _title      = EditorSceneSessionSubsystem::makeWindowTitle( gameTitle, scenePath, bDirty, pPlayState );
                return true;
            }

        private:
            string      _scenePath;
            string      _gameTitle;
            string      _title;
            const utf8* _pPlayState;
            uint8       _bDirty : 1;
            uint8       _bBuilt : 1; ///< 한 번이라도 지었는지(첫 프레임은 입력이 기본값과 같아도 짓는다)
        };

        struct EditorFrameStepsInternal
        {
            /** @brief 1) 파일 대화상자 결과, 단축키, 메뉴가 미룬 패널 열기 요청, 씬 세션(세대 동기화 · 미저장 확인)을 처리합니다. */
            static void runCommands()
            {
                // 대화상자는 별도 스레드가 띄우고 결과만 큐에 담는다 — 여기(메인 스레드)서 넘긴다.
                FileDialog::pollResults();
                editor::EditorSubsystem::getSubsystem<EditorInputActionSubsystem>().processFrame( editor::EditorSubsystem::getSubsystem<GameTimeScaleSubsystem>().getUnscaledDeltaTime().count() );
                EditorMenuBar::processOpenPanelRequests();
                EditorMenuBar::processSceneSession();
            }

            /** @brief 2) 버전 관리 상태를 갱신합니다(UI 쪽 표시 상태). */
            static void runSourceControl()
            {
                editor::EditorSubsystem::getSubsystem<EditorSourceControlSubsystem>().update();
            }

            /**
             * @brief 게임 단계 — 에셋 · 설정 파일 감시 사건을 꺼내고 임포트 결과를 반영합니다(캐시 리로드 · 씬 알림은 엔진 상태라 게임 스레드가 한다).
             * @details 예전에는 UI 프레임의 패널 앞에서 돌아 같은 프레임에 바뀐 머티리얼이 보였다. 이제 다음 UI 프레임이 그린다(한 프레임 늦다).
             */
            static void runAssetReload( const EditorPlaySessionWriteKey& /*key*/ )
            {
                editor::EditorSubsystem::getSubsystem<AssetHotReloadSubsystem>().update();
            }

            /** @brief 3) 열린 패널, 팝업, 알림을 그립니다. */
            static void runPanels()
            {
                editor::EditorSubsystem::getSubsystem<EditorPanelCollectionSubsystem>().drawOpenPanels();
                // 패널이 처음 나타나며 가져간 포커스보다 나중에 실행해야 한다
                editor::EditorSubsystem::getSubsystem<EditorDockLayout>().updateDefaultTabSelection(); // 필수 - 아래 패널 관리자와 같은 컨텍스트 서브시스템이다
                editor::EditorSubsystem::getSubsystem<EditorPopupSubsystem>().drawOpenPopups();
                EditorStatusViewModel::syncShaderReloadNotifications(); // 셰이더 재컴파일 실패 알림을 띄우고 고친 파일의 것은 닫는다
                EditorNotificationSubsystem& notificationManager = editor::EditorSubsystem::getSubsystem<EditorNotificationSubsystem>();
                notificationManager.update( ImGui::GetIO().DeltaTime );
                EditorNotificationView::draw( notificationManager.getNotifications() );
            }

            /** @brief 5) 창 제목에 게임, 씬, 미저장, 플레이 상태를 반영합니다. 여기서는 평소 제목만 정하고(`MainWindowSubsystem::setBaseTitle`), 창에 거는 것은 엔진이 프레임 끝에 한다. */
            static void runWindowTitle()
            {
                editor::EditorSubsystem::getSubsystem<EditorWindowTitleSubsystem>().update(); // 필수 - 이 파일의 SW_EDITOR_SUBSYSTEM 이 범위와 함께 만든다
            }

            /** @brief 6) 끝난 스크린샷 요청의 토스트를 띄웁니다. */
            static void runScreenshot()
            {
                EditorScreenshotCommands::update();
            }
        };
    } // namespace

    SW_EDITOR_SUBSYSTEM( EditorWindowTitleSubsystem );

    SW_EDITOR_REGISTER( EditorFrameStepRegistration, Commands, { "commands", EditorFrameStepOrder::kCommands }, &EditorFrameStepsInternal::runCommands );
    SW_EDITOR_REGISTER( EditorFrameStepRegistration, SourceControl, { "sourceControl", EditorFrameStepOrder::kSourceControl }, &EditorFrameStepsInternal::runSourceControl );
    SW_EDITOR_REGISTER( EditorGameStepRegistration, AssetReload, { "assetReload", EditorGameStepOrder::kAssetReload }, &EditorFrameStepsInternal::runAssetReload );
    SW_EDITOR_REGISTER( EditorFrameStepRegistration, Panels, { "panels", EditorFrameStepOrder::kPanels }, &EditorFrameStepsInternal::runPanels );
    SW_EDITOR_REGISTER( EditorFrameStepRegistration, WindowTitle, { "windowTitle", EditorFrameStepOrder::kWindowTitle }, &EditorFrameStepsInternal::runWindowTitle );
    SW_EDITOR_REGISTER( EditorFrameStepRegistration, Screenshot, { "screenshot", EditorFrameStepOrder::kScreenshot }, &EditorFrameStepsInternal::runScreenshot );
} // namespace sw::editor
