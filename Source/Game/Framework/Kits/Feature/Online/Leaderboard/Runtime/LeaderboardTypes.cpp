#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Leaderboard/Runtime/LeaderboardTypes.h"

#include "Core/Base/Constants.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"

namespace sw
{
    namespace
    {
        struct LeaderboardTypesInternal
        {
            /** @brief 시즌 보드의 시즌 하나에서 어긴 규칙을 @p outListError 에 더합니다. 시즌 번호는 앞선 시즌과 겹치지 않아야 합니다. */
            static void collectSeasonErrors( const LeaderboardDef& board, size_t seasonIndex, vector<string>& outListError )
            {
                const LeaderboardSeason& season = board._listSeason[seasonIndex];
                const auto               add    = [&]( const utf8* pRule )
                {
                    StringBuilder<constant::buffer::kMax256> message;
                    message.appendFormat( "시즌 %#: %#", season._seasonID, pRule );
                    outListError.push_back( message.toString() );
                };
                const string rangeError = ConfigRangeUtil::describeRangeErrors( season );
                if ( rangeError.empty() == false )
                    add( rangeError.c_str() );
                if ( board.findSeason( season._seasonID ) != &season )
                    add( "같은 번호의 시즌이 이미 있습니다" );
                if ( season._start.count() < 0 || season._end <= season._start )
                    add( "시작(startMs)이 0 이상이고 끝(endMs)보다 앞서야 합니다" );
                if ( board._bClientSubmit && season._listRewardTier.empty() == false )
                    add( "클라이언트가 점수를 내는 보드(clientSubmit)는 시즌 보상을 줄 수 없습니다" );
                for ( const LeaderboardRewardTier& tier : season._listRewardTier )
                {
                    const string tierRangeError = ConfigRangeUtil::describeRangeErrors( tier );
                    if ( tierRangeError.empty() == false )
                        add( tierRangeError.c_str() );
                    if ( tier._assetID.isEmpty() || tier._mailTitleKey.empty() )
                        add( "보상 구간은 자산(asset)과 우편 제목(mailTitle)이 있어야 합니다" );
                }
            }
        };
    } // namespace

    bool LeaderboardNameRule::isValidID( string_view id )
    {
        return StringUtil::isTokenText( id, LeaderboardLimit::kMaxIDSize, "_" );
    }

    string LeaderboardDef::describeRuleErrors() const
    {
        vector<string> listError;
        if ( LeaderboardNameRule::isValidID( _boardID ) == false )
            listError.push_back( "보드 id 는 0-9 a-z _ 로 된 1~32자여야 합니다" );
        if ( _sourceStat.empty() == false && LeaderboardNameRule::isValidID( _sourceStat ) == false )
            listError.push_back( "통계 이름(sourceStat)은 0-9 a-z _ 로 된 1~32자여야 합니다" );
        const string rangeError = ConfigRangeUtil::describeRangeErrors( *this ); // 시즌 목록은 칸이 아니라 아래에서 시즌마다 본다
        if ( rangeError.empty() == false )
            listError.push_back( rangeError );
        const bool bKnownEnums = _order < LeaderboardSortOrder::Count && _update < LeaderboardScoreUpdateMode::Count && _reset < LeaderboardResetPeriod::Count;
        if ( bKnownEnums == false )
            listError.push_back( "순서 · 갱신 · 초기화 값이 열거 밖입니다" );
        // 통계에 연결된 보드는 통계의 누적값을 받는다 — Sum 이면 누적값을 또 더해 부풀린다.
        if ( _sourceStat.empty() == false && _update == LeaderboardScoreUpdateMode::Sum )
            listError.push_back( "통계에 연결된 보드(sourceStat)는 Sum 으로 갱신할 수 없습니다" );
        if ( _reset != LeaderboardResetPeriod::Season && _listSeason.empty() == false )
            listError.push_back( "시즌 목록은 초기화가 Season 인 보드에만 둡니다" );
        for ( size_t seasonIndex = 0; seasonIndex < _listSeason.size(); ++seasonIndex )
        {
            LeaderboardTypesInternal::collectSeasonErrors( *this, seasonIndex, listError );
        }
        return StringUtil::join( listError, "; " );
    }

    string OnlineAchievementDef::describeRuleErrors() const
    {
        vector<string> listError;
        if ( LeaderboardNameRule::isValidID( _achievementID ) == false )
            listError.push_back( "업적 id 는 0-9 a-z _ 로 된 1~32자여야 합니다" );
        if ( LeaderboardNameRule::isValidID( _statName ) == false )
            listError.push_back( "통계 이름(stat)은 0-9 a-z _ 로 된 1~32자여야 합니다" );
        const string rangeError = ConfigRangeUtil::describeRangeErrors( *this );
        if ( rangeError.empty() == false )
            listError.push_back( rangeError );
        const bool bRewardReady = _rewardAmount > 0 && _mailTitleKey.empty() == false;
        if ( _rewardAssetID.isEmpty() == false && bRewardReady == false )
            listError.push_back( "보상(rewardAsset)이 있으면 수량(rewardAmount)과 우편 제목(mailTitle)이 있어야 합니다" );
        return StringUtil::join( listError, "; " );
    }
} // namespace sw
