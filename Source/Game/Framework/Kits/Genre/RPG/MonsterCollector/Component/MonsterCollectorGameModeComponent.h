/**
 * @file MonsterCollectorGameModeComponent.h
 * @brief 몬스터 수집 키트(`Game_MonsterCollector`)의 디렉터 — 풀밭을 걸어 야생 몬스터를 만나고 정한 수를 잡는 한 판을 진행합니다.
 *        키트의 전투(`MonsterBattle`) · 보관함(`MonsterStorage`) · 조우 표(`MonsterCollectorCatalog`)를 씬 데이터로 열고 명령으로 돌립니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트, 엔진 시계 · 렌더를 모른다)을 들고 씬과 잇는다. 입력 · 모습 · HUD 는 클라이언트 모듈
 *          (`Game_Client_MonsterCollector` 의 `MonsterCollectorViewComponent`)이 이 디렉터의 명령 · 읽기 API 로만 다룬다 — 전용 서버는 그 모듈을 짓지 않는다.
 *          전투는 명령 하나가 라운드 하나다(야생 쪽은 기대 피해가 가장 큰 기술을 쓴다). 쓰러진 개체를 바꾸는 동안은 교체 명령만 받는다. 쉼터에서는 파티를 회복하고 볼을 채운다.
 *          정한 수를 잡으면 승리, 파티가 모두 쓰러지면 패배다. 판이 끝나면 `_resultHold` 뒤 미니게임을 끝내고(디렉터 계약 ③) 잡은 수만큼의 보상을 결과 값으로 낸다.
 *          장르 완결 루프 시나리오: `dev/game/automation/monster_collector/monster_collector_slice.scenario.xml`.
 */
#pragma once
#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterCollector/MonsterBattle.h"
#include "Game/Framework/Kits/Genre/RPG/MonsterCollector/MonsterCollectorCatalog.h"
#include "Game/Framework/Kits/Genre/RPG/MonsterCollector/MonsterInstance.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Camera/ICameraFocusSource.h"
#include "Game/Framework/Runtime/Character/Combat/Damage/ElementChart.h"
#include "Game/Framework/Runtime/World/Encounter/StepEncounterCounter.h"
#include "Game/Framework/Runtime/World/Query/WalkSweep.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 몬스터 수집 판의 진행 단계입니다(감시 값 `MonsterCollector.Phase` 의 수). 승패(정한 수를 잡음 · 파티 전멸)는 베이스의 결과(`getMatchResult`)다. */
    ENUM()
    enum class MonsterCollectorPhase : uint8
    {
        Explore = 0, ///< 풀밭을 걷는다
        Battle,      ///< 야생 전투 명령을 기다린다
    };

    /** @brief 슬롯이 차 못 배운 기술 하나입니다(디렉터의 상태 칸). */
    REFLECT()
    struct MonsterPendingMove
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _moveID{};
        PROPERTY( Min = 0 )
        int32 _member{ 0 }; ///< 배울 파티 개체의 순서
    };

    /**
     * @brief 판이 열린 동안의 규칙 상태 둘(보관함 · 전투)입니다. 같은 카탈로그로 한꺼번에 만들어진다.
     * @details 카탈로그 없는 규칙 상태가 형식으로 없다: 둘은 기본 생성자가 없고 디렉터는 판을 열 때 이 묶음을 `optional` 로 쥔다(없으면 열리지 않은 판).
     *          열기 전 값은 디렉터의 `find…` 가 빈 값으로 답하고, 상태 참조(`getStorage` 등)는 열린 판에서만 부른다(상용 엔진의 "월드가 있어야 게임 상태가 있다" 와 같다).
     */
    struct SW_KIT_API MonsterCollectorGameState
    {
        MonsterStorage _storage;
        MonsterBattle  _battle;

        MonsterCollectorGameState( MonsterStorage&& storage, MonsterBattle&& battle )
            : _storage{ std::move( storage ) }
            , _battle{ std::move( battle ) }
        {
        }
    };

    /**
     * @class MonsterCollectorGameModeComponent
     * @brief 걷기(걸음 조우) ↔ 야생 전투(기술 · 볼 · 교체 · 도망) → 정한 수 포획 · 전멸을 명령으로 진행합니다.
     */
    REFLECT( Category = "MonsterCollector", DisplayName = "Monster Collector Game Mode", Tooltip = "Runs one MonsterCollector outing: step encounters, wild battles from commands and a capture goal" )
    class SW_KIT_API MonsterCollectorGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit MonsterCollectorGameModeComponent( GameObject& owner );
        ~MonsterCollectorGameModeComponent() override;

        // ---- 명령(게임 스레드) ----
        /** @brief 걷는 축을 넘깁니다. 다음 걸음이 쓰고 마지막 값으로 덮습니다. 걷는 단계가 아니면 받지 않고 false 입니다. */
        [[nodiscard]] bool submitMove( float2 move );
        /**
         * @brief 명령을 기다리는 개체의 기술 슬롯 @p moveSlot 을 상대의 @p targetSlot 자리에 씁니다. 1:1 은 바로 라운드가 돌고, 2:2 는 두 자리가 모두 명령을 받으면 돕니다.
         *        전투 중이 아니거나 빈 슬롯이거나 없는 자리이거나 교체를 기다리면 false 입니다.
         */
        [[nodiscard]] bool submitAttack( int32 moveSlot, int32 targetSlot = 0 );
        /** @brief 볼 하나를 던져 라운드를 돌립니다. 볼이 없거나 전투 명령을 받지 않으면 false 입니다. */
        [[nodiscard]] bool submitBall();
        /** @brief 파티의 @p partyIndex 로 바꿉니다. 쓰러진 자리를 채우는 교체는 라운드를 쓰지 않습니다. 바꿀 수 없으면 false 입니다. */
        [[nodiscard]] bool submitSwitch( int32 partyIndex );
        /** @brief 야생 전투에서 도망칩니다. 실패하면 상대만 움직입니다. 전투 명령을 받지 않으면 false 입니다. */
        [[nodiscard]] bool submitRun();
        /** @brief 쉼터에서 파티를 모두 회복하고 볼을 처음 수로 채웁니다. 쉼터 밖이면 false 입니다. */
        [[nodiscard]] bool submitRest();
        /** @brief 쉼터에서 파티 맨 뒤 개체를 보관함에 맡깁니다. 쉼터 밖이거나 싸울 수 있는 개체가 파티에 남지 않거나 보관함이 차면 false 입니다. */
        [[nodiscard]] bool submitDeposit();
        /** @brief 쉼터에서 보관함 맨 앞 개체를 파티로 데려옵니다. 쉼터 밖이거나 보관함이 비었거나 파티가 차면 false 입니다. */
        [[nodiscard]] bool submitWithdraw();
        /** @brief 쉼터에서 파티 맨 앞 둘의 순서를 바꿉니다. 쉼터 밖이거나 파티가 하나뿐이면 false 입니다. */
        [[nodiscard]] bool submitSwapLead();
        /** @brief 트레이너 곁에서 트레이너 전투(볼 · 도망 없음)를 엽니다. 이기면 한 번만 `Trainer Reward` 를 받습니다. 거리 밖이거나 이미 이겼거나 싸울 수 있는 개체가 없으면 false 입니다. */
        [[nodiscard]] bool submitChallenge();
        // 쌍둥이(2:2 트레이너)도 `submitChallenge` 가 연다. 싸울 수 있는 개체가 둘 있어야 받는다.
        /** @brief 진화석(`Stone Item`)을 파티 맨 앞 개체에 씁니다. 진화하지 않으면 돌을 쓰지 않고 false 입니다. */
        [[nodiscard]] bool submitUseStone();
        /**
         * @brief 걷는 중에 들판에 보이는 야생에게 볼을 던집니다. 등 뒤에서 던지면 `Back Hit Multiplier` 가 곱해지고, 뿌리치면 그 개체와 전투가 열립니다.
         *        보이는 야생이 없거나 `Throw Range` 밖이거나 볼 · 싸울 개체가 없으면 false 입니다.
         */
        [[nodiscard]] bool submitThrowBall();
        AbsolutePosition   getFieldMonsterPosition() const { return AbsolutePosition::fromGround( _fieldMonsterPosition ); }
        /** @brief 감시 값: 들판에 보이는 야생의 수(0 · 1)입니다. */
        FUNCTION( Watch = "MonsterCollector.FieldMonsters", Tooltip = "Wild monsters visible in the field" )
        int32 getFieldMonsterCount() const { return _fieldMonster._speciesID.empty() ? 0 : 1; }
        /** @brief 들판에 보이는 야생입니다. 없으면 nullptr 입니다. */
        const MonsterInstance* findFieldMonster() const { return _fieldMonster._speciesID.empty() ? nullptr : &_fieldMonster; }
        /** @brief 쉼터에서 다음 지닌 물건(`Held Items`)을 파티 맨 앞 개체에 들립니다. 남은 것이 없거나 이미 들고 있으면 false 입니다. */
        [[nodiscard]] bool submitGiveItem();
        /** @brief 쉼터에서 파티 맨 앞 둘로 알을 받습니다(`MonsterInstance::breed`). 판마다 한 번이고, 종이 맞지 않거나 둘 곳이 없으면 false 입니다. */
        [[nodiscard]] bool submitBreed();
        /** @brief 교환 상대 곁에서 파티 맨 앞(`Trade Want`)을 `Trade Give` 종(같은 레벨)과 바꿉니다. 받은 개체는 교환 진화 조건을 봅니다. 판마다 한 번이고, 바꿀 수 없으면 false 입니다. */
        [[nodiscard]] bool submitTrade();
        /** @brief 기다리는 진화의 @p branch 번째 대상(`getPendingEvolution`)으로 진화합니다. 기다리는 진화가 없거나 번호가 밖이거나 이제 조건이 안 맞으면 false 입니다. */
        [[nodiscard]] bool submitEvolve( int32 branch );
        /** @brief 기다리는 진화를 그만둡니다(포켓몬의 B). 그 개체는 다음 레벨까지 다시 묻지 않고, 돌은 남습니다. 기다리는 것이 없으면 false 입니다. */
        [[nodiscard]] bool submitCancelEvolution();
        /** @brief 쉼터에서 파티 맨 앞 개체를 앞 종으로 되돌립니다(`revertible` 분기만). 되돌릴 것이 없으면 false 입니다. */
        [[nodiscard]] bool submitDevolve();
        /** @brief 확인 · 취소를 기다리는 진화입니다. 그동안은 걷기 · 던지기 · 쉼터 · 교환 · 도전을 받지 않습니다. */
        const PendingEvolution& getPendingEvolution() const { return _pendingEvolution; }
        FUNCTION( Watch = "MonsterCollector.Evolving", Tooltip = "Branches of the evolution waiting for confirm or cancel (0 when none)" )
        int32 getPendingBranchCount() const { return static_cast<int32>( _pendingEvolution._targets.size() ); }
        /** @brief 지금 교환할 수 있으면 true 입니다(거리 · 앞선 개체의 종 · 아직 안 함). */
        bool isTradeReady() const;
        /** @brief 슬롯이 가득 차 못 배운 기술(전투 알림 `MoveLearnBlocked`)을 파티의 그 개체가 @p moveSlot 칸을 잊고 배우게 합니다. 걷는 단계가 아니거나 기다리는 기술이 없거나 슬롯이 범위 밖이면 false 입니다. */
        [[nodiscard]] bool submitReplaceMove( int32 moveSlot );
        /** @brief 못 배워 `submitReplaceMove` 를 기다리는 기술이 있으면 true 입니다. */
        FUNCTION( Watch = "MonsterCollector.PendingMove", Tooltip = "1 while a move blocked by full slots waits for ReplaceMove or skip" )
        bool hasPendingMove() const { return _pendingMoves.empty() == false; }
        /** @brief 기다리는 맨 앞 기술을 배우지 않고 버립니다(포켓몬의 "배우지 않는다"). 다음 기술이 있으면 그것이 앞으로 옵니다. 걷는 단계가 아니거나 기다리는 기술이 없으면 false 입니다. */
        [[nodiscard]] bool submitSkipMove();

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        /** @brief 이 판의 카탈로그입니다. 열기 전이면 nullptr 입니다. */
        const MonsterCollectorCatalog* findCatalog() const { return _pCatalog.get(); }
        /** @brief 보관함 · 전투 참조는 열린 판에서만 부른다(`isStarted`, 클라이언트 뷰는 열린 판에서만 돈다). 열리지 않았으면 멈춘다(`requireRun`). */
        const MonsterStorage& getStorage() const { return requireRun()._storage; }
        const MonsterBattle&  getBattle() const { return requireRun()._battle; }
        FUNCTION( Watch = "MonsterCollector.Phase", Tooltip = "MonsterCollectorPhase name of the monster collector game" )
        MonsterCollectorPhase getPhase() const { return _phase; }
        /** @brief 지금 명령을 받는 개체입니다(걷는 동안은 파티 맨 앞). 판이 열리기 전이면 nullptr 입니다. */
        const MonsterInstance* findLead() const;
        /** @brief 전투에서 다음 명령이 향하는 플레이어 자리입니다 — 교체를 기다리는 자리가 먼저다. */
        int32 getCommandPosition() const;
        /** @brief 쓰러진 개체 대신 나설 개체를 고르기를 기다리면 true 입니다. */
        bool isAwaitingSwitch() const { return _phase == MonsterCollectorPhase::Battle && getBattle().findSwitchPosition( kPlayerTeam ).has_value(); }
        /** @brief 감시 값: 명령을 받는 플레이어 자리의 순서입니다(1:1 과 전투 밖은 0). */
        FUNCTION( Watch = "MonsterCollector.CommandSlot", Tooltip = "Battle slot the next player command goes to" )
        int32 getCommandSlot() const { return _phase == MonsterCollectorPhase::Battle ? getCommandPosition() / MonsterBattle::kTeamCount : 0; }
        /** @brief 감시 값: 플레이어 편에서 서 있는 개체 수입니다(전투 밖은 0). */
        FUNCTION( Watch = "MonsterCollector.PlayerStanding", Tooltip = "Player monsters standing in the battle" )
        int32 getPlayerStandingCount() const { return _phase == MonsterCollectorPhase::Battle ? getBattle().countStanding( kPlayerTeam ) : 0; }
        /** @brief 감시 값: 상대 편에서 서 있는 개체 수입니다(전투 밖은 0). */
        FUNCTION( Watch = "MonsterCollector.FoeStanding", Tooltip = "Opposing monsters standing in the battle" )
        int32 getFoeStandingCount() const { return _phase == MonsterCollectorPhase::Battle ? getBattle().countStanding( kEnemyTeam ) : 0; }
        /** @brief 야생 상대의 HP 입니다. 전투 중이 아니면 0 입니다. */
        FUNCTION( Watch = "MonsterCollector.FoeHP", Tooltip = "HP of the wild monster (0 outside a battle)" )
        int32 getFoeHP() const;
        /** @brief 감시 값: 첫 상대 자리의 스피드 단계(−6..+6)입니다. 전투 중이 아니면 0 입니다. */
        FUNCTION( Watch = "MonsterCollector.FoeSpeedStage", Tooltip = "Speed stage of the first opposing monster (0 outside a battle)" )
        int32 getFoeSpeedStage() const { return _phase == MonsterCollectorPhase::Battle ? getBattle().getStage( kEnemyTeam, MonsterStat::Speed ) : 0; }
        /** @brief 감시 값: 첫 플레이어 자리에 나선 파티 순서입니다. 전투 중이 아니면 0 입니다. */
        FUNCTION( Watch = "MonsterCollector.ActiveIndex", Tooltip = "Party index of the monster in the first player slot (0 outside a battle)" )
        int32 getActiveIndex() const { return _phase == MonsterCollectorPhase::Battle ? getBattle().getActiveIndex( kPlayerTeam ) : 0; }
        /** @brief 감시 값: 명령을 받는 개체의 첫 기술 칸에 남은 PP 입니다. 판이 열리기 전이면 빈 값입니다. */
        FUNCTION( Watch = "MonsterCollector.LeadPP", Tooltip = "PP left in the first move slot of the monster that takes the commands" )
        optional<int32> findLeadPP() const;
        /** @brief 감시 값: 명령을 받는 개체의 종 id 입니다. 판이 열리기 전이면 빈 값입니다. */
        FUNCTION( Watch = "MonsterCollector.LeadSpecies", Tooltip = "Species id of the monster that takes the commands" )
        optional<string> findLeadSpecies() const;
        int32            getRemainingBallCount() const { return _remainingBallCount; }
        int32            getCaptureCount() const { return _captureCount; }
        int32            getCaptureGoal() const { return _captureGoal; }
        /** @brief 파티 개체 수입니다. 열린 판에서만 부른다. */
        int32 getPartySize() const { return static_cast<int32>( getStorage().getParty().size() ); }
        /** @brief 파티 맨 앞 개체의 총 경험치입니다. 열린 판에서만 부른다(열린 판의 파티는 비지 않는다). */
        int32 getLeaderXP() const;
        /** @brief 감시 값: 판이 열리기 전이면 빈 값입니다(보관함이 아직 없다). */
        FUNCTION( Watch = "MonsterCollector.PartySize", Tooltip = "Monsters in the party" )
        optional<int32> findPartySize() const { return _run.transformWith( *this, &MonsterCollectorGameModeComponent::getPartySize ); }
        FUNCTION( Watch = "MonsterCollector.LeaderXP", Tooltip = "Total experience of the first party monster" )
        optional<int32> findLeaderXP() const { return _run.transformWith( *this, &MonsterCollectorGameModeComponent::getLeaderXP ); }
        FUNCTION( Watch = "MonsterCollector.PartyEggs", Tooltip = "Eggs still in the party" )
        optional<int32> findPartyEggCount() const
        {
            return _run.transformWith( *this, []( const MonsterCollectorGameModeComponent& mode )
            {
                return static_cast<int32>( ContainerUtil::countIf( mode.getStorage().getParty(), []( const MonsterInstance& monster )
                { return monster.isEgg(); } ) );
            } );
        }
        FUNCTION( Watch = "MonsterCollector.BoxSize", Tooltip = "Monsters in the box" )
        optional<int32> findBoxSize() const
        {
            return _run.transformWith( *this, []( const MonsterCollectorGameModeComponent& mode )
            { return static_cast<int32>( mode.getStorage().getBox().size() ); } );
        }
        FUNCTION( Watch = "MonsterCollector.DexSeen", Tooltip = "Species met" )
        optional<int32> findDexSeen() const
        {
            return _run.transformWith( *this, []( const MonsterCollectorGameModeComponent& mode )
            { return mode.getStorage().getSeenCount(); } );
        }
        FUNCTION( Watch = "MonsterCollector.DexCaught", Tooltip = "Species owned at some point" )
        optional<int32> findDexCaught() const
        {
            return _run.transformWith( *this, []( const MonsterCollectorGameModeComponent& mode )
            { return mode.getStorage().getCaughtCount(); } );
        }
        FUNCTION( Watch = "MonsterCollector.LeaderFriendship", Tooltip = "Friendship of the first party monster" )
        optional<int32> findLeaderFriendship() const
        {
            return _run.transformWith( *this, []( const MonsterCollectorGameModeComponent& mode )
            { return mode.getStorage().getParty().front()._friendship._value; } );
        }
        AbsolutePosition getPlayerPosition() const { return AbsolutePosition::fromGround( _playerPosition ); }
        AbsolutePosition getRestPosition() const { return AbsolutePosition::fromGround( _restPosition ); }
        FUNCTION( Watch = "MonsterCollector.PlayerX", Tooltip = "Absolute ground-plane X (m) of the player" )
        float32 getPlayerX() const { return _playerPosition._x; }
        /** @brief 쉼터를 쓸 수 있는 거리 안이면 true 입니다. */
        bool isNearRest() const;

        [[nodiscard]] bool tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const;
        /** @brief 잡은 수 × `_captureReward` 를 돈으로 냅니다. 패배한 판은 내지 않습니다. */
        void collectExtraResult( vector<MinigameResultValue>& outValues ) const override;

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 열린 판의 규칙 상태입니다. 열리지 않았으면 호출 순서의 결함이라 모든 구성에서 멈춘다(0 · false 로 답하지 않는다). */
        const MonsterCollectorGameState& requireRun() const { return _run.value( SW_FUNCTION_SIGNATURE ); }
        MonsterCollectorGameState&       requireRun() { return _run.value( SW_FUNCTION_SIGNATURE ); }
        /** @brief 씬 데이터의 시작 개체로 보관함을 만듭니다. 모르는 종이거나 하나도 없으면 오류를 남기고 빈 값입니다. */
        [[nodiscard]] optional<MonsterStorage> makeStorage();
        void                                   updateExplore( float32 deltaTime );
        /** @brief `Throw Range` 가 있으면 조우 표에서 뽑은 야생을 `Field Monster Position` 에 세웁니다. 걸음 조우의 난수 수열은 건드리지 않습니다. */
        void spawnFieldMonster();
        /** @brief 잡은 개체를 보관함에 넣고 목표를 셉니다. 전투의 볼과 던지기가 함께 씁니다. */
        void acceptCapture( const MonsterInstance& captured );
        /** @brief 조우 표에서 야생 개체를 뽑아 전투를 엽니다. 맞는 조우가 없으면 걷기를 잇습니다. */
        void startWildBattle();
        /** @brief 파티와 @p foes 로 전투를 열고 전투 단계로 넘어갑니다(야생전 @p bWild 는 볼 · 도망을 쓰고, @p slotCount 2 는 2:2). */
        void startBattle( const vector<MonsterInstance>& foes, bool bWild, int32 slotCount );
        /** @brief @p speciesList 를 `Trainer Level` 로 세워 트레이너전을 엽니다. */
        void startTrainerBattle( const vector<CatalogKey<MonsterSpeciesDef>>& speciesList, int32 slotCount );
        /** @brief 플레이어가 @p target 에서 쓰는 거리(`_useRadius`) 안이면 true 입니다. */
        [[nodiscard]] bool isNear( const float2& target ) const;
        /** @brief 걷는 단계에서 쉼터를 쓸 수 있으면 true 입니다(회복 · 맡기기 · 데려오기 · 순서 바꾸기). */
        [[nodiscard]] bool isCampUsable() const;
        /** @brief 플레이어 행동과 야생의 행동으로 라운드 하나를 돌립니다. 쓸 수 없는 행동이면 false 입니다. */
        [[nodiscard]] bool playRound( const MonsterAction& action );
        /** @brief 상대 자리 @p position 의 행동입니다 — 기대 피해가 가장 큰 기술과 대상, 쓸 것이 없으면 비어 있습니다. */
        [[nodiscard]] optional<MonsterAction> findFoeAction( int32 position ) const;
        /** @brief 전투 알림의 소리를 쌓습니다 — 쓴 기술은 기술 표의 소리, 나머지는 이 판의 이벤트다. */
        void queueBattleSound( const MonsterBattleEvent& event );
        /** @brief 라운드 뒤: 알림을 로그로 내고 전투가 끝났으면 파티를 돌려받아 다음 단계로 넘깁니다. */
        void settleBattle();
        /** @brief 걷는 중이고 기다리는 진화가 없으면 true 입니다. */
        [[nodiscard]] bool canWalk() const;
        /** @brief 진화 조건이 맞은 첫 파티 개체의 진화를 시작합니다(거절한 레벨 이하는 건너뛴다). 이미 기다리면 그대로입니다. */
        void evolveParty();
        /** @brief 파티의 @p member 진화를 @p context 계기로 시작합니다. 맞는 분기가 없으면 false 입니다. */
        [[nodiscard]] bool startEvolution( int32 member, const EvolutionContext& context );
        /** @brief 기다리는 진화를 @p targetID 로 확인합니다. 이제 조건이 안 맞으면 취소하고 false 입니다. 부르는 쪽이 `_pendingEvolution` 의 원소를 주고 본문이 그 목록을 비우므로 값으로 받습니다. */
        bool completeEvolution( const hashed_string& targetID );
        /** @brief 파티의 @p member 를 @p speciesID 로 바꾸고 슬롯이 차 막힌 기술을 기다림에 더합니다. */
        [[nodiscard]] bool evolveMember( int32 member, const hashed_string& speciesID );
        /** @brief 못 배운 기술을 기다림에 더합니다. 이미 기다리면 그대로입니다. */
        void addPendingMove( int32 member, const hashed_string& moveID );
        /** @brief 파티의 @p member 가 기다리던 기술을 모두 지웁니다(파티를 떠날 때). */
        void removePendingMoves( int32 member );
        /** @brief 이 판의 시간대 · 지역에서 @p monster 가 @p itemID(없으면 비어 있다) · 교환 계기로 보는 진화 조건입니다. */
        EvolutionContext makeEvolutionContext( const MonsterInstance& monster, const hashed_string& itemID, bool bTrade ) const;
        /** @brief 판을 @p result(`Win` · `Lose`)로 끝내고 결과를 보여 주는 시간을 셉니다. */
        void finishGame( MatchResult result );

    private:
        PROPERTY( Category = "Rules", DisplayName = "Element Chart", Tooltip = "Type chart of the battles (required)" )
        AssetRef<ElementChart> _elementChart;
        PROPERTY( Category = "Party", DisplayName = "Starters", Tooltip = "Species ids (catalog) of the starting party" )
        vector<CatalogKey<MonsterSpeciesDef>> _starters{};
        PROPERTY( Category = "Party", DisplayName = "Starter Level", Min = 1, Max = 100 )
        int32 _starterLevel{ 10 };
        PROPERTY( Category = "Party", DisplayName = "Box Capacity", Min = 0 )
        int32 _boxCapacity{ 30 };
        PROPERTY( Category = "Encounter", DisplayName = "Area", Tooltip = "Area name of the encounter tables (catalog)" )
        hashed_string _area{};
        PROPERTY( Category = "Encounter", DisplayName = "Time Of Day", Tooltip = "Time group of the encounter tables" )
        hashed_string _timeOfDay{};
        PROPERTY( Category = "Encounter", DisplayName = "Rate", Tooltip = "Encounter chance per step", Min = 0.0, Max = 1.0, Units = ratio )
        float32 _encounterRate{ 0.2f };
        PROPERTY( Category = "Encounter", DisplayName = "Grace Steps", Tooltip = "Steps without an encounter after the previous one", Min = 0 )
        int32 _graceSteps{ 3 };
        PROPERTY( Category = "Capture", DisplayName = "Balls", Tooltip = "Balls carried at the start and after a rest", Min = 0 )
        int32 _ballCount{ 5 };
        PROPERTY( Category = "Capture", DisplayName = "Ball Multiplier", Min = 0.1 )
        float32 _ballMultiplier{ 1.0f };
        PROPERTY( Category = "Capture", DisplayName = "Goal", Tooltip = "Captures that finish the outing", Min = 1 )
        int32 _captureGoal{ 2 };
        PROPERTY( Category = "Capture", DisplayName = "Reward", Tooltip = "Money per capture reported to the hub", Min = 0 )
        int32 _captureReward{ 10 };
        PROPERTY( Category = "Capture", DisplayName = "Stone Item", Tooltip = "Item (item catalog) of the evolution stones; the species evolve into the <Evolve item> target (required when Stones is above 0)" )
        CatalogKey<ItemDef> _stoneItem{};
        PROPERTY( Category = "Capture", DisplayName = "Stones", Tooltip = "Evolution stones carried at the start and after a rest", Min = 0 )
        int32 _stoneCount{ 0 };
        PROPERTY( Category = "Capture", DisplayName = "Evolution Show", Tooltip = "Time a single-branch evolution plays before it completes; cancel during it", Min = 0.0, Units = s )
        Duration _evolutionShow{ Duration::fromSeconds( 3 ) };
        PROPERTY( Category = "Field Monster", DisplayName = "Throw Range", Tooltip = "Distance a ball reaches the visible wild monster; 0: none is placed", Min = 0.0, Units = m )
        float32 _throwRange{ 0.0f };
        PROPERTY( Category = "Field Monster", DisplayName = "Field Monster Position", Tooltip = "Absolute ground-plane position (X, Z) of the visible wild monster" )
        float2 _fieldMonsterPosition{ 0.0f, 0.0f };
        PROPERTY( Category = "Field Monster", DisplayName = "Field Monster Facing", Tooltip = "Ground-plane direction the visible wild monster looks in" )
        float2 _fieldMonsterFacing{ 1.0f, 0.0f };
        PROPERTY( Category = "Field Monster", DisplayName = "Back Hit Multiplier", Tooltip = "Extra ball multiplier for a throw from behind", Min = 1.0 )
        float32 _backHitMultiplier{ 1.5f };
        PROPERTY( Category = "Capture", DisplayName = "Held Items", Tooltip = "Traits with item=true (catalog) handed to the lead at the camp, one per command in this order" )
        vector<CatalogKey<MonsterTraitDef>> _heldItems{};
        PROPERTY( Category = "Trainer", DisplayName = "Trainer Position", Tooltip = "Absolute ground-plane position (X, Z) of the trainer; challenged within Use Radius" )
        float2 _trainerPosition{ 0.0f, 0.0f };
        PROPERTY( Category = "Trainer", DisplayName = "Trainer Team", Tooltip = "Species ids (catalog) of the trainer team; empty: no trainer in this outing" )
        vector<CatalogKey<MonsterSpeciesDef>> _trainerFoes{};
        PROPERTY( Category = "Trainer", DisplayName = "Twin Position", Tooltip = "Absolute ground-plane position (X, Z) of the twin trainers (two against two); challenged within Use Radius" )
        float2 _twinPosition{ 0.0f, 0.0f };
        PROPERTY( Category = "Trainer", DisplayName = "Twin Team", Tooltip = "Species ids (catalog) of the twin trainers; empty: no double battle in this outing" )
        vector<CatalogKey<MonsterSpeciesDef>> _twinFoes{};
        PROPERTY( Category = "Trainer", DisplayName = "Trainer Level", Min = 1, Max = 100 )
        int32 _trainerLevel{ 10 };
        PROPERTY( Category = "Trainer", DisplayName = "Trainer Reward", Tooltip = "Money reported to the hub for beating the trainer", Min = 0 )
        int32 _trainerReward{ 0 };
        PROPERTY( Category = "Trade", DisplayName = "Trade Position", Tooltip = "Absolute ground-plane position (X, Z) of the trading partner; traded within Use Radius" )
        float2 _tradePosition{ 0.0f, 0.0f };
        PROPERTY( Category = "Trade", DisplayName = "Trade Want", Tooltip = "Species id the partner asks for (must lead the party); empty with Trade Give: no trade" )
        CatalogKey<MonsterSpeciesDef> _tradeWant{};
        PROPERTY( Category = "Trade", DisplayName = "Trade Give", Tooltip = "Species id the partner hands over at the same level" )
        CatalogKey<MonsterSpeciesDef> _tradeGive{};
        PROPERTY( Category = "Field", DisplayName = "Start", Tooltip = "Absolute ground-plane position (X, Z) the player starts at" )
        float2 _startPosition{ 0.0f, 0.0f };
        PROPERTY( Category = "Field", DisplayName = "Rest", Tooltip = "Absolute ground-plane position (X, Z) of the camp" )
        float2 _restPosition{ 0.0f, 2.0f };
        PROPERTY( Category = "Field", DisplayName = "Walk", Tooltip = "Speed, body radius and the ground-plane box the player can walk in" )
        GroundWalkSettings _walkSettings{
            {-8.0f, -4.0f},
            {16.0f,  4.0f}
        };
        PROPERTY( Category = "Field", DisplayName = "Use Radius", Tooltip = "Distance at which the camp can be used", Min = 0.1, Units = m )
        float32 _useRadius{ 1.0f };
        PROPERTY( Category = "Field", DisplayName = "Step Length", Tooltip = "Distance walked per encounter step", Min = 0.1, Units = m )
        float32 _stepLength{ 1.0f };
        PROPERTY( Required, Category = "Sound", DisplayName = "MonsterBattleEventType Sounds", Tooltip = "Sound event per MonsterBattleEventType; an empty value is silent (every key must be written)" )
        EnumArray<MonsterBattleEventType, hashed_string> _eventSounds;
        PROPERTY( Required, Category = "Sound", DisplayName = "Encounter Sound" )
        hashed_string _encounterSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Evolved Sound" )
        hashed_string _evolvedSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Rest Sound" )
        hashed_string _restSound;

        BoundAssetRef<MonsterCollectorCatalog> _pCatalog;
        BoundAssetRef<ElementChart>            _pChart;
        PROPERTY( CustomState )
        optional<MonsterCollectorGameState> _run; ///< 비어 있으면 열리지 않은 판이다
        PROPERTY( RuntimeState )
        StepEncounterCounter _encounterCounter{}; ///< 두 셈의 범위는 안쪽 칸의 Min · Max(`restore` 와 같다)가 본다
        PROPERTY( Transient )
        vector<MonsterBattleEvent> _battleEvents;
        PROPERTY( RuntimeState )
        MonsterInstance _fieldMonster{}; ///< 들판에 보이는 야생(종 id 가 비면 없음)
        PROPERTY( RuntimeState )
        float2 _playerPosition{ 0.0f, 0.0f };
        PROPERTY( Transient )
        float2 _commandMove; ///< 마지막 입력 명령의 이동 축 — 클라이언트가 프레임마다 덮는 입력이라 싣지 않는다
        PROPERTY( RuntimeState )
        RateAccumulator _stride{}; ///< 다음 걸음까지 걸은 몫(걸음 단위, 0 이상 1 미만 — 상태 코덱이 밖의 값 · NaN 을 거절한다)
        PROPERTY( RuntimeState, Min = 0, Watch = "MonsterCollector.BallCount", Tooltip = "Balls left" )
        int32 _remainingBallCount{ 0 };
        PROPERTY( RuntimeState, Min = 0, Watch = "MonsterCollector.StoneCount", Tooltip = "Evolution stones left" )
        int32 _remainingStoneCount{ 0 };
        PROPERTY( RuntimeState, Min = 0, Watch = "MonsterCollector.TrainerWins", Tooltip = "Trainer battles won in this outing" )
        int32 _trainerWinCount{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _twinWinCount{ 0 };
        PROPERTY( RuntimeState, Min = 0, Watch = "MonsterCollector.ItemsGiven", Tooltip = "Held items handed out in this outing" )
        int32 _givenItemCount{ 0 };
        PROPERTY( RuntimeState, Min = 0, Watch = "MonsterCollector.Trades", Tooltip = "Trades done in this outing" )
        int32 _tradeCount{ 0 };
        PROPERTY( RuntimeState, Min = 0, Watch = "MonsterCollector.Eggs", Tooltip = "Eggs received in this outing" )
        int32 _eggCount{ 0 };
        PROPERTY( RuntimeState, Min = 0, Watch = "MonsterCollector.CaptureCount", Tooltip = "Monsters captured in this outing" )
        int32 _captureCount{ 0 };
        PROPERTY( RuntimeState, Min = 0, Watch = "MonsterCollector.BattleCount", Tooltip = "Battles opened in this outing" )
        int32 _battleCount{ 0 }; ///< 연 전투 수 — 전투마다의 난수 시드가 된다(저장을 거쳐도 같은 전투가 나온다)
        PROPERTY( RuntimeState )
        vector<MonsterPendingMove> _pendingMoves{}; ///< 슬롯이 차 못 배운 기술(막힌 순서). 파티 순서가 바뀌면 개체를 따라가고, 떠난 개체의 것은 지운다
        PROPERTY( RuntimeState )
        PendingEvolution _pendingEvolution{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _evolutionMember{ 0 }; ///< `_pendingEvolution` 의 파티 순서(기다리는 동안은 파티 순서를 바꾸는 명령을 받지 않는다)
        PROPERTY( RuntimeState )
        MonsterCollectorPhase _phase{ MonsterCollectorPhase::Explore };
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};

    private:
        PROPERTY( Interface = ICameraFocusSource )
        CameraFocusPort<MonsterCollectorGameModeComponent> _cameraFocusPort{ *this };
    };
} // namespace sw
