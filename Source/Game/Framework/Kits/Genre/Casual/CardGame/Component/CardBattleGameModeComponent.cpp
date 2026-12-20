#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/Component/CardBattleGameModeComponent.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

namespace sw
{
    namespace
    {
        struct CardBattleGameModeComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "CBGM" };
        };
    } // namespace

    CardBattleGameModeComponent::CardBattleGameModeComponent()
        : _pCatalog{}
        , _battle{}
    {
    }

    CardBattleGameModeComponent::~CardBattleGameModeComponent() = default;

    optional<CardBattle> CardBattleGameModeComponent::makeBattle() const
    {
        const CardBattleDeckDef* const  pDeck  = _pCatalog->findDeck( _deckID );
        const CardBattleEnemyDef* const pEnemy = _pCatalog->findEnemy( _enemyID );
        if ( pDeck == nullptr || pEnemy == nullptr )
        {
            SW_LOG_ERROR_ID( "CardBattle.DeckOrEnemyMissing", "Card battle game mode: deck '%#' or enemy '%#' is not in the catalog - the battle does not open", _deckID.c_str(), _enemyID.c_str() );
            return nullopt;
        }
        CardBattleEnemy enemy;
        enemy._listIntent           = pEnemy->_listIntent;
        enemy._hp                   = pEnemy->_hp;
        optional<CardBattle> battle = CardBattle::make( *_pCatalog, _battleSettings, pDeck->_listCard, enemy, _seed );
        if ( battle.has_value() == false )
            SW_LOG_ERROR_ID( "CardBattle.DeckNotOpened", "Card battle game mode: deck '%#' has no card or an unknown one - the battle does not open", _deckID.c_str() );
        return battle;
    }

    bool CardBattleGameModeComponent::startGame()
    {
        _battle.reset(); // 다시 여는 판이 앞 판의 전투를 쥐지 않게 먼저 비운다. 열지 못하면 열리지 않은 채로 남는다
        if ( acquireBoundCatalog( _pCatalog ) == false )
            return false;
        optional<CardBattle> battle = makeBattle();
        if ( battle.has_value() == false )
            return false;
        _battle.emplace( std::move( *battle ) );
        _autoPlayTimer.start( _autoPlayInterval );
        return true;
    }

    void CardBattleGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "CardBattle.Started", "[CardBattle] deck '%#' against '%#' (%# HP) - the player turn waits for commands (play card, end turn)", _deckID.c_str(), _enemyID.c_str(), getEnemyHP() );
    }

    bool CardBattleGameModeComponent::isAwaitingCommand() const
    {
        return isStarted() && requireBattle().getPhase() == MatchResult::Ongoing && isAutoPlayOn() == false;
    }

    bool CardBattleGameModeComponent::isPlayable( int32 handIndex ) const
    {
        return isStarted() && requireBattle().canPlay( handIndex );
    }

    const CardBattleEffect* CardBattleGameModeComponent::findEnemyIntent() const
    {
        return requireBattle().getEnemy().findIntent();
    }

    bool CardBattleGameModeComponent::playCard( int32 handIndex )
    {
        if ( isAwaitingCommand() == false )
            return false;
        if ( applyCard( handIndex ) == false )
        {
            getSoundQueue().queueEvent( _refusedSound );
            return false;
        }
        settle();
        return true;
    }

    bool CardBattleGameModeComponent::endTurn()
    {
        if ( isAwaitingCommand() == false )
            return false;
        applyEndTurn();
        settle();
        return true;
    }

    bool CardBattleGameModeComponent::applyCard( int32 handIndex )
    {
        CardBattle& battle        = requireBattle();
        const int32 enemyHPBefore = battle.getEnemy()._hp;
        const int32 blockBefore   = battle.getPlayerBlock();
        if ( battle.playCard( handIndex ) == false )
            return false;
        getSoundQueue().queueEvent( _playSound );
        if ( battle.getEnemy()._hp < enemyHPBefore )
            getSoundQueue().queueEvent( _hitSound );
        if ( battle.getPlayerBlock() > blockBefore )
            getSoundQueue().queueEvent( _blockSound );
        return true;
    }

    void CardBattleGameModeComponent::applyEndTurn()
    {
        CardBattle& battle         = requireBattle();
        const int32 playerHPBefore = battle.getPlayerHP();
        battle.endTurn();
        getSoundQueue().queueEvent( battle.getPlayerHP() < playerHPBefore ? _hurtSound : _endTurnSound );
    }

    void CardBattleGameModeComponent::stepAutoPlay()
    {
        for ( int32 handIndex = 0; handIndex < requireBattle().getHand().getCount(); ++handIndex )
        {
            if ( isPlayable( handIndex ) == false )
                continue;
            (void)applyCard( handIndex ); // 낼 수 있는 카드다
            return;
        }
        applyEndTurn();
    }

    void CardBattleGameModeComponent::settle()
    {
        // 부르는 곳은 모두 플레이어 차례에 한 수를 둔 바로 뒤다(`isAwaitingCommand` · `updateGame` 의 차례 갈래) — 차례가 끝난 수에서 한 번만 여기를 지난다.
        const CardBattle& battle = requireBattle();
        if ( battle.getPhase() == MatchResult::Ongoing )
            return;
        finishMatch( battle.getPhase() == MatchResult::Win ? MatchResult::Win : MatchResult::Lose );
        SW_LOG_INFO_ID( "CardBattle.Finished", "[CardBattle] %# on turn %# with %# HP left", battle.getPhase() == MatchResult::Win ? "victory" : "defeat", battle.getTurn(), battle.getPlayerHP() );
    }

    void CardBattleGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        if ( isAutoPlayOn() && _autoPlayTimer.update( frameTime ) )
        {
            stepAutoPlay();
            _autoPlayTimer.start( _autoPlayInterval );
            settle();
        }
    }

    void CardBattleGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( CardBattleGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 열린 판(`_battle`)만 쓰고 읽는다. 열리지 않은 판은 전투도 카탈로그도 없어 어느 쪽이든 거절이다.
        if ( io.check( _battle.has_value() ) == false )
            return;
        if ( io.isWriting() )
        {
            io.value( *_battle );
        }
        else
        {
            // 전투는 같은 카탈로그 · 같은 덱으로 새로 만들어 읽고 끝까지 맞을 때만 갈아 끼운다(키트 계약).
            // `StateIO::valueInitialized` 는 기본 생성을 요구해 못 쓴다 — 기본 생성자가 없는 전투라 만들기를 직접 쓴다.
            optional<CardBattle> made = makeBattle();
            if ( io.check( made.has_value() ) == false )
                return;
            io.value( *made );
            if ( io.isOk() == false )
                return;
            _battle.emplace( std::move( *made ) );
        }
        io.end();
    }
} // namespace sw
