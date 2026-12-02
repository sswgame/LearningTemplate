#include "pch.h"

#include "Engine/Replay/ReplayLaunchSubsystem.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/Log/Logger.h"

#include "Engine/Foundation/EngineSubsystemRegistration.h"
#include "Engine/Foundation/EngineSubsystems.h"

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
        const CommandLine* const pCommandLine = engine::findSubsystem<CommandLine>();
        if ( pCommandLine == nullptr )
            return true; // 명령줄 없이 선 범위(테스트 하네스)는 요청도 없다
        const CommandLine& commandLine = *pCommandLine;
        (void)commandLine.getArgument( CommandLineArgument::REPLAY, _playPath ); // 경로 인자는 받을 때 절대화했고 빈 값은 명령줄이 거절했다
        (void)commandLine.getArgument( CommandLineArgument::REPLAY_RECORD, _recordPath );
        bool bExitAfterPlay = false;
        (void)commandLine.getArgument( CommandLineArgument::REPLAY_EXIT, bExitAfterPlay );
        _bExitAfterPlay   = bExitAfterPlay ? SW_TRUE : SW_FALSE;
        int32 recordTicks = 0;
        (void)commandLine.getArgument( CommandLineArgument::REPLAY_RECORD_TICKS, recordTicks );
        if ( recordTicks < 0 || ( recordTicks > 0 && _recordPath.empty() ) )
        {
            SW_LOG_ERROR_ID( "ReplayLaunch.RecordTicksInvalid", "-replayRecordTicks=%# needs -replayRecord=<file> and a tick count of 0 or more", recordTicks );
            return false;
        }
        _recordTickLimit = static_cast<uint32>( recordTicks );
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
} // namespace sw

namespace sw
{
    // 명령줄의 리플레이 요청 — 게임의 리플레이 세션이 읽는다.
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( ReplayLaunchSubsystem, GameVisible, Process, Shared, (), SW_ENGINE_DEFAULT_FACTORY( ReplayLaunchSubsystem ) );
} // namespace sw
