/**
 * @file MetroidvaniaGameModeComponent.h
 * @brief 메트로배니아 키트(`Game_Metroidvania`)의 디렉터 — 방을 탐험하고 능력을 얻어 보스를 쓰러뜨리는 한 판을 진행합니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트 — 능력 · 지도 · 부적 · 죽음과 휴식 · 전투원)과 공용 2D 몸(`PlatformerMotor2D`) · 방 그래프(`AreaGraph`)를 들고 씬과 잇는다.
 *          입력 · 모습 · HUD 는 클라이언트 모듈(`Game_Client_Metroidvania` 의 `MetroidvaniaViewComponent`)이 이 디렉터의 명령 · 읽기 API 로만 다룬다 — 전용 서버는 그 모듈을 짓지 않는다.
 *          지형은 씬 데이터(칸 글자 줄 — `PlatformTileMap` 과 같은 글자)이고, 방은 방 그래프의 사각형(x · y · w · h, 칸 좌표)으로 알며, 적 · 줍는 것 · 지점은 카탈로그 id 에 씬의 자리를 맞춘 것이다.
 *          죽으면 가진 통화가 그 자리의 시체가 되고 마지막으로 쉰 곳에서 되살아난다. 시체 곁에 서면 되찾는다. 목표 플래그(`_goalFlag` — 보스 플래그)가 켜지면 이기고 `_resultHold` 뒤
 *          미니게임을 끝낸다(디렉터 계약 ③) — 가진 통화를 결과 값 `money` 로 내보낸다. 도중에 나가도 가진 통화는 나간다.
 *          장르 완결 루프 시나리오: `game/metroidvania/automation/metroidvania_slice.scenario.xml`.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/FixedStepTimer.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Asset/AssetRef.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaAbilitySet.h"
#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaCatalog.h"
#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaDeathRestState.h"
#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaDuelist.h"
#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaMapState.h"
#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaTrinketLoadout.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Random/GameRandom.h"
#include "Game/Framework/Runtime/Character/Movement/PlatformerMotor2D.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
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
    };

    /** @brief 씬에 놓인 적 하나입니다. */
    struct MetroidvaniaEnemy
    {
        MetroidvaniaDuelist _duelist{};
        hashed_string       _spawnID{}; ///< 처치 기록의 위치 id(놓인 순서로 정해진다)
        hashed_string       _enemyID{};
        float2              _position{};
        Countdown           _startup{};  ///< 공격이 닿기까지(0 이면 준비 동작 중이 아니다)
        Countdown           _cooldown{}; ///< 다음 공격 준비까지
        uint8               _bBoss{ SW_FALSE };
    };
} // namespace sw

namespace sw
{
    /**
     * @class MetroidvaniaGameModeComponent
     * @brief 탐험 → 능력 · 부적 줍기 → 쉬기 · 지도 → 전투 → 보스를 플레이어 입력 명령으로 진행합니다.
     */
    REFLECT( Category = "Metroidvania", DisplayName = "Metroidvania Game Mode", Tooltip = "Runs one Metroidvania exploration (rooms, abilities, rest, duels, boss) from player input commands" )
    class SW_KIT_API MetroidvaniaGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        MetroidvaniaGameModeComponent();
        ~MetroidvaniaGameModeComponent() override;

        void               serializeGameState( StateIO& io ) override;
        [[nodiscard]] bool readCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const override;

        // ---- 명령(게임 스레드) ----
        /** @brief 이번 프레임의 플레이어 입력을 넘깁니다. 이동 · 누른 채는 마지막 값으로 덮고 누름은 다음 걸음이 쓸 때까지 모읍니다. 판이 열렸고 이기기 전이면 true 입니다(`isAcceptingInput`). */
        [[nodiscard]] bool submitPlayerInput( const MetroidvaniaPlayerCommand& command );

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        /** @brief 판이 열렸고 이기기 전이라 입력 명령을 받으면 true 입니다(죽어 있는 동안도 받는다). */
        bool                                       isAcceptingInput() const override { return isStarted() && isMatchEnded() == false; }
        const PlatformerMotor2D&                   getMotor() const { return _motor; }
        const MetroidvaniaDuelist&                 getPlayer() const { return _player; }
        const MetroidvaniaDeathRestState&          getDeathRest() const { return _deathRest; }
        const MetroidvaniaMapState&                getMapState() const { return _mapState; }
        const vector<MetroidvaniaEnemy>&           getEnemies() const { return _listEnemy; }
        const vector<MetroidvaniaPickupPlacement>& getPickupPlacements() const { return _listPickupPlacement; }
        /** @brief 평면 자리(x 오른쪽, y 위)를 절대 자리로 옮깁니다. */
        static AbsolutePosition toAbsolute( const float2& position ) { return AbsolutePosition{ float3( position._x, position._y, 0.0f ) }; }
        /** @brief 적 @p index 가 서 있으면 true 입니다(쓰러지지 않았다). */
        bool isEnemyAlive( size_t index ) const { return index < _listEnemy.size() && _deathRest.isSpawnAlive( _listEnemy[index]._spawnID ); }
        /** @brief 줍는 것 @p index 를 아직 줍지 않았으면 true 입니다. */
        bool                 isPickupLeft( size_t index ) const { return index < _listPickupPlacement.size() && _mapState.isCollected( _listPickupPlacement[index]._pickupID.key() ) == false; }
        const hashed_string& getArea() const { return _area; }
        MetroidvaniaPhase    getExplorePhase() const { return _phase; }
        /** @brief 판 결과입니다. 감시 값 이름이 키트마다 달라 베이스 getter(`getMatchResult`)에 달 수 없어 여기서 넘긴다. */
        FUNCTION( Watch = "Metroidvania.Result", Tooltip = "MatchResult name of the metroidvania game" )
        MatchResult getResult() const { return getMatchResult(); }
        FUNCTION( Watch = "Metroidvania.Phase", Tooltip = "MetroidvaniaPhase name of the metroidvania game" )
        MetroidvaniaPhase getPhase() const { return _phase; }
        FUNCTION( Watch = "Metroidvania.PlayerX", Tooltip = "Player body X (m)" )
        float32 getPlayerX() const { return _motor.getPosition()._x; }
        FUNCTION( Watch = "Metroidvania.Abilities", Tooltip = "Abilities gained" )
        int32 getAbilityCount() const { return static_cast<int32>( _abilities.getAbilities().size() ); }
        /** @brief 가진 통화입니다. */
        FUNCTION( Watch = "Metroidvania.Currency", Tooltip = "Currency carried" )
        int32 getCurrency() const;
        FUNCTION( Watch = "Metroidvania.VisitedAreas", Tooltip = "Rooms visited" )
        int32 getVisitedAreaCount() const { return _graph.getVisitedCount(); }

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateMatch( GameSeconds frameTime ) override;
        /** @brief 가진 통화를 결과 값 `money` 로 냅니다. */
        void collectMinigameResult( vector<MinigameResultValue>& outListValue ) const override;

    private:
        /** @brief 씬 배치(적 · 줍는 것 · 지점)의 길이와 카탈로그 id 를 봅니다. 틀리면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool validatePlacement() const;
        [[nodiscard]] bool populateTerrain();
        /** @brief 씬 배치로 적을 세웁니다. 카탈로그 체력 규칙이 거절되면 false 입니다. */
        [[nodiscard]] bool populateEnemies( vector<MetroidvaniaEnemy>& outListEnemy ) const;
        void               stepExplore( StepSeconds step );
        void               stepMovement( StepSeconds step );
        void               stepPlayerCombat( StepSeconds step );
        void               stepEnemies( StepSeconds step );
        /** @brief 지금 자리의 방 · 줍는 것 · 시체를 봅니다. */
        void stepMarkers();
        /** @brief 바라보는 쪽 사거리 안의 적을 모두 칩니다. */
        void swing();
        void hitEnemy( MetroidvaniaEnemy& enemy );
        /** @brief 곁의 지점을 씁니다 — 열고, 쉬는 곳이면 쉬고 그 지역 지도를 사고, 빠른 이동 정거장이면 다음 정거장으로 간다. */
        void interactWithSite();
        void restAt( const MetroidvaniaSiteDef& site );
        void collectPickup( const hashed_string& pickupID );
        void killPlayer();
        /** @brief 되살아날 지점(없으면 시작 자리)에 몸을 세웁니다. */
        void            respawnPlayer();
        optional<int32> findSiteInReach() const;
        float2          findSitePosition( const hashed_string& siteID ) const;
        /** @brief 자리 @p position 을 품은 방입니다. 어느 방도 아니면 nullptr 입니다. */
        const AreaDef* findAreaAt( const float2& position ) const;
        void           settle();

    private:
        PROPERTY( Category = "Data", DisplayName = "Area Data", Tooltip = "Area graph of the rooms, rectangles in tile units (required)" )
        AssetRef<AreaGraph> _areaDataPath;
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
        PROPERTY( Category = "Enemy", DisplayName = "Damage", Min = 0.0 )
        float32 _enemyDamage{ 10.0f };
        PROPERTY( Category = "Enemy", DisplayName = "Boss Damage", Min = 0.0 )
        float32 _bossDamage{ 15.0f };
        PROPERTY( Category = "Enemy", DisplayName = "Boss Damage Taken Scale", Min = 0.01, Max = 1.0 )
        float32 _bossDamageTakenScale{ 0.4f };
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
        PROPERTY( Required, Category = "Sound", DisplayName = "MetroidvaniaDefenseResult Sounds", Tooltip = "Sound event per MetroidvaniaDefenseResult; an empty value is silent (every key must be written)" )
        EnumArray<MetroidvaniaDefenseResult, hashed_string> _arrDefenseSound;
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
        PROPERTY( Required, Category = "Sound", DisplayName = "Won Sound" )
        hashed_string _wonSound;

        BoundAssetRef<MetroidvaniaCatalog> _pCatalog;
        BoundAssetRef<ItemCatalog>         _pItemCatalog; ///< 부적(`MetroidvaniaTrinket` 조각, 게임 범위의 아이템 카탈로그)
        BoundAssetRef<AreaGraph>           _pAreas;       ///< 방 정의(탐색 상태는 `_graph` 사본이 가진다)
        PROPERTY( CustomState )
        AreaGraph _graph; ///< 방문 · 발견
        PROPERTY( Transient )
        PlatformTileMap _terrain;
        PROPERTY( RuntimeState )
        PlatformerMotor2D _motor{}; ///< 몸 설정은 싣지 않고 읽은 뒤 얻은 능력에서 다시 입힌다(`applyToMotor`)
        PROPERTY( CustomState )
        MetroidvaniaAbilitySet _abilities;
        PROPERTY( CustomState )
        MetroidvaniaMapState _mapState; ///< `_graph` 를 빌린다
        PROPERTY( CustomState )
        MetroidvaniaDeathRestState _deathRest; ///< `_wallet` 을 빌린다
        PROPERTY( CustomState )
        MetroidvaniaTrinketLoadout _loadout;
        PROPERTY( CustomState )
        MetroidvaniaDuelist _player;
        PROPERTY( RuntimeState )
        Wallet _wallet{}; ///< 죽음 · 쉼 상태가 빌리지만 `initialize` 는 잔액을 건드리지 않아 먼저 읽어도 된다
        PROPERTY( CustomState )
        GameFlags _flags; ///< Runtime 형식 GameFlags 는 해시 맵이고 표에 없는 플래그 칸만 버리는 손 본문이라 손 본문이 싣는다
        PROPERTY( RuntimeState )
        GameRandom _random{};
        PROPERTY( RuntimeState )
        FixedStepTimer _timer{};
        PROPERTY( RuntimeState )
        Countdown _attackCooldown{};
        PROPERTY( RuntimeState )
        Countdown _respawnDelay{};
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
    };
} // namespace sw
