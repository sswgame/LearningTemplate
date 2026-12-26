/**
 * @file MetroidvaniaGameModeComponent.h
 * @brief 메트로배니아 키트(`Game_Metroidvania`)의 디렉터 — 방을 탐험하고 능력을 얻어 보스를 쓰러뜨리는 한 판을 진행합니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트 — 능력 · 지도 · 부적 · 죽음과 휴식 · 전투원)과 공용 2D 몸(`PlatformerMotor2D`) · 방 그래프(`AreaGraph`)를 들고 씬과 잇는다.
 *          입력 · 모습 · HUD 는 클라이언트 모듈(`Game_Client_Metroidvania` 의 `MetroidvaniaViewComponent`)이 이 디렉터의 명령 · 읽기 API 로만 다룬다 — 전용 서버는 그 모듈을 짓지 않는다.
 *          지형은 씬 데이터(칸 글자 줄 — `PlatformTileMap` 과 같은 글자)이고, 방은 방 그래프의 사각형(x · y · w · h, 칸 좌표)으로 알며, 적 · 줍는 것 · 지점은 카탈로그 id 에 씬의 자리를 맞춘 것이다.
 *          죽으면 가진 통화가 그 자리의 시체가 되고 마지막으로 쉰 곳에서 되살아난다. 시체 곁에 서면 되찾는다. 목표 플래그(`_goalFlag` — 보스 플래그)가 켜지면 이기고 `_resultHold` 뒤
 *          미니게임을 끝낸다(디렉터 계약 ③) — 가진 통화를 결과 값 `money` 로 내보낸다. 도중에 나가도 가진 통화는 나간다.
 *          규칙에 죽음 상한(`deathLimit`)이 있으면 그만큼 죽은 판은 진다. 승 · 패를 디렉터 하나가 정하도록 조건 디렉터(`MatchGoalGameModeComponent`)를 곁에 붙이지 않는다.
 *          장르 완결 루프 시나리오: `dev/game/automation/metroidvania/metroidvania_slice.scenario.xml`.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/FixedStepTimer.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaAbilitySet.h"
#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaCatalog.h"
#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaCharmLoadout.h"
#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaCombatant.h"
#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaMapState.h"
#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaRespawnState.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Character/AI/AIPatternBrain.h"
#include "Game/Framework/Runtime/Character/Camera/ICameraFocusSource.h"
#include "Game/Framework/Runtime/Character/Combat/HitStopClock.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileSimulation.h"
#include "Game/Framework/Runtime/Character/Movement/PlatformerMotor2D.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/LootCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"
#include "Game/Framework/Runtime/World/Land/AreaGraph.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 판을 열 때 놓는 적 하나입니다(종과 자리를 한 줄에 둔다). */
    REFLECT()
    struct SW_KIT_API MetroidvaniaEnemyPlacement
    {
        REFLECT_BODY();
        PROPERTY( Required, Tooltip = "Enemy id in the catalog" )
        CatalogKey<MetroidvaniaEnemyDef> _enemyID{};
        PROPERTY( Required, Units = m )
        float2 _position{ 0.0f, 0.0f };
    };

    /** @brief 판에 놓는 줍는 것 하나입니다. */
    REFLECT()
    struct SW_KIT_API MetroidvaniaPickupPlacement
    {
        REFLECT_BODY();
        PROPERTY( Required, Tooltip = "Pickup id in the catalog" )
        CatalogKey<MetroidvaniaPickupDef> _pickupID{};
        PROPERTY( Required, Units = m )
        float2 _position{ 0.0f, 0.0f };
    };

    /** @brief 판에 놓는 지점(벤치 · 승강기) 하나입니다. */
    REFLECT()
    struct SW_KIT_API MetroidvaniaSitePlacement
    {
        REFLECT_BODY();
        PROPERTY( Required, Tooltip = "Site id in the catalog" )
        CatalogKey<MetroidvaniaSiteDef> _siteID{};
        PROPERTY( Required, Units = m )
        float2 _position{ 0.0f, 0.0f };
    };

    /** @brief 판의 진행 단계입니다(감시 값 `Metroidvania.Phase` 의 수). 판의 끝은 베이스의 결과(`getMatchResult`)다. */
    ENUM()
    enum class MetroidvaniaPhase : uint8
    {
        Explore = 0, ///< 탐험 · 전투
        Dead         ///< 죽어 되살아나기를 기다린다
    };

    /** @brief 한 프레임의 플레이어 입력입니다. 누름(`…Pressed`)은 이번 프레임에 눌렀다는 뜻이고 디렉터가 다음 걸음까지 모은다. */
    REFLECT()
    struct SW_KIT_API MetroidvaniaPlayerCommand
    {
        REFLECT_BODY();
        PROPERTY()
        float2 _move{ 0.0f, 0.0f };
        PROPERTY()
        uint8 _bJumpHeld{ SW_FALSE };
        PROPERTY()
        uint8 _bGuardHeld{ SW_FALSE };
        PROPERTY()
        uint8 _bHeavyHeld{ SW_FALSE }; ///< 누르는 동안 강공을 모으고 떼면 친다
        PROPERTY()
        uint8 _bJumpPressed{ SW_FALSE };
        PROPERTY()
        uint8 _bDashPressed{ SW_FALSE };
        PROPERTY()
        uint8 _bAttackPressed{ SW_FALSE };
        PROPERTY()
        uint8 _bParryPressed{ SW_FALSE };
        PROPERTY()
        uint8 _bUsePressed{ SW_FALSE }; ///< 곁의 지점을 쓴다(쉬기 · 지도 사기 · 빠른 이동)
        PROPERTY()
        uint8 _bFlaskPressed{ SW_FALSE }; ///< 물약을 마신다
        PROPERTY()
        uint8 _bCharmPressed{ SW_FALSE }; ///< 쉬는 곳 곁에서 고른 부적을 끼거나 벗는다
        PROPERTY()
        uint8 _bCharmNextPressed{ SW_FALSE }; ///< 쉬는 곳 곁에서 다음 부적을 고른다
        PROPERTY()
        uint8 _bFocusHeld{ SW_FALSE }; ///< 영혼으로 집중 회복(땅에서 누른 채, 문장이 허락하면 공중에서도)
        PROPERTY()
        uint8 _bToolPressed{ SW_FALSE }; ///< 문장의 도구를 던진다
        PROPERTY()
        uint8 _bCrestPressed{ SW_FALSE }; ///< 쉬는 곳 곁에서 다음 문장으로 갈아 낀다
        PROPERTY()
        uint8 _bListenPressed{ SW_FALSE }; ///< 곁의 적의 속마음을 듣는다

        /** @brief 앞 입력 @p queued 가 아직 쓰이지 않은 누름을 이 입력의 누름에 합칩니다(이동 · 든 상태는 이 입력이 이긴다). */
        void mergeQueuedPresses( const MetroidvaniaPlayerCommand& queued )
        {
            _bJumpPressed      = static_cast<uint8>( _bJumpPressed | queued._bJumpPressed );
            _bDashPressed      = static_cast<uint8>( _bDashPressed | queued._bDashPressed );
            _bAttackPressed    = static_cast<uint8>( _bAttackPressed | queued._bAttackPressed );
            _bParryPressed     = static_cast<uint8>( _bParryPressed | queued._bParryPressed );
            _bUsePressed       = static_cast<uint8>( _bUsePressed | queued._bUsePressed );
            _bFlaskPressed     = static_cast<uint8>( _bFlaskPressed | queued._bFlaskPressed );
            _bCharmPressed     = static_cast<uint8>( _bCharmPressed | queued._bCharmPressed );
            _bCharmNextPressed = static_cast<uint8>( _bCharmNextPressed | queued._bCharmNextPressed );
            _bToolPressed      = static_cast<uint8>( _bToolPressed | queued._bToolPressed );
            _bCrestPressed     = static_cast<uint8>( _bCrestPressed | queued._bCrestPressed );
            _bListenPressed    = static_cast<uint8>( _bListenPressed | queued._bListenPressed );
        }
    };

    /** @brief 휘두르기 한 번의 세기입니다. 기본값이 약공입니다. */
    struct MetroidvaniaSwing
    {
        float32 _damageScale{ 1.0f };
        float32 _poiseScale{ 1.0f };
        uint8   _bHeavy{ SW_FALSE };
    };

    /** @brief 씬에 놓인 적 하나입니다. 전투원(`MetroidvaniaCombatant::make`)을 받아 세운다. */
    struct MetroidvaniaEnemy
    {
        MetroidvaniaCombatant _duelist;
        hashed_string         _spawnID{}; ///< 처치 기록의 위치 id(놓인 순서로 정해진다)
        hashed_string         _enemyID{};
        float2                _position{};
        Countdown             _startup{};       ///< 공격이 닿기까지(0 이면 준비 동작 중이 아니다)
        Countdown             _cooldown{};      ///< 다음 공격 준비까지
        Countdown             _stagger{};       ///< 패리당한 경직이 남은 시간(그동안 막지도 치지도 못한다)
        StrikeState           _strike{};        ///< 부위 · 처치 횟수
        float32               _facing{ -1.0f }; ///< 바라보는 x 방향(+1 · -1). 준비 동작을 시작하거나 패턴으로 걸을 때만 플레이어 쪽으로 돈다(그 사이가 등 뒤 공격의 틈)
        uint8                 _bBoss{ SW_FALSE };
        uint8                 _bRush{ SW_FALSE }; ///< 연속 도전의 상대(처치 기록 없이 체력이 생사를 정한다)

        optional<AIPatternBrain> _brain{}; ///< 정의의 `pattern` 이 있으면 걷기와 공격할 때를 정한다. 없으면 제자리에서 닿는 거리의 플레이어를 친다

        explicit MetroidvaniaEnemy( MetroidvaniaCombatant&& duelist )
            : _duelist{ std::move( duelist ) }
        {
        }
    };

    /**
     * @brief 판이 열린 동안의 규칙 상태 다섯(능력 · 지도 · 죽음과 휴식 · 부적 · 플레이어 전투원)입니다. 같은 카탈로그로 한꺼번에 만들어지거나 하나도 만들어지지 않는다.
     * @details 카탈로그 없는 규칙 상태가 형식으로 없다: 다섯 상태는 기본 생성자가 없고 디렉터는 판을 열 때 이 묶음을 `optional` 로 쥔다(없으면 열리지 않은 판).
     *          열기 전 값은 디렉터의 `find…` 가 빈 값으로 답하고, 상태 참조(`getPlayer` 등)는 열린 판에서만 부른다(상용 엔진의 "월드가 있어야 게임 상태가 있다" 와 같다).
     */
    struct SW_KIT_API MetroidvaniaGameState
    {
        MetroidvaniaAbilitySet   _abilities;
        MetroidvaniaMapState     _mapState;  ///< 방 그래프를 빌린다
        MetroidvaniaRespawnState _deathRest; ///< 지갑을 빌린다
        MetroidvaniaCharmLoadout _loadout;
        MetroidvaniaCombatant    _player;

        MetroidvaniaGameState( MetroidvaniaAbilitySet&& abilities, MetroidvaniaMapState&& mapState, MetroidvaniaRespawnState&& deathRest, MetroidvaniaCharmLoadout&& loadout, MetroidvaniaCombatant&& player );

        /**
         * @brief 카탈로그 둘과 빌려 쓸 방 그래프 · 지갑 · 전리품 표로 다섯 상태를 만듭니다. 적이 전리품 표를 적으면 @p pLoot 가 있어야 한다(없으면 만들지 않는다).
         * @return 어느 상태든 만들지 못하면(까닭은 그 상태가 오류로 남긴다) 빈 값입니다.
         */
        [[nodiscard]] static optional<MetroidvaniaGameState> make( const MetroidvaniaCatalog& catalog, const ItemCatalog& items, AreaGraph& graph, Wallet& wallet, const LootCatalog* pLoot );

        /** @brief 능력을 뺀 네 상태를 이 차례로 싣습니다(능력은 플래그에서 되살린다). */
        void serializeState( StateIO& io );
    };

    /**
     * @class MetroidvaniaGameModeComponent
     * @brief 탐험 → 능력 · 부적 줍기 → 쉬기 · 지도 → 전투 → 보스를 플레이어 입력 명령으로 진행합니다.
     */
    REFLECT( Category = "Metroidvania", DisplayName = "Metroidvania Game Mode", Tooltip = "Runs one Metroidvania exploration (rooms, abilities, rest, duels, boss) from player input commands" )
    class SW_KIT_API MetroidvaniaGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        explicit MetroidvaniaGameModeComponent( GameObject& owner );
        ~MetroidvaniaGameModeComponent() override;

        [[nodiscard]] bool tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const;

        // ---- 명령(게임 스레드) ----
        /** @brief 이번 프레임의 플레이어 입력을 넘깁니다. 이동 · 누른 채는 마지막 값으로 덮고 누름은 다음 걸음이 쓸 때까지 모읍니다. 판이 열렸고 이기기 전이면 true 입니다(`isAcceptingInput`). */
        [[nodiscard]] bool submitPlayerInput( const MetroidvaniaPlayerCommand& command );

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        /** @brief 판이 열렸고 이기기 전이라 입력 명령을 받으면 true 입니다(죽어 있는 동안도 받는다). */
        bool                     isAcceptingInput() const override { return isStarted() && isMatchEnded() == false; }
        const PlatformerMotor2D& getMotor() const { return _motor; }
        /** @brief 아래 세 상태 참조는 열린 판에서만 부른다(`isStarted`, 클라이언트 뷰는 열린 판에서만 돈다). 열리지 않았으면 멈춘다(`requireRun`). */
        const MetroidvaniaCombatant&               getPlayer() const { return requireRun()._player; }
        const MetroidvaniaRespawnState&            getRespawnState() const { return requireRun()._deathRest; }
        const MetroidvaniaMapState&                getMapState() const { return requireRun()._mapState; }
        const AreaGraph&                           getAreaGraph() const { return _graph; }
        const vector<MetroidvaniaEnemy>&           getEnemies() const { return _listEnemy; }
        const vector<MetroidvaniaPickupPlacement>& getPickupPlacements() const { return _listPickupPlacement; }
        /** @brief 평면 자리(x 오른쪽, y 위)를 절대 자리로 옮깁니다. */
        static AbsolutePosition toAbsolute( const float2& position ) { return AbsolutePosition{ float3::fromPlanar( position ) }; }
        /** @brief 적 @p index 가 서 있으면 true 입니다(쓰러지지 않았다). 연속 도전이 도는 동안 놓인 적은 빠져 있다. */
        bool isEnemyAlive( size_t index ) const { return index < _listEnemy.size() && isFighting( _listEnemy[index] ); }
        /** @brief 날고 있는 던지는 도구입니다. */
        const vector<ProjectileState>& getTools() const { return _tools.getProjectiles(); }
        FUNCTION( Watch = "Metroidvania.ToolsFlying", Tooltip = "Thrown tools in flight" )
        int32 getFlyingToolCount() const { return static_cast<int32>( _tools.getProjectiles().size() ); }
        FUNCTION( Watch = "Metroidvania.InkSplashes", Tooltip = "Ink bursts left by hits on enemies" )
        int32 getInkCount() const { return _inkCount; }
        /** @brief 마지막 먹물이 튄 자리입니다. */
        const float2& getInkPosition() const { return _inkPosition; }
        /** @brief 줍는 것 @p index 를 아직 줍지 않았으면 true 입니다. */
        bool                 isPickupLeft( size_t index ) const { return index < _listPickupPlacement.size() && requireRun()._mapState.isCollected( _listPickupPlacement[index]._pickupID.key() ) == false; }
        const hashed_string& getArea() const { return _area; }
        FUNCTION( Watch = "Metroidvania.Phase", Tooltip = "MetroidvaniaPhase name of the metroidvania game" )
        MetroidvaniaPhase getPhase() const { return _phase; }
        FUNCTION( Watch = "Metroidvania.PlayerX", Tooltip = "Player body X (m)" )
        float32 getPlayerX() const { return _motor.getPosition()._x; }
        FUNCTION( Watch = "Metroidvania.PlayerY", Tooltip = "Player body Y (m)" )
        float32 getPlayerY() const { return _motor.getPosition()._y; }
        FUNCTION( Watch = "Metroidvania.PlayerHealth", Tooltip = "Health of the player" )
        optional<float32> findPlayerHealth() const
        {
            return _run.transform( []( const MetroidvaniaGameState& run )
            { return run._player.getHealthStateMachine().getHealth(); } );
        }
        /** @brief 감시 값: 플레이어에게 가장 가까운 산 적의 체력입니다. 싸울 적이 없으면 빈 값입니다. */
        FUNCTION( Watch = "Metroidvania.EnemyHealth", Tooltip = "Health of the living enemy nearest to the player" )
        optional<float32> findNearestEnemyHealth() const;
        FUNCTION( Watch = "Metroidvania.CorpseCurrency", Tooltip = "Currency lying in the player's corpse (0 = no corpse)" )
        optional<int32> findCorpseCurrency() const
        {
            return _run.transform( []( const MetroidvaniaGameState& run )
            { return run._deathRest.getCorpse()._currency; } );
        }
        FUNCTION( Watch = "Metroidvania.FlaskCount", Tooltip = "Flask charges left" )
        optional<int32> findFlaskCharges() const
        {
            return _run.transform( []( const MetroidvaniaGameState& run )
            { return run._deathRest.getFlaskCharges(); } );
        }
        /** @brief 개발 명령: 플레이어를 그 자리에 멈춰 세웁니다. 탐험 중이 아니면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "metroidvania.place", Tooltip = "Moves the player to a spot: x, y (m)" ) bool devPlace( float32 x, float32 y );
        /** @brief 개발 명령: 플레이어의 체력을 그만큼 깎습니다(막기 · 배율 없이). 탐험 중이 아니거나 수치가 0 이하면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "metroidvania.hurt", Tooltip = "Takes health from the player" ) bool devHurt( float32 damage );
        /** @brief 얻은 능력 수입니다. 열린 판에서만 부른다(열리지 않았으면 멈춘다). 열기 전에도 읽는 곳은 `findAbilityCount` 다. */
        int32 getAbilityCount() const { return static_cast<int32>( requireRun()._abilities.getAbilities().size() ); }
        /** @brief 가진 통화입니다. 열린 판에서만 부른다(열리지 않았으면 멈춘다 — 통화 이름이 카탈로그 규칙이다). 열기 전에도 읽는 곳은 `findCurrency` 다. */
        int32 getCurrency() const
        {
            (void)requireRun();
            return static_cast<int32>( _wallet.getBalance( _pCatalog->getRules()._currency ) );
        }
        /** @brief 감시 값: 판이 열리기 전이면 빈 값입니다(규칙 상태가 아직 없다). */
        FUNCTION( Watch = "Metroidvania.Abilities", Tooltip = "Abilities gained" )
        optional<int32> findAbilityCount() const { return _run.transformWith( *this, &MetroidvaniaGameModeComponent::getAbilityCount ); }
        FUNCTION( Watch = "Metroidvania.Currency", Tooltip = "Currency carried" )
        optional<int32> findCurrency() const { return _run.transformWith( *this, &MetroidvaniaGameModeComponent::getCurrency ); }
        FUNCTION( Watch = "Metroidvania.VisitedAreas", Tooltip = "Rooms visited" )
        int32 getVisitedAreaCount() const { return _graph.getVisitedCount(); }
        /** @brief 감시 값: 지도 화면에 그려지는 방 수입니다. 판이 열리기 전이면 빈 값입니다. */
        FUNCTION( Watch = "Metroidvania.MapAreas", Tooltip = "Rooms drawn on the map screen" )
        optional<int32> findMapAreaCount() const
        {
            return _run.transform( []( const MetroidvaniaGameState& run )
            { return run._mapState.computeShownAreaCount(); } );
        }
        /** @brief 감시 값: 판을 지기까지 남은 죽음 수입니다. 상한이 없는 규칙이거나 판이 열리기 전이면 빈 값입니다. */
        FUNCTION( Watch = "Metroidvania.DeathsLeft", Tooltip = "Deaths left before the game is lost; empty without a death limit" )
        optional<int32> findDeathsLeft() const;
        /** @brief 감시 값: 플레이어에게 가장 가까운 산 패턴 적이 들어선 단계 수입니다. 그런 적이 없으면 빈 값입니다. */
        FUNCTION( Watch = "Metroidvania.EnemyPhase", Tooltip = "Pattern phases entered by the nearest living enemy with a pattern" )
        optional<int32> findNearestEnemyPhase() const;
        FUNCTION( Watch = "Metroidvania.Exploration", Tooltip = "Visited rooms over all rooms (0..1); empty before the game opens" )
        optional<float32> findExplorationRatio() const
        {
            return _run.transform( []( const MetroidvaniaGameState& run )
            { return run._mapState.computeExplorationRatio(); } );
        }
        FUNCTION( Watch = "Metroidvania.Collection", Tooltip = "Collected pickups over all pickups (0..1); empty before the game opens" )
        optional<float32> findCollectionRatio() const
        {
            return _run.transform( []( const MetroidvaniaGameState& run )
            { return run._mapState.computeCollectionRatio(); } );
        }
        FUNCTION( Watch = "Metroidvania.FlaskMax", Tooltip = "Flask charge cap after upgrades" )
        optional<int32> findFlaskMaxCharges() const
        {
            return _run.transform( []( const MetroidvaniaGameState& run )
            { return run._deathRest.getFlaskMaxCharges(); } );
        }
        FUNCTION( Watch = "Metroidvania.FlaskHeal", Tooltip = "Health one flask drink restores after potency upgrades" )
        optional<float32> findFlaskHeal() const
        {
            return _run.transform( []( const MetroidvaniaGameState& run )
            { return run._deathRest.computeFlaskHeal(); } );
        }
        FUNCTION( Watch = "Metroidvania.Notches", Tooltip = "Charm notches after upgrades" )
        optional<int32> findNotchCount() const
        {
            return _run.transform( []( const MetroidvaniaGameState& run )
            { return run._loadout.getNotchCount(); } );
        }
        FUNCTION( Watch = "Metroidvania.Soul", Tooltip = "Soul gathered by hits (spent by focusing)" )
        int32 getSoul() const { return _soul; }
        FUNCTION( Watch = "Metroidvania.Focuses", Tooltip = "Focus heals completed" )
        int32 getFocusCount() const { return _focusCount; }
        FUNCTION( Watch = "Metroidvania.Pogos", Tooltip = "Down slashes that bounced the player off an enemy" )
        int32 getPogoCount() const { return _pogoCount; }
        FUNCTION( Watch = "Metroidvania.Parries", Tooltip = "Attacks the player parried" )
        int32 getParryCount() const { return _parryCount; }
        FUNCTION( Watch = "Metroidvania.Blocks", Tooltip = "Attacks the player blocked (guard or just guard)" )
        int32 getBlockCount() const { return _blockCount; }
        FUNCTION( Watch = "Metroidvania.GuardBreaks", Tooltip = "Times the player's guard broke" )
        int32 getGuardBreakCount() const { return _guardBreakCount; }
        /** @brief 감시 값: 플레이어의 가드 게이지(스태미나)입니다. 판이 열리기 전이면 빈 값입니다. */
        FUNCTION( Watch = "Metroidvania.GuardGauge", Tooltip = "Guard gauge (stamina) of the player" )
        optional<float32> findGuardGauge() const
        {
            return _run.transform( []( const MetroidvaniaGameState& run )
            { return run._player.getStamina().getValue(); } );
        }
        FUNCTION( Watch = "Metroidvania.Counters", Tooltip = "Attacks that countered an enemy wind-up" )
        int32 getCounterCount() const { return _counterCount; }
        FUNCTION( Watch = "Metroidvania.HitStopFrames", Tooltip = "Simulation steps the hit stop still skips (0 while the game runs)" )
        int32 getHitStopFrames() const { return _hitStop.getRemaining(); }
        FUNCTION( Watch = "Metroidvania.ChargedSwings", Tooltip = "Heavy attacks released at full charge" )
        int32 getChargedSwingCount() const { return _chargedSwingCount; }
        FUNCTION( Watch = "Metroidvania.Executions", Tooltip = "Finishing blows on posture-broken enemies" )
        int32 getExecutionCount() const { return _executionCount; }
        FUNCTION( Watch = "Metroidvania.Carves", Tooltip = "Materials carved from enemy parts" )
        int32 getCarveCount() const { return _carveCount; }
        FUNCTION( Watch = "Metroidvania.AttackReady", Tooltip = "1 when the player's attack cooldown is over" )
        int32 isAttackReady() const { return _attackCooldown.isActive() ? 0 : 1; }
        /** @brief 감시 값: 가장 먼저 닿는 적 공격까지 남은 시간(s)입니다. 준비 동작 중인 적이 없으면 빈 값입니다. */
        FUNCTION( Watch = "Metroidvania.EnemyStartup", Tooltip = "Seconds until the next enemy attack lands" )
        optional<float32> findEnemyStartup() const;
        FUNCTION( Watch = "Metroidvania.CharmsEquipped", Tooltip = "Charms worn" )
        optional<int32> findEquippedCharmCount() const
        {
            return _run.transform( []( const MetroidvaniaGameState& run )
            { return static_cast<int32>( run._loadout.getEquipped().size() ); } );
        }
        /** @brief 지금 문장입니다. 문장이 없는 카탈로그면 nullptr 입니다. */
        const MetroidvaniaCrestDef* findCurrentCrest() const;
        /** @brief 고르는 중인 부적입니다. 가진 것이 없으면 비어 있다. */
        hashed_string findCursorCharm() const;
        FUNCTION( Watch = "Metroidvania.CharmCursor", Tooltip = "Index of the selected charm" )
        int32 getCharmCursor() const { return _charmCursor; }
        FUNCTION( Watch = "Metroidvania.Crest", Tooltip = "Index of the crest worn" )
        int32 getCrestIndex() const { return _crest; }
        FUNCTION( Watch = "Metroidvania.ToolAmmo", Tooltip = "Tools left to throw" )
        int32 getToolAmmo() const { return _toolAmmo; }
        FUNCTION( Watch = "Metroidvania.ToolHits", Tooltip = "Thrown tools that hit an enemy" )
        int32 getToolHitCount() const { return _toolHitCount; }
        FUNCTION( Watch = "Metroidvania.QuestsDone", Tooltip = "Board quests rewarded" )
        int32 getQuestDoneCount() const { return static_cast<int32>( _listQuestDone.size() ); }
        FUNCTION( Watch = "Metroidvania.RushRound", Tooltip = "Enemies beaten in the running boss-rush; 0 when none runs" )
        int32 getRushRound() const { return _rushRound; }
        FUNCTION( Watch = "Metroidvania.RushesCleared", Tooltip = "Rush challenges won" )
        int32 getRushClearCount() const { return _rushClearCount; }
        FUNCTION( Watch = "Metroidvania.Thoughts", Tooltip = "Thoughts heard" )
        int32 getThoughtCount() const { return _thoughtCount; }
        /** @brief 지금 HUD 에 뜬 속마음입니다. 없으면 빈 글입니다. */
        const string& getThought() const { return _thought; }
        /** @brief 나침반을 끼고 지금 방의 지역 지도를 샀으면 방 이름입니다. 아니면 빈 이름입니다. */
        hashed_string findCompassRoom() const;
        FUNCTION( Watch = "Metroidvania.CompassShows", Tooltip = "1 when the compass shows the current room on the HUD" )
        int32 isCompassShown() const { return findCompassRoom().empty() ? 0 : 1; }
        /** @brief 가진 통화를 결과 값 `money` 로 냅니다. */
        void collectExtraResult( vector<MinigameResultValue>& outListValue ) const override;
        /** @brief 플레이어를 죽입니다(지형 · 체력 0 의 처리와 콘솔 `exec` 가 같이 부른다). 판이 열려 탐험 중이 아니면 false 입니다. */
        FUNCTION( Category = "Metroidvania", Exec )
        bool killPlayer();

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 열린 판의 규칙 상태입니다. 열리지 않았으면 호출 순서의 결함이라 모든 구성에서 멈춘다(0 · false 로 답하지 않는다). */
        const MetroidvaniaGameState& requireRun() const { return _run.value( SW_FUNCTION_SIGNATURE ); }
        MetroidvaniaGameState&       requireRun() { return _run.value( SW_FUNCTION_SIGNATURE ); }
        /** @brief 씬 배치(적 · 줍는 것 · 지점)의 길이와 카탈로그 id 를 봅니다. 틀리면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool validatePlacement() const;
        [[nodiscard]] bool populateTerrain();
        /** @brief 씬 배치로 적을 세웁니다. 카탈로그 체력 규칙이 거절되면 false 입니다. */
        [[nodiscard]] bool populateEnemies( vector<MetroidvaniaEnemy>& outListEnemy ) const;
        /** @brief 쉬거나 죽은 뒤 적을 다시 세웁니다. 처치 기록이 남는 적(보스)의 타격 상태(부위 · 남은 갈무리)는 그대로 둔다. */
        void respawnEnemies();
        /** @brief 배치 id @p spawnID 의 적 @p enemyID 하나를 @p position 에 세웁니다. */
        [[nodiscard]] optional<MetroidvaniaEnemy> makeEnemy( const hashed_string& spawnID, const hashed_string& enemyID, const float2& position ) const;
        /** @brief 도는 연속 도전의 이번 판 상대를 도전 지점 곁에 세웁니다. 도는 도전이 없으면 빈 값입니다. */
        [[nodiscard]] optional<MetroidvaniaEnemy> makeRushEnemy() const;
        /** @brief 이번 판의 회복을 주고 상대를 `_listEnemy` 끝에 더합니다. */
        void startRushRound();
        /** @brief 지금 싸우는 적이면 true 입니다. */
        bool isFighting( const MetroidvaniaEnemy& enemy ) const
        {
            if ( enemy._bRush == SW_TRUE )
                return enemy._duelist.getHealthStateMachine().isAlive();
            return _rush.empty() && requireRun()._deathRest.isSpawnAlive( enemy._spawnID );
        }
        /** @brief 날아가는 도구를 한 걸음 진행하고 맞은 적에 피해를 줍니다. */
        void stepTools( StepSeconds step );
        void splashInk( const float2& position );
        /** @brief 문장 · 도구 · 게시판 · 도전 · 귀 기울이기 입력을 처리합니다. */
        void stepSideInputs( StepSeconds step );
        void switchCrest();
        void refillTool();
        void throwTool();
        void listen();
        /** @brief 게시판: 걸린 의뢰를 받거나, 다 채웠으면 보상을 줍니다. */
        void useBoard( const hashed_string& questID );
        /** @brief 연속 도전의 상대가 쓰러졌으면 다음 판을 열거나 끝냅니다. */
        void stepRush();
        void stepExplore( StepSeconds step );
        void stepMovement( StepSeconds step );
        void stepPlayerCombat( StepSeconds step );
        /** @brief 강공을 누르는 동안 모으고, 떼면 스태미나를 쓰고 칩니다. */
        void stepHeavyAttack( StepSeconds step );
        void stepEnemies( StepSeconds step );
        /** @brief 패턴 적을 한 걸음 진행합니다(단계 · 걷기). 공격 상태에 들어선 걸음이면 true 입니다. */
        [[nodiscard]] bool stepPattern( MetroidvaniaEnemy& enemy, StepSeconds step );
        /** @brief 적을 x 로 @p delta 만큼 걷게 합니다. 벽 · 위험 칸 앞과 발판 끝에서 멈춘다. */
        void walkEnemy( MetroidvaniaEnemy& enemy, float32 delta ) const;
        /** @brief 피해가 들어간 적의 패턴에 맞았음을 알립니다. 패턴이 경직 상태로 가면 준비 동작이 끊긴다. */
        static void notifyPatternHit( MetroidvaniaEnemy& enemy );
        /** @brief 방어 결과의 연출(소리 · VFX · 카메라 흔들림 · 히트스톱)을 `<Defense>` 의 `<Cue>` 대로 냅니다. @p pSoundOverride 가 있으면 큐 소리 대신 냅니다. */
        void presentDefense( DefenseKind kind, const float2& position, const hashed_string* pSoundOverride );
        /** @brief 지금 자리의 방 · 줍는 것 · 시체를 봅니다. */
        void stepMarkers();
        /** @brief 바라보는 쪽 사거리 안의 적을 모두 칩니다. */
        void swing( const MetroidvaniaSwing& strength );
        void hitEnemy( MetroidvaniaEnemy& enemy, const MetroidvaniaSwing& strength );
        /** @brief 쓰러진 적의 전리품을 주고 처치를 기록합니다. */
        void settleKill( const MetroidvaniaEnemy& enemy );
        /** @brief 곁의 적(잘린 부위 · 시체)에서 갈무리합니다. 갈무리했으면 true 입니다. */
        bool carveNearby();
        /** @brief 곁의 지점을 씁니다 — 열고, 쉬는 곳이면 쉬고 그 지역 지도를 사고, 빠른 이동 정거장이면 다음 정거장으로 간다. */
        void interactWithSite();
        void restAt( const MetroidvaniaSiteDef& site );
        void collectPickup( const hashed_string& pickupID );
        /** @brief 부적 아이템 하나를 얻고 슬롯이 허락하면 낍니다(줍는 것과 전리품이 함께 쓴다). 부적이 아니면 false 입니다. */
        bool grantCharm( const hashed_string& itemID );
        /** @brief 적이 전리품 표를 하나라도 적었는지 반환합니다(그러면 `_lootDataPath` 가 필수다). */
        bool needsLootCatalog() const;
        /** @brief 쉬는 곳 곁에서만 다음 부적을 고르거나 고른 부적을 끼고 벗습니다(쉬지 않는다 — 쉬면 적이 다시 나온다). */
        void stepCharms();
        /** @brief 공격 간격(문장 배율 포함)을 겁니다. */
        void startAttackCooldown();
        /** @brief 되살아날 지점(없으면 시작 자리)에 몸을 세웁니다. */
        void respawnPlayer();
        /** @brief 죽어 기다린 뒤를 정합니다 — 죽음 상한에 닿았으면 판을 지고, 아니면 되살아납니다. */
        void            finishDeath();
        optional<int32> findSiteInReach() const;
        float2          findSitePosition( const hashed_string& siteID ) const;
        void            settle();

    private:
        PROPERTY( Category = "Data", DisplayName = "Area Data", Tooltip = "Area graph of the rooms, rectangles in tile units (required)" )
        AssetRef<AreaGraph> _areaDataPath;
        PROPERTY( Category = "Data", DisplayName = "Loot Data", Tooltip = "Loot tables of the enemies (required when an enemy of the catalog names a loot table)" )
        AssetRef<LootCatalog> _lootDataPath;
        PROPERTY( Category = "Map", DisplayName = "Terrain Rows", Tooltip = "Terrain text rows, top first ('#' wall, '-' one-way, 'H' ladder, '^' hazard, anything else empty)" )
        vector<string> _listTerrainRow{};
        PROPERTY( Category = "Map", DisplayName = "Start", Units = m )
        float2 _startPosition{ 2.5f, 1.5f };
        PROPERTY( Category = "Map", DisplayName = "Fall Y", Tooltip = "Below this Y the player dies", Units = m )
        float32 _fallY{ -3.0f };
        PROPERTY( Category = "Map", DisplayName = "Reach", Tooltip = "Distance inside which pickups are taken and sites used", Min = 0.1, Units = m )
        float32 _markerReach{ 1.0f };
        PROPERTY( Category = "Map", DisplayName = "Enemies", Tooltip = "Enemy id and position of each enemy" )
        vector<MetroidvaniaEnemyPlacement> _listEnemyPlacement{};
        PROPERTY( Category = "Map", DisplayName = "Pickups", Tooltip = "Pickup id and position of each pickup" )
        vector<MetroidvaniaPickupPlacement> _listPickupPlacement{};
        PROPERTY( Category = "Map", DisplayName = "Sites", Tooltip = "Site id and position of each site" )
        vector<MetroidvaniaSitePlacement> _listSitePlacement{};
        PROPERTY( Category = "Map", DisplayName = "Goal Flag", Tooltip = "Boss flag that wins the game (required)" )
        FlagName _goalFlag{};
        PROPERTY( Category = "Player", DisplayName = "Damage", Min = 0.0 )
        float32 _playerDamage{ 50.0f };
        PROPERTY( Category = "Player", DisplayName = "Poise Damage", Min = 0.0 )
        float32 _playerPoiseDamage{ 10.0f };
        PROPERTY( Category = "Player", DisplayName = "Reach", Min = 0.1, Units = m )
        float32 _playerReach{ 2.0f };
        PROPERTY( Category = "Player", DisplayName = "Attack Interval", Min = 0.05, Units = s )
        Duration _playerAttackInterval{ Duration::fromMilliseconds( 350 ) };
        PROPERTY( Category = "Player", DisplayName = "Heavy Damage Scale", Min = 1.0 )
        float32 _heavyDamageScale{ 1.4f };
        PROPERTY( Category = "Player", DisplayName = "Heavy Poise Scale", Min = 1.0 )
        float32 _heavyPoiseScale{ 2.0f };
        PROPERTY( Category = "Player", DisplayName = "Heavy Charge Time", Min = 0.05, Units = s )
        Duration _heavyChargeDuration{ Duration::fromMilliseconds( 600 ) };
        PROPERTY( Category = "Player", DisplayName = "Full Charge Scale", Tooltip = "Damage and poise multiplier of a heavy attack held for the whole charge time", Min = 1.0 )
        float32 _fullChargeScale{ 1.5f };
        PROPERTY( Category = "Enemy", DisplayName = "Damage", Min = 0.0 )
        float32 _enemyDamage{ 10.0f };
        PROPERTY( Category = "Enemy", DisplayName = "Boss Damage", Min = 0.0 )
        float32 _bossDamage{ 15.0f };
        PROPERTY( Category = "Enemy", DisplayName = "Boss Damage Taken Scale", Min = 0.01, Max = 1.0 )
        float32 _bossDamageTakenScale{ 0.4f };
        PROPERTY( Category = "Enemy", DisplayName = "Difficulty Scale", Tooltip = "Player damage taken per value of the content rule difficulty (empty: difficulty has no effect)" )
        vector<float32> _listDifficultyScale{};
        PROPERTY( Category = "Enemy", DisplayName = "Reach", Min = 0.1, Units = m )
        float32 _enemyReach{ 1.8f };
        PROPERTY( Category = "Enemy", DisplayName = "Startup", Tooltip = "Seconds from the attack pose to the hit (the parry window)", Min = 0.05, Units = s )
        Duration _enemyStartup{ Duration::fromMilliseconds( 500 ) };
        PROPERTY( Category = "Enemy", DisplayName = "Interval", Min = 0.05, Units = s )
        Duration _enemyInterval{ Duration::fromSeconds( 1 ) };
        PROPERTY( Category = "Result", DisplayName = "Respawn Delay", Min = 0.05, Units = s )
        Duration _respawnDelayDuration{ Duration::fromSeconds( 1 ) };
        PROPERTY( Category = "Result", DisplayName = "Seed", Tooltip = "Seed of the loot rolls (not 0)", Min = 1 )
        uint32 _seed{ 7 };
        PROPERTY( Required, Category = "Sound", DisplayName = "MetroidvaniaDeathRestEventKind Sounds", Tooltip = "Sound event per MetroidvaniaDeathRestEventKind; an empty value is silent (every key must be written)" )
        EnumArray<MetroidvaniaDeathRestEventKind, hashed_string> _arrEventSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Swing Sound" )
        hashed_string _swingSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Enemy Hit Sound" )
        hashed_string _enemyHitSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Pickup Sound" )
        hashed_string _pickupSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Fast Travel Sound" )
        hashed_string _fastTravelSound;

        BoundAssetRef<MetroidvaniaCatalog> _pCatalog;
        BoundAssetRef<ItemCatalog>         _pItemCatalog; ///< 부적(`MetroidvaniaCharm` 조각, 게임 범위의 아이템 카탈로그)
        BoundAssetRef<AreaGraph>           _pAreas;       ///< 방 정의(탐색 상태는 `_graph` 사본이 가진다)
        BoundAssetRef<LootCatalog>         _pLootCatalog; ///< 적의 전리품 표(적이 표를 적을 때만 받는다)
        PROPERTY( CustomState )
        AreaGraph _graph; ///< 방문 · 발견
        PROPERTY( Transient )
        PlatformTileMap _terrain;
        PROPERTY( RuntimeState )
        PlatformerMotor2D _motor{}; ///< 몸 설정은 싣지 않고 읽은 뒤 얻은 능력에서 다시 입힌다(`applyToMotor`)
        PROPERTY( RuntimeState )
        Wallet _wallet{}; ///< 죽음 · 쉼 상태가 빌린다(`_run` 이 만들어질 때 잔액을 건드리지 않아 먼저 읽어도 된다)
        PROPERTY( CustomState )
        optional<MetroidvaniaGameState> _run; ///< 비어 있으면 열리지 않은 판이다. `_graph` · `_wallet` 을 빌리므로 그 뒤에 선언한다(먼저 소멸한다)
        PROPERTY( CustomState )
        GameFlags _flags; ///< Runtime 형식 GameFlags 는 해시 맵이고 표에 없는 플래그 칸만 버리는 손 본문이라 손 본문이 싣는다
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState )
        FixedStepTimer _timer{};
        PROPERTY( RuntimeState )
        Countdown _attackCooldown{};
        PROPERTY( RuntimeState )
        Countdown _heavyCharge{}; ///< 남아 있으면 아직 다 모으지 못했다
        PROPERTY( RuntimeState )
        uint8 _bChargingHeavy{ SW_FALSE };
        PROPERTY( RuntimeState )
        int32 _chargedSwingCount{ 0 };
        PROPERTY( RuntimeState )
        Countdown _respawnDelay{};
        PROPERTY( RuntimeState, Min = 0 )
        int32 _deathCount{ 0 }; ///< 이 판에서 죽은 횟수(규칙 `deathLimit` 와 견준다)
        PROPERTY( RuntimeState )
        HitStopClock _hitStop{}; ///< 남아 있는 동안 걸음을 건너뛴다(누름은 멈춤이 끝난 걸음이 쓴다)
        PROPERTY( RuntimeState )
        int32 _parryCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _blockCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _guardBreakCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _counterCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _executionCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _carveCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _soul{ 0 };
        PROPERTY( RuntimeState, Units = s )
        Duration _focusedDuration{}; ///< 지금 집중을 누른 채 버틴 시간
        PROPERTY( RuntimeState )
        int32 _focusCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _charmCursor{ 0 };
        PROPERTY( RuntimeState )
        int32 _pogoCount{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _crest{ 0 }; ///< 카탈로그 `<Crest>` 순번
        PROPERTY( RuntimeState, Min = 0 )
        int32 _toolAmmo{ 0 };
        PROPERTY( RuntimeState )
        int32 _toolHitCount{ 0 };
        PROPERTY( RuntimeState )
        hashed_string _quest{}; ///< 받은 의뢰(비어 있으면 없음)
        PROPERTY( RuntimeState )
        int32 _questKills{ 0 };
        PROPERTY( RuntimeState )
        vector<hashed_string> _listQuestDone{};
        PROPERTY( RuntimeState )
        hashed_string _rush{}; ///< 도는 연속 도전(비어 있으면 없음)
        PROPERTY( RuntimeState )
        int32 _rushRound{ 0 };
        PROPERTY( RuntimeState )
        uint8 _bRushRoundWon{ SW_FALSE }; ///< 때리는 루프가 적 목록을 쥐고 있어 다음 판은 걸음 끝(`stepRush`)에 연다
        PROPERTY( RuntimeState )
        ProjectileSimulation _tools{}; ///< 날아가는 던지는 도구
        PROPERTY( RuntimeState )
        int32 _inkCount{ 0 };
        PROPERTY( RuntimeState )
        float2 _inkPosition{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        int32 _rushClearCount{ 0 };
        PROPERTY( RuntimeState )
        string _thought{};
        PROPERTY( RuntimeState )
        Countdown _thoughtShow{};
        PROPERTY( RuntimeState )
        int32 _thoughtCount{ 0 };
        /// 읽는 중 씬의 적 생성점에서 다시 채우고(`populateEnemies`) 수를 `expect` 로 맞추므로 손 본문이 싣는다.
        PROPERTY( CustomState )
        vector<MetroidvaniaEnemy> _listEnemy;
        PROPERTY( Transient )
        vector<MetroidvaniaDeathRestEvent> _listEvent;
        PROPERTY( RuntimeState )
        MetroidvaniaPlayerCommand _command{}; ///< 마지막 입력 명령. 누름은 다음 걸음이 쓸 때까지 모이므로 키 틱에 남은 누름이 복원 뒤 다음 걸음에 쓰이게 싣는다
        PROPERTY( RuntimeState )
        hashed_string _area{}; ///< 지금 방(어느 방도 아니면 마지막 방)
        PROPERTY( RuntimeState )
        MetroidvaniaPhase _phase{ MetroidvaniaPhase::Explore };

    private:
        PROPERTY( Interface = ICameraFocusSource )
        CameraFocusPort<MetroidvaniaGameModeComponent> _cameraFocusPort{ *this };
    };
} // namespace sw
