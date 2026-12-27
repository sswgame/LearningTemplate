#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Leaderboard/Editor/Model/LeaderboardEditModel.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/CalendarDate.h"

namespace sw::editor
{
    namespace
    {
        struct LeaderboardEditModelInternal
        {
            // 원소 · 칸 이름은 런타임 로더(`LeaderboardCatalog::loadRoot` · `readBoard`, 정의의 PROPERTY 이름)가 읽는 철자다.
            static constexpr const utf8* kBoardElement       = "Board";
            static constexpr const utf8* kSeasonElement      = "Season";
            static constexpr const utf8* kRewardElement      = "Reward";
            static constexpr const utf8* kAchievementElement = "Achievement";
            static constexpr const utf8* kIDAttribute        = "id";
            static constexpr const utf8* kResetAttribute     = "reset";
            static constexpr const utf8* kStartAttribute     = "startMs";
            static constexpr const utf8* kEndAttribute       = "endMs";
            static constexpr const utf8* kFromAttribute      = "from";
            static constexpr const utf8* kToAttribute        = "to";
            static constexpr const utf8* kAssetAttribute     = "asset";
            static constexpr const utf8* kAmountAttribute    = "amount";
            static constexpr const utf8* kMailTitleAttribute = "mailTitle";
            static constexpr const utf8* kStatAttribute      = "stat";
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
        : CatalogDomainEditModel{ stack, LeaderboardCatalog::kAssetType, {} }
        , _catalog{}
        , _listBoard{}
        , _listAchievementElement{}
    {
    }

    bool LeaderboardEditModel::loadRuntime( string_view text )
    {
        return _catalog.loadFromDetachedText( text, getSession().getTypeLabel() );
    }

    void LeaderboardEditModel::rebuildRows()
    {
        using Internal = LeaderboardEditModelInternal;
        _listBoard.clear();
        _listAchievementElement.clear();
        if ( isRuntimeLoaded() == false )
        {
            _catalog = LeaderboardCatalog{};
            return;
        }
        const vector<LeaderboardDef>& listBoard = _catalog.getBoards();
        const int32                   root      = getDocument().getParsed().getRootIndex();
        vector<int32>                 listBoardElement;
        vector<int32>                 listSeasonElement;
        collectChildren( root, Internal::kBoardElement, listBoardElement );
        collectChildren( root, Internal::kAchievementElement, _listAchievementElement );
        bool bMatched = matchRuntimeCount( listBoardElement.size(), listBoard.size() ) && matchRuntimeCount( _listAchievementElement.size(), _catalog.getAchievements().size() );
        _listBoard.reserve( listBoardElement.size() );
        for ( size_t boardIndex = 0; bMatched && boardIndex < listBoardElement.size(); ++boardIndex )
        {
            const vector<LeaderboardSeason>& listSeason = listBoard[boardIndex]._listSeason;
            LeaderboardBoardRow&             board      = _listBoard.emplace_back();
            board._element                              = listBoardElement[boardIndex];
            collectChildren( board._element, Internal::kSeasonElement, listSeasonElement );
            bMatched = matchRuntimeCount( listSeasonElement.size(), listSeason.size() );
            board._listSeason.reserve( listSeasonElement.size() );
            for ( size_t seasonIndex = 0; bMatched && seasonIndex < listSeasonElement.size(); ++seasonIndex )
            {
                LeaderboardSeasonRow& season = board._listSeason.emplace_back();
                season._element              = listSeasonElement[seasonIndex];
                collectChildren( season._element, Internal::kRewardElement, season._listRewardElement );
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
        const bool bLeaveSeason = name == Internal::kResetAttribute && StringUtil::equals( text, Internal::kSeasonReset, TextCase::IgnoreCase ) == false;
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
        return addElement( root, Internal::kBoardElement, {
                                                              CatalogXMLNewAttribute{ Internal::kIDAttribute, makeUniqueText( listElement, Internal::kIDAttribute, Internal::kNewBoardID ) }
        } );
    }

    bool LeaderboardEditModel::removeBoard( uint32 board )
    {
        return board < _listBoard.size() && removeElement( _listBoard[board]._element );
    }

    bool LeaderboardEditModel::addSeason( uint32 board, UnixMilliseconds now )
    {
        using Internal = LeaderboardEditModelInternal;
        if ( board >= _listBoard.size() )
            return false;
        // 시즌은 문서 순서와 시간 순서가 다를 수 있다 — 가장 늦게 끝나는 시즌에 잇고, 번호는 가장 큰 것 다음이다
        uint32           seasonID = 0;
        UnixMilliseconds start    = now;
        Duration         length   = kDefaultSeasonLength;
        for ( const LeaderboardSeason& season : _catalog.getBoards()[board]._listSeason )
        {
            if ( seasonID == 0 || season._end > start )
            {
                start  = season._end;
                length = season._end - season._start;
            }
            seasonID = MathUtil::max( seasonID, season._seasonID );
        }
        return addElement( _listBoard[board]._element, Internal::kSeasonElement,
                           {
                               makeInteger( Internal::kIDAttribute, static_cast<int64>( seasonID ) + 1 ),
                               makeInteger( Internal::kStartAttribute, start.count() ),
                               makeInteger( Internal::kEndAttribute, ( start + length ).count() ),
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
        const vector<LeaderboardRewardTier>& listTier  = _catalog.getBoards()[board]._listSeason[season]._listRewardTier;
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
        return addElement( pSeason->_element, Internal::kRewardElement,
                           {
                               makeInteger( Internal::kFromAttribute, rank ),
                               makeInteger( Internal::kToAttribute, rank ),
                               CatalogXMLNewAttribute{    Internal::kAssetAttribute,     asset},
                               makeInteger( Internal::kAmountAttribute, amount ),
                               CatalogXMLNewAttribute{Internal::kMailTitleAttribute, mailTitle},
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
        const vector<OnlineAchievementDef>& listAchievement = _catalog.getAchievements();
        return addElement( getDocument().getParsed().getRootIndex(), Internal::kAchievementElement,
                           {
                               CatalogXMLNewAttribute{ Internal::kIDAttribute, makeUniqueText( _listAchievementElement, Internal::kIDAttribute, Internal::kNewAchievementID ) },
                               CatalogXMLNewAttribute{ Internal::kStatAttribute, listAchievement.empty() ? string( Internal::kNewStat ) : listAchievement.back()._statName },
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
