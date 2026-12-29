#include "pch.h"

#include "Editor/Panels/Session/Multiplayer/Model/MultiplayerConditionsViewModel.h"

#include "Core/Base/Constants.h"
#include "Core/Container/span.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/Deadline.h"
#include "Core/Time/IClock.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/NetPlay/EditorNetPlaySessionSubsystem.h"
#include "Editor/Panels/Session/Multiplayer/Model/MultiplayerSessionViewModel.h"

#include "Engine/System/Config/EngineDefaultAssets.h"

#include "Foundation/Network/Transport/Datagram/NetEmulationTransport.h"
#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    namespace
    {
        struct MultiplayerConditionsViewModelInternal
        {
            /** @brief `netplay.stats` 의 기본 시한(초)입니다. */
            static constexpr int32 kDefaultStatsWaitSeconds = 30;
            /** @brief `netplay.waitResent` 가 보고를 다시 묻는 간격입니다. 재전송은 벽시계 시한으로 일어나므로 시간 간격으로 묻습니다. */
            static constexpr Duration kResentPoll = Duration::fromMilliseconds( 200 );
            /** @brief 자식 프로세스에 보고를 묻는 명령입니다(`NetSessionSubsystem` 의 개발 명령). */
            static constexpr const utf8* kStatsCommand = "net.emulation stats";
            /** @brief 클라이언트 대상 글의 머리입니다(`client2`). */
            static constexpr string_view kClientPrefix = "client";

            /** @brief 돌고 있는 프로세스마다의 마지막 보고를 모읍니다. 재전송 · 버림은 합, 손실 · RTT 는 가장 큰 값입니다. */
            static NetEmulationReport sumReports( const EditorNetPlaySessionSubsystem& session )
            {
                NetEmulationReport total;
                for ( int32 processIndex = 0; processIndex < session.getProcessCount(); ++processIndex )
                {
                    const NetEmulationReport& report = session.getProcessStatus( processIndex )._emulationReport;
                    total._sentPacketCount += report._sentPacketCount;
                    total._droppedPacketCount += report._droppedPacketCount;
                    total._resentMessageCount += report._resentMessageCount;
                    total._connectionCount += report._connectionCount;
                    total._measuredLossPercent = MathUtil::max( total._measuredLossPercent, report._measuredLossPercent );
                    total._rttMilliseconds     = MathUtil::max( total._rttMilliseconds, report._rttMilliseconds );
                }
                return total;
            }

            /** @brief 모은 보고(`sumReports`)의 칸 @p TField 입니다(감시 값 `Editor.NetPlay*` 가 `MultiplayerSessionViewModel::tryGetSessionWatch` 로 읽는다). */
            template <auto TField>
            [[nodiscard]] static float64 getReportField( const EditorNetPlaySessionSubsystem& session )
            {
                return static_cast<float64>( sumReports( session ).*TField );
            }

            /** @brief `netplay.command <server|client<N>|clients|all|<번호>> <명령>` — 그 프로세스들의 표준 입력에 한 줄을 보냅니다(회선 조절 · 끊기 · 개발 명령). */
            static DevCommandResult runCommand( const vector<string>& listArgument )
            {
                EditorNetPlaySessionSubsystem* pSession = MultiplayerSessionViewModel::findRunningSession();
                if ( pSession == nullptr )
                    return DevCommandFailure::make( "no multiplayer session is running" );
                int32 firstIndex = 0;
                int32 lastIndex  = 0;
                if ( MultiplayerConditionsViewModelInternal::tryParseTarget( listArgument[0], pSession->getProcessCount(), firstIndex, lastIndex ) == false )
                    return DevCommandFailure::makeFormat( "no process '%#' (server, client<N>, clients, all)", listArgument[0] );
                const string command   = StringUtil::join( span<const string>( listArgument.data() + 1, listArgument.size() - 1 ), " " ); // 첫 낱말은 대상이다
                int32        sentCount = 0;
                for ( int32 processIndex = firstIndex; processIndex <= lastIndex; ++processIndex )
                {
                    sentCount += pSession->sendProcessCommand( processIndex, command ) ? 1 : 0;
                }
                return DevCommandReply::okOrFailureFormat( sentCount != 0, "sent to %# process(es): %#", sentCount, command );
            }

            /** @brief 모든 프로세스에 보고를 한 번 묻고 모두 답하거나 @p timeout 이 지날 때까지 기다립니다. 답한 수를 돌려줍니다. */
            static int32 requestStats( EditorNetPlaySessionSubsystem& session, Duration timeout, int32& outAskedCount )
            {
                const int32    processCount = session.getProcessCount();
                vector<uint32> listReportCount;
                listReportCount.reserve( static_cast<size_t>( processCount ) );
                outAskedCount = 0;
                for ( int32 processIndex = 0; processIndex < processCount; ++processIndex )
                {
                    listReportCount.push_back( session.getProcessStatus( processIndex )._emulationReportCount );
                    outAskedCount += session.sendProcessCommand( processIndex, kStatsCommand ) ? 1 : 0;
                }
                const int32 askedCount    = outAskedCount;
                int32       answeredCount = 0;
                session.updateUntil( timeout, [&]
                {
                    answeredCount = 0;
                    for ( int32 processIndex = 0; processIndex < processCount; ++processIndex )
                    {
                        answeredCount += session.getProcessStatus( processIndex )._emulationReportCount != listReportCount[static_cast<size_t>( processIndex )] ? 1 : 0;
                    }
                    return answeredCount >= askedCount;
                } );
                return answeredCount;
            }

            /** @brief `netplay stats from <답한 수> of <물은 수> process(es): ...` 답 줄입니다. 시나리오가 이 앞머리를 로그에서 찾습니다. */
            static DevCommandReply makeStatsReply( const EditorNetPlaySessionSubsystem& session, int32 answeredCount, int32 askedCount )
            {
                const NetEmulationReport total = sumReports( session );
                return DevCommandReply::okFormat( "netplay stats from %# of %# process(es): resent %#, dropped %#, measured loss %#%%", answeredCount, askedCount, total._resentMessageCount,
                                                  total._droppedPacketCount, static_cast<int32>( total._measuredLossPercent ) );
            }

            /**
             * @brief `netplay.stats [<초>]` — 돌고 있는 프로세스마다 `net.emulation stats` 를 묻고 모두 답할 때까지 이 프레임을 붙잡습니다.
             * @details 시나리오는 프레임 단위라 답이 언제 오는지 모른다(`netplay.wait` 와 같은 이유). 답은 감시 값 `Editor.NetPlay*` 가 읽는다.
             */
            static DevCommandResult runStats( const vector<string>& listArgument )
            {
                int32      seconds      = kDefaultStatsWaitSeconds;
                const bool bSecondsRead = listArgument.empty() || DevCommandRegistrySubsystem::readIntArgument( listArgument[0], 0, MathUtil::kMaxInt32, seconds );
                if ( bSecondsRead == false )
                    return DevCommandFailure::invalidArguments();
                EditorNetPlaySessionSubsystem* pSession = MultiplayerSessionViewModel::findRunningSession();
                if ( pSession == nullptr )
                    return DevCommandFailure::make( "no multiplayer session is running" );
                int32       askedCount    = 0;
                const int32 answeredCount = requestStats( *pSession, Duration::fromSeconds( seconds ), askedCount );
                // 시한 안에 모두 답하지 않았으면 실패다
                return DevCommandReply::okOrFailure( askedCount != 0 && answeredCount >= askedCount, makeStatsReply( *pSession, answeredCount, askedCount ).toString() );
            }

            /**
             * @brief `netplay.waitResent <수> <초>`: 프로세스들이 다시 보낸 신뢰 메시지의 합이 <수> 이상이 될 때까지 보고를 거듭 물으며 이 프레임을 붙잡습니다.
             * @details 재전송은 연결의 벽시계 시한으로 일어납니다. 프레임 수로 기다리면 프레임이 빠른 구성(Release)에서 시한이 오기 전에 묻습니다.
             *          그래서 시간으로 기다립니다. 시한(<초>)을 넘기면 마지막 보고를 까닭으로 실패합니다. 기본 시한은 두지 않습니다.
             */
            static DevCommandResult runWaitResent( const vector<string>& listArgument )
            {
                int32      wantedCount = 0;
                int32      seconds     = 0;
                const bool bParsed     = DevCommandRegistrySubsystem::readIntArgument( listArgument[0], 0, MathUtil::kMaxInt32, wantedCount ) &&
                                         DevCommandRegistrySubsystem::readIntArgument( listArgument[1], 0, MathUtil::kMaxInt32, seconds );
                if ( bParsed == false )
                    return DevCommandFailure::invalidArguments();
                EditorNetPlaySessionSubsystem* pSession = MultiplayerSessionViewModel::findRunningSession();
                if ( pSession == nullptr )
                    return DevCommandFailure::make( "no multiplayer session is running" );
                const Deadline deadline      = Deadline::after( ClockReference::realTime(), Duration::fromSeconds( seconds ) );
                int32          askedCount    = 0;
                int32          answeredCount = 0;
                bool           bReached      = false;
                while ( true )
                {
                    answeredCount = requestStats( *pSession, deadline.getRemaining(), askedCount );
                    bReached      = static_cast<int32>( sumReports( *pSession )._resentMessageCount ) >= wantedCount;
                    if ( bReached || deadline.isExpired() )
                        break;
                    pSession->updateUntil( kResentPoll, []
                    { return false; } );
                }
                const DevCommandReply stats = makeStatsReply( *pSession, answeredCount, askedCount );
                if ( bReached )
                    return DevCommandReply::okFormat( "%# (resent reached %#)", stats, wantedCount );
                return DevCommandFailure::makeFormat( "%# (resent stayed below %# for %# s)", stats, wantedCount, seconds );
            }

            /** @brief 조건에서 패널 값을 만듭니다(지연 · 흔들림 · 손실 · 대역폭 — 중복 · 순서 바꿈은 패널에 없다). */
            static MultiplayerConditionsViewModel::EmulationParams makeLinkParams( const NetEmulationConditions& conditions )
            {
                MultiplayerConditionsViewModel::EmulationParams emulationParams;
                emulationParams._latencyMilliseconds         = static_cast<float32>( conditions._latency.toSeconds() * constant::time::kMillisecondsPerSecond );
                emulationParams._jitterMilliseconds          = static_cast<float32>( conditions._jitter.toSeconds() * constant::time::kMillisecondsPerSecond );
                emulationParams._lossPercent                 = conditions._lossRate * constant::ratio::kPercent<float32>;
                emulationParams._bandwidthKilobytesPerSecond = conditions._bandwidthBytesPerSecond / static_cast<int32>( constant::memory::kBytesPerKilobyte );
                return emulationParams;
            }

            /** @brief 패널 값을 조건으로 바꿉니다. 패널에 없는 칸은 기본값입니다. */
            static NetEmulationConditions makeConditions( const MultiplayerConditionsViewModel::EmulationParams& emulationParams )
            {
                NetEmulationConditions conditions;
                conditions._latency                 = Duration::fromMilliseconds( MathUtil::max( 0.0f, emulationParams._latencyMilliseconds ) );
                conditions._jitter                  = Duration::fromMilliseconds( MathUtil::max( 0.0f, emulationParams._jitterMilliseconds ) );
                conditions._lossRate                = MathUtil::clamp( emulationParams._lossPercent, 0.0f, constant::ratio::kPercent<float32> ) / constant::ratio::kPercent<float32>;
                conditions._bandwidthBytesPerSecond = MathUtil::max( 0, emulationParams._bandwidthKilobytesPerSecond ) * static_cast<int32>( constant::memory::kBytesPerKilobyte );
                return conditions;
            }

            /** @brief `net.emulation <up|down|both> latency=… …` — 그 방향을 이 값으로 둡니다(앞 상태와 상관없이). */
            static string makeLinkCommand( NetEmulationDirection direction, const MultiplayerConditionsViewModel::EmulationParams& emulationParams )
            {
                StringBuilder<constant::buffer::kMax256> commandBuilder;
                commandBuilder.appendFormat( "net.emulation %# %#", EnumNameCache::getEnumText( direction ), makeConditions( emulationParams ).makeOverrideText() );
                return commandBuilder.toString();
            }

            /** @brief `net.emulation both <프리셋>` — 두 방향을 프리셋으로 둡니다(양쪽이 같은 값이면 왕복이 그 회선이다). */
            static string makePresetCommand( string_view presetName )
            {
                StringBuilder<constant::buffer::kMax256> commandBuilder;
                commandBuilder.appendFormat( "net.emulation %# %#", EnumNameCache::getEnumText( NetEmulationDirection::Both ), presetName );
                return commandBuilder.toString();
            }

            /** @brief `net.emulation spike <초>` — 그동안 보내고 받는 것을 모두 버립니다. */
            static string makeSpikeCommand( Duration spike )
            {
                utf8 arrBuffer[constant::buffer::kMax32];
                (void)StringUtil::formatNumber( arrBuffer, constant::buffer::kMax32, spike > Duration::zero() ? spike.toSecondsFloat32() : 0.0f );
                StringBuilder<constant::buffer::kMax256> commandBuilder;
                commandBuilder.appendFormat( "net.emulation spike %#", arrBuffer );
                return commandBuilder.toString();
            }

            /**
             * @brief 명령 대상 글(`server` · `client<N>` · `clients` · `all` · 프로세스 번호)을 프로세스 번호 구간으로 읽습니다.
             * @details 0 번이 서버이고 클라이언트 N 은 N 번이다. 구간이 비거나 없는 번호면 false 입니다.
             */
            static bool tryParseTarget( string_view text, int32 processCount, int32& outFirstIndex, int32& outLastIndex )
            {
                using Internal            = MultiplayerConditionsViewModelInternal;
                int32      firstIndex     = 0;
                int32      lastIndex      = constant::InvalidIndex::kInt32;
                int32      number         = 0;
                const bool bClientName    = text.size() > Internal::kClientPrefix.size() && text.substr( 0, Internal::kClientPrefix.size() ) == Internal::kClientPrefix &&
                                            StringUtil::parseInt( text.substr( Internal::kClientPrefix.size() ), number ) && number >= 1;
                const bool bProcessNumber = bClientName == false && StringUtil::parseInt( text, number ) && number >= 0;
                if ( text == "all" )
                {
                    lastIndex = processCount - 1;
                }
                else if ( text == "server" )
                {
                    lastIndex = 0;
                }
                else if ( text == "clients" )
                {
                    firstIndex = 1;
                    lastIndex  = processCount - 1;
                }
                else if ( bClientName || bProcessNumber )
                {
                    firstIndex = number;
                    lastIndex  = number;
                }
                else
                {
                    return false;
                }
                if ( firstIndex > lastIndex || lastIndex >= processCount )
                    return false;
                outFirstIndex = firstIndex;
                outLastIndex  = lastIndex;
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( editorNetPlayResentMessages, "Editor.NetPlayResentMessages",
                         "Reliable messages the multiplayer session's processes resent, as last reported (netplay.stats asks again)",
                         (&MultiplayerSessionViewModel::tryGetSessionWatch<&MultiplayerConditionsViewModelInternal::getReportField<&NetEmulationReport::_resentMessageCount>>),
                         Simulation );
    SW_AUTOMATION_WATCH( editorNetPlayEmulationDroppedPackets, "Editor.NetPlayEmulationDroppedPackets", "Packets the multiplayer session's line emulation dropped, as last reported",
                         (&MultiplayerSessionViewModel::tryGetSessionWatch<&MultiplayerConditionsViewModelInternal::getReportField<&NetEmulationReport::_droppedPacketCount>>),
                         Simulation );
    // 손실은 프로세스 가운데 가장 큰 값이다(연결 쪽 추정이 흉내를 따라가는지 본다).
    SW_AUTOMATION_WATCH( editorNetPlayMeasuredLossPercent, "Editor.NetPlayMeasuredLossPercent",
                         "Highest packet loss (%) a connection of the multiplayer session measured, as last reported",
                         (&MultiplayerSessionViewModel::tryGetSessionWatch<&MultiplayerConditionsViewModelInternal::getReportField<&NetEmulationReport::_measuredLossPercent>>),
                         Simulation );
    SW_DEV_COMMAND( NetPlayCommand, "netplay.command", "netplay.command <server|client<N>|clients|all> <command...>",
                    "Send a console line (net.emulation, net.disconnect, dev commands) to processes of the multiplayer session", &MultiplayerConditionsViewModelInternal::runCommand );
    SW_DEV_COMMAND( NetPlayStats, "netplay.stats", "netplay.stats [<seconds>]", "Ask every process of the multiplayer session for its net emulation stats and wait for the answers",
                    &MultiplayerConditionsViewModelInternal::runStats );
    SW_DEV_COMMAND( NetPlayWaitResent, "netplay.waitResent", "netplay.waitResent <count> <seconds>",
                    "Ask the multiplayer session's processes for stats again and again until they resent at least that many reliable messages or the seconds run out",
                    &MultiplayerConditionsViewModelInternal::runWaitResent );

    MultiplayerConditionsViewModel::MultiplayerConditionsViewModel()
        : _listLink{}
        , _presetTable{}
        , _sessionPort{ 0 }
        , _bPresetTableAttempted{ SW_FALSE }
        , _bPresetTableFailed{ SW_FALSE }
    {
    }

    void MultiplayerConditionsViewModel::gather( optional<int32> targetIndex, State& outState )
    {
        const EditorNetPlaySessionSubsystem& session = MultiplayerSessionViewModel::getSession();
        outState._bActive                            = targetIndex.has_value() && *targetIndex >= 0 && session.isRunning() ? SW_TRUE : SW_FALSE;
        if ( outState._bActive == SW_FALSE )
        {
            _listLink.clear();
            return;
        }
        if ( _sessionPort != session.getPort() )
        {
            _sessionPort = session.getPort();
            _listLink.clear();
        }
        _listLink.resize( static_cast<size_t>( session.getProcessCount() ) );
        const ProcessLink* pLink = findLink( *targetIndex );
        outState._up             = pLink != nullptr ? pLink->_up : EmulationParams{};
        outState._down           = pLink != nullptr ? pLink->_down : EmulationParams{};

        // 프리셋: 표 경로는 엔진 기본 에셋 표가 원본이다. 읽지 못하면(이유는 표가 알린다) 단추가 없을 뿐 슬라이더는 그대로 쓰고, 실패 표시를 남긴다.
        if ( _bPresetTableAttempted == SW_FALSE )
        {
            _bPresetTableAttempted = SW_TRUE;
            _bPresetTableFailed    = _presetTable.loadFromAsset( AssetID{ editor::EditorSubsystem::getSubsystem<const EngineDefaultAssets>()._netEmulationPresets.get() } ) ? SW_FALSE : SW_TRUE;
        }
        outState._bPresetTableFailed = _bPresetTableFailed;
        outState._listPresetLabel.resize( _presetTable._listPreset.size() );
        for ( size_t index = 0; index < _presetTable._listPreset.size(); ++index )
        {
            outState._listPresetLabel[index] = _presetTable._listPreset[index]._label;
        }
    }

    MultiplayerConditionsViewModel::ProcessLink* MultiplayerConditionsViewModel::findLink( int32 targetIndex )
    {
        return targetIndex >= 0 && static_cast<size_t>( targetIndex ) < _listLink.size() ? &_listLink[static_cast<size_t>( targetIndex )] : nullptr;
    }

    void MultiplayerConditionsViewModel::setLink( int32 targetIndex, const EmulationParams& up, const EmulationParams& down )
    {
        ProcessLink* pLink = findLink( targetIndex );
        if ( pLink == nullptr )
            return;
        pLink->_up   = up;
        pLink->_down = down;
    }

    void MultiplayerConditionsViewModel::sendLink( NetEmulationDirection direction, int32 targetIndex, bool bApplyToAll )
    {
        const ProcessLink* pLink = findLink( targetIndex );
        if ( pLink == nullptr )
            return;
        const EmulationParams params = direction == NetEmulationDirection::Down ? pLink->_down : pLink->_up;
        if ( bApplyToAll )
            setAllLinks( direction, params );
        sendToTargets( targetIndex, bApplyToAll, MultiplayerConditionsViewModelInternal::makeLinkCommand( direction, params ) );
    }

    void MultiplayerConditionsViewModel::setAllLinks( NetEmulationDirection direction, const EmulationParams& params )
    {
        // 모두에 보낸 값은 모든 프로세스의 패널 값이다. 대상 칸만 두면 다른 프로세스를 고를 때 보낸 적 없는 옛 값이 보였다(프리셋 모두 적용과 같은 규칙).
        for ( ProcessLink& link : _listLink )
        {
            if ( direction == NetEmulationDirection::Down )
                link._down = params;
            else
                link._up = params;
        }
    }

    void MultiplayerConditionsViewModel::applyPreset( size_t presetIndex, int32 targetIndex, bool bApplyToAll )
    {
        if ( presetIndex >= _presetTable._listPreset.size() )
            return;
        const NetEmulationPresetDef& preset     = _presetTable._listPreset[presetIndex];
        const NetEmulationConditions conditions = preset.makeConditions();
        const int32                  firstIndex = bApplyToAll ? 0 : targetIndex;
        const int32                  lastIndex  = bApplyToAll ? static_cast<int32>( _listLink.size() ) - 1 : targetIndex;
        for ( int32 processIndex = firstIndex; processIndex <= lastIndex; ++processIndex )
        {
            ProcessLink* pLink = findLink( processIndex );
            if ( pLink == nullptr )
                continue;
            pLink->_up   = MultiplayerConditionsViewModelInternal::makeLinkParams( conditions );
            pLink->_down = MultiplayerConditionsViewModelInternal::makeLinkParams( conditions );
        }
        sendToTargets( targetIndex, bApplyToAll, MultiplayerConditionsViewModelInternal::makePresetCommand( preset._name ) );
    }

    void MultiplayerConditionsViewModel::disconnect( int32 targetIndex, bool bApplyToAll )
    {
        sendToTargets( targetIndex, bApplyToAll, "net.disconnect" );
    }

    void MultiplayerConditionsViewModel::reconnect( int32 targetIndex, bool bApplyToAll )
    {
        sendToTargets( targetIndex, bApplyToAll, "net.reconnect" );
    }

    void MultiplayerConditionsViewModel::spike( Duration duration, int32 targetIndex, bool bApplyToAll )
    {
        sendToTargets( targetIndex, bApplyToAll, MultiplayerConditionsViewModelInternal::makeSpikeCommand( duration ) );
    }

    void MultiplayerConditionsViewModel::refreshStats( int32 targetIndex, bool bApplyToAll )
    {
        sendToTargets( targetIndex, bApplyToAll, MultiplayerConditionsViewModelInternal::kStatsCommand );
    }

    void MultiplayerConditionsViewModel::sendToTargets( int32 targetIndex, bool bApplyToAll, const string& command )
    {
        EditorNetPlaySessionSubsystem& session    = MultiplayerSessionViewModel::getSession();
        const int32                    firstIndex = bApplyToAll ? 0 : targetIndex;
        const int32                    lastIndex  = bApplyToAll ? session.getProcessCount() - 1 : targetIndex;
        for ( int32 processIndex = firstIndex; processIndex <= lastIndex; ++processIndex )
        {
            if ( session.sendProcessCommand( processIndex, command ) == false )
                SW_LOG_WARNING_ID( "MultiplayerConditions.CouldNotSendProcess", "Could not send '%#' to process %# - it has exited", command, processIndex );
        }
    }
} // namespace sw::editor
