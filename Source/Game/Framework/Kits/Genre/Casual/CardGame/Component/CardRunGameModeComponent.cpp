#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/Component/CardRunGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"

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

    /** @brief 판의 단계마다 자리 수 · 자리 이름 · 고르기 · 건너뛰기 · 자동 진행입니다. 단계를 더하면 여기 한 줄을 더합니다. */
    struct CardRunGameModeComponent::StepOps
    {
        using Self = CardRunGameModeComponent;

        struct Row
        {
            int32 ( *_getSlotCount )( const Self& self );
            string ( *_findLabel )( const Self& self, int32 slot ); ///< 자리 안인 것은 부르는 쪽이 보았다
            bool ( *_confirm )( Self& self, int32 slot );           ///< 자리 안인 것은 부르는 쪽이 보았다
            bool ( *_skip )( Self& self );
            void ( *_stepAuto )( Self& self );
        };

        // ---- 자리 수 ----
        static int32 getMapSlotCount( const Self& self )
        {
            vector<int32> listChoice;
            self._run->collectChoices( listChoice );
            return static_cast<int32>( listChoice.size() );
        }

        static int32 getBattleSlotCount( const Self& self ) { return self._battle.has_value() ? self._battle->getHand().getCount() : 0; }

        static int32 getRewardSlotCount( const Self& self ) { return static_cast<int32>( self._run->getRewards().size() ); }

        static int32 getRestSlotCount( const Self& self ) { return self._run->getDeckSize() + 1; }

        static int32 getAltarSlotCount( const Self& self ) { return self._run->getDeckSize(); }

        static int32 getRoomSlotCount( const Self& self ) { return self._run->getRoomSpotCount(); }

        static int32 getNoSlotCount( const Self& ) { return 0; }

        // ---- 자리 이름 ----
        static string findMapLabel( const Self& self, int32 slot ) { return string( self.findSlotType( slot ).c_str() ); }

        static string findBattleLabel( const Self& self, int32 slot )
        {
            const CardBattleCardDef* const pDef = self._battle->findCardDef( self._battle->getHand().getAt( slot ) );
            return pDef != nullptr ? pDef->_name : string{};
        }

        static string findRewardLabel( const Self& self, int32 slot ) { return self.findCardName( self._run->getRewards()[static_cast<size_t>( slot )] ); }

        static string findRestLabel( const Self& self, int32 slot )
        {
            return slot == 0 ? string( SW_LOCKEYREF( "CardRun", "Heal" ) ) : self.findCardName( self._run->getDeck()[static_cast<size_t>( slot - 1 )] );
        }

        static string findAltarLabel( const Self& self, int32 slot ) { return self.findCardName( self._run->getDeck()[static_cast<size_t>( slot )] ); }

        static string findRoomLabel( const Self& self, int32 slot )
        {
            switch ( static_cast<CardRoomSpot>( slot ) )
            {
                case CardRoomSpot::Clock:
                {
                    return SW_LOCALIZED_MESSAGE( "CardRun", "RoomClock" ).addInteger( "hour", self._run->getClockHour() ).str();
                }
                case CardRoomSpot::Painting:
                {
                    return SW_LOCALIZED_MESSAGE( "CardRun", "RoomPainting" ).addInteger( "hour", self._run->getPaintingHour() ).str();
                }
                case CardRoomSpot::Drawer:
                {
                    return self._run->hasSafeKey() ? SW_LOCKEYREF( "CardRun", "RoomDrawerEmpty" ) : SW_LOCKEYREF( "CardRun", "RoomDrawer" );
                }
                case CardRoomSpot::Safe:
                {
                    return self._run->isSafeOpened() ? SW_LOCKEYREF( "CardRun", "RoomSafeOpen" ) : SW_LOCKEYREF( "CardRun", "RoomSafe" );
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

        static string findNoLabel( const Self&, int32 ) { return string{}; }

        // ---- 고르기 ----
        static bool confirmMap( Self& self, int32 slot )
        {
            vector<int32> listChoice;
            self._run->collectChoices( listChoice );
            if ( self._run->chooseNode( *self._pCatalog, listChoice[static_cast<size_t>( slot )] ) == false )
                return false;
            self.initializeBattle();
            return true;
        }

        static bool confirmBattle( Self& self, int32 slot ) { return self.applyConfirmBattle( slot ); }

        static bool confirmReward( Self& self, int32 slot ) { return self._run->takeReward( slot ); }

        static bool confirmRest( Self& self, int32 slot ) { return slot == 0 ? self._run->restHeal( *self._pCatalog ) : self._run->removeCard( slot - 1 ); }

        static bool confirmAltar( Self& self, int32 slot )
        {
            if ( self._altarDonor < 0 )
            {
                self._altarDonor = slot;
                return true;
            }
            if ( self._altarDonor == slot )
            {
                self._altarDonor = CardRun::kNoSlot; // 같은 카드를 다시 고르면 물린다
                return true;
            }
            if ( self._run->mergeImprint( *self._pCatalog, self._altarDonor, slot ) == false )
                return false;
            self._altarDonor = CardRun::kNoSlot;
            return true;
        }

        static bool confirmRoom( Self& self, int32 slot ) { return self.applyConfirmRoom( static_cast<CardRoomSpot>( slot ) ); }

        static bool confirmNothing( Self&, int32 ) { return false; }

        // ---- 건너뛰기 ----
        static bool skipMap( Self& self ) { return self.switchToNextRun(); }

        static bool skipBattle( Self& self )
        {
            self._listTribute.clear();
            self._battle->endTurn();
            self.getSoundQueue().queueEvent( self._endTurnSound );
            return true;
        }

        static bool skipReward( Self& self ) { return self._run->takeReward( CardRun::kNoSlot ); }

        static bool leaveNode( Self& self )
        {
            self._altarDonor = CardRun::kNoSlot;
            return self._run->leaveNode();
        }

        static bool skipNothing( Self& ) { return false; }

        // ---- 자동 진행 ----
        static void autoConfirmFirst( Self& self ) { (void)self.applyConfirm( 0 ); }

        static void autoBattle( Self& self )
        {
            for ( int32 slot = 0; slot < self._battle->getHand().getCount(); ++slot )
            {
                if ( self._battle->canPlay( slot ) == false )
                    continue;
                const int32 tributeCount = self._battle->findCardDef( self._battle->getHand().getAt( slot ) )->_tribute;
                self._listTribute.clear();
                for ( int32 other = 0; static_cast<int32>( self._listTribute.size() ) < tributeCount; ++other )
                {
                    if ( other != slot )
                        self._listTribute.push_back( other );
                }
                (void)self.applyConfirmBattle( slot );
                return;
            }
            (void)self.applySkip();
        }

        static void autoAltar( Self& self )
        {
            if ( self._run->getDeckSize() < 2 )
            {
                (void)self.applySkip();
                return;
            }
            (void)self.applyConfirm( self._altarDonor == 0 ? 1 : 0 );
        }

        static void autoLeaveRoom( Self& self ) { (void)self.applySkip(); } // 자동 진행은 방을 뒤지지 않는다

        static void autoNothing( Self& ) {}

        static const Row& getRow( CardRunPhase phase )
        {
            static constexpr EnumArray<CardRunPhase, Row> kArrRow = EnumArray<CardRunPhase, Row>::makeKeyed( {
                {     CardRunPhase::Map,             { &StepOps::getMapSlotCount, &StepOps::findMapLabel, &StepOps::confirmMap, &StepOps::skipMap, &StepOps::autoConfirmFirst }},
                {  CardRunPhase::Battle,       { &StepOps::getBattleSlotCount, &StepOps::findBattleLabel, &StepOps::confirmBattle, &StepOps::skipBattle, &StepOps::autoBattle }},
                {  CardRunPhase::Reward, { &StepOps::getRewardSlotCount, &StepOps::findRewardLabel, &StepOps::confirmReward, &StepOps::skipReward, &StepOps::autoConfirmFirst }},
                {    CardRunPhase::Rest,        { &StepOps::getRestSlotCount, &StepOps::findRestLabel, &StepOps::confirmRest, &StepOps::leaveNode, &StepOps::autoConfirmFirst }},
                {   CardRunPhase::Altar,            { &StepOps::getAltarSlotCount, &StepOps::findAltarLabel, &StepOps::confirmAltar, &StepOps::leaveNode, &StepOps::autoAltar }},
                {CardRunPhase::Finished,            { &StepOps::getNoSlotCount, &StepOps::findNoLabel, &StepOps::confirmNothing, &StepOps::skipNothing, &StepOps::autoNothing }},
                {    CardRunPhase::Room,           { &StepOps::getRoomSlotCount, &StepOps::findRoomLabel, &StepOps::confirmRoom, &StepOps::leaveNode, &StepOps::autoLeaveRoom }},
            } );
            return kArrRow[phase];
        }
    };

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
        if ( followBoundCatalog( _pCatalog ) == false )
            return false;
        optional<CardRun> run = CardRun::make( *_pCatalog, _runID, getSeed() );
        if ( run.has_value() == false )
            return false;
        _run.emplace( std::move( *run ) );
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
        return StepOps::getRow( _run->getStep() )._getSlotCount( *this );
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
        return StepOps::getRow( _run->getStep() )._findLabel( *this, slot );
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
        return StepOps::getRow( _run->getStep() )._confirm( *this, slot );
    }

    bool CardRunGameModeComponent::applyConfirmRoom( CardRoomSpot spot )
    {
        if ( spot != CardRoomSpot::Cartridge )
            return _run->searchRoom( *_pCatalog, spot );
        MinigameSubsystem* const pFlow    = GameInstanceSubsystem::findSubsystem<MinigameSubsystem>();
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
        return StepOps::getRow( _run->getStep() )._skip( *this );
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
        optional<CardRun> run = CardRun::make( *_pCatalog, listRun[nextIndex], getSeed() );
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
        StepOps::getRow( _run->getStep() )._stepAuto( *this );
    }

    void CardRunGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        if ( consumeAutoPlayStep( frameTime ) )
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
