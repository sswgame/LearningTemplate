/**
 * @file KlondikeGameModeComponent.h
 * @brief 카드 게임 키트(`Game_CardGame`)의 혼자 하는 솔리테어 디렉터 — 클론다이크(`KlondikeGame`) 한 판을 진행합니다. 뽑기 · 옮기기 · 되돌리기는 명령으로만 들어옵니다.
 * @details 규칙(`KlondikeGame`)을 들고 씬과 잇는다. 입력 · 모습 · HUD 는 클라이언트 모듈(`Game_Client_CardGame` 의 `KlondikeViewComponent`)이 이 디렉터의 명령 · 읽기 API 로만 다룬다.
 *          옮길 곳은 고르지 않는다: 출발 자리(`kWasteSource` 가 웨이스트, 1.. 이 열)만 정하면 파운데이션을 먼저 보고 그다음 열 위를 찾는다(모바일 솔리테어의 탭 옮기기).
 *          남은 것이 올리기뿐이면(`KlondikeGame::canAutoComplete`) 저절로 마저 올린다. 자동 플레이(`isAutoPlayOn`)는 올리기 → 뒤집기 → 웨이스트 놓기 → 뽑기 차례로 한 수씩 두고,
 *          스톡을 한 바퀴 돌도록 달라진 것이 없으면 진 것으로 끝낸다. 다 올리면 `win`(상금), 자동 플레이가 막히면 `lose` 로 미니게임을 끝낸다.
 *          시나리오: `game/cardgame/automation/klondike.scenario.xml`.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Kits/Genre/Casual/CardGame/KlondikeGame.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Random/WorldSeed.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class KlondikeGameModeComponent
     * @brief 섞기 → 뽑기 · 옮기기 · 되돌리기 → 다 올리면 승리 → 결과를 진행합니다.
     */
    REFLECT( Category = "CardGame", DisplayName = "Klondike Game Mode", Tooltip = "Runs one Klondike solitaire deal of the card kit from draw, move and undo commands, to the win" )
    class SW_KIT_API KlondikeGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        /** @brief 출발 자리 번호입니다. 웨이스트가 0 이고 열 c 는 c + 1 입니다. */
        static constexpr int32 kWasteSource = 0;
        static constexpr int32 kSourceCount = 1 + KlondikeState::kColumnCount;

        KlondikeGameModeComponent();
        ~KlondikeGameModeComponent() override;

        // ---- 명령(게임 스레드) ----
        /** @brief 스톡에서 뒤집습니다(비었으면 웨이스트를 되돌립니다). 명령을 받지 않는 때(`isAwaitingCommand`)이거나 뒤집을 것이 없으면 false 입니다. */
        [[nodiscard]] bool drawStock();
        /** @brief 출발 자리 @p source 의 맨 위에서 옮길 수 있는 데로 옮깁니다(파운데이션 먼저, 그다음 열 위에 가장 긴 앞면 줄). 명령을 받지 않는 때이거나 갈 데가 없으면 false 입니다. */
        [[nodiscard]] bool moveFrom( int32 source );
        /** @brief 마지막 옮기기를 되돌립니다. 명령을 받지 않는 때이거나 되돌릴 것이 없으면 false 입니다. */
        [[nodiscard]] bool undo();

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        /** @brief 판이 열렸고 끝나지 않았으며 사람이 하면 true 입니다(자동 플레이면 false). */
        bool isAwaitingCommand() const;
        bool isAcceptingInput() const override { return isAwaitingCommand(); }
        /** @brief 아래 읽기는 열린 판에서만 부른다(클라이언트 뷰는 열린 판에서만 돈다). 열리지 않았으면 멈춘다(`requireGame`). 열기 전에도 읽는 곳은 감시 값 `find…` 다. */
        const KlondikeGame& getGame() const { return requireGame(); }
        /** @brief 감시 값: 판이 열리기 전이면 빈 값입니다. */
        FUNCTION( Watch = "Klondike.Stock", Tooltip = "Cards left in the stock" )
        optional<int32> findStockCount() const
        {
            return _game.transform( []( const KlondikeGame& game )
            { return game.getState()._stock.getCount(); } );
        }
        FUNCTION( Watch = "Klondike.Waste", Tooltip = "Cards in the waste" )
        optional<int32> findWasteCount() const
        {
            return _game.transform( []( const KlondikeGame& game )
            { return game.getState()._waste.getCount(); } );
        }
        FUNCTION( Watch = "Klondike.Foundation", Tooltip = "Cards on the four foundations (52 wins)" )
        optional<int32> findFoundationCount() const { return _game.transform( &KlondikeGame::getFoundationCardCount ); }
        FUNCTION( Watch = "Klondike.Moves", Tooltip = "Moves made in this deal" )
        optional<int32> findMoveCount() const
        {
            return _game.transform( []( const KlondikeGame& game )
            { return game.getState()._moveCount; } );
        }
        FUNCTION( Watch = "Klondike.Undo", Tooltip = "Moves that can be undone" )
        optional<int32> findUndoCount() const { return _game.transform( &KlondikeGame::getUndoCount ); }

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 열린 판입니다. 열리지 않았으면 호출 순서의 결함이라 모든 구성에서 멈춘다(0 · false 로 답하지 않는다). */
        const KlondikeGame& requireGame() const
        {
            if ( _game.has_value() == false )
                ::sw::internal::reportContractViolation( SW_FUNCTION_SIGNATURE );
            return *_game;
        }
        KlondikeGame& requireGame()
        {
            if ( _game.has_value() == false )
                ::sw::internal::reportContractViolation( SW_FUNCTION_SIGNATURE );
            return *_game;
        }
        /** @brief 섞은 새 판을 엽니다. 설정이 범위 밖이면 오류를 남기고 빈 값입니다. */
        [[nodiscard]] optional<KlondikeGame> makeGame() const;
        /** @brief 스톡에서 뒤집고 소리를 쌓습니다. 뒤집을 것이 없으면 false 입니다. */
        bool applyDrawStock();
        /** @brief 출발 자리 @p source 의 맨 위를 파운데이션에 올립니다. 올릴 수 없으면 false 입니다. */
        bool moveToFoundationFrom( int32 source );
        /**
         * @brief 출발 자리 @p source 에서 열 위로 옮깁니다. 웨이스트는 맨 위 한 장, 열은 앞면 줄입니다.
         * @details @p bRevealOnly 면 뒤집힌 패를 드러내는 옮기기(열의 앞면 줄 전체)만 합니다 — 자동 플레이가 제자리 옮기기를 되풀이하지 않게 한다. 빈 열로 가는 맨 아래 킹은 제자리라 건너뛴다.
         */
        bool moveToTableauFrom( int32 source, bool bRevealOnly );
        /** @brief 자동 플레이의 한 수입니다. 둘 수 없거나 스톡을 한 바퀴 돌도록 달라진 것이 없으면 false 입니다. */
        bool stepAutoPlay();
        /** @brief 남은 것이 올리기뿐이면 마저 올리고, 다 올렸으면 이긴 것으로 끝냅니다. */
        void settle();

    private:
        PROPERTY( Category = "Klondike", DisplayName = "Rules", Tooltip = "Cards drawn at a time and how many times the waste turns over" )
        KlondikeRules _rules{};
        PROPERTY( Category = "Klondike", DisplayName = "Seed" )
        uint32 _seed{ DeterministicRandom32::kDefaultSeed };
        PROPERTY( Category = "Match", DisplayName = "Auto Play Interval", Tooltip = "Time between two auto play moves", Min = 0.01, Units = s )
        Duration _autoPlayInterval{ Duration::fromMilliseconds( 500 ) };
        PROPERTY( Required, Category = "Sound", DisplayName = "Move Sound" )
        hashed_string _moveSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Draw Sound" )
        hashed_string _drawSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Refused Sound" )
        hashed_string _refusedSound;

        PROPERTY( CustomState )
        optional<KlondikeGame> _game; ///< 판이 열렸을 때만 있다. 상태는 같은 설정으로 새로 만든 판에 읽는다
        PROPERTY( RuntimeState )
        Countdown _autoPlayTimer{}; ///< 자동 플레이의 다음 수
        PROPERTY( RuntimeState )
        int32 _idleDrawCount{ 0 }; ///< 자동 플레이가 올리기 · 놓기 없이 연달아 뽑은 수
    };
} // namespace sw
