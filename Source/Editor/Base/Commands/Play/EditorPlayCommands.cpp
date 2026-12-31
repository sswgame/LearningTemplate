#include "pch.h"

#include "Editor/Base/Commands/Play/EditorPlayCommands.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/Config/EditorPreferences.h"
#include "Editor/Base/Config/EditorPreferencesStore.h"
#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/ScopedEditorProfile.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/IEditorPanelSubsystem.h"
#include "Editor/Base/Workspace/Layout/EditorPanelID.h"
#include "Editor/Base/Workspace/Notification/EditorNotificationSubsystem.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Scene/EditorSceneSessionSubsystem.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorUICommandQueueSubsystem.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneLaunchVariables.h"

namespace sw::editor
{
    /**
     * @class EditorPlayLayoutSubsystem
     * @brief 플레이가 바꾼 배치의 UI 쪽 상태입니다(`EditorPlayCommands::update`). 에디터 서브시스템이라 컨텍스트와 함께 생기고 사라진다.
     * @details 도킹 배치는 UI 상태이므로 게임 스레드의 플레이 세션 상태와 분리한다.
     */
    class EditorPlayLayoutSubsystem final : public EditorSubsystem
    {
    public:
        optional<Process::DetachedID> _standaloneProcess; ///< 마지막으로 띄운 새 창 플레이. 분리 실행이라 세우지는 못하고 도는지만 묻는다

        uint8 _bParamsApplied    : 1; ///< 이 세션의 플레이 옵션(최대화)을 적용했다
        uint8 _bMaximizedForPlay : 1; ///< Maximize On Play 가 게임 뷰를 최대화했다. 멈추거나 Eject 하면 배치를 되돌린다
        uint8 _bSeenEjected      : 1; ///< 지난 UI 프레임에 본 Eject 상태(전이를 찾는다)

        SW_SUBSYSTEM_NAME( "EditorPlayLayoutSubsystem", MemoryTag::Editor );
        void resetToFreshEditor() override
        {
            _bParamsApplied    = SW_FALSE;
            _bMaximizedForPlay = SW_FALSE;
            _bSeenEjected      = SW_FALSE;
        }

        EditorPlayLayoutSubsystem()
            : _standaloneProcess{}
            , _bParamsApplied{ SW_FALSE }
            , _bMaximizedForPlay{ SW_FALSE }
            , _bSeenEjected{ SW_FALSE }
        {
        }
    };

    SW_EDITOR_SUBSYSTEM( EditorPlayLayoutSubsystem );

    namespace
    {
        struct EditorPlayCommandsInternal
        {
            static bool isSessionRunning() { return EditorPlaySessionSubsystem::getLiveState().isStopped() == false; }

            static bool canKeepChanges()
            {
                return isSessionRunning() && editor::EditorFocusUtil::getMainSceneSelection().getSelectedObjectCount() > 0;
            }

            // 씬은 Stop 이 남긴 상태를 적용할 때 바뀐다(`applyKeptStates` 도 거래를 받는다). 이 호출은 상태를 모으라고 보낼 뿐이지만 같은 형식을 따른다.
            static void runKeepChanges( EditorTransaction& /*transaction*/ ) { EditorPlayCommandsInternal::keepSelectedChanges(); }

            /** @brief 감시 값 `Editor.StandaloneGameRunning` 입니다. 새 창 플레이를 띄운 적이 없으면 값이 없습니다. */
            [[nodiscard]] static bool tryGetStandaloneGameRunning( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const EditorPlayLayoutSubsystem* const pLayout = editor::EditorSubsystem::findSubsystem<EditorPlayLayoutSubsystem>();
                if ( pLayout == nullptr || pLayout->_standaloneProcess.has_value() == false )
                    return false;
                outValue = Process::waitForDetachedExit( *pLayout->_standaloneProcess, 0 ) ? 0.0 : 1.0;
                return true;
            }

            static void runLaunchStandalone() { (void)EditorPlayCommandsInternal::launchStandalone(); } // 실패는 알림 · 로그가 알린다

            /**
             * @brief F8: Eject/Possess 를 UI 명령으로 보냅니다(`EditorUICommandType::ToggleEject`). 이 UI 프레임 뒤 게임 틱 시작에 적용됩니다. 플레이어 조종 중이면 Simulate 로 바꾸고
             *        씬 뷰를 앞으로(Eject), Eject 한 세션이면 다시 조종하고 게임 뷰를 앞으로 둡니다(Possess).
             * @details UI(메뉴 · 단축키 · 게임 뷰 툴바)는 세션을 바로 바꾸지 않는다 — UI 출력 계약(`EditorUICommandQueueSubsystem`).
             */
            static void toggleEject()
            {
                EditorUICommandQueueSubsystem::postToEditor( EditorUICommand::make( EditorUICommandType::ToggleEject ) );
            }

            /** @brief 고른 오브젝트의 지금 상태를 Stop 뒤에도 남기게 적으라고 UI 명령으로 보냅니다(`EditorUICommandType::KeepSelectedChanges` — 적으면 알림이 뜬다). */
            static void keepSelectedChanges()
            {
                EditorUICommandQueueSubsystem::postToEditor( EditorUICommand::make( EditorUICommandType::KeepSelectedChanges ) );
            }

            /** @brief 저장된 활성 씬을 새 창(엔진을 따로 띄운 프로세스)에서 엽니다(언리얼 Standalone Game). 띄웠으면 true 입니다. */
            static bool launchStandalone()
            {
                const Scene* pScene         = editor::EditorSceneUtil::getActiveScene();
                const bool   bSceneNotSaved = pScene == nullptr || pScene->getSourcePath().empty();
                if ( bSceneNotSaved )
                {
                    editor::EditorSubsystem::getSubsystem<EditorNotificationSubsystem>().push( { SW_LOCKEY( "EdCommon", "NotifyPlayNewWindowTitle" ), SW_LOCKEY( "EdCommon", "NotifyPlayNewWindowSaveFirst" ), NotificationType::Warning } );
                    return false;
                }
                // 새 창은 디스크의 씬을 연다(언리얼 Standalone 처럼) — 저장하지 않은 편집은 들어가지 않는다고 알린다.
                if ( editor::EditorSubsystem::getSubsystem<EditorSceneSessionSubsystem>().isSceneUnsaved() )
                    editor::EditorSubsystem::getSubsystem<EditorNotificationSubsystem>().push( { SW_LOCKEY( "EdCommon", "NotifyPlayNewWindowTitle" ), SW_LOCKEY( "EdCommon", "NotifyPlayNewWindowUnsaved" ), NotificationType::Warning } );
                const Process::Command              command = makeStandaloneCommand( editor::EditorSubsystem::getSubsystem<CommandLine>(), FileUtil::getExecutablePath(), pScene->getSourcePath(),
                                                                                     EditorSubsystem::getInEditorScope<EditorPreferencesFile>().get<EditorPlayPreferences>()._standaloneArguments );
                const optional<Process::DetachedID> process = Process::launchDetached( command );
                if ( process.has_value() == false )
                {
                    SW_LOG_WARNING_ID( "EditorPlay.FailedLaunchStandaloneGame", "Failed to launch the standalone game: %#", command.toCommandLine() );
                    return false;
                }
                editor::EditorSubsystem::getSubsystem<EditorPlayLayoutSubsystem>()._standaloneProcess = process;
                SW_LOG_INFO_ID( "EditorPlay.StandaloneGameLaunched", "Standalone game launched: %#", command.toCommandLine() );
                return true;
            }

            /**
             * @brief 새 창 플레이의 명령입니다 — 실행 파일, `-gv_firstScene=<씬>`, 환경설정의 덧붙일 인자(`StringUtil::splitQuotedTokens` 으로 나눈다) 순서입니다.
             *        엔진 자식이라 @p parent 가 자동화 실행이면 `-unattended` 가 붙는다(`Process::Command::forEngineChild`).
             */
            static Process::Command makeStandaloneCommand( const CommandLine& parent, const AbsolutePath& executablePath, string_view scenePath, string_view extraArguments )
            {
                StringBuilder<constant::buffer::kMax256> sceneArgument;
                sceneArgument.appendFormat( "-%#=%#", SW_GLOBAL_VARIABLE_NAME( gv_firstScene ), scenePath );
                vector<string>       listArgument{ sceneArgument.toString() };
                const vector<string> listExtraArgument = StringUtil::splitQuotedTokens( extraArguments );
                listArgument.insert( listArgument.end(), listExtraArgument.begin(), listExtraArgument.end() );
                // 자동화 실행이 띄운 새 창은 사람의 설정 · 세이브를 건드리지 않는다. 경로가 절대 경로가 아니면 빈 명령 - 띄우기가 실패로 알린다
                return Process::Command::forEngineChild( parent, executablePath, std::move( listArgument ) );
            }
        };
    } // namespace

    SW_EDITOR_COMMAND( PlayEject, "play.eject", "Eject / Possess", "Releases player control while playing and steps out to the scene view editor camera (press again to take control back)",
                       EditorCommandInfo( "Play", SW_EDITOR_ICON_NAME( "Controller" ) ).inMenu( EditorMenuType::Play, 4100 ).withKey( Key::F8 ),
                       &EditorPlayCommandsInternal::toggleEject, &EditorPlayCommandsInternal::isSessionRunning, NoScene, nullptr );
    SW_EDITOR_COMMAND( PlayKeepChanges, "play.keepChanges", "Keep Simulation Changes", "Keeps the current (play) state of the selected objects in the edit scene after Stop (one undo)",
                       EditorCommandInfo( "Play", SW_EDITOR_ICON_NAME( "Bookmark" ) ).inMenu( EditorMenuType::Play, 4110 ),
                       &EditorPlayCommandsInternal::runKeepChanges, &EditorPlayCommandsInternal::canKeepChanges, SceneDuringPlay, nullptr );
    SW_EDITOR_COMMAND( PlayStandalone, "play.standalone", "Play in New Window", "Launches the saved active scene without the editor in a new window (a separate process)",
                       EditorCommandInfo( "Play", SW_EDITOR_ICON_NAME( "Layout" ) ).inMenu( EditorMenuType::Play, 4120 ),
                       &EditorPlayCommandsInternal::runLaunchStandalone, nullptr, NoScene, nullptr );
    SW_AUTOMATION_WALL_WATCH( editorStandaloneGameRunning, "Editor.StandaloneGameRunning", "1 while the game Play in New Window started last runs (fails before the first)",
                              &EditorPlayCommandsInternal::tryGetStandaloneGameRunning, nullptr, Simulation );

    void EditorPlayCommands::update()
    {
        SW_EDITOR_PROFILE_SCOPE( "GT.Editor.playLayout" );
        EditorPlayLayoutSubsystem* const pLayout = editor::EditorSubsystem::findSubsystem<EditorPlayLayoutSubsystem>(); // 이 파일의 SW_EDITOR_SUBSYSTEM 이 컨텍스트와 함께 만든다
        IEditorPanelSubsystem* const     pPanels = editor::EditorSubsystem::findSubsystem<IEditorPanelSubsystem>();
        if ( pLayout == nullptr || pPanels == nullptr )
            return;
        EditorPlayLayoutSubsystem&                      layout = *pLayout;
        IEditorPanelSubsystem&                          panels = *pPanels;
        const EditorPlaySessionSubsystem::StateSnapshot play   = EditorPlaySessionSubsystem::getUIState(); // UI 쪽 — 게임 스레드가 넘긴 세션 전이를 본다
        if ( play.isStopped() )
        {
            layout._bParamsApplied = SW_FALSE;
            layout._bSeenEjected   = SW_FALSE;
            if ( layout._bMaximizedForPlay == SW_TRUE )
            {
                layout._bMaximizedForPlay = SW_FALSE;
                if ( panels.restoreMaximizedLayout() == false )
                    SW_LOG_WARNING_ID( "EditorPlay.LayoutBeforeMaximizePlay", "The layout before Maximize On Play is gone - use Panel > Reset Layout" );
            }
            return;
        }
        if ( layout._bParamsApplied == SW_FALSE )
        {
            layout._bParamsApplied = SW_TRUE;
            // Simulate 는 씬 뷰로 지켜보는 세션이라 게임 뷰를 키우지 않는다(유니티 Maximize On Play 도 게임 뷰의 플레이에만).
            if ( EditorSubsystem::getInEditorScope<EditorPreferencesFile>().get<EditorPlayPreferences>()._bMaximizeOnPlay && play.isSimulating() == false )
                layout._bMaximizedForPlay = panels.maximizePanel( editorpanel::kGameView ) ? SW_TRUE : SW_FALSE;
        }
        // Eject/Possess 전이 — 세션은 게임 스레드가 바꿨고(`EditorUICommandType::ToggleEject`), 배치 · 포커스는 여기서 맞춘다.
        const bool bEjected = play.isEjected();
        if ( bEjected == ( layout._bSeenEjected == SW_TRUE ) )
            return;
        layout._bSeenEjected = bEjected ? SW_TRUE : SW_FALSE;
        if ( bEjected )
        {
            // 최대화 중이면 씬 뷰가 닫혀 있으니 배치를 먼저 되돌린다.
            if ( layout._bMaximizedForPlay == SW_TRUE )
            {
                layout._bMaximizedForPlay = SW_FALSE;
                (void)panels.restoreMaximizedLayout(); // 없으면 지금 배치 그대로 씬 뷰를 연다
            }
            (void)panels.focusPanel( editorpanel::kSceneView ); // 패널이 없으면 세션만 바뀐다
            return;
        }
        (void)panels.focusPanel( editorpanel::kGameView ); // 패널이 없으면 세션만 바뀐다
    }

    // 콘솔 명령 — 시나리오 · 콘솔 입력 줄이 부른다(`DevCommandRegistrySubsystem`). 그 기능 옆에 둔다(언리얼 Exec 명령이 그 시스템 파일에 있는 것과 같다).
    // 콘솔은 게임 스레드에서 돈다 — 플레이 세션 열쇠(`EditorPlaySessionWriteKey`)를 만드는 입구라 이름 있는 형식이다(열쇠가 친구로 부른다).
    /** @struct EditorPlayConsoleCommands @brief 플레이 콘솔 명령(play · simulate · pause · stop · step)의 본문입니다. */
    struct EditorPlayConsoleCommands
    {
        static DevCommandResult runPlay( const vector<string>& /*listArgument*/ )
        {
            editor::EditorSubsystem::getSubsystem<EditorPlaySessionSubsystem>().startSession( EditorPlaySessionWriteKey{}, EditorPlaySessionMode::Play );
            return DevCommandReply::ok( "play" );
        }

        static DevCommandResult runSimulate( const vector<string>& /*listArgument*/ )
        {
            editor::EditorSubsystem::getSubsystem<EditorPlaySessionSubsystem>().startSession( EditorPlaySessionWriteKey{}, EditorPlaySessionMode::Simulate );
            return DevCommandReply::ok( "simulate" );
        }

        static DevCommandResult runPause( const vector<string>& /*listArgument*/ )
        {
            editor::EditorSubsystem::getSubsystem<EditorPlaySessionSubsystem>().pause( EditorPlaySessionWriteKey{} );
            return DevCommandReply::ok( "pause" );
        }

        static DevCommandResult runStop( const vector<string>& /*listArgument*/ )
        {
            editor::EditorSubsystem::getSubsystem<EditorPlaySessionSubsystem>().stop( EditorPlaySessionWriteKey{} );
            return DevCommandReply::ok( "stop" );
        }

        static DevCommandResult runStep( const vector<string>& listArgument )
        {
            uint32     frameCount            = 1;
            const bool bInvalidStepArguments = ( listArgument.size() == 1 && DevCommandRegistrySubsystem::readCountArgument( listArgument[0], frameCount ) == false ) || frameCount == 0;
            if ( bInvalidStepArguments )
                return DevCommandFailure::invalidArguments();
            editor::EditorSubsystem::getSubsystem<EditorPlaySessionSubsystem>().stepFrames( EditorPlaySessionWriteKey{}, frameCount );
            return DevCommandReply::okFormat( "step %#", frameCount );
        }
    };

    SW_DEV_COMMAND( Play, "play", "play", "Start (or switch to) play-in-editor", &EditorPlayConsoleCommands::runPlay );
    SW_DEV_COMMAND( Simulate, "simulate", "simulate", "Start (or switch to) simulate - world only, no player or game input",
                    &EditorPlayConsoleCommands::runSimulate );
    SW_DEV_COMMAND( Pause, "pause", "pause", "Pause the play session", &EditorPlayConsoleCommands::runPause );
    SW_DEV_COMMAND( Stop, "stop", "stop", "Stop the play session and restore the edited scene", &EditorPlayConsoleCommands::runStop );
    SW_DEV_COMMAND( Step, "step", "step [frames]", "Advance the play session by N frames, then pause", &EditorPlayConsoleCommands::runStep );
} // namespace sw::editor
