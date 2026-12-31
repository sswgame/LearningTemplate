/**
 * @file EditorScenarioRecordSubsystem.cpp
 * @brief 시나리오 녹화 — 실행 중 입력을 `.scenario.xml` 로 기록합니다. 개발 명령 `scenario.record start <path>` · `scenario.record stop` 과 Edit 메뉴 커맨드 하나입니다.
 * @details 녹화는 엔진의 `ScenarioRecorder` 가 하고, 여기서는 UI 프레임마다 입력 프레임을 넘기고(프레임 단계) 결과를 파일로 씁니다.
 *          기대(Expect) 단계는 녹화 뒤 손으로 더합니다.
 */
#include "pch.h"

#include "Editor/Base/Commands/Play/EditorScenarioRecordSubsystem.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Automation/Interface/AutomationScenario.h"
#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"
#include "Dev/Tools/Client/Automation/Runner/AutomationSessionSubsystem.h"
#include "Dev/Tools/Client/Automation/Scenario/ScenarioRecorder.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/View/EditorFrameStepRegistration.h"

#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/MainWindowSubsystem.h"

namespace sw::editor
{
    namespace
    {
        struct EditorScenarioRecordSubsystemInternal
        {
            /** @brief 기본 출력 경로 번호의 상한입니다. 다 찼으면 사람이 녹화 폴더를 비운다. */
            static constexpr uint32 kDefaultOutputNumberCount = 10000;

            /** @brief 녹화를 시작하고 결과를 만듭니다. */
            static DevCommandResult start( EditorScenarioRecordSubsystem& recorder, string_view path )
            {
                const expected<void> started = recorder.start( path );
                if ( started.has_value() == false )
                    return DevCommandFailure::make( started.error() );
                return DevCommandReply::okFormat( "recording input to %#", path );
            }

            static DevCommandResult runRecord( const vector<string>& listArgument )
            {
                EditorScenarioRecordSubsystem& recorder = editor::EditorSubsystem::getSubsystem<EditorScenarioRecordSubsystem>();
                if ( listArgument.size() == 2 && listArgument[0] == "start" )
                    return start( recorder, listArgument[1] );
                if ( listArgument.size() == 1 && listArgument[0] == "stop" )
                    return recorder.stop();
                return DevCommandFailure::invalidArguments();
            }

            /** @brief 메뉴 커맨드 — 녹화 중이 아니면 새 번호의 기본 경로로 시작하고, 녹화 중이면 멈추고 씁니다. */
            static void runToggle()
            {
                EditorScenarioRecordSubsystem& recorder = editor::EditorSubsystem::getSubsystem<EditorScenarioRecordSubsystem>();
                const DevCommandResult         result   = recorder.isRecording() ? recorder.stop() : start( recorder, EditorScenarioRecordSubsystemInternal::makeDefaultOutputPath() );
                if ( result.has_value() )
                    SW_LOG_INFO_ID( "EditorScenarioRecord.Reply", "%#", *result );
                else
                    SW_LOG_WARNING_ID( "EditorScenarioRecord.Failed", "%#", result.error()._reason );
            }

            /** @brief 프레임 단계 — 녹화 중이면 이번 입력 프레임의 이벤트를 엔진 프레임의 실제 경과(재생과 같은 시계)와 함께 넘깁니다. */
            static void runFrame()
            {
                EditorScenarioRecordSubsystem* const pRecorder = editor::EditorSubsystem::findSubsystem<EditorScenarioRecordSubsystem>(); // 확장 등록이 프레임 앞에 만든다
                if ( pRecorder == nullptr || pRecorder->isRecording() == false )
                    return;
                pRecorder->update( editor::EditorSubsystem::getSubsystem<InputSubsystem>(), editor::EditorSubsystem::getSubsystem<GameTimeScaleSubsystem>().getUnscaledDeltaTime() );
            }

            /** @brief 감시 값 `Editor.RecordedStepCount` 입니다. 마지막으로 쓴 녹화 파일을 시나리오로 다시 읽은 단계 수라, 읽히지 않는 파일이면 값이 없습니다. */
            [[nodiscard]] static bool tryGetRecordedStepCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const EditorScenarioRecordSubsystem* const pRecorder = editor::EditorSubsystem::findSubsystem<EditorScenarioRecordSubsystem>();
                const bool                                 bWritten  = pRecorder != nullptr && pRecorder->isRecording() == false;
                if ( bWritten == false || pRecorder->getOutputPath().empty() )
                    return false;
                string             text;
                AutomationScenario scenario;
                const bool         bRead = FileUtil::readTextFile( ScenarioRecorder::makeOutputDiskPath( pRecorder->getOutputPath() ), text ).has_value() &&
                                           scenario.parse( text, pRecorder->getOutputPath() ).has_value();
                if ( bRead == false )
                    return false;
                outValue = static_cast<float64>( scenario.getSteps().size() );
                return true;
            }

            /**
             * @brief 메뉴 커맨드가 쓰는 출력 경로 `Automation/Recorded/recorded-<번호>.scenario.xml` 입니다. 번호는 아직 파일이 없는 가장 작은 것이다.
             * @details 고정 이름이면 앞 녹화를 덮었다. 언리얼 스크린숏(`ScreenShot00000`)처럼 번호를 붙인다. 번호가 다 찼으면 빈 글이다.
             */
            static string makeDefaultOutputPath()
            {
                for ( uint32 number = 0; number < EditorScenarioRecordSubsystemInternal::kDefaultOutputNumberCount; ++number )
                {
                    StringBuilder<constant::buffer::kMax256> pathBuilder;
                    pathBuilder.appendFormat( "%#/Recorded/recorded-%#%#", kAutomationOutputFolder, number, AutomationScenario::kExtension );
                    if ( FileUtil::exists( ScenarioRecorder::makeOutputDiskPath( pathBuilder.view() ) ) == false )
                        return pathBuilder.toString();
                }
                return {};
            }
        };
    } // namespace

    SW_EDITOR_SUBSYSTEM( EditorScenarioRecordSubsystem );

    SW_DEV_COMMAND( ScenarioRecord, "scenario.record", "scenario.record start <Automation/...scenario.xml> | stop",
                    "Record live input into a scenario file (input steps only; add Expect steps by hand)", &EditorScenarioRecordSubsystemInternal::runRecord );

    SW_AUTOMATION_WATCH( editorRecordedStepCount, "Editor.RecordedStepCount", "Steps of the last recorded scenario file, read back from disk (fails when it does not parse)",
                         &EditorScenarioRecordSubsystemInternal::tryGetRecordedStepCount, Simulation );

    SW_EDITOR_REGISTER( EditorFrameStepRegistration, ScenarioRecord, { "scenarioRecord", EditorFrameStepOrder::kCommands - 50 }, &EditorScenarioRecordSubsystemInternal::runFrame );

    SW_EDITOR_COMMAND( ToggleScenarioRecord, "automation.toggleScenarioRecord", "Record Scenario (Start/Stop)",
                       "Records input while running to Automation/Recorded/recorded.scenario.xml. Press again to stop and write it",
                       EditorCommandInfo( "Editor", SW_EDITOR_ICON_NAME( "Camera" ) ).inMenu( EditorMenuType::Edit, 2910 ),
                       &EditorScenarioRecordSubsystemInternal::runToggle, nullptr, NoScene, nullptr );

    EditorScenarioRecordSubsystem::EditorScenarioRecordSubsystem()
        : _pRecorder{ make_unique<ScenarioRecorder>() }
        , _outputPath{}
    {
    }

    EditorScenarioRecordSubsystem::~EditorScenarioRecordSubsystem() = default;

    bool EditorScenarioRecordSubsystem::isRecording() const
    {
        return _pRecorder->isRecording();
    }

    expected<void> EditorScenarioRecordSubsystem::start( string_view outputPath )
    {
        if ( _pRecorder->isRecording() )
            return sw::unexpected( Error{ Error::Type::AlreadyExists, "already recording - stop it first", _outputPath } );
        if ( ScenarioRecorder::isAllowedOutputPath( outputPath ) == false )
            return sw::unexpected( Error{ Error::Type::InvalidArgument, "output must be a relative path under Automation/ ending in .scenario.xml", outputPath } );
        _pRecorder->start();
        _outputPath = string( outputPath );
        return {};
    }

    expected<DevCommandReply, DevCommandFailure> EditorScenarioRecordSubsystem::stop()
    {
        if ( _pRecorder->isRecording() == false )
            return DevCommandFailure::make( Error{ Error::Type::NotFound, "not recording", string_view{} } );
        ScenarioRecorder::RecordParams params;
        params._name                        = AutomationScenario::getScenarioStem( _outputPath );
        const MainWindowSubsystem* pWindows = editor::EditorSubsystem::findSubsystem<MainWindowSubsystem>(); // 에디터를 닫는 중이면 창이 먼저 내려갔을 수 있다
        const GenericWindow*       pWindow  = pWindows != nullptr ? pWindows->findWindow() : nullptr;
        params._clientWidth                 = pWindow != nullptr ? pWindow->getWidth() : 0;
        params._clientHeight                = pWindow != nullptr ? pWindow->getHeight() : 0;
        // 시나리오가 녹화를 켰으면 그 입력이 녹화할 내용이다 — 사람이 켠 녹화에는 가상 입력이 없다.
        const AutomationSessionSubsystem* pSession  = editor::EditorSubsystem::findSubsystem<AutomationSessionSubsystem>();
        params._bIncludeSynthetic                   = pSession != nullptr && pSession->isBusy();
        const ScenarioRecorder::RecordOutput output = _pRecorder->stop( params );
        AssetWriter                          writer{ AssetWriteBaseline::None };
        if ( writer.writeText( ScenarioRecorder::makeOutputDiskPath( _outputPath ), output._xmlText ) != AssetWriteResult::Written )
            return DevCommandFailure::make( Error{ Error::Type::ExternalFailure, "could not write the recording", _outputPath } );
        return DevCommandReply::okFormat( "wrote %# (%# steps, %# events skipped)", _outputPath, output._writtenStepCount, output._skippedEventCount );
    }

    void EditorScenarioRecordSubsystem::update( const InputSubsystem& input, RealSeconds deltaTime )
    {
        _pRecorder->update( input, deltaTime );
    }

    void EditorScenarioRecordSubsystem::finishOnExit()
    {
        if ( _pRecorder->isRecording() == false )
            return;
        const DevCommandResult written = stop();
        if ( written.has_value() )
            SW_LOG_INFO_ID( "EditorScenarioRecord.SavedOnExit", "Recording ended with the editor - %#", *written );
        else
            SW_LOG_WARNING_ID( "EditorScenarioRecord.LostOnExit", "Recording ended with the editor and could not be written: %#", written.error()._reason );
    }
} // namespace sw::editor
