#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/MatchmakingTypes.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"

namespace sw
{
    bool MatchmakingLimit::isValidMatchModeID( string_view modeID )
    {
        return StringUtil::isTokenText( modeID, MatchmakingLimit::kMaxIDSize, "_" );
    }

    string MatchModeDef::describeRuleErrors() const
    {
        // 값을 범위 안으로 맞춰 돌지 않는다. 팀 수 20 을 준 모드가 16 으로 돌면 아무도 모른다.
        vector<string> listError;
        if ( MatchmakingLimit::isValidMatchModeID( _modeID ) == false )
            listError.push_back( "모드 id 는 0-9 a-z _ 로 된 1~32자여야 합니다" );
        const string rangeError = ConfigRangeUtil::describeRangeErrors( *this );
        if ( rangeError.empty() == false )
        {
            listError.push_back( rangeError );
            return StringUtil::join( listError, "; " ); // 정원은 범위 안의 팀 수 · 팀 인원으로만 잰다
        }
        // 정원보다 큰 시작 인원의 방은 영영 시작하지 못한다. 정원이 로비 하한보다 작은 혼자 모드는 로비가 없어 기본값을 둔다
        const int32 capacity = MathUtil::max( computeMatchCapacity(), PartyLobbyLimit::kMinLobbySize );
        if ( _minStartMemberCount > capacity )
        {
            StringBuilder<constant::buffer::kMax256> message;
            message.appendFormat( "시작 인원(minStartMemberCount) %# 이 정원 %# 보다 큽니다", _minStartMemberCount, capacity );
            listError.push_back( message.toString() );
        }
        return StringUtil::join( listError, "; " );
    }

    int32 MatchModeDef::computeRatingWindow( Duration waited ) const
    {
        const int64 wholeSeconds = waited > Duration::zero() ? static_cast<int64>( waited.toSeconds() ) : 0; // 창은 지난 온전한 초마다 넓힌다
        const int64 window       = static_cast<int64>( _baseRatingWindow ) + wholeSeconds * _ratingWindowPerSecond;
        return static_cast<int32>( MathUtil::min<int64>( window, _maxRatingWindow ) );
    }

    bool PartySnapshot::hasMember( AccountID accountID ) const
    {
        return VectorUtil::contains( _listMemberID, accountID );
    }

    bool LobbySnapshot::hasMember( AccountID accountID ) const
    {
        return VectorUtil::containsBy<&LobbyMember::_accountID>( _listMember, accountID );
    }

    bool LobbySnapshot::isBanned( AccountID accountID ) const
    {
        return _voteKickState.isBanned( accountID );
    }

    bool LobbySnapshot::removeMember( AccountID accountID )
    {
        if ( VectorUtil::removeSingleBy<&LobbyMember::_accountID>( _listMember, accountID ) == 0 )
            return false;
        _voteKickState.removeVote( accountID );
        return true;
    }

    bool LobbySnapshot::kickMember( AccountID accountID, int32 maxBanCount )
    {
        if ( removeMember( accountID ) == false )
            return false;
        _voteKickState.ban( accountID, maxBanCount );
        return true;
    }

    bool LobbySnapshot::castKickVote( AccountID voterID, AccountID targetID, int32 minVoteCount )
    {
        return _voteKickState.cast( voterID, targetID, static_cast<int32>( _listMember.size() ) - 1, minVoteCount );
    }

    bool LobbySnapshot::isEveryoneReady() const
    {
        if ( static_cast<int32>( _listMember.size() ) < _minStartMemberCount )
            return false;
        for ( size_t index = 1; index < _listMember.size(); ++index )
        {
            if ( _listMember[index]._bReady == SW_FALSE )
                return false;
        }
        return true;
    }

    int32 MatchTicket::computeAverageRating() const
    {
        if ( _listMember.empty() )
            return 0;
        int64 ratingSum = 0;
        for ( const MatchMember& member : _listMember )
        {
            ratingSum += member._rating;
        }
        return static_cast<int32>( ratingSum / static_cast<int64>( _listMember.size() ) );
    }
} // namespace sw
