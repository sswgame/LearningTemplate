#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/CardRun.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/StructRows.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    optional<CardRun> CardRun::make( const CardBattleCatalog& catalog, const CatalogKey<CardRunDef>& runKey, uint32 seed )
    {
        const CardRunDef* pDef = catalog.findRun( runKey );
        if ( pDef == nullptr )
        {
            SW_LOG_ERROR_ID( "CardRun.UnknownRun", "CardRun: the catalog has no run '%#'", runKey.c_str() );
            return nullopt;
        }
        const CardBattleDeckDef* pDeck = catalog.findDeck( CatalogKey<CardBattleDeckDef>{ pDef->_deckID } );
        if ( pDeck == nullptr || pDeck->_listCard.empty() )
        {
            SW_LOG_ERROR_ID( "CardRun.DeckMissing", "CardRun: run '%#' names a missing or empty deck '%#'", runKey.c_str(), pDef->_deckID.c_str() );
            return nullopt;
        }
        CardRun run;
        if ( run._map.generate( pDef->makeMapRules(), seed ) == false )
            return nullopt;
        run._runID    = pDef->_id;
        run._listDeck = pDeck->_listCard;
        run._playerHP = pDef->_maxHP;
        run._random   = DeterministicRandom32{ seed };
        run._step     = CardRunPhase::Map;
        // 판의 난수를 쓰지 않는다 — 방이 생겨도 지도 · 전투의 섞기는 그대로다. 0 은 시계의 처음 눈금이라 정답에서 뺀다.
        run._paintingHour = 1 + static_cast<int32>( seed % static_cast<uint32>( kClockHourCount - 1 ) );
        return optional<CardRun>{ std::move( run ) };
    }

    CardRunPhase CardRun::getNodePhase( const CardRunDef& def, const hashed_string& type )
    {
        if ( def.isBattleType( type ) )
            return CardRunPhase::Battle;
        return type == def._restType ? CardRunPhase::Rest : CardRunPhase::Altar;
    }

    bool CardRun::chooseNode( const CardBattleCatalog& catalog, int32 nodeIndex )
    {
        if ( _step != CardRunPhase::Map )
            return false;
        const CardRunDef* pDef = catalog.findRun( CatalogKey<CardRunDef>{ _runID } );
        if ( pDef == nullptr || _map.moveTo( nodeIndex ) == false )
            return false;
        const hashed_string& type = _map.findNode( nodeIndex )->_type;
        _step                     = getNodePhase( *pDef, type );
        if ( _step != CardRunPhase::Battle )
            return true;
        vector<hashed_string> listEnemy;
        for ( const CardRunEncounterDef& encounter : pDef->_listEncounter )
        {
            if ( encounter._type == type )
                listEnemy.push_back( encounter._enemy );
        }
        // 카탈로그가 상대 없는 종류를 읽을 때 거절하고, 지도의 종류는 그 카탈로그의 규칙에서 나온다.
        _enemyID = listEnemy[static_cast<size_t>( _random.nextInt( 0, static_cast<int32>( listEnemy.size() ) - 1 ) )];
        return true;
    }

    optional<CardBattle> CardRun::makeBattle( const CardBattleCatalog& catalog, const CardBattleRules& settings ) const
    {
        if ( _step != CardRunPhase::Battle )
            return nullopt;
        const CardBattleEnemyDef* pEnemy = catalog.findEnemy( CatalogKey<CardBattleEnemyDef>{ _enemyID } );
        if ( pEnemy == nullptr )
        {
            SW_LOG_ERROR_ID( "CardRun.EnemyMissing", "CardRun: the catalog has no enemy '%#'", _enemyID.c_str() );
            return nullopt;
        }
        CardBattleEnemy enemy;
        enemy._listIntent     = pEnemy->_listIntent;
        enemy._hp             = pEnemy->_hp;
        CardBattleRules rules = settings;
        rules._playerHP       = _playerHP; // 체력은 판이 이어 든다
        // 노드마다 섞기가 다르고 같은 판 · 같은 노드는 같다(난수는 사본에서 뽑는다).
        DeterministicRandom32 battleRandom = _random;
        const uint32          battleSeed   = static_cast<uint32>( battleRandom.nextInt( 1, MathUtil::kMaxInt32 ) );
        return CardBattle::make( catalog, rules, _listDeck, enemy, battleSeed, _listImprint );
    }

    bool CardRun::finishBattle( const CardBattleCatalog& catalog, const CardBattle& battle )
    {
        const bool bOver = battle.getPhase() == MatchResult::Win || battle.getPhase() == MatchResult::Lose;
        if ( _step != CardRunPhase::Battle || bOver == false )
            return false;
        const CardRunDef* pDef = catalog.findRun( CatalogKey<CardRunDef>{ _runID } );
        if ( pDef == nullptr )
            return false;
        _playerHP = battle.getPlayerHP();
        (void)_random.nextInt( 0, 1 ); // 다음 전투의 섞기가 이번과 같지 않게 한 칸 넘긴다
        if ( battle.getPhase() == MatchResult::Lose )
        {
            finish( MatchResult::Lose );
            return true;
        }
        if ( _map.isFinished() )
        {
            finish( MatchResult::Win );
            return true;
        }
        vector<hashed_string> listPool = pDef->_listReward;
        _listReward.clear();
        while ( static_cast<int32>( _listReward.size() ) < kRewardChoiceCount && listPool.empty() == false )
        {
            const int32 picked = _random.nextInt( 0, static_cast<int32>( listPool.size() ) - 1 );
            _listReward.push_back( listPool[static_cast<size_t>( picked )] );
            VectorUtil::removeAtSwap( listPool, static_cast<size_t>( picked ) );
        }
        _step = _listReward.empty() ? CardRunPhase::Map : CardRunPhase::Reward;
        return true;
    }

    bool CardRun::takeReward( int32 rewardIndex )
    {
        if ( _step != CardRunPhase::Reward || rewardIndex >= static_cast<int32>( _listReward.size() ) )
            return false;
        if ( rewardIndex >= 0 )
            _listDeck.push_back( _listReward[static_cast<size_t>( rewardIndex )] );
        _listReward.clear();
        _step = CardRunPhase::Map;
        return true;
    }

    bool CardRun::restHeal( const CardBattleCatalog& catalog )
    {
        const CardRunDef* pDef = catalog.findRun( CatalogKey<CardRunDef>{ _runID } );
        if ( _step != CardRunPhase::Rest || pDef == nullptr )
            return false;
        DepletionUtil::restore( _playerHP, pDef->_restHeal, pDef->_maxHP );
        _step = CardRunPhase::Map;
        return true;
    }

    bool CardRun::removeCard( int32 deckIndex )
    {
        const bool bRemovable = 0 <= deckIndex && deckIndex < getDeckSize() && getDeckSize() > 1;
        if ( _step != CardRunPhase::Rest || bRemovable == false )
            return false;
        removeDeckEntry( deckIndex );
        _step = CardRunPhase::Map;
        return true;
    }

    bool CardRun::mergeImprint( const CardBattleCatalog& catalog, int32 donorIndex, int32 targetIndex )
    {
        const bool bDonorInDeck  = 0 <= donorIndex && donorIndex < getDeckSize();
        const bool bTargetInDeck = 0 <= targetIndex && targetIndex < getDeckSize();
        const bool bPair         = bDonorInDeck && bTargetInDeck && donorIndex != targetIndex;
        if ( _step != CardRunPhase::Altar || bPair == false )
            return false;
        const CardBattleCardDef* pDonor = catalog.find( _listDeck[static_cast<size_t>( donorIndex )] );
        if ( pDonor == nullptr )
            return false;
        vector<CardBattleImprint> listMoved;
        for ( const CardBattleEffect& effect : pDonor->_listEffect )
        {
            CardBattleImprint imprint;
            imprint._deckIndex = targetIndex;
            imprint._effect    = effect;
            listMoved.push_back( imprint );
        }
        for ( const CardBattleImprint& imprint : _listImprint )
        {
            if ( imprint._deckIndex != donorIndex )
                continue;
            CardBattleImprint moved = imprint;
            moved._deckIndex        = targetIndex;
            listMoved.push_back( moved );
        }
        for ( const CardBattleImprint& imprint : listMoved )
        {
            _listImprint.push_back( imprint );
        }
        removeDeckEntry( donorIndex ); // 바친 카드의 각인은 함께 빠지고 뒤 번호가 당겨진다
        _step = CardRunPhase::Map;
        return true;
    }

    bool CardRun::leaveNode()
    {
        const bool bAtSite = _step == CardRunPhase::Rest || _step == CardRunPhase::Altar;
        if ( bAtSite == false && _step != CardRunPhase::Room )
            return false;
        _step = CardRunPhase::Map;
        return true;
    }

    bool CardRun::standUp( const CardBattleCatalog& catalog )
    {
        const CardRunDef* pDef     = catalog.findRun( CatalogKey<CardRunDef>{ _runID } );
        const bool        bHasRoom = pDef != nullptr && pDef->_secretCardID.empty() == false;
        if ( _step != CardRunPhase::Map || bHasRoom == false )
            return false;
        _step = CardRunPhase::Room;
        return true;
    }

    bool CardRun::searchRoom( const CardBattleCatalog& catalog, const RoomSpot& spot )
    {
        const CardRunDef* pDef = catalog.findRun( CatalogKey<CardRunDef>{ _runID } );
        if ( _step != CardRunPhase::Room || pDef == nullptr )
            return false;
        return ( this->*spot._search )( *pDef );
    }

    const CardRun::RoomSpots& CardRun::getRoomSpots()
    {
        static const RoomSpots s_spots{};
        return s_spots;
    }

    const CardRun::RoomSpot& CardRun::getRoomSpot( int32 slot )
    {
        return StructRows<RoomSpots, RoomSpot>::view( getRoomSpots() )[static_cast<size_t>( slot )];
    }

    int32 CardRun::getRoomSpotCount() const
    {
        return static_cast<int32>( ContainerUtil::countIf( StructRows<RoomSpots, RoomSpot>::view( getRoomSpots() ), [this]( const RoomSpot& spot )
        { return _bSafeOpened || spot._bInsideSafe == false; } ) );
    }

    bool CardRun::turnClock( const CardRunDef& )
    {
        _clockHour = ( _clockHour + 1 ) % kClockHourCount;
        return true;
    }

    bool CardRun::lookAtPainting( const CardRunDef& )
    {
        return true; // 단서는 자리 이름에 보인다
    }

    bool CardRun::openDrawer( const CardRunDef& )
    {
        if ( _bSafeKey || _clockHour != _paintingHour )
            return false;
        _bSafeKey = true;
        return true;
    }

    bool CardRun::openSafe( const CardRunDef& def )
    {
        if ( _bSafeKey == false || _bSafeOpened )
            return false;
        _bSafeOpened = true;
        _listDeck.push_back( def._secretCardID );
        return true;
    }

    bool CardRun::takeCartridge( const CardRunDef& )
    {
        if ( _bSafeOpened == false )
            return false;
        ++_cartridgeCount;
        return true;
    }

    string CardRun::makeClockLabel() const
    {
        return SW_LOCALIZED_MESSAGE( "CardRun", "RoomClock" ).addInteger( "hour", _clockHour ).str();
    }

    string CardRun::makePaintingLabel() const
    {
        return SW_LOCALIZED_MESSAGE( "CardRun", "RoomPainting" ).addInteger( "hour", _paintingHour ).str();
    }

    string CardRun::makeDrawerLabel() const
    {
        return _bSafeKey ? SW_LOCKEYREF( "CardRun", "RoomDrawerEmpty" ) : SW_LOCKEYREF( "CardRun", "RoomDrawer" );
    }

    string CardRun::makeSafeLabel() const
    {
        return _bSafeOpened ? SW_LOCKEYREF( "CardRun", "RoomSafeOpen" ) : SW_LOCKEYREF( "CardRun", "RoomSafe" );
    }

    string CardRun::makeCartridgeLabel() const
    {
        return SW_LOCKEYREF( "CardRun", "RoomCartridge" );
    }

    int32 CardRun::getFloor() const
    {
        const RunNode* pNode = _map.findNode( _map.getCurrent() );
        return pNode != nullptr ? pNode->_floor : RunMap::kStart;
    }

    int32 CardRun::getColumn() const
    {
        const RunNode* pNode = _map.findNode( _map.getCurrent() );
        return pNode != nullptr ? pNode->_column : RunMap::kStart;
    }

    void CardRun::serializeState( StateIO& io )
    {
        io.reflected( *this );
    }

    void CardRun::validateRead( ValidationContext& context ) const
    {
        bool bImprintsInDeck = true;
        for ( const CardBattleImprint& imprint : _listImprint )
        {
            bImprintsInDeck = bImprintsInDeck && imprint._deckIndex < getDeckSize();
        }
        const bool bDeckPresent = _step == CardRunPhase::Finished || _listDeck.empty() == false;
        if ( bImprintsInDeck == false || bDeckPresent == false )
            context.addError( "CardRun.InconsistentState", "CardRun: an imprint points outside the deck or the deck is empty" );
    }

    void CardRun::removeDeckEntry( int32 deckIndex )
    {
        _listDeck.erase( _listDeck.begin() + deckIndex );
        VectorUtil::removeIf( _listImprint, [deckIndex]( const CardBattleImprint& imprint )
        { return imprint._deckIndex == deckIndex; } );
        for ( CardBattleImprint& imprint : _listImprint )
        {
            if ( imprint._deckIndex > deckIndex )
                --imprint._deckIndex;
        }
    }

    void CardRun::finish( MatchResult result )
    {
        _step   = CardRunPhase::Finished;
        _result = result;
        _listReward.clear();
    }
} // namespace sw
