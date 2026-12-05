#include "pch.h"

#include "Editor/Panels/OutputLog/Model/OutputLogViewModel.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationSessionSubsystem.h"

#include "Editor/Common/Commands/Asset/EditorAssetFileCommands.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Common/Workspace/Undo/EditorUICommandQueueSubsystem.h"

#include "Engine/Console/DevCommandRegistrySubsystem.h"

namespace sw::editor
{
    bool OutputLogViewModel::isPlayStopped()
    {
        return EditorPlaySessionSubsystem::getUIState().isStopped();
    }

    bool OutputLogViewModel::isPlayRunning()
    {
        return EditorPlaySessionSubsystem::getUIState().isPlaying() && EditorPlaySessionSubsystem::getUIState().isPaused() == false;
    }

    void OutputLogViewModel::pausePlay()
    {
        EditorUICommandQueueSubsystem::postToEditor( EditorUICommand::make( EditorUICommandKind::Pause ) ); // 이 UI 프레임 뒤 게임 틱 시작에 적용된다(UI 출력 계약)
    }

    bool OutputLogViewModel::showInFileExplorer( string_view absolutePath )
    {
        return EditorAssetFileCommands::showInFileExplorer( absolutePath );
    }

    shared_ptr<const AutomationLogPolicy> OutputLogViewModel::findScenarioLogPolicy()
    {
        const AutomationSessionSubsystem* const pSession = findSubsystem<AutomationSessionSubsystem>();
        return pSession != nullptr ? pSession->getLogPolicy() : nullptr;
    }

    namespace
    {
        struct ConsoleDevCommandsInternal
        {
            /** @brief `log.repeat` 한 번에 남길 수 있는 줄 수의 상한입니다(로그를 넘치게 하지 않는다). */
            static constexpr int32 kMaxRepeatCount = 1000;

            /** @brief `log.repeat <count> <warning|info> <text...>` — 같은 줄을 여러 번 남깁니다(Output Log 접기 테스트). */
            static DevCommandResult runLogRepeat( const vector<string>& listArgument )
            {
                if ( listArgument.size() < 3 )
                    return DevCommandFailure::invalidArguments();
                int32      count{ 0 };
                const bool bInvalidLogCount = StringUtil::parseInt( listArgument[0], count ) == false || count <= 0 || count > kMaxRepeatCount;
                if ( bInvalidLogCount )
                    return DevCommandFailure::invalidArguments();
                const bool bWarning = listArgument[1] == "warning";
                if ( bWarning == false && listArgument[1] != "info" )
                    return DevCommandFailure::invalidArguments();
                string text = listArgument[2];
                for ( size_t argumentIndex = 3; argumentIndex < listArgument.size(); ++argumentIndex )
                {
                    text += " ";
                    text += listArgument[argumentIndex];
                }
                for ( int32 lineIndex = 0; lineIndex < count; ++lineIndex )
                {
                    if ( bWarning )
                        SW_LOG_WARNING_ID( "Console.LogRepeat", "%#", text.c_str() );
                    else
                        SW_LOG_INFO_ID( "Console.LogRepeat", "%#", text.c_str() );
                }
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "logged %# lines", count );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }
        };
    } // namespace

    SW_DEV_COMMAND( LogRepeat, "log.repeat", "log.repeat <count> <warning|info> <text...>", "Write the same log line several times (Output Log Collapse checks)",
                    &ConsoleDevCommandsInternal::runLogRepeat );
} // namespace sw::editor
