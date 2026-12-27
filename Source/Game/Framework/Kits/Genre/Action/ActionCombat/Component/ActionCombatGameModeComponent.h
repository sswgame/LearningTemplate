/**
 * @file ActionCombatGameModeComponent.h
 * @brief 액션 컴뱃 키트(`Game_ActionCombat`)의 디렉터 — (입구 →) 홀 → 보스 → 결과 한 판을 진행합니다. 키트의 `ActionCombatRoom` 을 플레이어 입력 명령(`submitPlayerInput`)으로 돌립니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트의 `ActionCombatRoom`)을 들고 씬과 잇는다. 입력 읽기 · 모습 · HP 바는 클라이언트 모듈
 *          (`Game_Client_ActionCombat` 의 `ActionCombatViewComponent`)이 이 디렉터의 명령 · 읽기 API 로만 다룬다 — 전용 서버는 그 모듈을 짓지 않는다.
 *          룸은 전투만 안다. 플레이어 자리 · HP · 판의 단계(홀, 보스 대기, 보스, 승리, 패배)는 이 디렉터가 가진다(언리얼 GameMode 가 폰의 죽음을 받는 자리).
 *          적 배치는 씬 데이터(PROPERTY), 적 수치는 게임 서비스 `MonsterCatalog`(Hub 의 `*.monsters.xml`)이다.
 *          판이 끝나면(승리 · 패배) `_resultHold` 뒤 미니게임을 끝낸다(디렉터 계약 ③) — 승리는 결과 값 `heal`(`_victoryHeal`)만 내보내고 허브 캐릭터를 직접 고치지 않는다
 *          (허브의 `MinigameRewardComponent` 가 표대로 이펙트로 건다).
 *          장르 완결 루프 시나리오: `dev/game/automation/kit_demos/kit_demo_action_combat.scenario.xml`.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/FixedStepTimer.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"

#include "Game/Framework/Kits/Genre/Action/ActionCombat/ActionCombatRoom.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Combat/AwakeningGauge.h"
#include "Game/Framework/Runtime/Character/Combat/CommandMoveRunner.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 액션 컴뱃 판의 진행 단계입니다(감시 값 `ActionCombat.Phase` 의 수). 승패는 베이스의 결과(`getMatchResult`, 감시 값 `Match.Result`)다. */
    ENUM()
    enum class ActionCombatPhase : uint8
    {
        Hall = 0, ///< 홀 전투 중
        BossWait, ///< 홀을 깨고 보스 룸이 열리기를 기다린다
        Boss,     ///< 보스 전투 중(보스를 쓰러뜨리면 Win, 플레이어 HP 가 0 이면 Lose 로 끝난다)
        Entrance, ///< 홀 앞의 입구 전투 중(입구 배치가 있을 때만 — 깨면 홀이 열린다)
    };

    /**
     * @class ActionCombatGameModeComponent
     * @brief 홀(적 여럿) → 보스 → 승리 · 패배를 플레이어 입력 명령으로 진행합니다.
     */
    REFLECT( Category = "ActionCombat", DisplayName = "Action Combat Game Mode", Tooltip = "Runs one ActionCombat room run (hall, boss, result) from player input commands" )
    class SW_KIT_API ActionCombatGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit ActionCombatGameModeComponent( GameObject& owner );
        ~ActionCombatGameModeComponent() override;

        // ---- 명령(게임 스레드) ----
        /**
         * @brief 이번 프레임의 플레이어 입력을 넘깁니다. 다음 규칙 걸음(`updateGame`)이 걷기 · 공격 · 대시로 씁니다.
         * @details 이동은 마지막 값으로 덮고, 공격 · 대시 누름은 걸음이 쓸 때까지 모은다(한 걸음 사이에 들어온 누름을 잃지 않는다).
         * @return 판이 열렸고 승패가 나지 않아 입력을 받으면 true 입니다(`isAcceptingInput`). 아니면 받지 않고 false 입니다.
         */
        [[nodiscard]] bool submitPlayerInput( float2 move, bool bAttackPressed, bool bDashPressed );
        /** @brief 무기 교체 누름을 넘깁니다. 커맨드 버튼 3 이라 교체 기술(`CommandMoveEffect::SwapWeapon`)이 받습니다. 받는 조건은 `submitPlayerInput` 과 같습니다. */
        [[nodiscard]] bool submitWeaponSwap();

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        /** @brief 판이 열렸고 승패가 나지 않아 입력 명령을 받으면 true 입니다. */
        bool                    isAcceptingInput() const override;
        const ActionCombatRoom& getRoom() const { return _room; }
        ActionCombatPhase       getCombatPhase() const { return _phase; }
        FUNCTION( Watch = "ActionCombat.Phase", Tooltip = "ActionCombatPhase name of the action combat game" )
        ActionCombatPhase getPhase() const { return _phase; }
        FUNCTION( Watch = "ActionCombat.Alive", Tooltip = "Living enemies in the action combat room" )
        int32 getAliveEnemyCount() const { return _room.getAliveEnemyCount(); }
        FUNCTION( Watch = "ActionCombat.Projectiles", Tooltip = "Enemy projectiles in flight in the action combat room" )
        int32         getProjectileCount() const { return static_cast<int32>( _room.getProjectiles().size() ); }
        int32         getPlayerHP() const { return _playerHP; }
        int32         getPlayerMaxHP() const { return _playerMaxHP; }
        const float2& getPlayerPosition() const { return _playerPosition; }
        FUNCTION( Watch = "ActionCombat.PlayerX", Tooltip = "Player room-plane X (m) in the action combat run" )
        float32 getPlayerX() const { return _playerPosition._x; }
        FUNCTION( Watch = "ActionCombat.Cancels", Tooltip = "Recovery cancels done with command moves" )
        int32 getCancelCount() const { return _moveRunner.getCancelCount(); }
        FUNCTION( Watch = "ActionCombat.Awakened", Tooltip = "Whether the awakening state is on" )
        bool isAwakened() const { return _awakening.isActive(); }
        FUNCTION( Watch = "ActionCombat.AwakeningFill", Tooltip = "Awakening gauge 0 to 1" )
        float32 getAwakeningFill() const { return _awakening.getFill( _awakeningRules ); }
        /** @brief 승리면 결과 값 `heal`(`_victoryHeal`)을 냅니다. 패배는 넘길 값이 없다. */
        void collectExtraResult( vector<MinigameResultValue>& outListValue ) const override;

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 받아 둔 입력 명령으로 플레이어를 움직이고 룸 입력을 만듭니다. 모은 누름은 여기서 비운다. */
        ActionCombatRoomFrameInput consumeInput( float32 deltaTime );
        /** @brief 커맨드 기술이 있으면 공격 누름 대신 60 Hz 걸음의 커맨드 결과로 @p inoutInput 의 공격을 정합니다. 각성 배율도 여기서 곱합니다. */
        void applyCommandMoves( GameSeconds frameTime, ActionCombatRoomFrameInput& inoutInput );
        /** @brief 룸 결과(피해 · 클리어)로 단계를 넘깁니다. */
        void applyResult( const ActionCombatRoomFrameResult& result );
        /** @brief 씬의 룸 설정 · 자리와 스폰 목록(입구 · 홀 · 보스)을 @p room 에 겁니다. 시작과 상태 복원이 같은 룸을 세운다. */
        void configureRoom( ActionCombatRoom& room ) const;
        /** @brief 커맨드 기술이 있으면 기술 표를 받아 러너에 겁니다(없으면 비운다). 시작과 상태 복원이 함께 쓴다. */
        [[nodiscard]] bool bindCommandMoves();

    private:
        PROPERTY( Category = "Room", DisplayName = "Entrance Spawns", Tooltip = "Monsters and positions of the entrance fight before the hall; empty starts in the hall" )
        vector<ActionCombatRoomSpawnDef> _listEntranceSpawn{};
        PROPERTY( Category = "Room", DisplayName = "Hall Spawns", Tooltip = "Monsters and positions of the hall fight" )
        vector<ActionCombatRoomSpawnDef> _listHallSpawn{};
        PROPERTY( Category = "Room", DisplayName = "Boss Spawns", Tooltip = "Monsters and positions of the boss fight" )
        vector<ActionCombatRoomSpawnDef> _listBossSpawn{};
        PROPERTY( Required, Category = "Player", DisplayName = "Room", Tooltip = "Dash, invulnerability, attack cooldown and damage of the player; every value is required" )
        ActionCombatRoomRules _roomSettings{};
        PROPERTY( Category = "Player", DisplayName = "Command Moves", Tooltip = "Attacks by command with recovery cancel windows; empty keeps the single cooldown attack" )
        vector<CommandMoveDef> _listCommandMove{};
        PROPERTY( Category = "Player", DisplayName = "Move Data", Tooltip = "Move table holding the frames and cancel windows of the command moves (required when command moves are written)" )
        AssetRef<MoveCatalog> _moveDataPath;
        PROPERTY( Category = "Player", DisplayName = "Weapon Damage Scales", Tooltip = "Damage multiplier per weapon; a swap move cycles them" )
        vector<float32> _listWeaponDamageScale{};
        PROPERTY( Category = "Player", DisplayName = "Awakening", Tooltip = "Awakening gauge rules; zero capacity turns it off" )
        AwakeningRules _awakeningRules{};
        PROPERTY( Category = "Room", DisplayName = "Zone ID", Tooltip = "Zone whose clear gate the room locks (ClearGateStateChangedEvent); the room HUD of that zone follows it" )
        string _zoneID{};
        PROPERTY( Category = "Room", DisplayName = "Map Path", Tooltip = "Map of this room (RoomClearedEvent)" )
        string _mapPath{};
        PROPERTY( Category = "Room", DisplayName = "Return Map Path", Tooltip = "Overworld map to go back to when the player falls (PlayerDefeatedInRoomEvent)" )
        string _returnMapPath{};
        PROPERTY( Category = "Player", DisplayName = "Max HP", Min = 1 )
        int32 _playerMaxHP{ 100 };
        PROPERTY( Category = "Player", DisplayName = "Move Speed", Min = 0.0, Units = "m/s" )
        float32 _playerSpeed{ 4.0f };
        PROPERTY( Category = "Room", DisplayName = "Boss Delay", Tooltip = "Seconds between clearing the hall and the boss fight", Min = 0.1, Units = s )
        Duration _bossDelayDuration{ Duration::fromSeconds( 1 ) };
        PROPERTY( Category = "Result", DisplayName = "Victory Heal", Tooltip = "Result value 'heal' reported on victory (the hub turns it into an effect)", Min = 0 )
        int32 _victoryHeal{ 25 };

        PROPERTY( CustomState )
        ActionCombatRoom _room; ///< 손 본문이 싣는다. 설정 · 배치를 먼저 넣고 읽어야 하고, 종 정의를 지금 카탈로그에서 다시 찾는다
        PROPERTY( RuntimeState )
        Countdown _bossDelay{};
        PROPERTY( RuntimeState )
        float2 _playerPosition{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        FacingDirection _facing{ FacingDirection::Right };
        PROPERTY( RuntimeState, Watch = "ActionCombat.PlayerHP", Tooltip = "Player HP in the action combat run" )
        int32 _playerHP{ 100 };
        PROPERTY( RuntimeState, Min = 0, Watch = "ActionCombat.PlayerHits", Tooltip = "Hits that damaged the player in this run" )
        int32 _playerHitCount{ 0 };
        PROPERTY( RuntimeState )
        ActionCombatPhase _phase{ ActionCombatPhase::Hall };
        PROPERTY( RuntimeState )
        AwakeningGauge _awakening{};
        PROPERTY( RuntimeState, Watch = "ActionCombat.Weapon", Tooltip = "Index of the held weapon (Weapon Damage Scales)" )
        int32                      _weaponIndex{ 0 };
        BoundAssetRef<MoveCatalog> _pMoves{};
        PROPERTY( Transient )
        CommandMoveRunner _moveRunner{}; ///< shortcut: 복원(되감기)하면 입력 버퍼 · 진행 기술이 빈다. 리플레이 판이 커맨드를 쓰면 상태 칸으로 올린다
        PROPERTY( Transient )
        FixedStepTimer _moveTimer{}; ///< 커맨드 걸음(60 Hz)
        PROPERTY( Transient )
        uint16 _pendingButtons{ 0 }; ///< 아직 커맨드 걸음에 싣지 않은 누름(비트 0 공격, 1 대시, 2 무기 교체)
        PROPERTY( Transient )
        float2 _commandMove; ///< 마지막 입력 명령의 이동 축 — 클라이언트가 프레임마다 덮는 입력이라 싣지 않는다
        PROPERTY( Transient )
        uint8 _bAttackQueued : 1; ///< 다음 걸음이 쓸 공격 누름
        PROPERTY( Transient )
        uint8                  _bDashQueued : 1; ///< 다음 걸음이 쓸 대시 누름
        [[maybe_unused]] uint8 _reserved    : 6;
    };
} // namespace sw
