#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/Component/CardRunGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct CardRunGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "CRGM" };
        };
    } // namespace

    CardRunGameModeComponent::CardRunGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pCatalog{}
        , _run{}
        , _battle{}
        , _listTribute{}
        , _altarDonor{ CardRun::kNoSlot }
    {
    }

    CardRunGameModeComponent::~CardRunGameModeComponent() = default;

    bool CardRunGameModeComponent::startGame()
    {
        _run.reset();
        _battle.reset();
        _listTribute.clear();
        _altarDonor = CardRun::kNoSlot;
        if ( acquireBoundCatalog( _pCatalog ) == false )
            return false;
        optional<CardRun> run = CardRun::make( *_pCatalog, _runID, _seed );
        if ( run.has_value() == false )
            return false;
        _run.emplace( std::move( *run ) );
        _autoPlayTimer.start( _autoPlayInterval );
        return true;
    }

    void CardRunGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "CardRun.Started", "[CardRun] run '%#' opens with %# cards - waiting for a path", _runID.c_str(), _run->getDeckSize() );
    }

    bool CardRunGameModeComponent::isAwaitingCommand() const
    {
        return isStarted() && _run.has_value() && _run->getStep() != CardRunPhase::Finished && isAutoPlayOn() == false;
    }

    int32 CardRunGameModeComponent::getSlotCount() const
    {
        if ( _run.has_value() == false )
            return 0;
        switch ( _run->getStep() )
        {
            case CardRunPhase::Map:
            {
                vector<int32> listChoice;
                _run->collectChoices( listChoice );
                return static_cast<int32>( listChoice.size() );
            }
            case CardRunPhase::Battle:
            {
                return _battle.has_value() ? _battle->getHand().getCount() : 0;
            }
            case CardRunPhase::Reward:
            {
                return static_cast<int32>( _run->getRewards().size() );
            }
            case CardRunPhase::Rest:
            {
                return _run->getDeckSize() + 1;
            }
            case CardRunPhase::Altar:
            {
                return _run->getDeckSize();
            }
            case CardRunPhase::Room:
            {
                return _run->getRoomSpotCount();
            }
            case CardRunPhase::Finished:
            {
                return 0;
            }
        }
        return 0;
    }

    bool CardRunGameModeComponent::isSlotEnabled( int32 slot ) const
    {
        const bool bInRow = 0 <= slot && slot < getSlotCount();
        if ( bInRow == false )
            return false;
        return _run->getStep() != CardRunPhase::Battle || _battle->canPlay( slot );
    }

    bool CardRunGameModeComponent::isSlotMarked( int32 slot ) const
    {
        if ( _run.has_value() == false )
            return false;
        if ( _run->getStep() == CardRunPhase::Altar )
            return slot == _altarDonor;
        return VectorUtil::contains( _listTribute, slot );
    }

    hashed_string CardRunGameModeComponent::findSlotType( int32 slot ) const
    {
        if ( _run.has_value() == false || _run->getStep() != CardRunPhase::Map )
            return hashed_string{};
        vector<int32> listChoice;
        _run->collectChoices( listChoice );
        const bool bInRow = 0 <= slot && slot < static_cast<int32>( listChoice.size() );
        if ( bInRow == false )
            return hashed_string{};
        return _run->getMap().findNode( listChoice[static_cast<size_t>( slot )] )->_type;
    }

    optional<CardRunPhase> CardRunGameModeComponent::findSlotPhase( int32 slot ) const
    {
        const hashed_string     type = findSlotType( slot );
        const CardRunDef* const pDef = type.empty() ? nullptr : _pCatalog->findRun( _runID );
        return pDef != nullptr ? optional<CardRunPhase>{ CardRun::getNodePhase( *pDef, type ) } : nullopt;
    }

    string CardRunGameModeComponent::findSlotLabel( int32 slot ) const
    {
        const bool bInRow = 0 <= slot && slot < getSlotCount();
        if ( bInRow == false )
            return string{};
        const size_t index = static_cast<size_t>( slot );
        switch ( _run->getStep() )
        {
            case CardRunPhase::Map:
            {
                return string( findSlotType( slot ).c_str() );
            }
            case CardRunPhase::Battle:
            {
                const CardBattleCardDef* pDef = _battle->findCardDef( _battle->getHand().getAt( slot ) );
                return pDef != nullptr ? pDef->_name : string{};
            }
            case CardRunPhase::Reward:
            {
                return findCardName( _run->getRewards()[index] );
            }
            case CardRunPhase::Rest:
            {
                return slot == 0 ? string( SW_LOCKEYREF( "CardRun", "Heal" ) ) : findCardName( _run->getDeck()[index - 1] );
            }
            case CardRunPhase::Altar:
            {
                return findCardName( _run->getDeck()[index] );
            }
            case CardRunPhase::Room:
            {
                switch ( static_cast<CardRoomSpot>( slot ) )
                {
                    case CardRoomSpot::Clock:
                    {
                        return SW_LOCALIZED_MESSAGE( "CardRun", "RoomClock" ).addInteger( "hour", _run->getClockHour() ).str();
                    }
                    case CardRoomSpot::Painting:
                    {
                        return SW_LOCALIZED_MESSAGE( "CardRun", "RoomPainting" ).addInteger( "hour", _run->getPaintingHour() ).str();
                    }
                    case CardRoomSpot::Drawer:
                    {
                        return _run->hasSafeKey() ? SW_LOCKEYREF( "CardRun", "RoomDrawerEmpty" ) : SW_LOCKEYREF( "CardRun", "RoomDrawer" );
                    }
                    case CardRoomSpot::Safe:
                    {
                        return _run->isSafeOpened() ? SW_LOCKEYREF( "CardRun", "RoomSafeOpen" ) : SW_LOCKEYREF( "CardRun", "RoomSafe" );
                    }
                    case CardRoomSpot::Cartridge:
                    {
                        return SW_LOCKEYREF( "CardRun", "RoomCartridge" );
                    }
                    case CardRoomSpot::Count:
                    {
                        break;
                    }
                }
                return string{};
            }
            case CardRunPhase::Finished:
            {
                return string{};
            }
        }
        return string{};
    }

    string CardRunGameModeComponent::findCardName( const hashed_string& cardID ) const
    {
        const CardBattleCardDef* const pDef = _pCatalog->find( cardID ); // 덱의 id 는 카탈로그를 읽을 때 참조 표가 확인했다
        return pDef != nullptr ? pDef->_name : string( cardID.c_str() );
    }

    optional<int32> CardRunGameModeComponent::findPlayerHP() const
    {
        if ( _battle.has_value() )
            return optional<int32>{ _battle->getPlayerHP() };
        return _run.transform( &CardRun::getPlayerHP );
    }

    optional<int32> CardRunGameModeComponent::findEnemyHP() const
    {
        if ( _battle.has_value() == false )
            return nullopt;
        return optional<int32>{ _battle->getEnemy()._hp };
    }

    optional<int32> CardRunGameModeComponent::findSlotCount() const
    {
        if ( _run.has_value() == false )
            return nullopt;
        return optional<int32>{ getSlotCount() };
    }

    bool CardRunGameModeComponent::confirm( int32 slot )
    {
        if ( isAwaitingCommand() == false )
            return false;
        if ( applyConfirm( slot ) == false )
        {
            getSoundQueue().queueEvent( _refusedSound );
            return false;
        }
        settle();
        return true;
    }

    bool CardRunGameModeComponent::skip()
    {
        if ( isAwaitingCommand() == false || applySkip() == false )
            return false;
        settle();
        return true;
    }

    bool CardRunGameModeComponent::toggleTribute( int32 slot )
    {
        const bool bBattle = isAwaitingCommand() && _battle.has_value();
        if ( bBattle == false )
            return false;
        const bool bInHand = 0 <= slot && slot < _battle->getHand().getCount();
        if ( bInHand == false )
            return false;
        if ( VectorUtil::contains( _listTribute, slot ) )
        {
            VectorUtil::removeIf( _listTribute, [slot]( int32 marked )
            { return marked == slot; } );
        }
        else
        {
            _listTribute.push_back( slot );
        }
        return true;
    }

    bool CardRunGameModeComponent::applyConfirmBattle( int32 slot )
    {
        if ( _battle->playCard( slot, _listTribute ) == false )
            return false;
        _listTribute.clear(); // 낸 뒤에는 손패 자리가 밀린다
        getSoundQueue().queueEvent( _playSound );
        return true;
    }

    bool CardRunGameModeComponent::applyConfirm( int32 slot )
    {
        const bool bInRow = 0 <= slot && slot < getSlotCount();
        if ( bInRow == false )
            return false;
        switch ( _run->getStep() )
        {
            case CardRunPhase::Map:
            {
                vector<int32> listChoice;
                _run->collectChoices( listChoice );
                if ( _run->chooseNode( *_pCatalog, listChoice[static_cast<size_t>( slot )] ) == false )
                    return false;
                initializeBattle();
                return true;
            }
            case CardRunPhase::Battle:
            {
                return applyConfirmBattle( slot );
            }
            case CardRunPhase::Reward:
            {
                return _run->takeReward( slot );
            }
            case CardRunPhase::Rest:
            {
                return slot == 0 ? _run->restHeal( *_pCatalog ) : _run->removeCard( slot - 1 );
            }
            case CardRunPhase::Altar:
            {
                if ( _altarDonor < 0 )
                {
                    _altarDonor = slot;
                    return true;
                }
                if ( _altarDonor == slot )
                {
                    _altarDonor = CardRun::kNoSlot; // 같은 카드를 다시 고르면 물린다
                    return true;
                }
                if ( _run->mergeImprint( *_pCatalog, _altarDonor, slot ) == false )
                    return false;
                _altarDonor = CardRun::kNoSlot;
                return true;
            }
            case CardRunPhase::Room:
            {
                return applyConfirmRoom( static_cast<CardRoomSpot>( slot ) );
            }
            case CardRunPhase::Finished:
            {
                return false;
            }
        }
        return false;
    }

    bool CardRunGameModeComponent::applyConfirmRoom( CardRoomSpot spot )
    {
        if ( spot != CardRoomSpot::Cartridge )
            return _run->searchRoom( *_pCatalog, spot );
        MinigameSubsystem* const pFlow    = game::findSubsystem<MinigameSubsystem>();
        const bool               bNoGenre = pFlow == nullptr || _listGenreMinigame.empty();
        if ( bNoGenre || _run->searchRoom( *_pCatalog, spot ) == false )
            return false;
        const size_t genre = static_cast<size_t>( _run->getCartridgeCount() - 1 ) % _listGenreMinigame.size();
        pFlow->requestEnter( _listGenreMinigame[genre].view(), nullopt );
        return true;
    }

    bool CardRunGameModeComponent::standUp()
    {
        if ( isAwaitingCommand() == false )
            return false;
        return _run->standUp( *_pCatalog );
    }

    bool CardRunGameModeComponent::applySkip()
    {
        switch ( _run->getStep() )
        {
            case CardRunPhase::Battle:
            {
                _listTribute.clear();
                _battle->endTurn();
                getSoundQueue().queueEvent( _endTurnSound );
                return true;
            }
            case CardRunPhase::Reward:
            {
                return _run->takeReward( CardRun::kNoSlot );
            }
            case CardRunPhase::Rest:
            case CardRunPhase::Altar:
            case CardRunPhase::Room:
            {
                _altarDonor = CardRun::kNoSlot;
                return _run->leaveNode();
            }
            case CardRunPhase::Map:
            {
                return switchToNextRun();
            }
            case CardRunPhase::Finished:
            {
                return false;
            }
        }
        return false;
    }

    bool CardRunGameModeComponent::switchToNextRun()
    {
        if ( _run->getFloor() != RunMap::kStart || _listOtherRun.empty() )
            return false;
        vector<CatalogKey<CardRunDef>> listRun{ _runID };
        listRun.insert( listRun.end(), _listOtherRun.begin(), _listOtherRun.end() );
        size_t nextIndex = 0;
        for ( size_t index = 0; index < listRun.size(); ++index )
        {
            if ( listRun[index] == CatalogKey<CardRunDef>{ _run->getRunID() } )
                nextIndex = ( index + 1 ) % listRun.size();
        }
        optional<CardRun> run = CardRun::make( *_pCatalog, listRun[nextIndex], _seed );
        if ( run.has_value() == false )
            return false; // 까닭은 `CardRun::make` 가 남겼다
        *_run = std::move( *run );
        SW_LOG_INFO_ID( "CardRun.RunChosen", "[CardRun] run '%#' with %# cards", _run->getRunID().c_str(), _run->getDeckSize() );
        return true;
    }

    void CardRunGameModeComponent::initializeBattle()
    {
        _listTribute.clear();
        _battle.reset();
        if ( _run->getStep() != CardRunPhase::Battle )
            return;
        optional<CardBattle> battle = _run->makeBattle( *_pCatalog, _battleSettings );
        if ( battle.has_value() )
            _battle.emplace( std::move( *battle ) );
    }

    void CardRunGameModeComponent::settle()
    {
        const bool bBattleOver = _battle.has_value() && _battle->getPhase() != MatchResult::Ongoing;
        if ( bBattleOver && _run->finishBattle( *_pCatalog, *_battle ) )
        {
            _battle.reset();
            _listTribute.clear();
        }
        if ( _run->getStep() != CardRunPhase::Finished || isMatchEnded() )
            return;
        finishMatch( _run->getResult() );
        SW_LOG_INFO_ID( "CardRun.Finished", "[CardRun] %# on floor %# with %# HP and %# cards", _run->getResult() == MatchResult::Win ? "victory" : "defeat", _run->getFloor(), _run->getPlayerHP(), _run->getDeckSize() );
    }

    void CardRunGameModeComponent::stepAutoPlay()
    {
        switch ( _run->getStep() )
        {
            case CardRunPhase::Map:
            case CardRunPhase::Reward:
            case CardRunPhase::Rest:
            {
                (void)applyConfirm( 0 );
                return;
            }
            case CardRunPhase::Battle:
            {
                for ( int32 slot = 0; slot < _battle->getHand().getCount(); ++slot )
                {
                    if ( _battle->canPlay( slot ) == false )
                        continue;
                    const int32 tributeCount = _battle->findCardDef( _battle->getHand().getAt( slot ) )->_tribute;
                    _listTribute.clear();
                    for ( int32 other = 0; static_cast<int32>( _listTribute.size() ) < tributeCount; ++other )
                    {
                        if ( other != slot )
                            _listTribute.push_back( other );
                    }
                    (void)applyConfirmBattle( slot );
                    return;
                }
                (void)applySkip();
                return;
            }
            case CardRunPhase::Altar:
            {
                if ( _run->getDeckSize() < 2 )
                {
                    (void)applySkip();
                    return;
                }
                (void)applyConfirm( _altarDonor == 0 ? 1 : 0 );
                return;
            }
            case CardRunPhase::Room:
            {
                (void)applySkip(); // 자동 진행은 방을 뒤지지 않는다
                return;
            }
            case CardRunPhase::Finished:
            {
                return;
            }
        }
    }

    void CardRunGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        if ( isAutoPlayOn() && _autoPlayTimer.updateRepeat( frameTime, _autoPlayInterval, true ) )
        {
            stepAutoPlay();
            settle();
        }
    }

    void CardRunGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( CardRunGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false || io.validateFilled( _run ) == false )
            return;
        // 판을 먼저 읽고, 읽은 판으로 전투를 새로 만들어 그 위에 전투 상태를 읽는다. 끝까지 맞을 때만 갈아 끼운다.
        CardRun staged = *_run;
        io.value( staged );
        bool bBattle = _battle.has_value();
        io.value( bBattle );
        io.value( _altarDonor );
        io.list( _listTribute, 4, [&]( int32& slot )
        { io.value( slot ); } );
        if ( io.isOk() == false )
            return;
        if ( bBattle )
        {
            const bool bRead = io.optionalValue( _battle, [this, &staged]
            { return staged.makeBattle( *_pCatalog, _battleSettings ); } );
            if ( bRead == false )
                return;
        }
        else if ( io.isReading() )
        {
            _battle.reset();
        }
        io.end();
        if ( io.isReading() && io.isOk() )
            *_run = std::move( staged );
    }
} // namespace sw
