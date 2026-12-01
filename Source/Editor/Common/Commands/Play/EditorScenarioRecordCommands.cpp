/**
 * @file EditorScenarioRecordCommands.cpp
 * @brief 시나리오 녹화 — 실행 중 입력을 `.scenario.xml` 로 기록합니다. 개발 명령 `scenario.record start <path>` · `scenario.record stop` 과 Edit 메뉴 커맨드 하나입니다.
 * @details 녹화는 엔진의 `ScenarioRecorder` 가 하고, 여기서는 UI 프레임마다 입력 프레임을 넘기고(프레임 단계) 결과를 파일로 씁니다.
 *          출력 경로는 `Saved/Automation/` 아래의 상대 경로(`.scenario.xml`)로 제한합니다. 기대(Expect) 단계는 녹화 뒤 손으로 더합니다.
 */
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/String/StringBuilder.h"

#include "DevTools/Client/Automation/Scenario/ScenarioRecorder.h"

#include "Editor/Common/Asset/AssetWriter.h"
#include "Editor/Common/Commands/EditorCommandSubsystem.h"
#include "Editor/Common/Config/EditorIconGlyphTable.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Layout/EditorStateSubsystem.h"
#include "Editor/Common/Workspace/View/EditorFrameStepRegistration.h"

#include "Engine/Automation/Scenario/AutomationScenario.h"
#include "Engine/Config/GameTimeScaleSubsystem.h"
#include "Engine/Console/DevCommandRegistrySubsystem.h"
#include "Engine/Input/InputSubsystem.h"
#include "Engine/Window/GenericWindow.h"
#include "Engine/Window/MainWindowSubsystem.h"

namespace sw::editor
{
    namespace
    {
        struct EditorScenarioRecordCommandsInternal
        {
            /// @brief 메뉴 커맨드가 쓰는 출력 경로입니다.
            [[nodiscard]] static string makeDefaultOutputPath()
            {
                StringBuilder<constant::buffer::kMax256> pathBuilder;
                pathBuilder.appendFormat( "%#/Recorded/recorded.scenario.xml", kAutomationOutputFolder );
                return string( pathBuilder.view() );
            }

            /** @brief 녹화가 프레임 사이에 들고 있는 상태입니다. 에디터 범위의 상태 저장소가 소유한다. */
            struct RecordState
            {
                ScenarioRecorder _recorder{};
                string           _outputPath{}; ///< 녹화가 끝나면 쓸 경로(`Saved/Automation/…` 글)
            };

            static RecordState& getState() { return getEditorState<RecordState>(); }

            [[nodiscard]] static bool startRecording( const string& path, string& outReply )
            {
                if ( ScenarioRecorder::isAllowedOutputPath( path ) == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "output must be a relative path under Saved/Automation/ ending in .scenario.xml, got '%#'", path );
                    outReply = string( replyBuilder.view() );
                    return false;
                }
                getState()._recorder.start();
                getState()._outputPath = path;
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "recording input to %#", path );
                outReply = string( replyBuilder.view() );
                return true;
            }

            [[nodiscard]] static bool stopRecording( string& outReply )
            {
                if ( getState()._recorder.isRecording() == false )
                {
                    outReply = "not recording";
                    return false;
                }
                ScenarioRecordOptions options;
                options._name                       = PathText::removeExtension( PathText::removeExtension( PathText::getFileNamePart( getState()._outputPath ) ) ); // a.scenario.xml → a
                const GenericWindow* pWindow        = editor::getSubsystem<MainWindowSubsystem>().getWindow();
                options._clientWidth                = pWindow != nullptr ? pWindow->getWidth() : 0;
                options._clientHeight               = pWindow != nullptr ? pWindow->getHeight() : 0;
                const ScenarioRecordOutput output   = getState()._recorder.stop( options );
                const AbsolutePath         diskPath = ScenarioRecorder::makeOutputDiskPath( getState()._outputPath );
                AssetWriter                writer;
                if ( writer.writeText( diskPath, output._xmlText ) != AssetWriteResult::Written )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "could not write '%#'", getState()._outputPath );
                    outReply = string( replyBuilder.view() );
                    return false;
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "wrote %# (%# steps, %# events skipped)", getState()._outputPath, output._writtenStepCount, output._skippedEventCount );
                outReply = string( replyBuilder.view() );
                return true;
            }

            static DevCommandResult runRecord( const vector<string>& listArgument )
            {
                string reply;
                if ( listArgument.size() == 2 && listArgument[0] == "start" )
                {
                    const bool bStarted = startRecording( listArgument[1], reply );
                    return DevCommandRegistrySubsystem::makeResult( bStarted, std::move( reply ) );
                }
                if ( listArgument.size() == 1 && listArgument[0] == "stop" )
                {
                    const bool bStopped = stopRecording( reply );
                    return DevCommandRegistrySubsystem::makeResult( bStopped, std::move( reply ) );
                }
                return DevCommandFailure::invalidArguments();
            }

            /** @brief 메뉴 커맨드 — 녹화 중이 아니면 기본 경로로 시작하고, 녹화 중이면 멈추고 씁니다. */
            static void runToggle()
            {
                string     reply;
                const bool bOk = getState()._recorder.isRecording() ? stopRecording( reply ) : startRecording( makeDefaultOutputPath(), reply );
                if ( bOk )
                    SW_LOG_INFO_ID( "EditorScenarioRecord.Reply", "%#", reply.c_str() );
                else
                    SW_LOG_WARNING_ID( "EditorScenarioRecord.Failed", "%#", reply.c_str() );
            }

            /** @brief 프레임 단계 — 녹화 중이면 이번 입력 프레임의 이벤트를 엔진 프레임의 실제 경과(재생과 같은 시계)와 함께 넘깁니다. */
            static void runFrame()
            {
                if ( getState()._recorder.isRecording() == false )
                    return;
                getState()._recorder.update( editor::getSubsystem<InputSubsystem>(), editor::getSubsystem<GameTimeScaleSubsystem>().getUnscaledDeltaTime().count() );
            }
        };
    } // namespace

    SW_DEV_COMMAND( ScenarioRecord, "scenario.record", "scenario.record start <Saved/Automation/...scenario.xml> | stop",
                    "Record live input into a scenario file (input steps only; add Expect steps by hand)", &EditorScenarioRecordCommandsInternal::runRecord );

    SW_EDITOR_FRAME_STEP( ScenarioRecord, "scenarioRecord", EditorFrameStepOrder::kCommands - 50, &EditorScenarioRecordCommandsInternal::runFrame );

    SW_EDITOR_COMMAND( ToggleScenarioRecord, "automation.toggleScenarioRecord", &EditorScenarioRecordCommandsInternal::runToggle, nullptr, NoScene, nullptr );
} // namespace sw::editor
