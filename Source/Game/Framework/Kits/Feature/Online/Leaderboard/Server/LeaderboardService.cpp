#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Leaderboard/Server/LeaderboardService.h"

#include "Core/Serialization/BitWriter.h"

#include "Game/Framework/Kits/Feature/Online/Leaderboard/Runtime/LeaderboardProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Leaderboard/Server/LeaderboardScoreSink.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/AccountPresence.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlinePushRelay.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDirectory.h"

namespace sw
{
    LeaderboardService::LeaderboardService()
        : _listCompletionScratch{}
        , _listUnlockScratch{}
        , _pService{ nullptr }
        , _pDirectory{ nullptr }
        , _pPresence{ nullptr }
    {
    }

    void LeaderboardService::initialize( LeaderboardLogic* pService, const IAccountDirectory* pDirectory, AccountPresence* pPresence, MetricRegistry& metricRegistry )
    {
        _pService   = pService;
        _pDirectory = pDirectory;
        _pPresence  = pPresence;
        initializeCalls( metricRegistry, OnlineServerKitName::kLeaderboard, pService != nullptr );
    }

    void LeaderboardService::shutdown()
    {
        _calls.clear();
        _pService   = nullptr;
        _pDirectory = nullptr;
        _pPresence  = nullptr;
        setReady( false );
    }

    void LeaderboardService::handleCall( OnlineServerCall<LeaderboardMethod::GetTop> call, const OnlineCallContext& context, const LeaderboardTopRequest& request )
    {
        _pService->readTop( request._boardID, request._offset, request._count, context._now, call._callID );
    }

    void LeaderboardService::handleCall( OnlineServerCall<LeaderboardMethod::GetAround> call, const OnlineCallContext& context, const LeaderboardAroundRequest& request )
    {
        _pService->readAround( request._boardID, context._accountID, request._radius, context._now, call._callID );
    }

    void LeaderboardService::handleCall( OnlineServerCall<LeaderboardMethod::GetStats> call, const OnlineCallContext& context, const LeaderboardListPageRequest& request )
    {
        _pService->readStats( context._accountID, request._cursor, request._maxCount, call._callID );
    }

    void LeaderboardService::handleCall( OnlineServerCall<LeaderboardMethod::SubmitScore> call, const OnlineCallContext& context, const LeaderboardSubmitRequest& request )
    {
        const LeaderboardDef* pBoard = _pService->findBoard( request._boardID );
        if ( pBoard == nullptr || pBoard->_bClientSubmit == false )
        {
            LeaderboardSubmitReply reply;
            reply._result = pBoard == nullptr ? LeaderboardResult::UnknownBoard : LeaderboardResult::NotAllowed; // 점수는 서버가 낸다. 클라이언트가 낼 수 있는 보드가 아니면 거절한다
            (void)respond( call, reply );
            return;
        }
        AccountIdentity identity;
        if ( _pDirectory == nullptr || _pDirectory->tryGetIdentity( context._accountID, identity ) == false )
            identity._displayName.clear();
        _pService->submitScore( request._boardID, context._accountID, identity._displayName, request._score, context._idempotencyKey, context._now, call._callID );
    }

    void LeaderboardService::handleCall( OnlineServerCall<LeaderboardMethod::GetAchievements> call, const OnlineCallContext& context, const LeaderboardListPageRequest& request )
    {
        _pService->readAchievements( context._accountID, request._cursor, request._maxCount, call._callID );
    }

    void LeaderboardService::handleCall( OnlineServerCall<LeaderboardMethod::GetSeasonResult> call, const OnlineCallContext& context, const LeaderboardSeasonRequest& request )
    {
        _pService->readSeasonResult( request._boardID, request._seasonID, context._accountID, call._callID );
    }

    void LeaderboardService::handleCall( OnlineServerCall<LeaderboardMethod::GetScoresOf> call, const OnlineCallContext& context, const LeaderboardScoresRequest& request )
    {
        _pService->readScoresOf( request._boardID, request._listAccountID, context._now, call._callID );
    }

    void LeaderboardService::handleCall( OnlineServerCall<LeaderboardMethod::GetAchievementProgress> call, const OnlineCallContext& context, const OnlineNoBody& /*request*/ )
    {
        _pService->readAchievementProgress( context._accountID, call._callID );
    }

    void LeaderboardService::fillReply( LeaderboardSubmitReply& reply, LeaderboardCompletion& completion )
    {
        reply._score  = completion._score;
        reply._result = completion._result._result;
    }

    void LeaderboardService::fillReply( LeaderboardEntriesReply& reply, LeaderboardCompletion& completion )
    {
        reply._listEntry = std::move( completion._listEntry );
        reply._periodID  = completion._periodID;
        reply._result    = completion._result._result;
    }

    void LeaderboardService::fillReply( LeaderboardStatsReply& reply, LeaderboardCompletion& completion )
    {
        reply._listStat   = std::move( completion._listStat );
        reply._nextCursor = std::move( completion._nextCursor );
    }

    void LeaderboardService::fillReply( LeaderboardAchievementsReply& reply, LeaderboardCompletion& completion )
    {
        reply._listAchievement = std::move( completion._listAchievement );
        reply._nextCursor      = std::move( completion._nextCursor );
    }

    void LeaderboardService::fillReply( LeaderboardProgressReply& reply, LeaderboardCompletion& completion )
    {
        reply._listProgress = std::move( completion._listProgress );
    }

    void LeaderboardService::fillReply( LeaderboardSeasonReply& reply, LeaderboardCompletion& completion )
    {
        if ( completion._listEntry.empty() == false )
            reply._entry = completion._listEntry.front();
        reply._periodID = completion._periodID;
        reply._result   = completion._result._result;
    }

    void LeaderboardService::onAccountJoined( OnlineServiceHost& /*host*/, AccountID accountID )
    {
        if ( _pService != nullptr )
            _pService->retainStats( accountID ); // 매칭 실력이 메모리에서 읽는다
    }

    void LeaderboardService::onAccountLeft( OnlineServiceHost& /*host*/, AccountID accountID )
    {
        if ( _pService != nullptr )
            _pService->releaseStats( accountID );
    }

    void LeaderboardService::onServiceTick( OnlineServiceHost& host, UnixMilliseconds now )
    {
        if ( _pService == nullptr )
            return;
        _pService->removeDeletedAccountsFromCache( now );
        _calls.publishPendingCount();
        _listCompletionScratch.clear();
        _pService->takeCompletions( _listCompletionScratch );
        for ( LeaderboardCompletion& completion : _listCompletionScratch )
        {
            if ( completion._requestTag == LeaderboardScoreSink::kRequestTag )
            {
                // 게임 서버의 제출이라 답할 호출이 없다 — 남지 못한 점수를 소리 없이 잃지 않게 로그에 남긴다.
                if ( completion._result == LeaderboardResult::Ok && completion._operation == LeaderboardOperation::StatChange )
                {
                    SW_LOG_INFO_ID( "Leaderboard.ServerStatStored", "Leaderboard: 게임 서버의 통계를 저장했다 - 누적 %#", completion._score );
                }
                else if ( completion._result == LeaderboardResult::Ok )
                {
                    SW_LOG_INFO_ID( "Leaderboard.ServerScoreStored", "Leaderboard: the game server's score is stored - best %#", completion._score );
                }
                else
                {
                    SW_LOG_ERROR_ID( "Leaderboard.ServerScoreLost", "Leaderboard: the game server's score could not be stored (error %#, result %#)", completion._result._errorCode,
                                     static_cast<int32>( completion._result._result ) );
                }
                continue;
            }
            (void)completeByMethod( completion._requestTag, completion ); // 요청 태그가 0이면(내부에서 건 작업) 버린다. 연결이 닫혔으면 호스트가 버린다
        }

        _listUnlockScratch.clear();
        _pService->pollAchievementUnlocks( _listUnlockScratch );
        for ( const AchievementUnlock& unlock : _listUnlockScratch )
        {
            sendPushOrRelay( host, _pPresence, unlock._accountID, LeaderboardPushID::Achievement, unlock._state );
        }
    }

    // 다른 서버에 접속한 계정에게 가는 알림이다. 받는 서버가 이 항목으로 자기 빌드의 번호와 B 를 만든다(OnlinePushRelay.h).
    const OnlinePushRelayEntry kLeaderboardAchievementRelay{ "Leaderboard.Achievement", LeaderboardMethod::Achievement{}, LeaderboardProtocol::MessageTypes{} };
} // namespace sw
