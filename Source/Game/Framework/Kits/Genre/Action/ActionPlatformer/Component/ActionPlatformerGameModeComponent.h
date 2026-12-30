/**
 * @file ActionPlatformerGameModeComponent.h
 * @brief 액션 플랫포머 키트(`Game_ActionPlatformer`)의 디렉터 — 스테이지 한 판을 진행합니다. 키트의 몸(`ActionPlatformerMotor`)과 진행(`ActionStageRun`)을 플레이어 입력 명령(`submitPlayerInput`)으로 돌립니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트)을 들고 씬과 잇는다. 입력 읽기 · 모습은 클라이언트 모듈(`Game_Client_ActionPlatformer` 의 `ActionPlatformerViewComponent`)이
 *          이 디렉터의 명령 · 읽기 API 로만 다룬다 — 전용 서버는 그 모듈을 짓지 않는다.
 *          지형은 씬 데이터(키트 글자 형식의 줄 — '#' 벽, '-' 발판, 'D' 흙, 'O' 갈고리 지점, 나머지는 빈 칸)이고, 체크포인트 · 비밀 · 골은 스테이지 정의(카탈로그)의 id 에 씬의 자리를 맞춘 것이다.
 *          아래로 떨어지거나(낙사) 개발 명령 `actionplatformer.kill` 로 죽으면(목숨 하나) 공통 부활 흐름(`RespawnFlow`)이 스테이지의 `<Respawn>` 규칙대로
 *          다시 세운다 — 마지막 체크포인트 · 제자리(낭떠러지면 가까운 설 자리, `ActionPlatformerRespawnWorld`) · 시작 지점. 골에 닿으면 깨고 결과(시간 · 피격 · 수집 점수와 등급)를 남긴다.
 *          장르 완결 루프 시나리오: `dev/game/automation/kit_demos/kit_demo_action_platformer.scenario.xml`, 부활: `dev/game/automation/kit_demos/kit_demo_respawn.scenario.xml`.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"
#include "Core/Time/FixedStepTimer.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Kits/Genre/Action/ActionBase/AIPatternBrain.h"
#include "Game/Framework/Kits/Genre/Action/ActionBase/PlatformerMotor2D.h"
#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionGrapplingHook.h"
#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionPlatformerCatalog.h"
#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionPlatformerCombatSimulation.h"
#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionPlatformerMotor.h"
#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionRogueRun.h"
#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/ActionStageRun.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Combat/MoveFrameData.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileDef.h"
#include "Game/Framework/Runtime/Character/Combat/Weapon/WeaponCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Respawn/RespawnFlow.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 판을 열 때 놓는 적 하나입니다(패턴과 자리, 맞아야 쓰러지는 횟수를 한 줄에 둔다). */
    REFLECT()
    struct SW_KIT_API ActionPlatformerEnemyPlacement
    {
        REFLECT_BODY();
        PROPERTY( Required, Tooltip = "Pattern id in the catalog" )
        hashed_string _patternID{};
        PROPERTY( Required, Units = m )
        float2 _position{ 0.0f, 0.0f };
        PROPERTY( Min = 1, Tooltip = "Hits that fell the enemy" )
        int32 _health{ 2 };
    };

    /** @brief `ActionPlatformerPlayerCommand::_presses` 의 비트입니다. 합치기 · 비우기가 칸 하나라 새 누름은 비트만 더합니다. */
    ENUM( Flags )
    enum class ActionPlatformerPress : uint8
    {
        None   = 0,
        Attack = 1u << 0,
        Parry  = 1u << 1,
        Switch = 1u << 2,
        Cast   = 1u << 3,
        Dash   = 1u << 4,
        Eat    = 1u << 5
    };

    /**
     * @brief 한 프레임의 플레이어 입력입니다. 누름(`_presses`)은 이번 프레임에 눌렀다는 뜻이고 디렉터가 다음 걸음까지 모은다. 누른 채(`…Held`)는 마지막 값으로 덮는다(눌린 순간은 디렉터가 가린다).
     * @details 이동 · 점프 · 대시 · 글라이드 · 갈고리 · 드릴은 몸의 이동 모드(`ActionMotorInput`)로, 공격 · 패리 · 사격은 싸움 시뮬레이션으로 간다.
     */
    REFLECT()
    struct SW_KIT_API ActionPlatformerPlayerCommand
    {
        REFLECT_BODY();
        PROPERTY()
        float2 _move{}; ///< -1..1. y 는 사다리 · 발판 내려가기 · 대시와 드릴 방향
        PROPERTY()
        float2 _aim{}; ///< 겨눈 방향(-1..1). 0 이면 바라보는 쪽이다. 근접 · 사격 · `Bolt` 주문이 이 방향으로 나간다
        PROPERTY()
        uint8 _bJumpHeld{ SW_FALSE };
        PROPERTY()
        uint8 _bGlideHeld{ SW_FALSE };
        PROPERTY()
        uint8 _bGrappleHeld{ SW_FALSE };
        PROPERTY()
        uint8 _bDrillHeld{ SW_FALSE };
        PROPERTY()
        uint8 _bFireHeld{ SW_FALSE };
        PROPERTY()
        uint8 _bAimHeld{ SW_FALSE };
        PROPERTY()
        ActionPlatformerPress _presses{ ActionPlatformerPress::None }; ///< 이번 프레임의 누름
        PROPERTY()
        uint8 _choice{ 0 }; ///< 갈림길 판의 고르기 누름(칸 번호 + 1, 0 은 없음)

        /** @brief 앞 입력 @p queued 가 아직 쓰이지 않은 누름을 이 입력의 누름에 합칩니다(이동 · 든 상태는 이 입력이 이긴다). */
        void mergeQueuedPresses( const ActionPlatformerPlayerCommand& queued )
        {
            _presses = EnumUtil::setFlag( _presses, queued._presses );
            _choice  = _choice != 0 ? _choice : queued._choice;
        }

        /** @brief 누름을 모두 버립니다(이동 · 든 상태는 둡니다). */
        void clearPresses()
        {
            _presses = ActionPlatformerPress::None;
            _choice  = 0;
        }

        /** @brief @p press(`ActionPlatformerPress`)가 눌려 있었으면 지우고 true 입니다. 한 번 누른 것은 한 번만 쓰인다. */
        [[nodiscard]] bool takePress( ActionPlatformerPress press )
        {
            const bool bPressed = EnumUtil::hasAnyFlag( _presses, press );
            _presses            = EnumUtil::clearFlag( _presses, press );
            return bPressed;
        }
    };

    /**
     * @class ActionPlatformerGameModeComponent
     * @brief 시작 → 체크포인트 · 비밀 → 골(또는 게임 오버)을 플레이어 입력 명령으로 진행합니다.
     * @details 판의 끝은 다른 키트 디렉터처럼 `finishMatch` 다 — 깨면 Win, 목숨이 다 떨어지면 Lose 로 미니게임을 끝낸다. 진행(`ActionStageRun`)의 결과와 같은 값이다.
     */
    REFLECT( Category = "ActionPlatformer", DisplayName = "Action Platformer Game Mode", Tooltip = "Runs one ActionPlatformer stage (checkpoints, secrets, goal, grade) from player input commands" )
    class SW_KIT_API ActionPlatformerGameModeComponent : public MatchGameModeComponent
    {
    public:
        /** @brief 씬에 놓인 적 하나입니다. 두뇌는 카탈로그의 패턴을 빌려 돈다. */
        struct Enemy
        {
            AIPatternBrain _brain;
            hashed_string  _patternID{}; ///< 뷰가 패턴마다의 모습을 고른다
            float2         _position{ 0.0f, 0.0f };
            int32          _health{ 1 };
            int32          _maxHealth{ 1 };
            uint8          _bAlive{ SW_TRUE };
            float32        _throwSpeed{ 0.0f }; ///< 던져져 나는 가로 속도(0 이면 던져지지 않았다)
            float32        _throwLeft{ 0.0f };  ///< 떨어지기까지 남은 비행 거리

            explicit Enemy( const AIPatternBrain& brain )
                : _brain{ brain }
            {
            }
        };

        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( ActionPlatformerGameModeComponent ); ///< 개발 명령 `actionplatformer.kill` 이 씬의 디렉터를 찾는다(`findUnique`)

        explicit ActionPlatformerGameModeComponent( GameObject& owner );
        ~ActionPlatformerGameModeComponent() override;

        // ---- 명령(게임 스레드) ----
        /**
         * @brief 이번 프레임의 플레이어 입력 명령을 넘깁니다. 누른 채는 마지막 값으로 덮고 누름은 다음 걸음이 쓸 때까지 모읍니다. 점프 누름(눌린 순간)은 디렉터가 누른 채 깃발로 가린다.
         * @return 판이 열렸고 진행 중이라 입력을 받으면 true 입니다(죽어 있는 동안도 받는다 — 되살아난 뒤 첫 걸음이 쓴다). 아니면 받지 않고 false 입니다.
         */
        [[nodiscard]] bool submitPlayerInput( const ActionPlatformerPlayerCommand& command );
        /** @brief 플레이어를 그 자리에서 죽입니다(목숨 하나, 부활 흐름 시작). 진행 중이 아니거나 이미 죽어 있으면 false 입니다. 낙사와 개발 명령이 부릅니다. */
        [[nodiscard]] bool killPlayer();

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        /** @brief 판이 열렸고 진행 중(깸 · 게임 오버 전)이라 입력 명령을 받으면 true 입니다. */
        bool                   isAcceptingInput() const override;
        const PlatformTileMap& getTileMap() const { return _map; }
        /** @brief 열린 판의 진행입니다. 열린 판에서만 부른다(`isStarted`, 클라이언트 뷰는 열린 판에서만 돈다). 열리지 않았으면 멈춘다(`requireRun`). */
        const ActionStageRun& getRun() const { return requireRun(); }
        /** @brief 씬이 놓은 비밀 자리입니다(스테이지 정의의 비밀 순서). */
        const vector<float2>& getSecretPositions() const { return _listSecretPosition; }
        float32               getGoalX() const { return _goalX; }
        float2                getPlayerPosition() const { return _body.getPosition(); }
        /** @brief 아래 감시 값 다섯은 판이 열리기 전이면 빈 값입니다(진행이 아직 없다). */
        FUNCTION( Watch = "ActionPlatformer.State", Tooltip = "ActionStageState name of the action platformer run" )
        optional<ActionStageState> findRunState() const { return _run.transform( &ActionStageRun::getState ); }
        FUNCTION( Watch = "ActionPlatformer.Checkpoint", Tooltip = "Last checkpoint index passed (-1 = the stage start)" )
        optional<int32> findCheckpointIndex() const { return _run.transform( &ActionStageRun::getCheckpointIndex ); }
        FUNCTION( Watch = "ActionPlatformer.Secrets", Tooltip = "Secrets picked up (committed and carried)" )
        optional<int32> findSecretCount() const
        {
            return _run.transform( []( const ActionStageRun& run )
            { return run.getSecretCommittedCount() + run.getSecretPendingCount(); } );
        }
        FUNCTION( Watch = "ActionPlatformer.Lives", Tooltip = "Lives left" )
        optional<int32> findLives() const { return _run.transform( &ActionStageRun::getLives ); }
        FUNCTION( Watch = "ActionPlatformer.Score", Tooltip = "Run score 0..100 (time, hits, secrets)" )
        optional<float32> findScore() const
        {
            return _run.transform( []( const ActionStageRun& run )
            { return run.computeResult()._score; } );
        }
        FUNCTION( Watch = "ActionPlatformer.PlayerX", Tooltip = "Player body world X" )
        float32 getPlayerX() const { return _body.getPosition()._x; }
        FUNCTION( Watch = "ActionPlatformer.PlayerY", Tooltip = "Player body world Y" )
        float32 getPlayerY() const { return _body.getPosition()._y; }
        FUNCTION( Watch = "ActionPlatformer.RespawnPhase", Tooltip = "RespawnPhase name of the respawn flow" )
        RespawnPhase getRespawnPhase() const { return _respawn.getPhase(); }
        int32        getRespawnCount() const { return _respawnCount; }
        /** @brief 마지막 부활의 정책입니다. 아직 부활하지 않았으면 값이 없다. */
        FUNCTION( Watch = "ActionPlatformer.LastRespawnPolicy", Tooltip = "RespawnPolicyType name of the last respawn (no value before the first one)" )
        optional<RespawnPolicyType> findLastRespawnPolicy() const { return _lastRespawnPolicy; }
        FUNCTION( Watch = "ActionPlatformer.InPlaceUses", Tooltip = "Respawns used by the in-place policy" )
        int32 getInPlaceUses() const { return _respawn.getPolicyUses( RespawnPolicyType::InPlace ); }
        FUNCTION( Watch = "ActionPlatformer.MoveMode", Tooltip = "ActionMoveMode name of the body (Normal, Glide, Grapple, Drill)" )
        ActionMoveMode getMoveMode() const { return _body.getMode(); }
        FUNCTION( Watch = "ActionPlatformer.Hooked", Tooltip = "ActionGrapplingHookTarget name of what the chain holds (None, Enemy, Shot)" )
        ActionGrapplingHookTarget  getHookTarget() const { return _hook.getTarget(); }
        const ActionGrapplingHook& getHook() const { return _hook; }
        /** @brief 방 갈림길을 도는 판(`Rogue` 를 적은 판)이면 true 입니다. */
        bool                  isRogue() const { return _rogueID.empty() == false; }
        const ActionRogueRun& getRogue() const { return _rogue.getRun(); }
        /** @brief 갈림길 판의 저장한 계정 진행을 지우고 준비 단계로 엽니다. */
        FUNCTION( DevCommand = "actionplatformer.reset_rogue", Tooltip = "Forget permanent upgrades and gold of the rogue run" )
        void resetRogueProgress();
        /** @brief 지금 곳의 적을 모두 쓰러뜨립니다. 방의 모습을 씨앗이 정하는 판을 시나리오가 지나갈 때 쓴다. 진행 중이 아니면 아무것도 하지 않습니다. */
        FUNCTION( DevCommand = "actionplatformer.clear_room", Tooltip = "Defeat every enemy of the current room" )
        void defeatEnemies();
        /** @brief 보고 있는 컷신입니다. 없으면 nullptr 입니다. */
        const ActionCutsceneDef* findCutscene() const;
        FUNCTION( Watch = "ActionPlatformer.Cutscene", Tooltip = "Panel index of the cutscene on screen (no value = none)" )
        optional<int32> findCutscenePanel() const;
        /** @brief 갈림길 판의 지금 선택지 글입니다(칸 순서). 갈림길 판이 아니면 비웁니다. */
        void describeRogueChoices( vector<string>& outListText ) const;
        FUNCTION( Watch = "ActionPlatformer.RoguePhase", Tooltip = "ActionRoguePhase name of the rogue run" )
        ActionRoguePhase getRoguePhase() const { return _rogue.getRun().getPhase(); }
        FUNCTION( Watch = "ActionPlatformer.Gold", Tooltip = "Gold of the rogue run (kept across runs)" )
        int32 getRogueGold() const { return _rogue.getRun().getGold(); }
        FUNCTION( Watch = "ActionPlatformer.Health", Tooltip = "Health of the rogue run" )
        int32 getRogueHealth() const { return _rogue.getRun().getHealth(); }
        FUNCTION( Watch = "ActionPlatformer.Mana", Tooltip = "Spell mana of the rogue run" )
        int32 getRogueMana() const { return _rogue.getRun().getMana(); }
        FUNCTION( Watch = "ActionPlatformer.Satiety", Tooltip = "How full the player of the rogue run is" )
        int32 getSatiety() const { return _rogue.getRun().getSatiety(); }
        FUNCTION( Watch = "ActionPlatformer.Foods", Tooltip = "Foods in the bag of the rogue run" )
        int32 getFoodCount() const { return static_cast<int32>( _rogue.getRun().getFoods().size() ); }
        /** @brief 체력 · 마나 · 배부름을 최대에 견준 비율(0..1)입니다. 갈림길 판이 아니면 0 입니다(HUD 막대). */
        float3 computeRogueRatio() const;
        /** @brief 가방 맨 앞 음식의 이름입니다. 비었으면 빈 글입니다. */
        string_view findNextFoodName() const;
        FUNCTION( Watch = "ActionPlatformer.Masks", Tooltip = "Masks held in the rogue run (the first one is worn)" )
        int32 getMaskCount() const { return static_cast<int32>( _rogue.getRun().getMasks().size() ); }
        FUNCTION( Watch = "ActionPlatformer.MaskWorn", Tooltip = "Id of the mask worn now (empty = no mask)" )
        hashed_string getWornMaskID() const { return _rogue.getRun().getMasks().empty() ? hashed_string{} : _rogue.getRun().getMasks().front()._id; }
        /** @brief 든 가면 @p slot(0 은 쓴 것, 1 은 남는 것)의 랭크입니다(1 부터, 가면을 버리면 남은 가면이 오른다). 그 칸에 가면이 없으면 빈 값입니다. */
        optional<int32> findMaskRank( int32 slot ) const;
        FUNCTION( Watch = "ActionPlatformer.MaskRank", Tooltip = "Rank of the mask worn now (no value = no mask)" )
        optional<int32> findWornMaskRank() const { return findMaskRank( 0 ); }
        FUNCTION( Watch = "ActionPlatformer.SpareMaskRank", Tooltip = "Rank of the spare mask (no value = no spare mask)" )
        optional<int32> findSpareMaskRank() const { return findMaskRank( 1 ); }
        /** @brief 가면을 다시 바꿔 쓸 수 있기까지 남은 프레임 수입니다(콤보 전환의 쿨다운). 싸움이 없는 판이면 빈 값입니다. */
        FUNCTION( Watch = "ActionPlatformer.SwapWait", Tooltip = "Frames until the masks (or the two combos) can be swapped again" )
        optional<int32> findSwapWaitFrames() const { return _combat.transform( &ActionPlatformerCombatSimulation::getSwitchCooldownFrames ); }
        /** @brief 든 가면 @p slot(0 은 쓴 것, 1 은 남는 것)의 이름입니다. 없으면 빈 글입니다. */
        string_view findMaskName( int32 slot ) const;
        /** @brief 가면을 다시 바꿔 쓸 수 있기까지 찬 비율(0..1, 1 이면 바로 바꾼다)입니다(HUD 막대). */
        float32 computeSwapReadyRatio() const;
        FUNCTION( Watch = "ActionPlatformer.Curses", Tooltip = "Boons still in their cursed rooms" )
        int32 getCurseCount() const { return static_cast<int32>( _rogue.getRun().getBuild()._listCurse.size() ); }
        FUNCTION( Watch = "ActionPlatformer.Chapter", Tooltip = "Chapter index of the rogue run (0 = the first map)" )
        int32 getRogueChapter() const { return _rogue.getRun().getChapterIndex(); }
        FUNCTION( Watch = "ActionPlatformer.TagBonuses", Tooltip = "Tag count bonuses the boons of this run reached" )
        int32 countTagBonuses() const;
        FUNCTION( Watch = "ActionPlatformer.Upgrades", Tooltip = "Permanent upgrades owned" )
        int32 getUpgradeCount() const { return static_cast<int32>( _rogue.getRun().getPermanent()._listRank.size() ); }
        FUNCTION( Watch = "ActionPlatformer.Facilities", Tooltip = "NPCs rescued in the rogue run (each opens its facility before a run)" )
        int32 getFacilityCount() const { return static_cast<int32>( _rogue.getRun().getRescued().size() ); }
        /** @brief 눈앞에 걸 수 있는 적 탄이 있으면 1 입니다. */
        FUNCTION( Watch = "ActionPlatformer.ShotInReach", Tooltip = "1 while the chain could catch an enemy shot" )
        int32 getShotInReach() const { return findShotInReach().has_value() ? 1 : 0; }
        /** @brief 아래 감시 값 둘은 판이 열리기 전이면 빈 값입니다. */
        FUNCTION( Watch = "ActionPlatformer.Hits", Tooltip = "Hits the player took (they cost grade points)" )
        optional<int32> findHitCount() const
        {
            return _run.transform( []( const ActionStageRun& run )
            { return run.computeResult()._hitCount; } );
        }
        FUNCTION( Watch = "ActionPlatformer.EnemiesAlive", Tooltip = "Enemies still standing" )
        optional<int32> findEnemiesAlive() const;
        /** @brief 지금 든 콤보의 자리입니다(0 은 `Combo`, 1 은 `Switch Combo`). 싸움이 없는 판이면 빈 값입니다. */
        FUNCTION( Watch = "ActionPlatformer.ComboSlot", Tooltip = "0 = the Combo weapon, 1 = the Switch Combo weapon" )
        optional<int32> findComboSlot() const
        {
            if ( _combat.has_value() == false )
                return nullopt;
            return _combat->getComboID() == _switchComboID ? 1 : 0;
        }
        /** @brief 플레이어가 눈앞을 향한 방향입니다(−1 · 1). */
        int32 getPlayerFacing() const { return _playerFacing; }
        /** @brief 겨눈 방향(길이 1)입니다. 조준 입력이 없으면 바라보는 쪽입니다. */
        float2 computeAim() const;
        /** @brief 싸움이 열린 판이면 시뮬레이션(탄 · 콤보 · 패리), 아니면 nullptr 입니다. */
        const ActionPlatformerCombatSimulation* findCombat() const { return _combat.findValue(); }
        const vector<Enemy>&                    getEnemies() const { return _listEnemy; }

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /**
         * @class RogueSession
         * @brief 갈림길 판의 진행(`ActionRogueRun`)과 그 판이 쓰는 강화 표입니다. 진행의 규칙은 늘 이 판의 강화 표와 함께만 부르고, 판을 넘는 계정 진행의 읽기 · 쓰기도 여기서만 한다.
         * @details 상태 바이트는 진행만 싣는다(강화 표는 씬 데이터에서 다시 받는다).
         */
        class RogueSession final
        {
        public:
            RogueSession();

            /** @brief 강화 표를 받을 자리입니다(`loadRequired` 가 채운다). */
            BoundAssetRef<RunUpgradeCatalog>& getUpgradeRef() { return _pUpgrades; }
            const ActionRogueRun&             getRun() const { return _run; }
            void                              serialize( StateIO& io ) { io.value( _run ); }

            /** @brief 진행을 비웁니다(강화 표는 둡니다). */
            void clear() { _run = ActionRogueRun{}; }
            /** @brief 준비 단계로 열고 저장한 계정 진행을 얹습니다. 진행 파일 이름이 틀렸으면 false 입니다. */
            [[nodiscard]] bool open( const GameModeComponent& gameMode, const ActionRogueDef& def, uint32 seed );
            /** @brief 저장한 계정 진행을 지우고 준비 단계로 엽니다. */
            void resetProgress( const GameModeComponent& gameMode, const ActionRogueDef& def, uint32 seed );
            /** @brief 계정 진행을 파일에 씁니다(이 실행이 거절한 파일은 `PlayerStatsSubsystem` 이 막아 덮지 않는다). */
            void saveProgress( const GameModeComponent& gameMode ) const;

            // ---- 아래는 `ActionRogueRun` 의 같은 이름 규칙을 이 판의 강화 표로 부른다 ----
            [[nodiscard]] bool   choose( const ActionRogueDef& def, int32 slot );
            void                 clearRoom( const ActionRogueDef& def );
            void                 fail( const ActionRogueDef& def );
            void                 hurt( const ActionRogueDef& def, int32 damage );
            [[nodiscard]] bool   spendMana( int32 cost ) { return _run.spendMana( cost ); }
            void                 gainMana( const ActionRogueDef& def );
            void                 takeFood( const hashed_string& foodID ) { _run.takeFood( foodID ); }
            const ActionFoodDef* eatFood( const ActionRogueDef& def, const ActionPlatformerCatalog& catalog );
            const ActionMaskDef* swapMask( const ActionRogueDef& def, ActionPlatformerCombatSimulation& combat );
            int32                getBonus( const ActionRogueDef& def, const utf8* pStat ) const;
            int32                countTagBonuses() const;
            /** @brief 체력 · 마나 · 배부름을 최대에 견준 비율(0..1)입니다. */
            float3 computeRatio( const ActionRogueDef& def ) const;
            /** @brief 지금 단계의 선택지 글을 담습니다. 강화 표를 받기 전이면 아무것도 담지 않습니다. */
            void describeChoices( const ActionRogueDef& def, vector<string>& outListText ) const;

        private:
            ActionRogueRun                   _run;
            BoundAssetRef<RunUpgradeCatalog> _pUpgrades;
        };

        /** @brief 열린 판의 진행입니다. 열리지 않았으면 호출 순서의 결함이라 모든 구성에서 멈춘다(0 · false 로 답하지 않는다). */
        const ActionStageRun& requireRun() const { return _run.value( SW_FUNCTION_SIGNATURE ); }
        ActionStageRun&       requireRun() { return _run.value( SW_FUNCTION_SIGNATURE ); }
        /** @brief 지형 줄 @p listRow 로 칸 지형과 키트 격자를 칠합니다. 줄이 없거나 읽지 못하면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool populateTerrain( const vector<string>& listRow );
        /** @brief 지금 서 있는 곳이 갈림길의 방이면 조각까지 붙인 그 방, 아니면(씬의 자리) 값이 없습니다. */
        optional<ActionRoomDef> makeActiveRoom() const;
        /** @brief 지금 곳(방 또는 씬)의 지형을 칠합니다. */
        [[nodiscard]] bool populateAreaTerrain();
        /** @brief 지금 곳(방 또는 씬)의 적을 세웁니다. */
        [[nodiscard]] bool populateAreaEnemies();
        /** @brief 지금 곳을 새로 엽니다 — 지형, 몸, 적, 싸움, 사슬. */
        [[nodiscard]] bool openArea();
        /** @brief 지금 쓰는 콤보입니다(갈림길 판은 판마다 뽑은 것). */
        const hashed_string& getActiveComboID() const;
        /** @brief 싸우지 않는 단계(준비 · 갈림길 · 축복)의 고르기 누름을 처리합니다. 방에 들어서면 그 방을 엽니다. */
        void updateRogueChoice();
        /** @brief 씬이 적은 갈림길 판(`_rogueID`)의 카탈로그 · 강화 표를 확인하고 준비 단계로 엽니다. 데이터가 틀렸으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool openRogue();
        /** @brief 컷신을 넘깁니다. 공격을 누르면 건너뛴다. 보는 동안 세상은 멈춘다. */
        void updateCutscene( float32 deltaTime );
        /** @brief 주문 @p spell 을 마나 @p manaCost 를 내고 씁니다. 맞힐 적이 없거나 마나가 모자라면 아무것도 하지 않습니다. */
        void castSpell( const ActionSpellDef& spell, int32 manaCost );
        /** @brief 가면을 바꿔 쓰고 새 가면의 교대 기술을 마나 없이 냅니다. 가면이 하나뿐이거나 콤보 전환이 거절되면(쿨다운 · 캔슬 창 밖) 아무것도 하지 않습니다. */
        void swapMask();
        /** @brief 음식 하나를 먹습니다. 배가 부르거나 가방이 비었으면 아무것도 하지 않습니다. */
        void eatFood();
        /** @brief 방의 적을 다 쓰러뜨렸습니다. 마지막 방이면 판을 이깁니다. */
        void clearRogueRoom();
        /** @brief 챕터가 @p chapterBefore 에서 바뀌었으면 씬의 자리를 다시 엽니다(새 지도에서는 아직 어느 방에도 서지 않아, 저장한 판을 읽을 때 세우는 지형 · 적과 같아야 한다). */
        void enterNewChapter( int32 chapterBefore );
        /** @brief 씬의 체크포인트 · 비밀 자리 수가 스테이지 정의의 id 수와 같은지 봅니다. 다르면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool validateMarkers( const ActionStageDef& stage ) const;
        /** @brief 몸을 @p position 에 멈춰 세웁니다(시작 · 되살아남). */
        void placeBody( const float2& position );
        /** @brief 몸의 자리로 체크포인트 · 비밀 · 낙사 · 골을 진행에 알립니다. */
        void applyMarkers();
        /** @brief 죽어 있는 동안 부활 흐름을 돌리고, 스폰하면 몸을 그 자리에 세웁니다. */
        void updateRespawn( GameSeconds frameTime );
        /** @brief 싸움을 쓰는 판(`_comboID` 를 적은 판)의 카탈로그 · 기술 표를 받습니다. 적지 않은 판은 아무것도 하지 않고 true 입니다. */
        [[nodiscard]] bool loadCombatData();
        /** @brief 콤보를 정하고 총을 장비한 싸움 시뮬레이션을 만듭니다(판을 열 때와 읽을 때가 같은 순서로 부른다). 모르는 콤보 · 총이면 오류를 남기고 비어 있습니다. */
        [[nodiscard]] optional<ActionPlatformerCombatSimulation> makeCombat() const;
        /** @brief 배치 @p listPlacement 로 적을 세웁니다. 모르는 패턴이면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool populateEnemies( const vector<ActionPlatformerEnemyPlacement>& listPlacement );
        /** @brief 사슬로 걸기 · 끌어오기 · 던지기 · 돌진 처치를 처리합니다. 사슬이 쥐면 @p input 의 갈고리 입력을 몸에 주지 않는다. */
        void updateHook( ActionMotorInput& input, float32 deltaTime );
        /** @brief 살아 있는 적(@p pExclude 는 뺀다)의 자리와 `_listEnemy` 번호를 담습니다. */
        void gatherAliveEnemies( const Enemy* pExclude, vector<float2>& outListPosition, vector<size_t>& outListIndex ) const;
        /** @brief 눈앞에 걸 수 있는 가장 가까운 적 탄입니다. */
        [[nodiscard]] optional<ProjectileState> findShotInReach() const;
        /** @brief 쥔 것을 눈앞 쪽으로 던집니다. */
        void throwHooked();
        /** @brief 던져진 적을 날립니다. 다른 적 · 벽에 부딪히거나 거리를 다 날면 다친다. */
        void stepThrownEnemy( Enemy& enemy );
        /** @brief 규칙 걸음(60 Hz) 하나만큼 싸움을 진행합니다 — 입력, 근접, 탄, 적 두뇌, 맞음. */
        void stepCombat();
        void stepMelee();
        void stepEnemies();
        /** @brief 적 하나가 @p damage 만큼 맞습니다. 쓰러지면 로그를 남깁니다. */
        void hurtEnemy( Enemy& enemy, int32 damage = 1 );
        /** @brief 플레이어가 한 대 맞습니다(점수의 피격 감점, 목숨은 그대로). */
        void hurtPlayer();
        /** @brief 싸움 알림을 로그로 남깁니다(시나리오가 로그 id 로 확인한다). */
        void settleCombatEvents();

    private:
        PROPERTY( Category = "Data", DisplayName = "Stage", Tooltip = "Stage id in the catalog" )
        CatalogKey<ActionStageDef> _stageID{};
        PROPERTY( Category = "Stage", DisplayName = "Terrain Rows", Tooltip = "Terrain text rows, top first ('#' wall, '-' one-way, 'D' dirt, 'O' grapple point, anything else empty)" )
        vector<string> _listTerrainRow{};
        PROPERTY( Category = "Stage", DisplayName = "Checkpoint X", Tooltip = "World X of each stage checkpoint, in the stage's checkpoint order", Units = m )
        vector<float32> _listCheckpointX{};
        PROPERTY( Category = "Stage", DisplayName = "Secret Positions", Tooltip = "World position of each stage secret, in the stage's secret order", Units = m )
        vector<float2> _listSecretPosition{};
        PROPERTY( Category = "Stage", DisplayName = "Start", Units = m )
        float2 _startPosition{ 1.5f, 1.6f };
        PROPERTY( Category = "Stage", DisplayName = "Goal X", Units = m )
        float32 _goalX{ 0.0f };
        PROPERTY( Category = "Stage", DisplayName = "Fall Y", Tooltip = "Below this world Y the player dies", Units = m )
        float32 _fallY{ -3.0f };
        PROPERTY( Category = "Stage", DisplayName = "Pickup Radius", Min = 0.1, Units = m )
        float32 _pickupRadius{ 0.6f };
        PROPERTY( Category = "Combat", DisplayName = "Combo", Tooltip = "Combo id in the catalog; empty = the stage has no fighting (no enemies, melee, gun or parry)" )
        hashed_string _comboID{};
        PROPERTY( Category = "Combat", DisplayName = "Switch Combo", Tooltip = "Combo of the second weapon the switch input swaps to; empty = no switching" )
        hashed_string _switchComboID{};
        PROPERTY( Category = "Combat", DisplayName = "Muzzle Offset", Tooltip = "Distance in front of the player where its shots start", Min = 0.0, Units = m )
        float32 _muzzleOffset{ 0.6f };
        PROPERTY( Category = "Combat", DisplayName = "Move Data", Tooltip = "Move table of the combo (required when a combo is written)" )
        AssetRef<MoveCatalog> _moveDataPath;
        PROPERTY( Category = "Combat", DisplayName = "Weapon", Tooltip = "Weapon id of the gun the player carries; empty = no gun" )
        hashed_string _weaponID{};
        PROPERTY( Category = "Combat", DisplayName = "Gun Reserve Ammo", Min = 0 )
        int32 _gunReserveAmmo{ 40 };
        PROPERTY( Category = "Combat", DisplayName = "Gun Seed", Tooltip = "Seed of the gun spread (not 0)", Min = 1 )
        uint32 _gunSeed{ 1 };
        PROPERTY( Category = "Combat", DisplayName = "Enemies", Tooltip = "Pattern, position and health of each enemy" )
        vector<ActionPlatformerEnemyPlacement> _listEnemyPlacement{};
        PROPERTY( Category = "Combat", DisplayName = "Melee Reach", Tooltip = "Distance in front of the player that the active frames of a move reach", Min = 0.1, Units = m )
        float32 _meleeReach{ 1.6f };
        PROPERTY( Category = "Combat", DisplayName = "Enemy Reach", Tooltip = "Distance inside which an attacking enemy hits the player", Min = 0.1, Units = m )
        float32 _enemyReach{ 1.2f };
        PROPERTY( Category = "Combat", DisplayName = "Enemy Radius", Tooltip = "Hit radius of an enemy body for shots", Min = 0.1, Units = m )
        float32 _enemyRadius{ 0.5f };
        PROPERTY( Category = "Combat", DisplayName = "Player Radius", Tooltip = "Hit radius of the player body for enemy shots", Min = 0.1, Units = m )
        float32 _playerRadius{ 0.5f };
        PROPERTY( Category = "Combat", DisplayName = "Enemy Speed", Tooltip = "Walk speed at moveX 1 of a pattern state", Min = 0.0, Units = m )
        float32 _enemySpeed{ 2.0f };
        PROPERTY( Category = "Combat", DisplayName = "Enemy Shot Damage", Min = 0.0 )
        float32 _enemyShotDamage{ 1.0f };
        PROPERTY( Category = "Combat", DisplayName = "Enemy Shot Lifetime", Min = 0.1, Units = s )
        Duration _enemyShotLifetime{ Duration::fromSeconds( 3 ) };

        PROPERTY( Category = "Rogue", DisplayName = "Rogue", Tooltip = "<Rogue> id in the catalog; empty = a single fixed stage" )
        hashed_string _rogueID{};
        PROPERTY( Category = "Rogue", DisplayName = "Upgrade Data", Tooltip = "Boons and permanent upgrades of the rogue run (required with Rogue)" )
        AssetRef<RunUpgradeCatalog> _upgradeDataPath;
        PROPERTY( Category = "Rogue", DisplayName = "Rogue Seed", Tooltip = "Seed of the branching map, the boons and the loadout (not 0)", Min = 1 )
        uint32 _rogueSeed{ 1 };

        PROPERTY( RuntimeState, Watch = "ActionPlatformer.Respawns", Tooltip = "Times the player stood up again" )
        int32                                  _respawnCount{ 0 };
        BoundAssetRef<ActionPlatformerCatalog> _pCatalog;
        BoundAssetRef<MoveCatalog>             _pMoves;
        BoundAssetRef<WeaponCatalog>           _pWeapons;
        BoundAssetRef<ProjectileCatalog>       _pProjectiles;
        PROPERTY( NoSave )
        PlatformTileMap _map;
        PROPERTY( NoSave )
        ActionTerrainGrid _terrain;
        PROPERTY( CustomSave )
        ActionPlatformerMotor _body;
        PROPERTY( CustomSave )
        optional<ActionStageRun> _run; ///< 열린 판의 진행(카탈로그와 함께만 만든다). 열리지 않았으면 비어 있다
        PROPERTY( CustomSave )
        RespawnFlow _respawn; ///< 규칙은 스테이지의 `<Respawn>`
        PROPERTY( NoSave )
        vector<RespawnSpawnPoint> _listSpawnPoint; ///< 시작 지점 하나(`start`)
        PROPERTY( RuntimeState )
        optional<RespawnPolicyType> _lastRespawnPolicy{}; ///< 마지막 부활의 정책. 아직 부활하지 않았으면 비어 있다
        PROPERTY( RuntimeState )
        uint8 _bJumpHeldLastFrame : 1;
        PROPERTY( RuntimeState )
        uint8 _bGrappleHeldLastFrame : 1;
        PROPERTY( RuntimeState )
        uint8                  _bFireHeldLastStep : 1;
        [[maybe_unused]] uint8 _reserved          : 5;
        PROPERTY( RuntimeState, Watch = "ActionPlatformer.LastRespawnShift", Tooltip = "Distance between where the player died and where it stood up last time (m)" )
        float32 _lastRespawnShift{ 0.0f }; ///< 마지막 부활에서 죽은 자리와 선 자리의 거리(m)
        PROPERTY( CustomSave )
        optional<ActionPlatformerCombatSimulation> _combat; ///< 싸움을 쓰는 판(`_comboID`)에서만 있다
        PROPERTY( CustomSave )
        vector<Enemy> _listEnemy; ///< 읽는 중 씬 배치에서 다시 채우고 수를 `expect` 로 맞추므로 손 본문이 싣는다
        PROPERTY( RuntimeState )
        FixedStepTimer _combatTimer{}; ///< 싸움은 60 Hz 걸음이다(`ActionPlatformerCombatSimulation::kFrameTime`)
        PROPERTY( NoSave, ReadOnly, Watch = "ActionPlatformer.TimeScale", Tooltip = "World time scale of the last tick (aim slow motion)" )
        float32 _timeScale{ 1.0f };
        PROPERTY( NoSave )
        vector<ActionPlatformerCombatEvent> _listCombatEvent;
        PROPERTY( RuntimeState )
        int32 _playerFacing{ 1 };
        PROPERTY( RuntimeState )
        ActionGrapplingHook _hook{}; ///< 사슬이 쥔 것과 조준 감속의 남은 양
        PROPERTY( RuntimeState )
        hashed_string _cutsceneID{}; ///< 방에 들어서며 보는 컷신(비면 없음)
        PROPERTY( RuntimeState )
        float32 _cutsceneTime{ 0.0f };
        PROPERTY( CustomSave )
        RogueSession _rogue; ///< 갈림길 판(`_rogueID`)에서만 쓴다. 읽는 쪽이 방을 다시 열기 전에 필요해 손 본문이 싣는다
        PROPERTY( NoSave )
        ActionPlatformerPlayerCommand _command{}; ///< 마지막 입력 명령 — 클라이언트가 프레임마다 덮는 입력이라 싣지 않는다
    };
} // namespace sw
