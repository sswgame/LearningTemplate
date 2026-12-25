/**
 * @file CardBattleGameModeComponent.h
 * @brief 카드 게임 키트(`Game_CardGame`)의 혼자 하는 판 디렉터 — 덱 전투(`CardBattle`) 한 판을 진행합니다. 카드 내기 · 턴 끝은 명령(`playCard` · `endTurn`)으로만 들어옵니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트, 엔진 시계 · 렌더를 모른다)을 들고 씬과 잇는다. 입력 · 모습 · HUD 는 클라이언트 모듈(`Game_Client_CardGame` 의 `CardBattleViewComponent`)이
 *          이 디렉터의 명령 · 읽기 API 로만 다룬다 — 전용 서버는 그 모듈을 짓지 않는다. 자동 플레이(`isAutoPlayOn`)면 낼 수 있는 앞 패부터 내고 턴을 마친다.
 *          둘이 하는 판(허브의 카드 탁자)은 서버가 행동을 중계 · 판정하는 셰딩 카드 판이라 디렉터가 다르다 — 여기는 서버 없이 한 프로세스에서 끝나는 판이다.
 *          덱 · 상대는 카탈로그(`CardBattleCatalog` 의 `<Deck>` · `<Enemy>`)다. 이기면 `win`(상금), 쓰러지면 `lose` 로 미니게임을 끝낸다.
 *          시나리오: `dev/game/automation/card_game/card_game.scenario.xml`.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/CardBattle.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class CardBattleGameModeComponent
     * @brief 덱 섞기 → 내 턴(카드 내기) ↔ 상대 턴 → 승패 → 결과를 진행합니다.
     */
    REFLECT( Category = "CardGame", DisplayName = "Card Battle Game Mode", Tooltip = "Runs one deck battle of the card kit from play card and end turn commands, to victory or defeat" )
    class SW_KIT_API CardBattleGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit CardBattleGameModeComponent( GameObject& owner );
        ~CardBattleGameModeComponent() override;

        // ---- 명령(게임 스레드) ----
        /** @brief 손의 @p handIndex 번째 카드를 냅니다. 명령을 받지 않는 때(`isAwaitingCommand`)이거나 낼 수 없는 카드(없는 자리 · 에너지 부족)면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "cardbattle.play", Tooltip = "Play the card at a hand index (0 = leftmost)" ) bool playCard( int32 handIndex );
        /** @brief 카탈로그의 카드 한 장을 손에 쥐여 줍니다(`CardBattle::addCardToHand`). 명령을 받지 않는 때면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "cardbattle.givehand", Tooltip = "Put one catalog card into the hand" ) bool giveCard( const hashed_string& cardID );
        /** @brief 내 턴을 마칩니다(상대가 할 일을 하고 다음 턴이 열린다). 명령을 받지 않는 때면 false 입니다. */
        [[nodiscard]] bool endTurn();

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        /** @brief 판이 열렸고 내 턴이며 사람이 하면 true 입니다(자동 플레이면 false). */
        bool isAwaitingCommand() const;
        bool isAcceptingInput() const override { return isAwaitingCommand(); }
        /** @brief 아래 전투 읽기는 열린 판에서만 부른다(클라이언트 뷰는 열린 판에서만 돈다). 열리지 않았으면 멈춘다(`requireBattle`). 열기 전에도 읽는 곳은 감시 값 `find…` 다. */
        const CardBattle& getBattle() const { return requireBattle(); }
        /** @brief 손의 @p handIndex 번째 카드를 지금 낼 수 있으면 true 입니다(에너지가 된다). */
        bool isPlayable( int32 handIndex ) const;
        /** @brief 상대가 이번 턴 끝에 할 일입니다. 할 일이 없으면 nullptr 입니다. */
        const CardBattleEffect* findEnemyIntent() const;
        MatchResult             getPhase() const { return requireBattle().getPhase(); }
        int32                   getTurn() const { return requireBattle().getTurn(); }
        int32                   getPlayerHP() const { return requireBattle().getPlayerHP(); }
        int32                   getEnemyHP() const { return requireBattle().getEnemy()._hp; }
        int32                   getHandCount() const { return requireBattle().getHand().getCount(); }
        int32                   getEnergy() const { return requireBattle().getEnergy(); }
        int32                   getDrawPileCount() const { return requireBattle().getDrawPile().getCount(); }
        int32                   getExhaustPileCount() const { return requireBattle().getExhaustPile().getCount(); }
        /** @brief 감시 값: 판이 열리기 전이면 빈 값입니다(전투가 아직 없다). */
        FUNCTION( Watch = "CardBattle.Phase", Tooltip = "MatchResult name of the deck battle" )
        optional<MatchResult> findPhase() const { return _battle.transform( &CardBattle::getPhase ); }
        FUNCTION( Watch = "CardBattle.Turn", Tooltip = "Deck battle turn (1 = first)" )
        optional<int32> findTurn() const { return _battle.transform( &CardBattle::getTurn ); }
        FUNCTION( Watch = "CardBattle.PlayerHP", Tooltip = "Player HP" )
        optional<int32> findPlayerHP() const { return _battle.transform( &CardBattle::getPlayerHP ); }
        FUNCTION( Watch = "CardBattle.EnemyHP", Tooltip = "Enemy HP" )
        optional<int32> findEnemyHP() const { return _battle.transformWith( *this, &CardBattleGameModeComponent::getEnemyHP ); }
        FUNCTION( Watch = "CardBattle.HandCount", Tooltip = "Cards in hand" )
        optional<int32> findHandCount() const { return _battle.transformWith( *this, &CardBattleGameModeComponent::getHandCount ); }
        FUNCTION( Watch = "CardBattle.Energy", Tooltip = "Energy left this turn" )
        optional<int32> findEnergy() const { return _battle.transform( &CardBattle::getEnergy ); }
        FUNCTION( Watch = "CardBattle.Block", Tooltip = "Player block left this turn" )
        optional<int32> findPlayerBlock() const { return _battle.transform( &CardBattle::getPlayerBlock ); }
        FUNCTION( Watch = "CardBattle.DrawPile", Tooltip = "Cards in the draw pile" )
        optional<int32> findDrawPileCount() const { return _battle.transformWith( *this, &CardBattleGameModeComponent::getDrawPileCount ); }
        FUNCTION( Watch = "CardBattle.ExhaustPile", Tooltip = "Cards exhausted in this battle" )
        optional<int32> findExhaustPileCount() const { return _battle.transformWith( *this, &CardBattleGameModeComponent::getExhaustPileCount ); }

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 열린 판의 전투입니다. 열리지 않았으면 호출 순서의 결함이라 모든 구성에서 멈춘다(0 · false 로 답하지 않는다). */
        const CardBattle& requireBattle() const { return _battle.value( SW_FUNCTION_SIGNATURE ); }
        CardBattle&       requireBattle() { return _battle.value( SW_FUNCTION_SIGNATURE ); }
        /** @brief 카탈로그의 덱 · 상대로 전투를 엽니다. 없는 덱 · 상대이거나 덱이 비면 오류를 남기고 빈 값입니다. 카탈로그를 받은 뒤에만 부른다. */
        [[nodiscard]] optional<CardBattle> makeBattle() const;
        /** @brief 자동 플레이의 한 수 — 낼 수 있는 앞 패를 내거나, 없으면 턴을 마칩니다. */
        void stepAutoPlay();
        /** @brief 패를 내고 그 결과의 소리를 쌓습니다(규칙이 알림을 내지 않아 앞뒤의 값을 견준다). 낼 수 없으면 false 입니다. */
        bool applyCard( int32 handIndex );
        /** @brief 턴을 마치고 상대의 차례 결과의 소리를 쌓습니다. */
        void applyEndTurn();
        /** @brief 승패가 났으면 로그를 남기고 결과 보이기를 시작합니다. */
        void settle();

    private:
        PROPERTY( Category = "Battle", DisplayName = "Deck", Required, Tooltip = "Deck id in the catalog" )
        CatalogKey<CardBattleDeckDef> _deckID{};
        PROPERTY( Category = "Battle", DisplayName = "Enemy", Required, Tooltip = "Enemy id in the catalog" )
        CatalogKey<CardBattleEnemyDef> _enemyID{};
        PROPERTY( Required, Category = "Battle", DisplayName = "Rules", Tooltip = "Player HP, energy, draw and hand limit; every value is required" )
        CardBattleRules _battleSettings{};
        PROPERTY( Category = "Battle", DisplayName = "Seed" )
        uint32 _seed{ DeterministicRandom32::kDefaultSeed };
        PROPERTY( Category = "Match", DisplayName = "Auto Play Interval", Tooltip = "Time between two auto play moves", Min = 0.01, Units = s )
        Duration _autoPlayInterval{ Duration::fromMilliseconds( 500 ) };
        PROPERTY( Required, Category = "Sound", DisplayName = "Play Sound" )
        hashed_string _playSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Hit Sound" )
        hashed_string _hitSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Block Sound" )
        hashed_string _blockSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "End Turn Sound" )
        hashed_string _endTurnSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Hurt Sound" )
        hashed_string _hurtSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Refused Sound" )
        hashed_string _refusedSound;

        BoundAssetRef<CardBattleCatalog> _pCatalog;
        PROPERTY( CustomState )
        optional<CardBattle> _battle; ///< 판이 열렸을 때만 있다. 상태는 같은 카탈로그 · 덱으로 새로 만든 전투에 읽는다
        PROPERTY( RuntimeState )
        Countdown _autoPlayTimer{}; ///< 자동 플레이의 다음 수
    };
} // namespace sw
