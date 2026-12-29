#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Leaderboard/Server/LeaderboardScoreSink.h"

#include "Game/Framework/Kits/Feature/Online/Leaderboard/Server/LeaderboardLogic.h"

#include "Foundation/Network/Request/NetRequestClient.h"

namespace sw
{
    LeaderboardScoreSink::LeaderboardScoreSink( LeaderboardLogic& service )
        : _service{ service }
    {
    }

    LeaderboardResult LeaderboardScoreSink::submitScore( string_view boardID, AccountID accountID, int64 score, const NetIdempotencyKey& idempotencyKey, UnixMilliseconds now )
    {
        if ( accountID == kInvalidAccountID || idempotencyKey.isValid() == false )
            return LeaderboardResult::NotAllowed;
        if ( _service.findBoard( boardID ) == nullptr )
            return LeaderboardResult::UnknownBoard;
        _service.submitScore( boardID, accountID, string_view{}, score, idempotencyKey, now, kRequestTag ); // 표시 이름은 로직이 계정 이름 색인에서 채운다
        return LeaderboardResult::Ok;
    }

    LeaderboardResult LeaderboardScoreSink::addStat( string_view statName, AccountID accountID, int64 delta, const NetIdempotencyKey& idempotencyKey, UnixMilliseconds now )
    {
        const bool bNamed = accountID != kInvalidAccountID && LeaderboardNameRule::isValidID( statName );
        if ( bNamed == false || idempotencyKey.isValid() == false )
            return LeaderboardResult::NotAllowed;
        _service.changeStat( accountID, string_view{}, statName, delta, LeaderboardScoreUpdateMode::Sum, idempotencyKey, now, kRequestTag );
        return LeaderboardResult::Ok;
    }
} // namespace sw
