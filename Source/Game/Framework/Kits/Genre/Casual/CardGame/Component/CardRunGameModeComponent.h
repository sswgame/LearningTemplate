/**
 * @file CardRunGameModeComponent.h
 * @brief 카드 게임 키트(`Game_CardGame`)의 덱 빌딩 로그라이트 디렉터 — 갈림길 판(`CardRun`) 하나를 전투(`CardBattle`)와 번갈아 진행합니다.
 * @details 화면은 단계마다 "고를 자리" 한 줄이다: 지도는 갈 노드, 전투는 손패, 보상은 보상 카드, 쉼터는 [회복, 덱의 카드 덜기 …], 제단은 덱의 카드(첫째는 바칠 것, 둘째는 새길 것).
 *          명령은 `confirm(자리)` · `skip()` · `toggleTribute(자리)` 셋이라 클라이언트 뷰(`CardRunViewComponent`)가 단계를 몰라도 된다.
 *          보스를 이기면 `win`, 쓰러지면 `lose` 로 미니게임을 끝낸다. 시나리오: `dev/game/automation/card_game/card_run.scenario.xml`.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/CardBattle.h"
#include "Game/Framework/Kits/Genre/Casual/CardGame/CardRun.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class CardRunGameModeComponent
     * @brief 지도 → 전투 · 보상 · 쉼터 · 제단 → 보스를 진행합니다.
     */
    REFLECT( Category = "CardGame", DisplayName = "Card Run Game Mode", Tooltip = "Runs one branching deck building run: battles, rewards, rest sites and sigil altars up to the boss" )
    class SW_KIT_API CardRunGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit CardRunGameModeComponent( GameObject& owner );
        ~CardRunGameModeComponent() override;

        // ---- 명령(게임 스레드) ----
        /** @brief 지금 단계의 @p slot 번째 자리를 고릅니다. 명령을 받지 않는 때이거나 할 수 없는 자리면 false 입니다. */
        [[nodiscard]] bool confirm( int32 slot );
        /** @brief 전투는 턴 끝, 보상은 건너뛰기, 쉼터 · 제단은 지나가기, 첫 노드를 고르기 전의 지도는 다음 여정으로 바꾸기입니다. */
        [[nodiscard]] bool skip();
        /** @brief 전투에서 @p slot 번째 손패를 제물로 표시하거나 지웁니다. */
        [[nodiscard]] bool toggleTribute( int32 slot );
        /** @brief 지도 단계에서 일어나 방을 뒤집니다(돌아오기는 `skip`). */
        [[nodiscard]] bool standUp();

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        bool isAwaitingCommand() const;
        bool isAcceptingInput() const override { return isAwaitingCommand(); }
        /** @brief 판이 열렸으면 true 입니다. 아래 읽기는 열린 판에서만 부른다. */
        bool              hasRun() const { return _run.has_value(); }
        const CardRun&    getRun() const { return _run.value( SW_FUNCTION_SIGNATURE ); }
        const CardBattle* findBattle() const { return _battle.has_value() ? &*_battle : nullptr; }
        int32             getSlotCount() const;
        /** @brief 지금 낼 수 있거나 고를 수 있는 자리면 true 입니다. */
        bool isSlotEnabled( int32 slot ) const;
        /** @brief 제물로 표시했거나 제단에 바치기로 고른 자리면 true 입니다. */
        bool isSlotMarked( int32 slot ) const;
        /** @brief 지도 단계의 @p slot 번째 노드 종류입니다. 그 밖이면 빈 이름입니다. */
        hashed_string findSlotType( int32 slot ) const;
        /** @brief 지도 단계의 @p slot 번째 노드로 가면 열리는 단계입니다. 지도 단계가 아니거나 자리 밖이면 없습니다. */
        optional<CardRunPhase> findSlotPhase( int32 slot ) const;
        /** @brief @p slot 번째 자리의 이름입니다(노드 종류 · 카드 이름 · 카드 id). 자리 밖이면 빈 글입니다. */
        string findSlotLabel( int32 slot ) const;

        FUNCTION( Watch = "CardRun.Step", Tooltip = "CardRunPhase name of the run" )
        optional<CardRunPhase> findStep() const { return _run.transform( &CardRun::getStep ); }
        FUNCTION( Watch = "CardRun.Floor", Tooltip = "Floor of the current node (-1 before the first pick)" )
        optional<int32> findFloor() const { return _run.transform( &CardRun::getFloor ); }
        FUNCTION( Watch = "CardRun.Column", Tooltip = "Map column of the current node (-1 before the first pick)" )
        optional<int32> findColumn() const { return _run.transform( &CardRun::getColumn ); }
        FUNCTION( Watch = "CardRun.RunID", Tooltip = "Run id of the open run" )
        optional<hashed_string> findRunID() const { return _run.transform( &CardRun::getRunID ); }
        FUNCTION( Watch = "CardRun.DeckSize", Tooltip = "Cards in the run deck" )
        optional<int32> findDeckSize() const { return _run.transform( &CardRun::getDeckSize ); }
        FUNCTION( Watch = "CardRun.Imprints", Tooltip = "Imprinted effects on the deck" )
        optional<int32> findImprintCount() const { return _run.transform( &CardRun::getImprintCount ); }
        FUNCTION( Watch = "CardRun.PlayerHP", Tooltip = "Player HP (of the battle while one is open)" )
        optional<int32> findPlayerHP() const;
        FUNCTION( Watch = "CardRun.EnemyHP", Tooltip = "Enemy HP while a battle is open" )
        optional<int32> findEnemyHP() const;
        FUNCTION( Watch = "CardRun.SlotCount", Tooltip = "Choices in the current step" )
        optional<int32> findSlotCount() const;
        FUNCTION( Watch = "CardRun.ClockHour", Tooltip = "Hour the room clock shows" )
        optional<int32> findClockHour() const { return _run.transform( &CardRun::getClockHour ); }
        FUNCTION( Watch = "CardRun.Cartridges", Tooltip = "Times the cartridge from the safe was played" )
        optional<int32> findCartridgeCount() const { return _run.transform( &CardRun::getCartridgeCount ); }

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        [[nodiscard]] bool applyConfirm( int32 slot );
        [[nodiscard]] bool applySkip();
        [[nodiscard]] bool applyConfirmBattle( int32 slot );
        /** @brief 방의 자리를 뒤집니다. 카트리지면 다음 장르의 미니게임을 위에 쌓아 엽니다(끝나면 카드판으로 돌아온다). */
        [[nodiscard]] bool applyConfirmRoom( CardRoomSpot spot );
        /** @brief 첫 노드를 고르기 전이면 목록의 다음 여정으로 판을 다시 엽니다. 다른 여정이 없거나 이미 길에 올랐으면 false 입니다. */
        [[nodiscard]] bool switchToNextRun();
        /** @brief 노드를 고른 뒤 전투 단계면 전투를 엽니다. */
        void initializeBattle();
        /** @brief 끝난 전투를 판에 넘기고, 판이 끝났으면 결과를 보이기 시작합니다. */
        void settle();
        void stepAutoPlay();
        /** @brief 카드의 표시 이름입니다. */
        string findCardName( const hashed_string& cardID ) const;

    private:
        PROPERTY( Category = "Run", DisplayName = "Run", Required, Tooltip = "Run id in the catalog" )
        CatalogKey<CardRunDef> _runID{};
        PROPERTY( Category = "Run", DisplayName = "Other Runs", Tooltip = "Runs the player can switch to before the first pick, in this order after the first run" )
        vector<CatalogKey<CardRunDef>> _listOtherRun{};
        PROPERTY( Required, Category = "Battle", DisplayName = "Rules", Tooltip = "Energy, draw and hand limit; player HP comes from the run" )
        CardBattleRules _battleSettings{};
        PROPERTY( Category = "Run", DisplayName = "Seed" )
        uint32 _seed{ DeterministicRandom32::kDefaultSeed };
        PROPERTY( Category = "Run", DisplayName = "Genre Minigames", Tooltip = "Minigames the safe cartridge switches to, one per play in this order" )
        vector<hashed_string> _listGenreMinigame{};
        PROPERTY( Category = "Match", DisplayName = "Auto Play Interval", Tooltip = "Time between two auto play moves", Min = 0.01, Units = s )
        Duration _autoPlayInterval{ Duration::fromMilliseconds( 500 ) };
        PROPERTY( Required, Category = "Sound", DisplayName = "Play Sound" )
        hashed_string _playSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "End Turn Sound" )
        hashed_string _endTurnSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Refused Sound" )
        hashed_string _refusedSound;

        BoundAssetRef<CardBattleCatalog> _pCatalog;
        PROPERTY( CustomState )
        optional<CardRun> _run;
        PROPERTY( CustomState )
        optional<CardBattle> _battle; ///< 전투 단계에만 있다
        PROPERTY( CustomState )
        vector<int32> _listTribute; ///< 제물로 표시한 손패 자리
        PROPERTY( CustomState )
        int32 _altarDonor{ CardRun::kNoSlot }; ///< 제단에서 바치기로 고른 덱 자리(-1 이면 아직)
        PROPERTY( RuntimeState )
        Countdown _autoPlayTimer{};
    };
} // namespace sw
