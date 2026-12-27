/**
 * @file MechArenaGameModeComponent.h
 * @brief 기체 대전 키트(`Game_MechArena`)의 디렉터 — 팀 대 팀 한 판을 진행합니다. 키트의 판(`MechArenaSimulation`)을 플레이어 입력 명령과 컴퓨터 조종사로 고정 걸음마다 돌립니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트, 엔진 시계 · 렌더를 모른다)을 들고 씬과 잇는다. 입력 · 모습 · HUD 는 클라이언트 모듈
 *          (`Game_Client_MechArena` 의 `MechArenaViewComponent`)이 이 디렉터의 명령 · 읽기 API 로만 다룬다 — 전용 서버는 그 모듈을 짓지 않는다.
 *          조종사 번호는 플레이어(0) → 동료 → 적 순서다. 기체는 게임 기능이 건 `MechCatalog`, 무기 · 탄은 게임 범위의 `WeaponCatalog` · `ProjectileCatalog`, 근접 기술은 씬이 가리키는 `MoveCatalog` 다.
 *          씬이 개발 트리(`_hangarTreePath`)를 걸면 플레이어 덱은 개발한 기체만 출격하고, 판이 끝날 때 개발 포인트를 받는다(`MechHangar`). 소유는 플랫폼 클라우드 저장에 남는다.
 *          판이 끝나면 `_resultHold` 뒤 미니게임을 끝낸다(디렉터 계약 ③) — 이기면 결과 값 `money`(`_winReward`). 자동 플레이면 플레이어도 컴퓨터가 쥔다.
 *          장르 완결 루프 시나리오: `dev/game/automation/mech_arena/mech_arena_slice.scenario.xml`.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/FixedStepTimer.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Kits/Genre/Action/MechArena/MechArenaSimulation.h"
#include "Game/Framework/Kits/Genre/Action/MechArena/MechCatalog.h"
#include "Game/Framework/Kits/Genre/Action/MechArena/MechHangar.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Camera/ICameraFocusSource.h"
#include "Game/Framework/Runtime/Character/Combat/MoveFrameData.h"
#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AbsolutePosition;

    /** @brief 판을 열 때 놓는 컴퓨터 조종사 하나입니다(기체와 자리를 한 줄에 둔다). */
    REFLECT()
    struct SW_KIT_API MechArenaPilotPlacement
    {
        REFLECT_BODY();
        PROPERTY( Required, Tooltip = "Mech id in the mech catalog" )
        CatalogKey<MechDef> _mechID{};
        PROPERTY( Required, Units = m )
        float3 _position{ 0.0f, 0.0f, 0.0f };
    };

    /** @brief 컴퓨터 조종사의 손놀림입니다. 생각할 때 고른 옆걸음 방향을 다음 생각까지 쥔다. 디렉터의 상태 칸(`MechArenaGameModeComponent::_listAIState`) 원소로 실린다. */
    REFLECT()
    struct MechArenaAIState
    {
        REFLECT_BODY();

        PROPERTY()
        Countdown _think{};
        PROPERTY( Min = -1, Max = 1 )
        float32 _strafeSign{ 1.0f };
    };

    /**
     * @class MechArenaGameModeComponent
     * @brief 출격 → 전투(격추 · 리스폰 · 기체 교체) → 팀 게이지나 시간으로 결과를 진행합니다.
     */
    REFLECT( Category = "MechArena", DisplayName = "Mech Arena Game Mode", Tooltip = "Runs one MechArena team match: pilot 0 from input commands (or the computer on auto play), the rest by the computer" )
    class SW_KIT_API MechArenaGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        static constexpr int32 kPlayer = 0; ///< 사람 조종사 번호. 팀 번호는 공용 `kPlayerTeam` · `kEnemyTeam`(`TeamAttitude.h`)

        explicit MechArenaGameModeComponent( GameObject& owner );
        ~MechArenaGameModeComponent() override;

        [[nodiscard]] bool tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const;

        // ---- 명령(게임 스레드) ----
        /**
         * @brief 이번 프레임의 플레이어 입력을 넘깁니다. 이동 · 사격 · 부유는 마지막 값으로 덮고, 나머지 누름(대시 · 점프 · 근접 · 특수기 · 변형 · 록온 · 스킬)은 다음 걸음이 쓸 때까지 모읍니다.
         * @return 판이 열렸고 끝나지 않아 입력을 받으면 true 입니다(`isAcceptingInput`).
         */
        [[nodiscard]] bool submitPlayerInput( const MechInput& input );
        /** @brief 격추되어 리스폰을 기다리는 플레이어의 다음 기체를 덱의 다음 슬롯으로 바꿉니다. 격추되지 않았거나 덱이 하나거나 팀 게이지가 모자라면 false 입니다. */
        [[nodiscard]] bool requestNextMech();
        /** @brief 개발 트리에서 다음 기체를 포인트로 개발해 저장합니다. 출격 목록에는 다음 판부터 든다. 트리가 없거나 개발할 수 있는 기체가 없으면 false 입니다. */
        [[nodiscard]] bool unlockNextMech();
        /** @brief 플레이어가 지금 탄 기체의 도색을 도색 표의 다음 것으로 바꿔 저장합니다. 격납고가 없거나 도색 표가 비었거나 기체가 없으면 false 입니다. */
        [[nodiscard]] bool paintNextLivery();

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        /** @brief 판이 열렸고 끝나지 않아 입력 명령을 받으면 true 입니다. */
        bool isAcceptingInput() const override { return isStarted() && requireSimulation().isMatchEnded() == false; }
        /** @brief 열린 판입니다. 열린 판에서만 부른다(`isStarted`, 클라이언트 뷰는 열린 판에서만 돈다). 열리지 않았으면 멈춘다(`requireSimulation`). */
        const MechArenaSimulation& getSimulation() const { return requireSimulation(); }
        /** @brief 조종사의 절대 자리(발밑)입니다. 없는 번호이거나 판이 열리기 전이면 원점입니다(카메라가 열리기 전에도 묻는다). */
        AbsolutePosition getPilotPosition( int32 pilot ) const;
        /** @brief 조종사의 체력 비율(0..1)입니다. 격추됐으면 0 입니다. 열린 판에서만 부른다. */
        float32 computeHealthRatio( int32 pilot ) const;
        /** @brief 플레이어가 지금 든 주무기의 탄창입니다. 주무기가 없으면 0, 판이 열리기 전이면 없음입니다. */
        FUNCTION( Watch = "MechArena.PlayerAmmo", Tooltip = "Magazine of the player's main weapon" )
        optional<int32> findPlayerAmmo() const;
        /** @brief 플레이어 조종사의 상태입니다(`MechPilotState` — 0 출격 전, 1 움직임, 2 다운, 3 격추, 4 판 끝). 판이 열리기 전이면 없음입니다. */
        FUNCTION( Watch = "MechArena.PlayerState", Tooltip = "MechPilotState name of the player pilot" )
        optional<MechPilotState> findPlayerState() const;
        int32                    getPlayerGauge() const { return requireSimulation().getTeamGauge( kPlayerTeam ); }
        FUNCTION( Watch = "MechArena.EnemyGauge", Tooltip = "Cost gauge left for the enemy team" )
        optional<int32> findEnemyGauge() const
        {
            return _simulation.transform( []( const MechArenaSimulation& world )
            { return world.getTeamGauge( kEnemyTeam ); } );
        }
        /** @brief 판이 끝났으면 1 입니다. 판이 열리기 전이면 없음입니다. */
        FUNCTION( Watch = "MechArena.Ended", Tooltip = "1 when the mech arena match is over" )
        optional<int32> findEnded() const
        {
            return _simulation.transform( []( const MechArenaSimulation& world )
            { return world.isMatchEnded() ? 1 : 0; } );
        }
        FUNCTION( Watch = "MechArena.DevelopPoints", Tooltip = "Unspent development points of the hangar" )
        int32 getUnlockPoints() const { return _hangar.getPoints(); }
        FUNCTION( Watch = "MechArena.SortieCount", Tooltip = "Mechs of the player deck that sortie in this match (owned ones)" )
        int32 getSortieCount() const { return static_cast<int32>( _listSortie.size() ); }
        /** @brief 플레이어가 지금 탄 기체에 입힌 도색입니다. 판이 없거나 고르지 않았거나 도색 표에 없는 id 면 nullptr 입니다. */
        const LiveryDef* findPlayerLivery() const;
        FUNCTION( Watch = "MechArena.Livery", Tooltip = "Livery id painted on the player's current mech ('(none)' when unpainted)" )
        string describePlayerLivery() const;
        FUNCTION( Watch = "MechArena.PlayerMech", Tooltip = "Mech id the player pilots now ('(none)' before the match opens)" )
        string describePlayerMech() const;
        /** @brief 플레이어가 록온한 조종사의 번호입니다. 록온이 없으면 -1, 판이 열리기 전이면 없음입니다. */
        FUNCTION( Watch = "MechArena.LockTarget", Tooltip = "Pilot number the player is locked on (-1 = none)" )
        optional<int32> findPlayerLockTarget() const;
        FUNCTION( Watch = "MechArena.BoostHeat", Tooltip = "Boost heat of the player's mech (0 = cool, 1 = overheated)" )
        optional<float32> findPlayerBoostHeat() const;
        FUNCTION( Watch = "MechArena.Overheated", Tooltip = "1 while the player's boost is locked by overheating" )
        optional<int32> findPlayerOverheated() const;

        // ---- 개발 명령 ----
        /** @brief 조종사 @p pilot 의 체력을 그만큼 깎습니다. 때린 쪽 없는 피해라 다운치 · 경직은 없습니다. 판이 열리지 않았거나 없는 번호이거나 수치가 0 이하면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "mecharena.hurt", Tooltip = "Damages a pilot: pilot number, health (0 = player, then allies, then enemies)" ) bool devHurt( int32 pilot, float32 damage );
        /** @brief 조종사 @p pilot 을 땅의 그 자리로 옮깁니다. 판이 열리지 않았거나 없는 번호면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "mecharena.place", Tooltip = "Moves a pilot to a spot on the ground: pilot number, x, z" ) bool devPlace( int32 pilot, float32 x, float32 z );
        FUNCTION( DevCommand = "mecharena.pacify", Tooltip = "1 = computer pilots stand still, 0 = they fight again" )
        void devIdleBots( int32 enabled ) { _bBotIdle = enabled != 0 ? SW_TRUE : SW_FALSE; }

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 열린 판입니다. 열리지 않았으면 호출 순서의 결함이라 모든 구성에서 멈춘다(0 · false 로 답하지 않는다). */
        const MechArenaSimulation& requireSimulation() const { return _simulation.value( SW_FUNCTION_SIGNATURE ); }
        MechArenaSimulation&       requireSimulation() { return _simulation.value( SW_FUNCTION_SIGNATURE ); }
        /** @brief 씬 데이터의 두 팀으로 판을 엽니다(출격은 `startGame`). 목록 길이가 다르거나 기체를 놓을 수 없으면 오류를 남기고 없음입니다. */
        [[nodiscard]] optional<MechArenaSimulation> makeWorld() const;
        /** @brief 조종사 하나를 판에 더합니다. 거절되면 오류를 남기고 false 입니다. */
        [[nodiscard]] static bool addPilot( MechArenaSimulation& inoutWorld, const MechPilotDesc& config );
        /** @brief 받아 둔 입력 명령으로 한 걸음의 입력을 만듭니다. 모은 누름은 여기서 비운다. */
        MechInput consumePlayerInput();
        /** @brief 컴퓨터가 쥔 @p pilot 의 한 걸음 입력입니다 — 가까운 적에게 다가가 쏘고, 거리를 지키며 옆으로 돌고, 닿으면 벤다. */
        MechInput       makeBotInput( int32 pilot, StepSeconds step );
        optional<int32> findNearestEnemy( int32 pilot ) const;
        /** @brief 판의 알림 @p event 의 소리입니다 — 특수기는 슬롯, 근접은 기술 표, 나머지는 알림마다 하나다. 없으면 빈 이름입니다. */
        hashed_string findEventSound( const MechArenaEvent& event ) const;
        void          settle();
        /** @brief 개발 트리와 저장된 소유를 열고 이번 판의 출격 목록을 정합니다. 트리를 걸지 않은 씬은 덱 전부가 출격합니다. 걸었는데 못 읽으면 false 입니다. */
        [[nodiscard]] bool openHangar();
        void               saveHangar() const;

    private:
        PROPERTY( Category = "Match", DisplayName = "Rules", Tooltip = "Match rules (seconds, meters)" )
        MechArenaRules _rules{};
        PROPERTY( Category = "Match", DisplayName = "Move Data", Tooltip = "Move catalog of the melee weapon slots (required)" )
        AssetRef<MoveCatalog> _moveDataPath;
        PROPERTY( Category = "Player", DisplayName = "Player Deck", Tooltip = "Mech ids (catalog) the player can fly, the first one launches" )
        vector<CatalogKey<MechDef>> _listPlayerMech{};
        PROPERTY( Category = "Player", DisplayName = "Player Skills", Tooltip = "Skill ids (catalog) the player equips" )
        vector<CatalogKey<MechSkillDef>> _listPlayerSkill{};
        PROPERTY( Category = "Hangar", DisplayName = "Development Tree File", Tooltip = "Skill tree catalog whose skill ids are mech ids; empty = the whole deck is owned" )
        AssetRef<SkillTreeCatalog> _hangarTreePath;
        PROPERTY( Category = "Hangar", DisplayName = "Development Tree", Tooltip = "Tree id inside the development tree file" )
        hashed_string _hangarTreeID{};
        PROPERTY( Category = "Hangar", DisplayName = "Points For Win", Tooltip = "Development points for a won match", Min = 0 )
        int32 _developPointsWin{ 100 };
        PROPERTY( Category = "Hangar", DisplayName = "Points For Loss", Tooltip = "Development points for a lost or drawn match", Min = 0 )
        int32 _developPointsLoss{ 50 };
        PROPERTY( Category = "Player", DisplayName = "Player Spawn", Units = m )
        float3 _playerSpawn{ 0.0f, 0.0f, 0.0f };
        PROPERTY( Category = "Teams", DisplayName = "Allies", Tooltip = "Mech and spawn of each computer pilot on the player's team" )
        vector<MechArenaPilotPlacement> _listAllyPlacement{};
        PROPERTY( Category = "Teams", DisplayName = "Enemies", Tooltip = "Mech and spawn of each enemy pilot" )
        vector<MechArenaPilotPlacement> _listEnemyPlacement{};
        PROPERTY( Category = "Computer", DisplayName = "Think Interval", Tooltip = "Seconds between two decisions of a computer pilot", Min = 0.05, Units = s )
        Duration _botThink{ Duration::fromMilliseconds( 600 ) };
        PROPERTY( Category = "Computer", DisplayName = "Keep Distance", Tooltip = "A computer pilot walks in until this close, then circles", Min = 0.1, Units = m )
        float32 _botKeepDistance{ 12.0f };
        PROPERTY( Category = "Computer", DisplayName = "Fire Range", Min = 0.1, Units = m )
        float32 _botFireRange{ 30.0f };
        PROPERTY( Category = "Computer", DisplayName = "Melee Range", Min = 0.1, Units = m )
        float32 _botMeleeRange{ 4.0f };
        PROPERTY( Category = "Computer", DisplayName = "Dash Chance", Tooltip = "Chance to dash at a decision", Min = 0.0, Max = 1.0 )
        float32 _botDashChance{ 0.25f };
        PROPERTY( Category = "Computer", DisplayName = "Special Chance", Tooltip = "Chance to use the special weapon at a decision", Min = 0.0, Max = 1.0 )
        float32 _botSpecialChance{ 0.3f };
        PROPERTY( Required, Category = "Sound", DisplayName = "MechArenaEventKind Sounds", Tooltip = "Sound event per MechArenaEventKind; an empty value is silent (every key must be written)" )
        EnumArray<MechArenaEventKind, hashed_string> _arrEventSound;

        BoundAssetRef<MechCatalog>         _pMechs;
        BoundAssetRef<WeaponCatalog>       _pWeapons;
        BoundAssetRef<ProjectileCatalog>   _pProjectiles;
        BoundAssetRef<MoveCatalog>         _pMoves;
        shared_ptr<const SkillTreeCatalog> _pHangarCatalog; ///< `_hangar` 가 가리키는 트리의 주인
        PROPERTY( Transient )
        MechHangar _hangar; ///< 판 상태가 아니라 플랫폼 클라우드 저장에 남는 소유
        PROPERTY( Transient )
        vector<hashed_string> _listSortie; ///< 판을 열 때 정한 출격 덱. 판 상태는 덱을 기체 id 로 따로 싣는다
        PROPERTY( CustomState )
        optional<MechArenaSimulation> _simulation; ///< 열린 판만 있다. 읽을 때는 같은 설정 · 카탈로그로 다시 연 판에 읽는다(`optionalValue`)
        PROPERTY( RuntimeState )
        FixedStepTimer _timer{}; ///< 걸음 하나가 판의 고정 걸음 하나다 — 누름은 걸음에 한 번만 든다
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState )
        vector<MechArenaAIState> _listAIState{}; ///< 조종사마다 하나(개수는 손 본문이 판과 견준다)
        PROPERTY( Transient )
        uint8 _bBotIdle : 1; ///< 개발 명령 `mecharena.pacify` 가 컴퓨터 조종사를 세워 두었다
        PROPERTY( Transient )
        vector<MechArenaEvent> _listEvent;
        PROPERTY( RuntimeState )
        MechInput _command{}; ///< 마지막 입력 명령. 누름은 다음 걸음이 쓸 때까지 모이므로 키 틱에 남은 누름이 복원 뒤 다음 걸음에 쓰이게 싣는다

    private:
        PROPERTY( Interface = ICameraFocusSource )
        CameraFocusPort<MechArenaGameModeComponent> _cameraFocusPort{ *this };
    };
} // namespace sw
