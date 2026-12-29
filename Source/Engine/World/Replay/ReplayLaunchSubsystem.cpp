#include "pch.h"

#include "Engine/World/Replay/ReplayLaunchSubsystem.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"

namespace sw
{
    ReplayLaunchSubsystem::ReplayLaunchSubsystem()
        : _playPath{}
        , _recordPath{}
        , _recordTickLimit{ 0 }
        , _bExitAfterPlay{ SW_FALSE }
    {
    }

    bool ReplayLaunchSubsystem::readCommandLine()
    {
        const CommandLine* const pCommandLine = engine::EngineScopeUtil::findSubsystem<CommandLine>();
        if ( pCommandLine == nullptr )
            return true; // 명령줄 없이 선 범위(테스트 하네스)는 요청도 없다
        const CommandLine& commandLine = *pCommandLine;
        commandLine.overrideIfGiven( CommandLineArgument::REPLAY, _playPath ); // 경로 인자는 받을 때 절대화했고 빈 값은 명령줄이 거절했다
        commandLine.overrideIfGiven( CommandLineArgument::REPLAY_RECORD, _recordPath );
        bool bExitAfterPlay = false;
        commandLine.overrideIfGiven( CommandLineArgument::REPLAY_EXIT, bExitAfterPlay );
        _bExitAfterPlay    = bExitAfterPlay ? SW_TRUE : SW_FALSE;
        uint32 recordTicks = 0; // 음수는 명령줄 범위 표가 거절했다
        commandLine.overrideIfGiven( CommandLineArgument::REPLAY_RECORD_TICKS, recordTicks );
        if ( recordTicks > 0 && _recordPath.empty() )
        {
            SW_LOG_ERROR_ID( "ReplayLaunch.RecordTicksInvalid", "-replayRecordTicks=%# needs -replayRecord=<file>", recordTicks );
            return false;
        }
        _recordTickLimit = recordTicks;
        if ( _playPath.empty() == false && _recordPath.empty() == false )
        {
            SW_LOG_ERROR_ID( "ReplayLaunch.PlayAndRecord", "-replay and -replayRecord cannot be given together - a replay that is playing is not recorded" );
            return false;
        }
        if ( bExitAfterPlay && _playPath.empty() )
        {
            SW_LOG_ERROR_ID( "ReplayLaunch.ExitWithoutPlay", "-replayExit needs -replay=<file> - there is no playback to wait for" );
            return false;
        }
        return true;
    }

    // 명령줄의 리플레이 요청 — 게임의 리플레이 세션이 읽는다.
    SW_ENGINE_SUBSYSTEM_SLOT( ReplayLaunchSubsystem );
    SW_ENGINE_SUBSYSTEM( ReplayLaunchSubsystem, Shared, engine::kDefaultSubsystemFactory );
} // namespace sw
