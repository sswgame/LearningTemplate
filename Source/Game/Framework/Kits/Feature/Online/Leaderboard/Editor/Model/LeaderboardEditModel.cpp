#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Leaderboard/Editor/Model/LeaderboardEditModel.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/CalendarDate.h"

#include "Engine/Data/Serialization/XML/XMLFields.h"

namespace sw::editor
{
    namespace
    {
        struct LeaderboardEditModelInternal
        {
            // 루트 원소의 이름은 런타임 로더(`LeaderboardCatalog::loadRoot`)가 읽는 철자다. 그 안의 원소(`<Season>` · `<Reward>`)는 정의의 칸에서 이름을 얻는다.
            static constexpr const utf8* kBoardElement       = "Board";
            static constexpr const utf8* kAchievementElement = "Achievement";
            static constexpr const utf8* kSeasonReset        = "Season"; ///< `LeaderboardResetPeriod::Season` 의 데이터 철자

            // 앞 항목이 없을 때 새 항목이 적는 값 — 규칙을 지키는 가장 작은 값이고 사람이 바로 고친다.
            static constexpr const utf8* kNewBoardID       = "board";
            static constexpr const utf8* kNewAchievementID = "achievement";
            static constexpr const utf8* kNewStat          = "kills";
            static constexpr const utf8* kNewAsset         = "cur.gem";
            static constexpr const utf8* kNewMailTitle     = "mail.season_reward";
        };
    } // namespace

    LeaderboardEditModel::LeaderboardEditModel( CommandStack& stack )
        : CatalogRuntimeEditModel<LeaderboardCatalog>{ stack, {} }
        , _listBoard{}
        , _listAchievementElement{}
    {
    }

    void LeaderboardEditModel::rebuildRows()
    {
        using Internal = LeaderboardEditModelInternal;
        _listBoard.clear();
        _listAchievementElement.clear();
        if ( isRuntimeLoaded() == false )
        {
            _runtime = LeaderboardCatalog{};
            return;
        }
        const vector<LeaderboardDef>& listBoard = _runtime.getBoards();
        const int32                   root      = getDocument().getParsed().getRootIndex();
        vector<int32>                 listBoardElement;
        vector<int32>                 listSeasonElement;
        const string                  seasonName = XMLFields::getFieldAttributeName( &LeaderboardDef::_listSeason );
        const string                  rewardName = XMLFields::getFieldAttributeName( &LeaderboardSeason::_listRewardTier );
        collectChildren( root, Internal::kBoardElement, listBoardElement );
        collectChildren( root, Internal::kAchievementElement, _listAchievementElement );
        bool bMatched = matchRuntimeCount( listBoardElement.size(), listBoard.size() ) && matchRuntimeCount( _listAchievementElement.size(), _runtime.getAchievements().size() );
        _listBoard.reserve( listBoardElement.size() );
        for ( size_t boardIndex = 0; bMatched && boardIndex < listBoardElement.size(); ++boardIndex )
        {
            const vector<LeaderboardSeason>& listSeason = listBoard[boardIndex]._listSeason;
            LeaderboardBoardRow&             board      = _listBoard.emplace_back();
            board._element                              = listBoardElement[boardIndex];
            collectChildren( board._element, seasonName, listSeasonElement );
            bMatched = matchRuntimeCount( listSeasonElement.size(), listSeason.size() );
            board._listSeason.reserve( listSeasonElement.size() );
            for ( size_t seasonIndex = 0; bMatched && seasonIndex < listSeasonElement.size(); ++seasonIndex )
            {
                LeaderboardSeasonRow& season = board._listSeason.emplace_back();
                season._element              = listSeasonElement[seasonIndex];
                collectChildren( season._element, rewardName, season._listRewardElement );
                bMatched = matchRuntimeCount( season._listRewardElement.size(), listSeason[seasonIndex]._listRewardTier.size() );
            }
        }
        if ( bMatched )
            return;
        _listBoard.clear();
        _listAchievementElement.clear();
    }

    bool LeaderboardEditModel::setField( int32 element, string_view name, string_view text )
    {
        using Internal          = LeaderboardEditModelInternal;
        const bool bLeaveSeason = name == XMLFields::getFieldAttributeName( &LeaderboardDef::_reset ) && StringUtil::equals( text, Internal::kSeasonReset, TextCase::IgnoreCase ) == false;
        if ( bLeaveSeason )
        {
            for ( const LeaderboardBoardRow& board : _listBoard )
            {
                if ( board._element != element || board._listSeason.empty() )
                    continue;
                vector<int32> listSeasonElement;
                for ( const LeaderboardSeasonRow& season : board._listSeason )
                {
                    listSeasonElement.push_back( season._element );
                }
                const optional<string> value = text.empty() ? nullopt : optional<string>{ string( text ) };
                return editElements( {
                                         CatalogElementAttribute{ element, string( name ), value }
                },
                                     std::move( listSeasonElement ) );
            }
        }
        return setText( element, name, text );
    }

    const LeaderboardSeasonRow* LeaderboardEditModel::findSeason( uint32 board, uint32 season ) const
    {
        const bool bFound = board < _listBoard.size() && season < _listBoard[board]._listSeason.size();
        return bFound ? &_listBoard[board]._listSeason[season] : nullptr;
    }

    bool LeaderboardEditModel::addBoard()
    {
        using Internal = LeaderboardEditModelInternal;
        if ( isRuntimeLoaded() == false )
            return false;
        const int32   root = getDocument().getParsed().getRootIndex();
        vector<int32> listElement;
        collectChildren( root, Internal::kBoardElement, listElement );
        const string idName = XMLFields::getFieldAttributeName( &LeaderboardDef::_boardID );
        return addElement( root, Internal::kBoardElement, {
                                                              CatalogXMLNewAttribute{ idName, makeUniqueText( listElement, idName, Internal::kNewBoardID ) }
        } );
    }

    bool LeaderboardEditModel::removeBoard( uint32 board )
    {
        return board < _listBoard.size() && removeElement( _listBoard[board]._element );
    }

    bool LeaderboardEditModel::addSeason( uint32 board, UnixMilliseconds now )
    {
        if ( board >= _listBoard.size() )
            return false;
        // 시즌은 문서 순서와 시간 순서가 다를 수 있다 — 가장 늦게 끝나는 시즌에 잇고, 번호는 가장 큰 것 다음이다
        uint32           seasonID = 0;
        UnixMilliseconds start    = now;
        Duration         length   = kDefaultSeasonLength;
        for ( const LeaderboardSeason& season : _runtime.getBoards()[board]._listSeason )
        {
            if ( seasonID == 0 || season._end > start )
            {
                start  = season._end;
                length = season._end - season._start;
            }
            seasonID = MathUtil::max( seasonID, season._seasonID );
        }
        return addElement( _listBoard[board]._element, XMLFields::getFieldAttributeName( &LeaderboardDef::_listSeason ),
                           {
                               makeInteger( XMLFields::getFieldAttributeName( &LeaderboardSeason::_seasonID ), static_cast<int64>( seasonID ) + 1 ),
                               makeInteger( XMLFields::getFieldAttributeName( &LeaderboardSeason::_start ), start.count() ),
                               makeInteger( XMLFields::getFieldAttributeName( &LeaderboardSeason::_end ), ( start + length ).count() ),
                           } );
    }

    bool LeaderboardEditModel::removeSeason( uint32 board, uint32 season )
    {
        const LeaderboardSeasonRow* pSeason = findSeason( board, season );
        return pSeason != nullptr && removeElement( pSeason->_element );
    }

    bool LeaderboardEditModel::addReward( uint32 board, uint32 season )
    {
        using Internal                      = LeaderboardEditModelInternal;
        const LeaderboardSeasonRow* pSeason = findSeason( board, season );
        if ( pSeason == nullptr )
            return false;
        const vector<LeaderboardRewardTier>& listTier  = _runtime.getBoards()[board]._listSeason[season]._listRewardTier;
        int64                                rank      = 1;
        int64                                amount    = 1;
        string                               asset     = Internal::kNewAsset;
        string                               mailTitle = Internal::kNewMailTitle;
        if ( listTier.empty() == false )
        {
            const LeaderboardRewardTier& last = listTier.back();
            rank                              = static_cast<int64>( last._rankTo ) + 1; // 나머지 전부를 뜻하는 최댓값 뒤면 로더가 범위 밖으로 거절한다
            amount                            = last._amount;
            asset                             = last._assetID.getText();
            mailTitle                         = last._mailTitleKey;
        }
        return addElement( pSeason->_element, XMLFields::getFieldAttributeName( &LeaderboardSeason::_listRewardTier ),
                           {
                               makeInteger( XMLFields::getFieldAttributeName( &LeaderboardRewardTier::_rankFrom ), rank ),
                               makeInteger( XMLFields::getFieldAttributeName( &LeaderboardRewardTier::_rankTo ), rank ),
                               CatalogXMLNewAttribute{     XMLFields::getFieldAttributeName( &LeaderboardRewardTier::_assetID ),     asset},
                               makeInteger( XMLFields::getFieldAttributeName( &LeaderboardRewardTier::_amount ), amount ),
                               CatalogXMLNewAttribute{XMLFields::getFieldAttributeName( &LeaderboardRewardTier::_mailTitleKey ), mailTitle},
        } );
    }

    bool LeaderboardEditModel::removeReward( uint32 board, uint32 season, uint32 tier )
    {
        const LeaderboardSeasonRow* pSeason = findSeason( board, season );
        const bool                  bFound  = pSeason != nullptr && tier < pSeason->_listRewardElement.size();
        return bFound && removeElement( pSeason->_listRewardElement[tier] );
    }

    bool LeaderboardEditModel::addAchievement()
    {
        using Internal = LeaderboardEditModelInternal;
        if ( isRuntimeLoaded() == false )
            return false;
        const vector<OnlineAchievementDef>& listAchievement = _runtime.getAchievements();
        const string                        idName          = XMLFields::getFieldAttributeName( &OnlineAchievementDef::_achievementID );
        return addElement( getDocument().getParsed().getRootIndex(), Internal::kAchievementElement,
                           {
                               CatalogXMLNewAttribute{ idName, makeUniqueText( _listAchievementElement, idName, Internal::kNewAchievementID ) },
                               CatalogXMLNewAttribute{ XMLFields::getFieldAttributeName( &OnlineAchievementDef::_statName ),
                                                      listAchievement.empty() ? string( Internal::kNewStat ) : listAchievement.back()._statName },
        } );
    }

    bool LeaderboardEditModel::removeAchievement( uint32 achievement )
    {
        return achievement < _listAchievementElement.size() && removeElement( _listAchievementElement[achievement] );
    }

    CalendarDate LeaderboardEditModel::toDate( UnixMilliseconds time )
    {
        return CalendarDate::fromUnixDays( MathUtil::floorDivide( time.toSeconds(), constant::time::kSecondsPerDay ) );
    }
} // namespace sw::editor
