#include "pch.h"

#include "Editor/Panels/Session/Multiplayer/Model/MultiplayerSyncClientQuery.h"

#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"

#include "Editor/Base/Workspace/NetPlay/EditorNetPlaySessionSubsystem.h"

namespace sw::editor
{
    MultiplayerSyncClientQuery::MultiplayerSyncClientQuery()
        : _pendingProcesses{}
        , _pendingReportCounts{}
        , _objectPendingProcesses{}
        , _objectPendingCounts{}
        , _objectTicks{}
        , _objectLists{}
        , _pendingWatches{}
        , _objectWatch{}
        , _errorText{}
        , _bObjectRequest{ SW_FALSE }
    {
        // 칸 수가 바뀌어도 모든 칸이 "기다리지 않음(-1)" 으로 시작한다.
        for ( int32 sourceIndex = 0; sourceIndex < EditorStateHashComparer::kSourceCount; ++sourceIndex )
        {
            _pendingProcesses[sourceIndex]       = constant::invalid_index::kInt32;
            _objectPendingProcesses[sourceIndex] = constant::invalid_index::kInt32;
        }
    }

    bool MultiplayerSyncClientQuery::requestClientHistory( IEditorNetPlayProcesses& processes, const EditorStateHashComparer& compare, int32 sourceIndex, int32 processIndex )
    {
        const EditorNetPlayProcessStatus&        status  = processes.getProcessStatus( processIndex );
        const string&                            channel = compare.getHashChannel();
        StringBuilder<constant::buffer::kMax256> commandBuilder;
        commandBuilder.appendFormat( "state.hashline %#", kClientHistoryTicks );
        if ( channel != StateHashHistorySubsystem::kSceneChannelName )
            commandBuilder.appendFormat( " %#", channel );
        const string command = commandBuilder.toString();
        if ( processes.sendProcessCommand( processIndex, command ) == false )
        {
            SW_LOG_WARNING_ID( "MultiplayerSync.SyncCouldNotAsk", "Sync could not ask %# for its history (the process has exited)", status._label );
            return false;
        }
        _pendingProcesses[sourceIndex]    = processIndex;
        _pendingReportCounts[sourceIndex] = status._stateHashReportCount;
        _pendingWatches[sourceIndex].restart();
        _errorText.clear();
        return true;
    }

    void MultiplayerSyncClientQuery::pollHistory( const IEditorNetPlayProcesses& processes, EditorStateHashComparer& compare, Duration timeout )
    {
        for ( int32 sourceIndex = 0; sourceIndex < EditorStateHashComparer::kSourceCount; ++sourceIndex )
        {
            const int32 processIndex = _pendingProcesses[sourceIndex];
            if ( processIndex < 0 )
                continue;
            if ( processes.isRunning() == false )
            {
                _pendingProcesses[sourceIndex] = constant::invalid_index::kInt32; // 세션이 끝났다 — 답이 올 곳이 없다
                continue;
            }
            const EditorNetPlayProcessStatus& status = processes.getProcessStatus( processIndex );
            if ( status._stateHashReportCount == _pendingReportCounts[sourceIndex] )
            {
                // 클라이언트는 잘못된 질문에 오류 줄로 답하고 그 답은 이력 답 수를 늘리지 않는다 - 상한 없이 기다리면 영원히 대기 상태로 남는다.
                if ( _pendingWatches[sourceIndex].getElapsed() >= timeout )
                {
                    _pendingProcesses[sourceIndex] = constant::invalid_index::kInt32;
                    StringBuilder<constant::buffer::kMax256> errorTextBuilder;
                    errorTextBuilder.appendFormat( "Timed out waiting for %#'s history (no valid answer within %# ms)", status._label, timeout.toMilliseconds() );
                    _errorText = errorTextBuilder.toString();
                    SW_LOG_WARNING_ID( "MultiplayerSync.Sync", "Sync %#", _errorText );
                }
                continue;
            }
            _pendingProcesses[sourceIndex] = constant::invalid_index::kInt32;
            string report;
            StateHashHistorySubsystem::writeReport( status._stateHashes, report );
            if ( compare.loadFromReport( sourceIndex, status._label, report ) == false )
                SW_LOG_WARNING_ID( "MultiplayerSync.SyncCouldNotTake", "Sync could not take %#'s history: %#", status._label, compare.getLastError() );
            else
                compare.setClientOrigin( sourceIndex, processIndex );
        }
    }

    void MultiplayerSyncClientQuery::startObjectCompare( IEditorNetPlayProcesses& processes, EditorStateHashComparer& compare, Duration timeout )
    {
        _bObjectRequest    = SW_FALSE;
        uint64 channelTick = 0;
        // 채널(서버) 칸을 먼저 읽어 그 틱을 안다 — 클라이언트에는 그 틱 이상의 답만 받는다(멈춘 서버를 클라이언트가 아직 따라오는 중일 수 있다).
        for ( int32 sourceIndex = 0; sourceIndex < EditorStateHashComparer::kSourceCount; ++sourceIndex )
        {
            _objectPendingProcesses[sourceIndex] = constant::invalid_index::kInt32;
            if ( compare.getClientOrigin( sourceIndex ) >= 0 )
                continue;
            if ( compare.readObjectsFromChannel( sourceIndex, _objectTicks[sourceIndex], _objectLists[sourceIndex] ) == false )
            {
                SW_LOG_WARNING_ID( "MultiplayerSync.SyncCouldNotCompare", "Sync could not compare objects: %#", compare.getLastError() );
                return;
            }
            channelTick = _objectTicks[sourceIndex] > channelTick ? _objectTicks[sourceIndex] : channelTick;
        }
        for ( int32 sourceIndex = 0; sourceIndex < EditorStateHashComparer::kSourceCount; ++sourceIndex )
        {
            const int32 processIndex = compare.getClientOrigin( sourceIndex );
            if ( processIndex < 0 )
                continue;
            // 클라이언트는 디버그 채널이 없다 - 표준 입력의 한 줄 답(`state.objectline`)을 기다린다.
            const uint32 reportCount = processes.isRunning() ? processes.getProcessStatus( processIndex )._objectHashReportCount : 0;
            if ( processes.isRunning() == false || processes.requestObjectHashes( processIndex, channelTick ) == false )
            {
                SW_LOG_WARNING_ID( "MultiplayerSync.SyncCouldNotAsk2", "Sync could not ask slot %# for its object hashes (the session or the process is gone)", sourceIndex );
                return;
            }
            _objectPendingProcesses[sourceIndex] = processIndex;
            _objectPendingCounts[sourceIndex]    = reportCount;
        }
        _bObjectRequest = SW_TRUE;
        _errorText.clear();
        _objectWatch.restart();
        pollObjects( processes, compare, timeout ); // 채널 칸뿐이면 바로 견준다
    }

    void MultiplayerSyncClientQuery::pollObjects( const IEditorNetPlayProcesses& processes, EditorStateHashComparer& compare, Duration timeout )
    {
        if ( _bObjectRequest == SW_FALSE )
            return;
        bool bAllIn = true;
        for ( int32 sourceIndex = 0; sourceIndex < EditorStateHashComparer::kSourceCount; ++sourceIndex )
        {
            const int32 processIndex = _objectPendingProcesses[sourceIndex];
            if ( processIndex < 0 )
                continue;
            if ( processes.isRunning() == false )
            {
                _bObjectRequest = SW_FALSE; // 세션이 끝났다 - 답이 올 곳이 없다
                return;
            }
            const EditorNetPlayProcessStatus& status = processes.getProcessStatus( processIndex );
            if ( status._objectHashReportCount == _objectPendingCounts[sourceIndex] )
            {
                bAllIn = false;
                continue;
            }
            _objectTicks[sourceIndex]            = status._objectHashTick;
            _objectLists[sourceIndex]            = status._objectHashes;
            _objectPendingProcesses[sourceIndex] = constant::invalid_index::kInt32;
        }
        if ( bAllIn == false )
        {
            if ( _objectWatch.getElapsed() >= timeout )
            {
                _bObjectRequest = SW_FALSE;
                StringBuilder<constant::buffer::kMax256> errorTextBuilder;
                errorTextBuilder.appendFormat( "Timed out waiting for the object hashes (no valid answer within %# ms)", timeout.toMilliseconds() );
                _errorText = errorTextBuilder.toString();
                SW_LOG_WARNING_ID( "MultiplayerSync.Sync", "Sync %#", _errorText );
            }
            return;
        }
        _bObjectRequest = SW_FALSE;
        if ( compare.compareObjects( _objectTicks[0], _objectLists[0], _objectTicks[1], _objectLists[1] ) == false )
            SW_LOG_WARNING_ID( "MultiplayerSync.SyncCouldNotCompare", "Sync could not compare objects: %#", compare.getLastError() );
    }

    void MultiplayerSyncClientQuery::poll( IEditorNetPlayProcesses& processes, EditorStateHashComparer& compare, Duration timeout )
    {
        pollHistory( processes, compare, timeout );
        pollObjects( processes, compare, timeout );
    }
} // namespace sw::editor
