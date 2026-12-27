/**
 * @file PartyGameModeComponent.h
 * @brief 파티 아레나 키트(`Game_PartyArena`)의 디렉터 — 라운드 시리즈 한 판을 진행합니다. 라운드(`PartyRoundSeries`)마다 트램펄린 무대(`TrampolineArena`)를 열고, 사람은 명령(`submitPlayerInput`)으로, 나머지는 봇(`TrampolineArena::makeBotInput`)으로 겨룹니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트, 엔진 시계 · 렌더를 모른다)을 들고 씬과 잇는다. 입력 · 모습 · HUD 는 클라이언트 모듈(`Game_Client_PartyArena` 의 `PartyArenaViewComponent`)이
 *          이 디렉터의 명령 · 읽기 API 로만 다룬다 — 전용 서버는 그 모듈을 짓지 않는다. 자동 플레이(`isAutoPlayOn`)면 사람도 봇이 움직인다.
 *          무대 좌표는 절대 자리(가운데가 원점)다. 먼저 우승 점수에 닿거나 라운드 상한까지 하면 끝난다 — 상한에서는 총점이 가장 높은 한 명이 이기고 같으면 무승부다.
 *          우승하면 `win`(상금), 아니면 `lose` 로 미니게임을 끝낸다. 시나리오: `dev/game/automation/party_arena/party_arena.scenario.xml`.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Kits/Genre/Casual/PartyArena/PartyItemSpawner.h"
#include "Game/Framework/Kits/Genre/Casual/PartyArena/PartyRoundSeries.h"
#include "Game/Framework/Kits/Genre/Casual/PartyArena/PartySeriesState.h"
#include "Game/Framework/Kits/Genre/Casual/PartyArena/TrampolineArena.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AbsolutePosition;

    /** @brief 판의 단계입니다(감시 값 `PartyArena.Phase` 는 열거자 이름을 낸다). */
    ENUM()
    enum class PartyGamePhase : uint8
    {
        Round = 0,    ///< 라운드를 겨루는 중
        Intermission, ///< 라운드 사이에 쉰다
        Finished,     ///< 우승자가 정해졌다(무승부면 우승자가 없다)
    };

    /**
     * @class PartyGameModeComponent
     * @brief 라운드 열기 → 겨루기 → 순위 점수 → 다음 라운드 → 우승을 진행합니다.
     */
    REFLECT( Category = "PartyArena", DisplayName = "Party Game Mode", Tooltip = "Runs one PartyArena round series on the trampoline arena: the player from input commands, the rivals by bots" )
    class SW_KIT_API PartyGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        static constexpr int32 kLocalPlayer = 0;  ///< 사람의 번호다
        static constexpr int32 kNoWinner    = -1; ///< 우승자가 없다(끝나지 않았거나 무승부)

        explicit PartyGameModeComponent( GameObject& owner );
        ~PartyGameModeComponent() override;

        // ---- 명령(게임 스레드) ----
        /** @brief 사람의 이번 프레임 입력입니다(눌림은 다음 고정 걸음까지 남는다 — `TrampolineArena::setInput`). 입력을 받지 않는 때(`isAcceptingInput`)면 false 입니다. */
        [[nodiscard]] bool submitPlayerInput( const TrampolineInput& input );
        /** @brief 락스텝 와이어(`TrampolineArena::writeInput`)로 쓴 @p player 의 입력을 받습니다. 사람의 입력(`submitPlayerInput`)도 이 길로 들어온다. 입력을 받지 않는 때이거나 바이트가 깨졌거나 남으면 false 입니다(버리고 경고를 남긴다). */
        [[nodiscard]] bool submitEncodedInput( int32 player, const vector<uint8>& bytes );
        /** @brief 개발 명령: 아이템 효과를 줍니다(`TrampolineArena::giveItem`). 라운드를 겨루는 중이 아니면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "party.giveitem", Tooltip = "Give a party item to a player (0 is the local player)" ) bool givePlayerItem( int32 player, const hashed_string& itemID );
        /** @brief 개발 명령: 사람을 그 자리의 공중에 멈춰 둡니다(`TrampolineArena::placePlayer`). 라운드를 겨루는 중이 아니면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "party.place", Tooltip = "Put a player still in the air: player, x, y, z (m, arena centre is the origin)" ) bool placePlayerAt( int32 player, float32 x, float32 y, float32 z );
        /** @brief 개발 명령: 0 이 아니면 봇이 아무것도 누르지 않고 제자리에서 튑니다. */
        [[nodiscard]] FUNCTION( DevCommand = "party.freezebots", Tooltip = "1 stops the bot input, 0 lets the bots play again" ) bool freezeBots( int32 frozen );

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        /** @brief 라운드를 겨루는 중이고 사람이 움직이면 true 입니다(자동 플레이면 false). */
        bool                   isAcceptingInput() const override;
        const TrampolineArena& getArena() const { return _arena; }
        /** @brief 시리즈 읽기는 열린 판에서만 부른다(클라이언트 뷰는 열린 판에서만 돈다). 열리지 않았으면 멈춘다(`requireSeries`). 열기 전에도 읽는 곳은 감시 값 `find…` 다. */
        const PartySeriesState& getSeries() const { return requireSeries(); }
        /** @brief 사람 @p player 의 절대 자리입니다. 없는 번호면 원점입니다. */
        AbsolutePosition getPlayerPosition( int32 player ) const;
        FUNCTION( Watch = "PartyArena.Phase", Tooltip = "PartyGamePhase name of the party game" )
        PartyGamePhase getPhase() const { return _phase; }
        int32          getRound() const { return requireSeries().getRoundNumber(); }
        /** @brief 감시 값: 판이 열리기 전이면 빈 값입니다(시리즈가 아직 없다). */
        FUNCTION( Watch = "PartyArena.Round", Tooltip = "Round number (0 = first)" )
        optional<int32> findRound() const { return _series.transform( &PartySeriesState::getRoundNumber ); }
        FUNCTION( Watch = "PartyArena.PlayerScore", Tooltip = "Round score of the local player" )
        int32 getPlayerRoundScore() const;
        int32 getPlayerTotal() const { return requireSeries().getTotal( kLocalPlayer ); }
        FUNCTION( Watch = "PartyArena.PlayerTotal", Tooltip = "Placement points of the local player" )
        optional<int32> findPlayerTotal() const { return _series.transformWith( *this, &PartyGameModeComponent::getPlayerTotal ); }
        int32           getPlayerRingOutCount() const { return _playerRingOutCount; }
        FUNCTION( Watch = "PartyArena.PlayerCombo", Tooltip = "Bounce combo of the local player" )
        int32 getPlayerCombo() const;
        FUNCTION( Watch = "PartyArena.PlayerHeight", Tooltip = "Height of the local player above the trampoline (m)" )
        float32 getPlayerHeight() const;
        FUNCTION( Watch = "PartyArena.Invulnerable", Tooltip = "1 while the local player cannot be hit after a respawn" )
        int32 getPlayerInvulnerable() const;
        FUNCTION( Watch = "PartyArena.PlayerEventCount", Tooltip = "Arena events of the local player so far; key: TrampolineEventType name (Hit counts being hit)" )
        optional<int32> findPlayerEventCount( const hashed_string& typeName ) const;

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 열린 판의 시리즈입니다. 열리지 않았으면 호출 순서의 결함이라 모든 구성에서 멈춘다(0 · false 로 답하지 않는다). */
        const PartySeriesState& requireSeries() const { return _series.value( SW_FUNCTION_SIGNATURE ); }
        PartySeriesState&       requireSeries() { return _series.value( SW_FUNCTION_SIGNATURE ); }
        /** @brief 카탈로그를 빌려 시리즈를 만듭니다. 열지 못하면 오류를 남기고 빈 값입니다. 카탈로그를 받은 뒤에만 부른다. */
        [[nodiscard]] optional<PartySeriesState> makeSeries() const;
        /** @brief 시리즈 @p series 의 지금 라운드로 무대를 준비합니다(출발은 하지 않는다). 설정이 틀렸으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool startRound( const PartySeriesState& series, TrampolineArena& outArena ) const;
        /** @brief 무대 · 시리즈 이벤트를 로그로 냅니다. */
        void reportEvents();
        /** @brief 끝난 라운드의 점수를 시리즈에 넣고 다음 단계로 넘깁니다. */
        void settleRound();
        /** @brief 우승자 @p winner 로 판을 끝냅니다. */
        void finishSeries( int32 winner );
        /** @brief 라운드 상한에서 총점이 가장 높은 한 명입니다. 같은 총점이 둘이면 `kNoWinner` 입니다. */
        int32 findLeader() const;

    private:
        PROPERTY( Category = "Data", DisplayName = "Items", Tooltip = "Arena item spawn file (which items and how often; the items are PartyItem fragments in the item catalog); empty plays without items" )
        AssetRef<PartyItemSpawner> _items;
        PROPERTY( Category = "Match", DisplayName = "Bots", Tooltip = "Players moved by bots", Min = 1, Max = 3 )
        int32 _botCount{ 2 };
        PROPERTY( Category = "Match", DisplayName = "Round Limit", Tooltip = "The series ends after this many rounds even without a winner", Min = 1 )
        int32 _roundLimit{ 5 };
        PROPERTY( Category = "Match", DisplayName = "Intermission", Min = 0.1, Units = s )
        Duration _intermission{ Duration::fromSeconds( 2 ) };
        PROPERTY( Category = "Match", DisplayName = "Seed" )
        uint32 _seed{ DeterministicRandom32::kDefaultSeed };
        PROPERTY( Category = "Arena", DisplayName = "Arena Settings" )
        TrampolineRules _arenaSettings{};
        PROPERTY( Required, Category = "Sound", DisplayName = "TrampolineEventType Sounds", Tooltip = "Sound event per TrampolineEventType; an empty value is silent (every key must be written)" )
        EnumArray<TrampolineEventType, hashed_string> _arrEventSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Round Sound" )
        hashed_string _roundSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Item Spawned Sound" )
        hashed_string _itemSpawnedSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Item Expired Sound" )
        hashed_string _itemExpiredSound;

        BoundAssetRef<PartyRoundSeries> _pCatalog;
        BoundAssetRef<PartyItemSpawner> _pItems;       ///< 아이템 없는 판이면 비었다
        BoundAssetRef<ItemCatalog>      _pItemCatalog; ///< `PartyItem` 조각(게임 범위의 아이템 카탈로그). 아이템 없는 판이면 비었다
        PROPERTY( CustomState )
        optional<PartySeriesState> _series; ///< 판이 열렸을 때만 있다. 상태는 같은 카탈로그 · 사람 수로 새로 만든 시리즈에 읽는다
        PROPERTY( CustomState )
        TrampolineArena _arena; ///< 읽은 시리즈의 라운드로 연 뒤에 읽는다(valueInitialized)
        PROPERTY( Transient )
        vector<TrampolineEvent> _listArenaEvent;
        PROPERTY( Transient )
        vector<PartyItemEvent> _listItemEvent;
        PROPERTY( Transient )
        vector<PartySeriesEvent> _listSeriesEvent;
        PROPERTY( RuntimeState )
        Countdown _phaseTimer{}; ///< 쉬는 시간
        PROPERTY( RuntimeState )
        PartyGamePhase _phase{ PartyGamePhase::Round };
        PROPERTY( RuntimeState, Min = -1 )
        int32 _winner{ kNoWinner };
        PROPERTY( RuntimeState, Min = 0, Watch = "PartyArena.PlayerRingOuts", Tooltip = "Times the local player fell off the arena" )
        int32 _playerRingOutCount{ 0 }; ///< 사람이 떨어진 수(모든 라운드)
        PROPERTY( Transient, ReadOnly, Watch = "PartyArena.PlayerHits", Tooltip = "Rivals the local player knocked back with a dash" )
        int32 _playerHitCount{ 0 };
        PROPERTY( Transient )
        EnumArray<TrampolineEventType, int32> _arrPlayerEventCount{}; ///< 사람의 알림을 종류마다 센 수(모든 라운드)
        PROPERTY( Transient )
        uint8                  _bBotsFrozen : 1; ///< 개발 명령 `party.freezebots`
        [[maybe_unused]] uint8 _reserved    : 7;
    };
} // namespace sw
