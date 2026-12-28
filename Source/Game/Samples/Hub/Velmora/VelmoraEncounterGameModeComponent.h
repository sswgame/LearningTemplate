/**
 * @file VelmoraEncounterGameModeComponent.h
 * @brief 벨모라 골짜기의 지역 전투 — 액션 어드벤처 디렉터(`AdventureGameModeComponent`)가 기다리게 한 전투를 액션 룸(홀 → 보스)으로 돌립니다.
 * @details 키트 둘을 섞는 자리라 게임이 가진다 — 지역 · 몸 · 퀘스트는 Game_ActionAdventure, 룸 전투 · 몬스터 표는 Game_ActionCombat 이고 두 키트는 서로를 모른다
 *          (도시 · RTS 를 섞는 `FrontierSkirmishGameModeComponent` 와 같은 자리).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureTargeting.h"
#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureWeaponWear.h"
#include "Game/Framework/Kits/Genre/Action/ActionCombat/ActionCombatRoom.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AdventureGameModeComponent;
    class AdventureRegionCatalog;
    struct AdventureRegionDef;
    struct ItemDef;

    /** @brief 전투의 단계입니다(감시 값 `Velmora.Phase` 가 이름을 읽는다). */
    ENUM()
    enum class VelmoraPhase : uint8
    {
        Explore = 0, ///< 지역 사이를 걷는다(전투 없음)
        Hall,        ///< 지역 전투의 홀
        BossWait,    ///< 홀을 깨고(또는 보스만 있는 지역에 들어서) 보스가 나오기를 기다린다
        Boss         ///< 보스 전투
    };

    /**
     * @class VelmoraEncounterGameModeComponent
     * @brief 같은 오브젝트의 앞에 붙은 액션 어드벤처 디렉터의 지역 전투를 돌립니다. 적 수치는 게임 서비스 `MonsterCatalog` 다.
     * @details 전투가 열리면 디렉터가 게이트를 닫고(플레이어가 그 지역에 묶인다), 여기서 홀 → 보스 대기 → 보스를 돌린다. 닿은 피해(`MonsterStatsDef::_atk`)는 4분의 1 하트 단위로 디렉터에 준다.
     *          입력은 명령(`submitCombatInput`)으로 받는다 — 읽는 쪽 · 룸 그리기는 클라이언트 전용 `VelmoraEncounterViewComponent` 다.
     *          싸움(단계 · 보스 지연 · 모인 누름 · 지역 · 룸)을 싣는다. 키 복원 · 리플레이가 싸움 중간에서 기록과 같게 잇는다.
     *          룸은 길이가 붙은 구간에 실어, 확장 팩을 끈 판에서 그 지역이 표에 없으면 구간을 건너뛰고 싸움을 닫는다(디렉터가 플레이어를 일어설 지역으로 옮긴다).
     */
    REFLECT( Category = "Velmora", DisplayName = "Velmora Encounter Game Mode",
             Tooltip = "Runs the region fights (hall, boss) of the Adventure Game Mode in front of it on the same object with the ActionCombat room" )
    class VelmoraEncounterGameModeComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();

        static constexpr StateFormatDesc kStateFormat{ "VLEN" };
        static constexpr StateFormatDesc kRoomFormat{ "VLRM" }; ///< 룸 구간(지역이 표에서 빠진 판은 길이로 건너뛴다)

        explicit VelmoraEncounterGameModeComponent( GameObject& owner );
        ~VelmoraEncounterGameModeComponent() override;

        /**
         * @brief 이번 프레임의 공격 · 대시 누름과 주목 버튼 상태를 넘깁니다. 누름은 걸음이 쓸 때까지 모은다(싸움이 없는 걸음은 버린다). 판이 열리지 않았으면 false 입니다.
         * @param bTargetHeld 주목 버튼을 누르고 있는지(마지막 값이 다음 걸음에 쓰인다 — 누르고 있는 동안 대상을 쥐고, 떼면 놓는다)
         */
        [[nodiscard]] bool submitCombatInput( bool bAttackPressed, bool bDashPressed, bool bTargetHeld );

        // ---- 같은 오브젝트의 영웅 규칙(`VelmoraHeroGameModeComponent`)이 룸의 적에게 내는 명령(게임 스레드, 싸움 중) ----
        /** @brief 룸의 적 @p index 를 칩니다(`ActionCombatRoom::strikeEnemy`). 쓰러지면 처치 보상을 줍니다. */
        [[nodiscard]] bool strikeEnemy( uint32 index, float32 damage );
        void               holdEnemy( uint32 index, Duration duration ) { _room.holdEnemy( index, duration ); }
        void               setEnemyDormant( uint32 index, bool bDormant ) { _room.setEnemyDormant( index, bDormant ); }
        void               extendPlayerInvulnerable( Duration duration ) { _room.extendPlayerInvulnerable( duration ); }

        // ---- 읽기(클라이언트 · 감시 값) ----
        const ActionCombatRoom& getRoom() const { return _room; }
        bool                    isFighting() const { return _phase == VelmoraPhase::Hall || _phase == VelmoraPhase::Boss; }
        /** @brief 주목 상태입니다. 클라이언트가 대상 표식을 그린다(대상 자리는 `getTargeting().getTargetPosition()`). */
        const AdventureTargeting& getTargeting() const { return _targeting; }
        FUNCTION( Watch = "Velmora.Phase", Tooltip = "VelmoraPhase name of the region fight" )
        VelmoraPhase getPhase() const { return _phase; }
        FUNCTION( Watch = "Velmora.Alive", Tooltip = "Living enemies in the Velmora region fight" )
        int32 getAliveEnemyCount() const { return _room.getAliveEnemyCount(); }
        /** @brief 다음 공격 입력이 먹으면 true 입니다 — 쿨다운이 끝났고 걸음을 기다리는 공격도 없다. */
        FUNCTION( Watch = "Velmora.AttackReady", Tooltip = "1 once the Velmora player's attack cooldown has run out (the next attack press lands)" )
        bool isAttackReady() const { return _room.isAttackReady() && _bAttackQueued == SW_FALSE; }
        /** @brief 가방의 무기에 남은 내구도입니다. 부서져 없으면 0 이고, 가방이 없으면(판이 열리지 않음) 값이 없습니다. */
        FUNCTION( Watch = "Velmora.WeaponDurability", Tooltip = "Durability left on the Velmora player's weapon; 0 while bare-handed" )
        optional<float32> findWeaponDurability() const;
        FUNCTION( Watch = "Velmora.Targeting", Tooltip = "AdventureTargetingState name of the Velmora player's lock-on" )
        AdventureTargetingState getTargetingState() const { return _targeting.getState(); }
        /** @brief 가방의 무기를 @p amount 만큼 닳립니다. 닳릴 무기가 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "velmora.wear", Tooltip = "Wear the player's weapon down by this durability; fails while bare-handed" )
        bool wearWeapon( float32 amount );

    protected:
        [[nodiscard]] bool startGame() override;
        /** @brief 이 판이 새로 열렸으면(복원이 아니면) 디렉터에 남은 열린 전투를 닫습니다. */
        void onGameStarted() override;
        void updateGame( GameSeconds frameTime ) override;
        void serializeGameState( StateIO& io ) override;

    private:
        /** @brief 지역 표의 전투 종이 모두 몬스터 표에 있는지 봅니다. 없는 종마다 오류를 남기고 false 입니다. */
        [[nodiscard]] static bool validateRegionMonsters( const AdventureRegionCatalog& regions );
        /** @brief @p region 의 전투를 엽니다(홀이 있으면 홀, 없으면 보스 대기). */
        void startEncounter( const AdventureRegionDef& region, AdventureGameModeComponent& director );
        void beginBossWait( AdventureGameModeComponent& director );
        /** @brief 이번 걸음에 쓰러진 적의 처치 보상(`MonsterDef::_drops`)을 디렉터를 거쳐 지갑 · 몸에 줍니다. 금(`getDrop`)은 처치 로그에 현상금으로 싣는다. 종은 `startGame` 이 몬스터 표에 있음을 보았다. */
        static void payDrops( const ActionCombatRoomFrameResult& result, AdventureGameModeComponent& director );
        /** @brief 룸을 비우고 탐험으로 되돌립니다(클리어가 아닌 끝). */
        void stopEncounter();
        /**
         * @brief 이번 걸음의 공격이 적에게 닿으면 무기 슬롯으로 한 번 쳐서 내구도를 닳리고, 그 피해를 @p input 에 싣습니다.
         * @details 서버에서 산 무기가 있으면 그것부터 쓴다. 무기가 부서져 가방에 없으면(맨손) 최소 피해를 싣는다.
         */
        void applyWeaponStrike( GameSeconds frameTime, ActionCombatRoomFrameInput& input );
        /**
         * @brief 주목 버튼에 따라 대상을 쥐거나 놓고, 대상이 있으면 공격이 대상 쪽을 향하게 합니다(`input._facing`). 대시 누름이 옆 · 뒤 입력과 함께 오면 회피이고 그 무적을 룸에 더합니다.
         * @details 이동 입력은 대상 쪽이 앞인 틀(옆 = 대상을 도는 쪽, 뒤 = 멀어지는 쪽)로 옮겨 `AdventureTargeting::update` 에 준다. 걸음은 디렉터가 이미 걸었다.
         */
        void applyTargeting( GameSeconds frameTime, AdventureGameModeComponent& director, ActionCombatRoomFrameInput& input );

    private:
        PROPERTY( Category = "Combat", DisplayName = "Boss Delay", Tooltip = "Seconds between clearing the hall (or entering a boss region) and the boss fight", Min = 0.1, Units = s )
        Duration _bossDelayDuration{ Duration::fromSeconds( 1 ) };
        PROPERTY( Required, Category = "Player", DisplayName = "Room", Tooltip = "Dash, invulnerability, attack cooldown and damage of the player; every value is required" )
        ActionCombatRoomRules _roomSettings{};
        PROPERTY( Category = "Player", DisplayName = "Transformed Room", Tooltip = "Room rules while the player is transformed in the shadow world: the weapon is not used and does not wear. Not written: no change" )
        ActionCombatRoomRules _transformedRoomSettings{}; ///< 적었는지는 `_attackRadius` 가 0 보다 큰지로 안다(적는 값은 `Min=0.01`)

        PROPERTY( Required, Category = "Player", DisplayName = "Weapon Wear", Tooltip = "Durability rules of the player's weapon: wear per hit, break damage multiplier, warning ratio" )
        AdventureWeaponWearRules _weaponWearRules{};
        PROPERTY( Required, Category = "Player", DisplayName = "Weapon Item", Tooltip = "Item id of the weapon the player starts with; its bag slot deals the swing damage and wears" )
        CatalogKey<ItemDef> _weaponItem{};
        PROPERTY( Required, Category = "Player", DisplayName = "Targeting", Tooltip = "Lock-on: dead zone of the strafe input, evade durations and the invulnerable time of an evade; every value is required" )
        AdventureTargetingRules _targetingRules{};

        PROPERTY( CustomState )
        ActionCombatRoom _room; ///< 지역 배치로 초기화한 새 룸에 읽는다(`valueInitialized`) — 반사 구조체 칸이면 자기 손 본문의 적 · 투사체가 빠진다
        PROPERTY( RuntimeState )
        Countdown _bossDelay{};
        PROPERTY( RuntimeState )
        hashed_string _region{}; ///< 싸움을 연 지역(룸 배치를 다시 세우는 정체). 탐험으로 돌아가도 다음 싸움까지 남는다
        PROPERTY( RuntimeState )
        VelmoraPhase _phase{ VelmoraPhase::Explore };
        PROPERTY( RuntimeState )
        AdventureTargeting _targeting{}; ///< 싸움 중 주목 상태(대상 · 회피 · 무적 남은 시간). 싸움이 닫히면 놓는다
        PROPERTY( Transient )
        vector<LockOnCandidate> _lockCandidates{}; ///< 걸음마다 다시 채우는 그릇(상태 아님)
        PROPERTY( RuntimeState )
        uint8 _bAttackQueued : 1; ///< 다음 걸음이 쓸 공격 누름
        PROPERTY( RuntimeState )
        uint8 _bDashQueued : 1; ///< 다음 걸음이 쓸 대시 누름
        PROPERTY( RuntimeState )
        uint8                  _bTargetHeld : 1; ///< 주목 버튼을 누르고 있다(마지막으로 넘어온 값)
        [[maybe_unused]] uint8 _reserved    : 5;
    };
} // namespace sw
