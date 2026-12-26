#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/Component/MetroidvaniaGameModeComponent.h"

#include "Core/Algorithm/NearestTracker.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaSoulRule.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemStackList.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        struct MetroidvaniaGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "MVGM" };

            static constexpr const utf8* kDamageStat = "damage"; ///< 부적 능력치 이름 — 플레이어 공격력에 더한다(부적 아이템의 `<Stats damage>`)

            /** @brief 칸 한 변(m)입니다. 씬의 자리와 방 사각형이 이 격자의 월드 좌표다. */
            static constexpr float32 kTileSize = 1.0f;
            /** @brief 플레이어가 적보다 이만큼 위에서 치면 위(`HitZone::High`) 타격입니다. */
            static constexpr float32 kHighZoneHeight = 0.6f;
            /** @brief 속마음을 듣는 거리는 휘두르기 거리의 이 배수입니다. */
            static constexpr float32  kListenReachScale = 2.0f;
            static constexpr Duration kThoughtShow      = Duration::fromSeconds( 3 ); ///< 속마음 글이 HUD 에 남는 시간

            static constexpr const utf8* kRushSpawnID = "rush"; ///< 도전 상대의 위치 id(처치 기록에 남지 않는다)
            /** @brief 던지는 도구와 적의 맞음 반지름(m)입니다. */
            static constexpr float32 kToolRadius  = 0.1f;
            static constexpr float32 kEnemyRadius = 0.45f;
        };

        /** @brief 날아가는 도구가 맞힐 수 있는 적 하나입니다. */
        struct MetroidvaniaToolTarget
        {
            float2 _position{};
            int32  _index{ 0 }; ///< `_listEnemy` 첨자
        };

        /** @brief 던지는 도구가 묻는 세계: 싸우는 적(원)과 단단한 칸입니다. */
        class MetroidvaniaToolWorld final : public IProjectileWorld
        {
        public:
            MetroidvaniaToolWorld( const PlatformTileMap& terrain, const vector<MetroidvaniaToolTarget>& listTarget )
                : _terrain{ terrain }
                , _listTarget{ listTarget }
            {
            }

            bool sweep( const ProjectileState& projectile, const float3& from, const float3& to, ProjectileHit& outHit ) const override
            {
                const float2  start{ from._x, from._y };
                const float2  segment       = float2{ to._x, to._y } - start;
                const float32 lengthSquared = segment.getLengthSquared();
                const float32 radius        = MetroidvaniaGameModeComponentInternal::kEnemyRadius + projectile._radius;
                float32       nearest       = 2.0f; // 선분 매개변수(0..1) 밖의 값이면 맞은 적이 없다
                for ( const MetroidvaniaToolTarget& target : _listTarget )
                {
                    if ( projectile.hasHit( ProjectileTargetID::fromIndex( target._index ) ) )
                        continue;
                    const float2  offset = target._position - start;
                    const float32 ratio  = lengthSquared > 0.0f ? MathUtil::clamp( ( offset._x * segment._x + offset._y * segment._y ) / lengthSquared, 0.0f, 1.0f ) : 0.0f;
                    const float2  point  = start + segment * ratio;
                    if ( float2::getDistanceSquared( point, target._position ) > radius * radius || ratio >= nearest )
                        continue;
                    nearest          = ratio;
                    outHit._position = float3::fromPlanar( point );
                    outHit._other    = ProjectileTargetID::fromIndex( target._index );
                    outHit._kind     = ProjectileHitKind::Target;
                }
                // 벽은 선분이 지나는 칸을 차례로 본다(끝 칸만 보면 한 걸음에 칸보다 멀리 가는 도구가 얇은 벽을 건너뛴다). 벽이 적보다 앞이면 벽에서 멈춘다.
                const optional<PlatformTileHit> wall = _terrain.findSolidOnSegment( start, float2{ to._x, to._y } );
                if ( wall.has_value() == false )
                    return nearest <= 1.0f;
                const float32 wallRatio = lengthSquared > 0.0f ? MathUtil::clamp( ( wall->_position - start ).dot( segment ) / lengthSquared, 0.0f, 1.0f ) : 0.0f;
                if ( nearest <= wallRatio )
                    return true;
                const bool bEnteredFace = wall->_normal.getLengthSquared() > 0.0f; // 벽 안에서 출발했으면 들어선 면이 없다
                outHit                  = ProjectileHit{};
                outHit._position        = float3::fromPlanar( wall->_position );
                outHit._normal          = bEnteredFace ? float3{ wall->_normal._x, wall->_normal._y, 0.0f } : float3{ segment._x > 0.0f ? -1.0f : 1.0f, 0.0f, 0.0f };
                outHit._kind            = ProjectileHitKind::Surface;
                return true;
            }

        private:
            const PlatformTileMap&                _terrain;
            const vector<MetroidvaniaToolTarget>& _listTarget;
        };
    } // namespace

    MetroidvaniaGameModeComponent::MetroidvaniaGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pCatalog{}
        , _pItemCatalog{}
        , _pAreas{}
        , _pLootCatalog{}
        , _graph{}
        , _terrain{}
        , _run{}
        , _flags{}
        , _listEnemy{}
        , _listEvent{}
    {
        _tools.setPlaneNormal( float3{ 0.0f, 0.0f, 1.0f } ); // 2D(XY) 평면
    }

    MetroidvaniaGameModeComponent::~MetroidvaniaGameModeComponent() = default;

    MetroidvaniaGameState::MetroidvaniaGameState( MetroidvaniaAbilitySet&& abilities, MetroidvaniaMapState&& mapState, MetroidvaniaRespawnState&& deathRest, MetroidvaniaCharmLoadout&& loadout, MetroidvaniaCombatant&& player )
        : _abilities{ std::move( abilities ) }
        , _mapState{ std::move( mapState ) }
        , _deathRest{ std::move( deathRest ) }
        , _loadout{ std::move( loadout ) }
        , _player{ std::move( player ) }
    {
    }

    optional<MetroidvaniaGameState> MetroidvaniaGameState::make( const MetroidvaniaCatalog& catalog, const ItemCatalog& items, AreaGraph& graph, Wallet& wallet, const LootCatalog* pLoot )
    {
        // 하나라도 못 만들면 아무것도 돌려주지 않는다 — 까닭은 그 상태가 오류로 남겼다.
        optional<MetroidvaniaCombatant> player = MetroidvaniaCombatant::make( catalog );
        if ( player.has_value() == false )
            return nullopt;
        optional<MetroidvaniaRespawnState> deathRest = MetroidvaniaRespawnState::make( catalog, wallet, pLoot ); // 적이 표를 적었는데 @p pLoot 가 없거나 표가 없으면 여기서 멈춘다
        if ( deathRest.has_value() == false )
            return nullopt;
        optional<MetroidvaniaCharmLoadout> loadout = MetroidvaniaCharmLoadout::make( catalog, items );
        if ( loadout.has_value() == false )
            return nullopt;
        return optional<MetroidvaniaGameState>{
            MetroidvaniaGameState{ MetroidvaniaAbilitySet{ catalog }, MetroidvaniaMapState{ catalog, graph }, std::move( *deathRest ), std::move( *loadout ), std::move( *player ) }
        };
    }

    void MetroidvaniaGameState::serializeState( StateIO& io )
    {
        // 능력은 싣지 않는다 — 플래그가 정본이고 읽은 뒤 `restoreFromFlags` 로 되살린다(디렉터 `serializeGameState`).
        io.value( _mapState );
        if ( io.isOk() == false )
            return;
        io.value( _deathRest );
        if ( io.isOk() == false )
            return;
        io.value( _loadout );
        if ( io.isOk() == false )
            return;
        io.value( _player );
    }

    bool MetroidvaniaGameModeComponent::validatePlacement() const
    {
        if ( _goalFlag.isValid() == false )
        {
            SW_LOG_ERROR_ID( "Metroidvania.GoalFlagMissing", "Metroidvania game mode: the goal flag is empty - the game does not open" );
            return false;
        }
        bool bAllFound = true;
        for ( const MetroidvaniaEnemyPlacement& enemy : _listEnemyPlacement )
        {
            if ( _pCatalog->findEnemy( enemy._enemyID.key() ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "Metroidvania.UnknownEnemy", "Metroidvania game mode: enemy '%#' is not in the catalog - the game does not open", enemy._enemyID.c_str() );
            bAllFound = false;
        }
        for ( const MetroidvaniaPickupPlacement& pickup : _listPickupPlacement )
        {
            if ( _pCatalog->findPickup( pickup._pickupID.key() ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "Metroidvania.UnknownPickup", "Metroidvania game mode: pickup '%#' is not in the catalog - the game does not open", pickup._pickupID.c_str() );
            bAllFound = false;
        }
        for ( const MetroidvaniaSitePlacement& site : _listSitePlacement )
        {
            if ( _pCatalog->findSite( site._siteID.key() ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "Metroidvania.UnknownSite", "Metroidvania game mode: site '%#' is not in the catalog - the game does not open", site._siteID.c_str() );
            bAllFound = false;
        }
        for ( const MetroidvaniaSiteDef& site : _pCatalog->getSites() )
        {
            if ( site._rush.empty() || _pCatalog->findRush( site._rush ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "Metroidvania.UnknownRush", "Metroidvania game mode: site '%#' names a rush '%#' that is not in the catalog - the game does not open", site._id.c_str(), site._rush.c_str() );
            bAllFound = false;
        }
        for ( const MetroidvaniaRushDef& rush : _pCatalog->getRushDefs() )
        {
            for ( const MetroidvaniaRushRound& round : rush._listRound )
            {
                if ( _pCatalog->findEnemy( round._enemy ) != nullptr )
                    continue;
                SW_LOG_ERROR_ID( "Metroidvania.UnknownRushEnemy", "Metroidvania game mode: rush '%#' names an enemy '%#' that is not in the catalog - the game does not open", rush._id.c_str(), round._enemy.c_str() );
                bAllFound = false;
            }
        }
        return bAllFound;
    }

    bool MetroidvaniaGameModeComponent::populateTerrain()
    {
        string text = StringUtil::join( _listTerrainRow, "\n" );
        text += '\n'; // 줄마다 줄바꿈으로 끝난다
        if ( _listTerrainRow.empty() || _terrain.loadFromDetachedText( text, MetroidvaniaGameModeComponentInternal::kTileSize, float2{ 0.0f, 0.0f } ) == false )
        {
            SW_LOG_ERROR_ID( "Metroidvania.TerrainUnreadable", "Metroidvania game mode: the scene has no readable terrain rows - the game does not open" );
            return false;
        }
        return true;
    }

    bool MetroidvaniaGameModeComponent::populateEnemies( vector<MetroidvaniaEnemy>& outListEnemy ) const
    {
        outListEnemy.clear();
        for ( size_t index = 0; index < _listEnemyPlacement.size(); ++index )
        {
            fixed_string<constant::buffer::kMax32> spawnID;
            formatstring( spawnID, "enemy%#", index );
            const MetroidvaniaEnemyPlacement& placement = _listEnemyPlacement[index];
            optional<MetroidvaniaEnemy>       enemy     = makeEnemy( hashed_string( spawnID.view() ), placement._enemyID.key(), placement._position );
            if ( enemy.has_value() == false )
                return false;
            outListEnemy.push_back( std::move( *enemy ) );
        }
        return true;
    }

    void MetroidvaniaGameModeComponent::respawnEnemies()
    {
        vector<MetroidvaniaEnemy> listFresh;
        (void)populateEnemies( listFresh ); // 카탈로그 규칙은 판을 열 때 받아들여졌다
        // 처치 기록이 남는 적(보스)은 주검이 그대로다. 타격 상태까지 새로 세우면 갈무리한 부위가 돌아와 쉴 때마다 다시 갈무리한다.
        const MetroidvaniaRespawnState& deathRest = requireRun()._deathRest;
        for ( MetroidvaniaEnemy& fresh : listFresh )
        {
            if ( deathRest.isSpawnAlive( fresh._spawnID ) )
                continue;
            const MetroidvaniaEnemy* const pOld = VectorUtil::findBy<&MetroidvaniaEnemy::_spawnID>( _listEnemy, fresh._spawnID );
            if ( pOld == nullptr )
                continue;
            fresh._strike   = pOld->_strike;
            fresh._position = pOld->_position; // 걷다가 쓰러진 자리에 주검이 남는다
        }
        _listEnemy = std::move( listFresh );
    }

    optional<MetroidvaniaEnemy> MetroidvaniaGameModeComponent::makeEnemy( const hashed_string& spawnID, const hashed_string& enemyID, const float2& position ) const
    {
        optional<MetroidvaniaCombatant> duelist = MetroidvaniaCombatant::make( *_pCatalog );
        if ( duelist.has_value() == false )
            return nullopt;
        MetroidvaniaEnemy enemy{ std::move( *duelist ) };
        enemy._spawnID                  = spawnID;
        enemy._enemyID                  = enemyID;
        enemy._position                 = position;
        const MetroidvaniaEnemyDef& def = *_pCatalog->findEnemy( enemy._enemyID ); // 있는지는 `validatePlacement` 가 보았다
        enemy._bBoss                    = def._bBoss ? SW_TRUE : SW_FALSE;
        enemy._duelist.getDefense().setModifiers( 1.0f, def._guardCostScale );
        enemy._strike.reset( def._strike );
        if ( enemy._bBoss == SW_TRUE )
            enemy._duelist.setDamageTakenScale( _bossDamageTakenScale );
        if ( def._pattern.empty() == false )
        {
            const AIPatternDef* const pPattern = _pCatalog->findPattern( def._pattern );
            enemy._brain.emplace( _pCatalog->getPatternCatalog() );
            if ( pPattern == nullptr || enemy._brain->initialize( *pPattern, static_cast<int32>( enemy._facing ) ) == false )
            {
                SW_LOG_ERROR_ID( "Metroidvania.UnknownPattern", "메트로배니아 디렉터: 적 '%#' 의 패턴 '%#' 이 카탈로그에 없거나 시작 상태가 없습니다", enemyID.c_str(), def._pattern.c_str() );
                return nullopt;
            }
        }
        return optional<MetroidvaniaEnemy>{ std::move( enemy ) };
    }

    bool MetroidvaniaGameModeComponent::needsLootCatalog() const
    {
        for ( const MetroidvaniaEnemyDef& enemy : _pCatalog->getEnemies() )
        {
            if ( enemy._lootTable.empty() == false )
                return true;
            for ( const BodyPartDef& part : enemy._strike._listPart )
            {
                if ( part._carveTable.empty() == false )
                    return true;
            }
        }
        return false;
    }

    bool MetroidvaniaGameModeComponent::startGame()
    {
        _run.reset(); // 다시 여는 판이 앞 판의 상태를 쥐지 않게 먼저 비운다. 열지 못하면 열리지 않은 채로 남는다
        _pLootCatalog.reset();
        const bool bCatalogsBound = acquireBoundCatalog( _pCatalog ) && acquireBoundCatalog( _pItemCatalog );
        if ( bCatalogsBound == false || acquireRequired( _areaDataPath, _pAreas ) == false )
            return false;
        if ( needsLootCatalog() && acquireRequired( _lootDataPath, _pLootCatalog ) == false )
            return false;
        const bool bWorldBuilt = validatePlacement() && populateTerrain() && populateEnemies( _listEnemy );
        if ( bWorldBuilt == false )
            return false;
        _graph = *_pAreas;
        _graph.resetState();
        _flags.clear();
        optional<MetroidvaniaGameState> run = MetroidvaniaGameState::make( *_pCatalog, *_pItemCatalog, _graph, _wallet, _pLootCatalog.get() );
        if ( run.has_value() == false )
            return false;
        _run.emplace( std::move( *run ) );
        _motor = PlatformerMotor2D{};
        _run->_abilities.applyToMotor( _motor );
        _motor.setPosition( _startPosition );
        _random = DeterministicRandom32( _seed );
        _hitStop.clear();
        _parryCount      = 0;
        _blockCount      = 0;
        _guardBreakCount = 0;
        _counterCount    = 0;
        _executionCount  = 0;
        _carveCount      = 0;
        _heavyCharge.clear();
        _bChargingHeavy    = SW_FALSE;
        _chargedSwingCount = 0;
        _deathCount        = 0;
        _soul              = 0;
        _focusedDuration   = Duration::zero();
        _focusCount        = 0;
        _pogoCount         = 0;
        _crest             = 0;
        _charmCursor       = 0;
        _toolHitCount      = 0;
        _quest             = hashed_string{};
        _questKills        = 0;
        _listQuestDone.clear();
        _rush           = hashed_string{};
        _bRushRoundWon  = SW_FALSE;
        _rushRound      = 0;
        _rushClearCount = 0;
        _tools.clear();
        _inkCount    = 0;
        _inkPosition = float2{ 0.0f, 0.0f };
        _thought.clear();
        _thoughtShow.clear();
        _thoughtCount = 0;
        refillTool();
        stepMarkers();
        return true;
    }

    void MetroidvaniaGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "Metroidvania.Started", "[Metroidvania] %# rooms, %# enemies, %# pickups - the player input arrives as commands", _graph.getAreas().size(), _listEnemy.size(), _listPickupPlacement.size() );
    }

    bool MetroidvaniaGameModeComponent::submitPlayerInput( const MetroidvaniaPlayerCommand& command )
    {
        if ( isAcceptingInput() == false )
            return false;
        const MetroidvaniaPlayerCommand queued = _command;
        _command                               = command;
        _command.mergeQueuedPresses( queued );
        return true;
    }

    bool MetroidvaniaGameModeComponent::tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        return tryMakeCameraFocus( toAbsolute( _motor.getPosition() )._value, outFocusObject, outFocusPosition );
    }

    optional<float32> MetroidvaniaGameModeComponent::findNearestEnemyHealth() const
    {
        NearestTracker<float32, NearestTie::First> nearest;
        for ( size_t index = 0; _run.has_value() && index < _listEnemy.size(); ++index )
        {
            if ( isEnemyAlive( index ) )
                nearest.offer( float2::getDistanceSquared( _listEnemy[index]._position, _motor.getPosition() ), _listEnemy[index]._duelist.getHealthStateMachine().getHealth() );
        }
        return nearest.getBest();
    }

    optional<int32> MetroidvaniaGameModeComponent::findNearestEnemyPhase() const
    {
        NearestTracker<int32, NearestTie::First> nearest;
        for ( size_t index = 0; _run.has_value() && index < _listEnemy.size(); ++index )
        {
            if ( _listEnemy[index]._brain.has_value() && isEnemyAlive( index ) )
                nearest.offer( float2::getDistanceSquared( _listEnemy[index]._position, _motor.getPosition() ), _listEnemy[index]._brain->getPhaseCount() );
        }
        return nearest.getBest();
    }

    optional<int32> MetroidvaniaGameModeComponent::findDeathsLeft() const
    {
        const int32 limit = _run.has_value() ? _pCatalog->getRules()._deathLimit : 0;
        return limit > 0 ? optional<int32>{ MathUtil::max( 0, limit - _deathCount ) } : nullopt;
    }

    bool MetroidvaniaGameModeComponent::devPlace( float32 x, float32 y )
    {
        if ( isAcceptingInput() == false || _phase != MetroidvaniaPhase::Explore )
            return false;
        _motor.setPosition( float2{ x, y } );
        _motor.setVelocity( float2{ 0.0f, 0.0f } );
        return true;
    }

    bool MetroidvaniaGameModeComponent::devHurt( float32 damage )
    {
        const bool bInExplore = isAcceptingInput() && _phase == MetroidvaniaPhase::Explore;
        if ( bInExplore == false || damage <= 0.0f )
            return false;
        (void)requireRun()._player.getHealthStateMachine().applyDamage( damage, 0.0f );
        return true;
    }

    optional<int32> MetroidvaniaGameModeComponent::findSiteInReach() const
    {
        for ( size_t index = 0; index < _listSitePlacement.size(); ++index )
        {
            if ( float2::getDistanceSquared( _listSitePlacement[index]._position, _motor.getPosition() ) <= _markerReach * _markerReach )
                return static_cast<int32>( index );
        }
        return nullopt;
    }

    float2 MetroidvaniaGameModeComponent::findSitePosition( const hashed_string& siteID ) const
    {
        const MetroidvaniaSitePlacement* pSite = VectorUtil::findIf( _listSitePlacement, [&siteID]( const MetroidvaniaSitePlacement& site )
        { return site._siteID.key() == siteID; } );
        return pSite != nullptr ? pSite->_position : _startPosition; // 쉰 적이 없으면 시작 자리다
    }

    void MetroidvaniaGameModeComponent::stepMovement( StepSeconds step )
    {
        PlatformerInput input;
        input._move                = _command._move;
        input._bJumpHeld           = _command._bJumpHeld;
        input._bJumpPressed        = _command._bJumpPressed;
        input._bDashPressed        = _command._bDashPressed;
        MetroidvaniaGameState& run = requireRun();
        input                      = run._abilities.filterInput( input );
        if ( _focusedDuration > Duration::zero() )
        {
            input = PlatformerInput{}; // 집중하는 동안은 서 있는다
            if ( _motor.isGrounded() == false )
                _motor.setVelocity( float2{ 0.0f, 0.0f } ); // 공중 집중은 떠 있는다
        }
        if ( run._player.canDodge() == false )
            input._bDashPressed = SW_FALSE; // 스태미나가 모자라면 대시하지 못한다
        _motor.update( _terrain, input, step );
        // 몸이 대시를 거절하면(쿨다운 · 대시 중 · 공중 대시 0) 스태미나를 쓰지 않는다.
        if ( _motor.hasEvent( PlatformerEvent::kDashed ) )
            (void)run._player.tryDodge();
    }

    void MetroidvaniaGameModeComponent::hitEnemy( MetroidvaniaEnemy& enemy, const MetroidvaniaSwing& strength )
    {
        MetroidvaniaGameState& run = requireRun();
        StatBlock              stats;
        run._loadout.mergeStats( stats );
        const StrikeRules&          rules       = _pCatalog->findEnemy( enemy._enemyID )->_strike;
        const MetroidvaniaCrestDef* pCrest      = findCurrentCrest();
        const float32               damageScale = strength._damageScale * run._loadout.computeSynergyDamageScale() * ( pCrest != nullptr ? pCrest->_damageScale : 1.0f );
        HealthStateMachine&         health      = enemy._duelist.getHealthStateMachine();
        if ( enemy._strike.tryExecute( rules, health, nullopt ) )
        {
            ++_executionCount;
            (void)_hitStop.request( HitStopClock::computeFrames( rules._hitstop, _timer.getStep().count() ) );
            getSoundQueue().queueEvent( _enemyHitSound );
            splashInk( enemy._position );
            if ( health.isAlive() == false )
                settleKill( enemy );
            return;
        }

        const float2 offset = _motor.getPosition() - enemy._position;
        StrikeAttack attack;
        attack._damage      = run._player.applyRiposteMultiplier( _playerDamage + stats.getValue( hashed_string( MetroidvaniaGameModeComponentInternal::kDamageStat ) ), enemy._duelist ) * damageScale;
        attack._poiseDamage = _playerPoiseDamage * strength._poiseScale;
        attack._bHeavy      = strength._bHeavy;
        attack._kind        = StrikeKind::Slash;
        attack._bBack       = offset._x * enemy._facing < 0.0f ? SW_TRUE : SW_FALSE;
        attack._zone        = offset._y > MetroidvaniaGameModeComponentInternal::kHighZoneHeight ? HitZone::High : ( attack._bBack == SW_TRUE ? HitZone::Back : HitZone::Front );
        attack._bCounter    = enemy._startup.isActive() && StrikeState::isCounter( rules, enemy._startup.getRemaining(), attack._bBack == SW_FALSE ) ? SW_TRUE : SW_FALSE;

        const StrikeResult          strike = enemy._strike.plan( rules, health, attack );
        const MetroidvaniaHitResult hit    = enemy._duelist.receiveAttack( strike._damage, strike._poiseDamage, constant::invalid_index::kInt32, attack._bBack == SW_TRUE ? -1.0f : 1.0f );
        // 가드가 깨진 적은 피해를 다 받는다 — 큐의 히트스톱 · 흔들림은 두고 소리는 적 피격음이다(큐 소리는 플레이어 몫이다).
        const DefenseKind kind = hit._defense._kind;
        if ( kind == DefenseKind::Hit )
            getSoundQueue().queueEvent( _enemyHitSound );
        else
            presentDefense( kind, enemy._position, kind == DefenseKind::GuardBroken ? &_enemyHitSound : nullptr );

        const StrikePartEvent event      = enemy._strike.record( rules, strike, attack, hit._healthDamage );
        const bool            bCountered = attack._bCounter == SW_TRUE && hit._healthDamage > 0.0f;
        if ( bCountered )
        {
            ++_counterCount;
            enemy._startup.clear();
            enemy._cooldown.start( _enemyInterval );
        }
        if ( bCountered || event._bSevered == SW_TRUE )
            (void)_hitStop.request( HitStopClock::computeFrames( rules._hitstop, _timer.getStep().count() ) );
        if ( hit._healthDamage > 0.0f )
        {
            _soul = MetroidvaniaSoulRule::gain( _soul, _pCatalog->getRules()._soulPerHit, _pCatalog->getRules()._soulMax );
            splashInk( enemy._position );
            notifyPatternHit( enemy );
        }
        if ( health.isAlive() == false )
            settleKill( enemy );
    }

    void MetroidvaniaGameModeComponent::notifyPatternHit( MetroidvaniaEnemy& enemy )
    {
        if ( enemy._brain.has_value() && enemy._brain->notifyHit() )
            enemy._startup.clear();
    }

    void MetroidvaniaGameModeComponent::settleKill( const MetroidvaniaEnemy& enemy )
    {
        if ( enemy._bRush == SW_TRUE )
        {
            _bRushRoundWon = SW_TRUE; // 도전 상대는 처치 기록 · 통화 · 의뢰 · 플래그가 없다
            return;
        }
        MetroidvaniaGameState& run = requireRun();
        ItemStackList          drops;
        (void)run._deathRest.recordKill( enemy._spawnID, enemy._enemyID, _flags, _random, drops );
        const MetroidvaniaQuestDef* pQuest = _pCatalog->findQuest( _quest );
        if ( pQuest != nullptr && pQuest->_enemy == enemy._enemyID )
            ++_questKills;
        for ( const ItemStack& stack : drops.getItems() )
        {
            (void)grantCharm( stack._itemID ); // 부적이 아닌 전리품은 이 키트가 쓰지 않는다
        }
    }

    bool MetroidvaniaGameModeComponent::carveNearby()
    {
        MetroidvaniaGameState& run = requireRun();
        for ( MetroidvaniaEnemy& enemy : _listEnemy )
        {
            if ( enemy._bRush == SW_TRUE || float2::getDistanceSquared( enemy._position, _motor.getPosition() ) > _markerReach * _markerReach )
                continue;
            const StrikeRules&    rules = _pCatalog->findEnemy( enemy._enemyID )->_strike;
            const bool            bDead = run._deathRest.isSpawnAlive( enemy._spawnID ) == false;
            const optional<int32> part  = enemy._strike.findCarvePart( rules, bDead );
            if ( part.has_value() == false || _pLootCatalog.get() == nullptr )
                continue;
            ItemStackList drops;
            if ( _pLootCatalog->roll( rules._listPart[static_cast<size_t>( *part )]._carveTable, _random, drops, _wallet ) == false ) // 표 이름이 틀리면 false 다
                continue;
            enemy._strike.consumeCarve( *part );
            for ( const ItemStack& stack : drops.getItems() )
            {
                (void)grantCharm( stack._itemID );
            }
            ++_carveCount;
            getSoundQueue().queueEvent( _pickupSound );
            return true;
        }
        return false;
    }

    bool MetroidvaniaGameModeComponent::grantCharm( const hashed_string& itemID )
    {
        MetroidvaniaGameState& run = requireRun();
        if ( run._loadout.grantCharm( itemID ) == false )
            return false;
        (void)run._loadout.equip( itemID ); // 슬롯이 모자라면 가방에 남는다
        return true;
    }

    void MetroidvaniaGameModeComponent::stepCharms()
    {
        const optional<int32> found = findSiteInReach();
        if ( found.has_value() == false )
            return;
        const MetroidvaniaSiteDef* const pSite = _pCatalog->findSite( _listSitePlacement[static_cast<size_t>( *found )]._siteID.key() );
        if ( pSite != nullptr && pSite->_bRest )
        {
            MetroidvaniaCharmLoadout&    loadout   = requireRun()._loadout;
            const vector<hashed_string>& listOwned = loadout.getOwned();
            if ( listOwned.empty() )
                return;
            if ( _command._bCharmNextPressed == SW_TRUE )
                _charmCursor = static_cast<int32>( ( static_cast<size_t>( _charmCursor ) + 1 ) % listOwned.size() );
            if ( _command._bCharmPressed == SW_TRUE )
                (void)loadout.toggle( listOwned[static_cast<size_t>( _charmCursor ) % listOwned.size()] );
        }
    }

    hashed_string MetroidvaniaGameModeComponent::findCursorCharm() const
    {
        if ( _run.has_value() == false || _run->_loadout.getOwned().empty() )
            return hashed_string{};
        const vector<hashed_string>& listOwned = _run->_loadout.getOwned();
        return listOwned[static_cast<size_t>( _charmCursor ) % listOwned.size()];
    }

    void MetroidvaniaGameModeComponent::swing( const MetroidvaniaSwing& strength )
    {
        const float2  position = _motor.getPosition();
        const float32 facing   = static_cast<float32>( _motor.getFacing() );
        // 공중에서 아래를 누르고 치면 아래 베기다: 발밑의 적을 치고 닿으면 튀어 오른다.
        const bool                  bDownSlash = _command._move._y < -0.5f && _motor.isGrounded() == false;
        bool                        bBounced   = false;
        const MetroidvaniaCrestDef* pCrest     = findCurrentCrest();
        const float32               reach      = _playerReach * ( pCrest != nullptr ? pCrest->_reachScale : 1.0f );
        for ( MetroidvaniaEnemy& enemy : _listEnemy )
        {
            const float2 offset  = enemy._position - position;
            const bool   bInArc  = bDownSlash ? offset._y < 0.0f : offset._x * facing >= 0.0f;
            const bool   bTarget = isFighting( enemy ) && bInArc;
            if ( bTarget && offset.getLengthSquared() <= reach * reach )
            {
                hitEnemy( enemy, strength );
                bBounced = bDownSlash;
            }
        }
        if ( bBounced )
        {
            ++_pogoCount;
            _motor.setVelocity( float2{ _motor.getVelocity()._x, _pCatalog->getRules()._pogoSpeed } );
        }
    }

    void MetroidvaniaGameModeComponent::startAttackCooldown()
    {
        const MetroidvaniaCrestDef* pCrest = findCurrentCrest();
        _attackCooldown.start( _playerAttackInterval.scaledBy( pCrest != nullptr ? pCrest->_intervalScale : 1.0f ) );
    }

    void MetroidvaniaGameModeComponent::stepPlayerCombat( StepSeconds step )
    {
        MetroidvaniaGameState& run = requireRun();
        // 넘겨 낀 부적의 대가(아니면 1) x 난이도
        run._player.setDamageTakenScale( run._loadout.computeDamageTakenScale() * ContentRulesComponent::computeDifficultyScale( getOwner().getManager(), _listDifficultyScale ) );
        run._player.setGuarding( _command._bGuardHeld == SW_TRUE );
        if ( _command._bParryPressed == SW_TRUE )
            run._player.pressGuard();
        run._player.update( step );
        (void)_attackCooldown.update( step ); // 끝났는지는 아래 isActive 로 본다
        const bool bWantsLight = _command._bAttackPressed == SW_TRUE && _bChargingHeavy == SW_FALSE;
        const bool bCanSwing   = bWantsLight && _attackCooldown.isActive() == false && run._player.tryAttack();
        if ( bCanSwing )
        {
            startAttackCooldown();
            getSoundQueue().queueEvent( _swingSound );
            swing( MetroidvaniaSwing{} );
        }
        stepHeavyAttack( step );
        if ( _command._bFlaskPressed == SW_TRUE )
            (void)run._deathRest.drinkFlask( run._player.getHealthStateMachine() ); // 충전이 없으면 할 일이 없다
        const MetroidvaniaRules&    rules     = _pCatalog->getRules();
        const MetroidvaniaCrestDef* pCrest    = findCurrentCrest();
        const bool                  bCanStand = _motor.isGrounded() || ( pCrest != nullptr && pCrest->_bAirFocus );
        const bool                  bFocusing = _command._bFocusHeld == SW_TRUE && bCanStand && _command._bAttackPressed == SW_FALSE;
        if ( MetroidvaniaSoulRule::advanceFocus( _soul, _focusedDuration, bFocusing, Duration::fromSeconds( step.count() ), rules._focusCost, rules._focusTime ) )
        {
            ++_focusCount;
            (void)run._player.getHealthStateMachine().heal( rules._focusHeal ); // 가득 차 있으면 영혼만 쓴다(할로우 나이트)
        }
    }

    void MetroidvaniaGameModeComponent::stepHeavyAttack( StepSeconds step )
    {
        (void)_heavyCharge.update( step ); // 다 모았는지는 아래 isActive 로 본다
        if ( _command._bHeavyHeld == SW_TRUE )
        {
            const bool bCanStart = _bChargingHeavy == SW_FALSE && _attackCooldown.isActive() == false;
            if ( bCanStart )
            {
                _bChargingHeavy = SW_TRUE;
                _heavyCharge.start( _heavyChargeDuration );
            }
            return;
        }
        if ( _bChargingHeavy == SW_FALSE )
            return;
        _bChargingHeavy    = SW_FALSE;
        const bool bFull   = _heavyCharge.isActive() == false;
        const bool bCanHit = requireRun()._player.tryHeavyAttack();
        if ( bCanHit == false )
            return;
        MetroidvaniaSwing strength;
        strength._damageScale = _heavyDamageScale * ( bFull ? _fullChargeScale : 1.0f );
        strength._poiseScale  = _heavyPoiseScale * ( bFull ? _fullChargeScale : 1.0f );
        strength._bHeavy      = SW_TRUE;
        _chargedSwingCount += bFull ? 1 : 0;
        startAttackCooldown();
        getSoundQueue().queueEvent( _swingSound );
        swing( strength );
    }

    void MetroidvaniaGameModeComponent::walkEnemy( MetroidvaniaEnemy& enemy, float32 delta ) const
    {
        if ( delta == 0.0f )
            return;
        // shortcut: 적은 칸 하나만 앞을 본다. 한 걸음에 한 칸 넘게 가거나 경사 · 계단을 오르는 적이 필요하면 `PlatformerMotor2D` 를 준다.
        const float32      nextX  = enemy._position._x + delta;
        const float32      frontX = nextX + ( delta > 0.0f ? MetroidvaniaGameModeComponentInternal::kEnemyRadius : -MetroidvaniaGameModeComponentInternal::kEnemyRadius );
        const int32        tileX  = _terrain.computeTileX( frontX );
        const int32        tileY  = _terrain.computeTileY( enemy._position._y );
        const PlatformTile front  = _terrain.getTile( tileX, tileY );
        const PlatformTile floor  = _terrain.getTile( tileX, tileY - 1 );
        const bool         bOpen  = front != PlatformTile::Solid && front != PlatformTile::Hazard;
        const bool         bFloor = floor == PlatformTile::Solid || floor == PlatformTile::OneWay;
        if ( bOpen && bFloor )
            enemy._position._x = nextX;
    }

    bool MetroidvaniaGameModeComponent::stepPattern( MetroidvaniaEnemy& enemy, StepSeconds step )
    {
        AIPatternBrain&           brain  = *enemy._brain;
        const HealthStateMachine& health = enemy._duelist.getHealthStateMachine();
        const float2              offset = _motor.getPosition() - enemy._position;
        (void)brain.enterPhase( health.getHealth() / health.getSettings()._maxHealth );
        brain.setFacing( offset._x >= 0.0f ? 1 : -1 );
        const AIPatternAction action = brain.advanceFrame( offset.getLength() );
        if ( action._moveX != 0.0f )
        {
            enemy._facing = static_cast<float32>( brain.getFacing() );
            float32 delta = action._moveX * _pCatalog->findEnemy( enemy._enemyID )->_moveSpeed * step.count();
            if ( delta * offset._x > 0.0f ) // 다가갈 때는 플레이어를 지나치지 않는다(머리 위의 플레이어 밑에서 떨지 않게)
                delta = MathUtil::clamp( delta, -MathUtil::abs( offset._x ), MathUtil::abs( offset._x ) );
            walkEnemy( enemy, delta );
        }
        return action._bAttack == SW_TRUE && action._bStateChanged == SW_TRUE;
    }

    void MetroidvaniaGameModeComponent::stepEnemies( StepSeconds step )
    {
        MetroidvaniaGameState& run = requireRun();
        for ( MetroidvaniaEnemy& enemy : _listEnemy )
        {
            if ( isFighting( enemy ) == false )
                continue;
            enemy._duelist.update( step );
            enemy._duelist.getHealthStateMachine().discardEvents();
            (void)enemy._cooldown.update( step ); // 끝났는지는 아래 isActive 로 본다
            (void)enemy._stagger.update( step );
            const bool bStaggered = enemy._duelist.getHealthStateMachine().isPoiseBroken() || enemy._stagger.isActive();
            const bool bGuards    = _pCatalog->findEnemy( enemy._enemyID )->_bGuard && enemy._startup.isActive() == false && bStaggered == false;
            enemy._duelist.setGuarding( bGuards );
            const bool bInReach = float2::getDistanceSquared( enemy._position, _motor.getPosition() ) <= _enemyReach * _enemyReach;
            if ( bStaggered )
            {
                enemy._startup.clear(); // 무너지거나 패리당한 적의 준비 동작은 끊긴다
                continue;
            }
            // 준비 동작 중에는 패턴도 멈춘다. 패턴 적의 간격은 패턴 상태의 프레임이 정하므로 쿨다운을 보지 않는다.
            bool bStartsAttack = false;
            if ( enemy._startup.isActive() == false )
                bStartsAttack = enemy._brain.has_value() ? stepPattern( enemy, step ) : ( bInReach && enemy._cooldown.isActive() == false );
            if ( enemy._startup.update( step ) )
            {
                enemy._cooldown.start( _enemyInterval );
                if ( bInReach == false )
                    continue;
                const float32               facing    = static_cast<float32>( _motor.getFacing() );
                const float32               facingDot = ( enemy._position._x - _motor.getPosition()._x ) * facing >= 0.0f ? 1.0f : -1.0f;
                const MetroidvaniaHitResult hit =
                    run._player.receiveAttack( enemy._bBoss == SW_TRUE ? _bossDamage : _enemyDamage, 0.0f, constant::invalid_index::kInt32, facingDot );
                const DefenseKind kind = hit._defense._kind;
                presentDefense( kind, _motor.getPosition(), nullptr );
                if ( hit._healthDamage > 0.0f )
                    _focusedDuration = Duration::zero(); // 맞으면 집중이 끊긴다
                if ( kind == DefenseKind::Parried )
                {
                    ++_parryCount;
                    enemy._stagger.start( _pCatalog->getRules()._defense._parryStagger );
                }
                else if ( kind == DefenseKind::Blocked || kind == DefenseKind::JustBlocked )
                {
                    ++_blockCount;
                }
                else if ( kind == DefenseKind::GuardBroken )
                {
                    ++_guardBreakCount;
                }
            }
            else if ( bStartsAttack )
            {
                enemy._facing = _motor.getPosition()._x >= enemy._position._x ? 1.0f : -1.0f;
                enemy._startup.start( _enemyStartup );
            }
        }
    }

    void MetroidvaniaGameModeComponent::presentDefense( DefenseKind kind, const float2& position, const hashed_string* pSoundOverride )
    {
        const DefenseRules&        rules = _pCatalog->getRules()._defense;
        const DefenseCueDef* const pCue  = rules.findCue( kind );
        if ( pCue == nullptr )
            return;
        getSoundQueue().queueEvent( pSoundOverride != nullptr ? *pSoundOverride : pCue->_sound );
        (void)_hitStop.request( HitStopClock::computeFrames( pCue->_hitstop, _timer.getStep().count() ) );
        const GameObjectManager* const pManager = getOwner().getManager();
        if ( pManager != nullptr )
            rules.presentCue( kind, *pManager, toAbsolute( position )._value );
    }

    optional<float32> MetroidvaniaGameModeComponent::findEnemyStartup() const
    {
        optional<float32> shortest;
        for ( size_t index = 0; _run.has_value() && index < _listEnemy.size(); ++index )
        {
            const Countdown& startup    = _listEnemy[index]._startup;
            const bool       bWindingUp = isEnemyAlive( index ) && startup.isActive();
            const bool       bShorter   = shortest.has_value() == false || startup.getRemaining() < *shortest;
            if ( bWindingUp && bShorter )
                shortest = startup.getRemaining();
        }
        return shortest;
    }

    void MetroidvaniaGameModeComponent::collectPickup( const hashed_string& pickupID )
    {
        MetroidvaniaGameState&             run     = requireRun();
        const MetroidvaniaPickupDef* const pPickup = run._mapState.collectPickup( pickupID );
        if ( pPickup == nullptr )
            return;
        if ( pPickup->_ability.empty() == false && run._abilities.grantAbility( pPickup->_ability, _flags ) )
            run._abilities.applyToMotor( _motor );
        if ( pPickup->_charm.empty() == false )
            (void)grantCharm( pPickup->_charm.key() );
        run._loadout.addNotches( pPickup->_notches );
        for ( int32 count = 0; count < pPickup->_flaskChargeUpgrades; ++count )
        {
            if ( run._deathRest.upgradeFlaskCharges() == false )
                break; // 상한이다
        }
        for ( int32 count = 0; count < pPickup->_flaskPotencyUpgrades; ++count )
        {
            run._deathRest.upgradeFlaskPotency();
        }
        getSoundQueue().queueEvent( _pickupSound );
        SW_LOG_INFO_ID( "Metroidvania.Pickup", "[Metroidvania] picked up '%#' - %# abilities, completion %# percent", pPickup->_id.c_str(), getAbilityCount(), run._mapState.computeCompletionPercent() );
    }

    void MetroidvaniaGameModeComponent::stepMarkers()
    {
        MetroidvaniaGameState& run      = requireRun();
        const float2           position = _motor.getPosition();
        const AreaDef* const   pArea    = _graph.findAreaAt( position );
        if ( pArea != nullptr && pArea->_id != _area )
        {
            _area = pArea->_id;
            if ( run._mapState.enterArea( _area ) )
                SW_LOG_INFO_ID( "Metroidvania.AreaEntered", "[Metroidvania] room '%#' explored for the first time", _area.c_str() );
        }
        for ( const MetroidvaniaPickupPlacement& pickup : _listPickupPlacement )
        {
            if ( float2::getDistanceSquared( pickup._position, position ) <= _markerReach * _markerReach )
                collectPickup( pickup._pickupID.key() );
        }
        (void)run._deathRest.tryRecoverCorpse( _area, position ); // 시체 곁이 아니면 할 일이 없다(되찾음은 알림으로 읽는다)
    }

    void MetroidvaniaGameModeComponent::restAt( const MetroidvaniaSiteDef& site )
    {
        MetroidvaniaGameState& run = requireRun();
        if ( run._deathRest.rest( site._id, run._player.getHealthStateMachine() ) == false )
            return;
        refillTool();
        _tools.clear();
        _rush          = hashed_string{}; // 쉬면 도전은 끝난다
        _bRushRoundWon = SW_FALSE;
        _rushRound     = 0;
        // 쉬면 보스가 아닌 적이 다시 나온다 — 전투원도 처음 상태로 세운다(보스의 처치 기록과 주검은 남는다).
        respawnEnemies();
        run._mapState.recordVisitedAreas();
        const AreaDef* const pArea = _graph.findArea( site._area );
        if ( pArea == nullptr )
            return;
        if ( run._mapState.buyRegionMap( pArea->_region, _wallet, _pCatalog->getRules()._currency ) == MetroidvaniaMapPurchase::Bought )
            SW_LOG_INFO_ID( "Metroidvania.MapBought", "[Metroidvania] bought the map of '%#'", pArea->_region.c_str() );
    }

    void MetroidvaniaGameModeComponent::interactWithSite()
    {
        const optional<int32> found = findSiteInReach();
        if ( found.has_value() == false )
            return;
        const hashed_string              siteID = _listSitePlacement[static_cast<size_t>( *found )]._siteID.key();
        const MetroidvaniaSiteDef* const pSite  = _pCatalog->findSite( siteID );
        if ( pSite == nullptr )
            return;
        MetroidvaniaGameState& run     = requireRun();
        const bool             bOpened = run._mapState.activateSite( siteID );
        if ( pSite->_quest.empty() == false )
        {
            useBoard( pSite->_quest );
            return;
        }
        if ( pSite->_rush.empty() == false )
        {
            if ( _rush.empty() )
            {
                _rush      = pSite->_rush;
                _rushRound = 0;
                for ( MetroidvaniaEnemy& enemy : _listEnemy )
                {
                    enemy._startup.clear(); // 빠지는 적의 준비 동작이 도전 뒤에 이어지지 않는다
                }
                startRushRound();
                SW_LOG_INFO_ID( "Metroidvania.RushStarted", "[Metroidvania] rush '%#' started", _rush.c_str() );
            }
            return;
        }
        if ( pSite->_bRest )
        {
            restAt( *pSite );
            return;
        }
        if ( bOpened || pSite->_bFastTravel == false )
            return; // 처음 쓰면 열기만 한다
        for ( size_t step = 1; step < _listSitePlacement.size(); ++step )
        {
            const MetroidvaniaSitePlacement& next = _listSitePlacement[( static_cast<size_t>( *found ) + step ) % _listSitePlacement.size()];
            if ( run._mapState.canFastTravel( siteID, next._siteID.key() ) == false )
                continue;
            _motor.setPosition( next._position );
            _motor.setVelocity( float2{ 0.0f, 0.0f } );
            getSoundQueue().queueEvent( _fastTravelSound );
            SW_LOG_INFO_ID( "Metroidvania.FastTravel", "[Metroidvania] travelled from '%#' to '%#'", siteID.c_str(), next._siteID.c_str() );
            return;
        }
    }

    const MetroidvaniaCrestDef* MetroidvaniaGameModeComponent::findCurrentCrest() const
    {
        return _pCatalog.get() != nullptr ? VectorUtil::findAt( _pCatalog->getCrests(), _crest ) : nullptr;
    }

    hashed_string MetroidvaniaGameModeComponent::findCompassRoom() const
    {
        if ( _run.has_value() == false || _run->_loadout.hasCompass() == false )
            return hashed_string{};
        const AreaDef* pArea = _graph.findArea( _area );
        return pArea != nullptr && _run->_mapState.hasRegionMap( pArea->_region ) ? _area : hashed_string{};
    }

    void MetroidvaniaGameModeComponent::refillTool()
    {
        const MetroidvaniaCrestDef* pCrest = findCurrentCrest();
        const MetroidvaniaToolDef*  pTool  = pCrest != nullptr ? _pCatalog->findTool( pCrest->_tool ) : nullptr;
        _toolAmmo                          = pTool != nullptr ? pTool->_ammo : 0;
    }

    void MetroidvaniaGameModeComponent::switchCrest()
    {
        const optional<int32> found = findSiteInReach();
        if ( found.has_value() == false || _pCatalog->getCrests().empty() )
            return;
        const MetroidvaniaSiteDef* const pSite = _pCatalog->findSite( _listSitePlacement[static_cast<size_t>( *found )]._siteID.key() );
        if ( pSite == nullptr || pSite->_bRest == false )
            return;
        _crest = static_cast<int32>( ( static_cast<size_t>( _crest ) + 1 ) % _pCatalog->getCrests().size() );
        refillTool();
    }

    void MetroidvaniaGameModeComponent::throwTool()
    {
        const MetroidvaniaCrestDef* pCrest = findCurrentCrest();
        const MetroidvaniaToolDef*  pTool  = pCrest != nullptr ? _pCatalog->findTool( pCrest->_tool ) : nullptr;
        if ( pTool == nullptr || _toolAmmo <= 0 )
            return;
        --_toolAmmo;
        getSoundQueue().queueEvent( _swingSound );
        ProjectileState shot;
        shot._defID            = pTool->_id;
        shot._position         = float3::fromPlanar( _motor.getPosition() );
        shot._previousPosition = shot._position;
        shot._velocity         = float3{ static_cast<float32>( _motor.getFacing() ) * pTool->_speed, 0.0f, 0.0f };
        shot._damage           = pTool->_damage;
        shot._gravity          = pTool->_gravity;
        shot._radius           = MetroidvaniaGameModeComponentInternal::kToolRadius;
        shot._range            = pTool->_bReturns ? pTool->_range * 2.0f : pTool->_range;
        shot._pierceLeft       = pTool->_bReturns ? MathUtil::kMaxInt32 : 0;
        shot._payload          = pTool->_bReturns ? 1u : 0u; // 1: 아직 돌아서지 않은 원반
        (void)_tools.spawn( shot );
    }

    void MetroidvaniaGameModeComponent::stepTools( StepSeconds step )
    {
        if ( _tools.getProjectiles().empty() )
            return;
        vector<MetroidvaniaToolTarget> listTarget;
        for ( size_t index = 0; index < _listEnemy.size(); ++index )
        {
            if ( isFighting( _listEnemy[index] ) )
                listTarget.push_back( MetroidvaniaToolTarget{ _listEnemy[index]._position, static_cast<int32>( index ) } );
        }
        const MetroidvaniaToolWorld world{ _terrain, listTarget };
        for ( const ProjectileEvent& event : _tools.step( step.count(), world ) )
        {
            if ( event._kind != ProjectileEvent::Kind::Hit || event._hit._kind != ProjectileHitKind::Target )
                continue;
            MetroidvaniaEnemy& enemy = _listEnemy[static_cast<size_t>( event._hit._other.toIndex() )];
            if ( isFighting( enemy ) == false )
                continue; // 같은 걸음의 앞 도구가 쓰러뜨렸다
            const float32               facingDot = enemy._facing * event._projectile._velocity._x <= 0.0f ? 1.0f : -1.0f;
            const MetroidvaniaHitResult hit       = enemy._duelist.receiveAttack( event._projectile._damage, 0.0f, constant::invalid_index::kInt32, facingDot );
            if ( hit._healthDamage <= 0.0f )
                continue;
            ++_toolHitCount;
            getSoundQueue().queueEvent( _enemyHitSound );
            splashInk( enemy._position );
            notifyPatternHit( enemy );
            if ( enemy._duelist.getHealthStateMachine().isAlive() == false )
                settleKill( enemy );
        }
        for ( ProjectileState& tool : _tools.getMutableProjectiles() )
        {
            const MetroidvaniaToolDef* pTool = _pCatalog->findTool( tool._defID );
            const bool                 bTurn = tool._payload == 1u && pTool != nullptr && tool._travelled >= pTool->_range;
            if ( bTurn == false )
                continue;
            tool._velocity._x = -tool._velocity._x;
            tool._payload     = 0u;
            tool.clearHits(); // 돌아오는 길에 같은 적을 다시 벤다
        }
    }

    void MetroidvaniaGameModeComponent::splashInk( const float2& position )
    {
        ++_inkCount;
        _inkPosition = position;
    }

    void MetroidvaniaGameModeComponent::listen()
    {
        const float32 reach = _playerReach * MetroidvaniaGameModeComponentInternal::kListenReachScale;
        for ( const MetroidvaniaEnemy& enemy : _listEnemy )
        {
            const MetroidvaniaEnemyDef& def    = *_pCatalog->findEnemy( enemy._enemyID );
            const bool                  bHeard = def._thought.empty() == false && isFighting( enemy ) &&
                                                 float2::getDistanceSquared( enemy._position, _motor.getPosition() ) <= reach * reach;
            if ( bHeard )
            {
                _thought = def._thought;
                _thoughtShow.start( MetroidvaniaGameModeComponentInternal::kThoughtShow );
                ++_thoughtCount;
                return;
            }
        }
    }

    void MetroidvaniaGameModeComponent::useBoard( const hashed_string& questID )
    {
        const MetroidvaniaQuestDef* pQuest = _pCatalog->findQuest( questID );
        if ( pQuest == nullptr || VectorUtil::contains( _listQuestDone, questID ) )
            return;
        if ( _quest != questID )
        {
            _quest      = questID;
            _questKills = 0;
            SW_LOG_INFO_ID( "Metroidvania.QuestTaken", "[Metroidvania] took the quest '%#'", questID.c_str() );
            return;
        }
        if ( _questKills < pQuest->_count )
            return;
        _wallet.add( _pCatalog->getRules()._currency, pQuest->_reward );
        if ( pQuest->_charm.empty() == false )
            (void)grantCharm( pQuest->_charm.key() );
        _listQuestDone.push_back( questID );
        _quest = hashed_string{};
        getSoundQueue().queueEvent( _pickupSound );
        SW_LOG_INFO_ID( "Metroidvania.QuestDone", "[Metroidvania] finished the quest '%#' (+%#)", questID.c_str(), pQuest->_reward );
    }

    optional<MetroidvaniaEnemy> MetroidvaniaGameModeComponent::makeRushEnemy() const
    {
        const MetroidvaniaRushDef* pRush       = _pCatalog->findRush( _rush );
        const bool                 bRoundValid = pRush != nullptr && 0 <= _rushRound && static_cast<size_t>( _rushRound ) < pRush->_listRound.size();
        if ( bRoundValid == false )
            return nullopt;
        for ( const MetroidvaniaSitePlacement& placement : _listSitePlacement )
        {
            const MetroidvaniaSiteDef* pSite = _pCatalog->findSite( placement._siteID.key() );
            if ( pSite == nullptr || pSite->_rush != _rush )
                continue;
            optional<MetroidvaniaEnemy> enemy = makeEnemy( hashed_string( MetroidvaniaGameModeComponentInternal::kRushSpawnID ),
                                                           pRush->_listRound[static_cast<size_t>( _rushRound )]._enemy, placement._position + pRush->_offset );
            if ( enemy.has_value() )
                enemy->_bRush = SW_TRUE;
            return enemy;
        }
        return nullopt;
    }

    void MetroidvaniaGameModeComponent::startRushRound()
    {
        optional<MetroidvaniaEnemy> enemy = makeRushEnemy();
        if ( enemy.has_value() == false )
            return;
        if ( _pCatalog->findRush( _rush )->_listRound[static_cast<size_t>( _rushRound )]._bHeal )
        {
            HealthStateMachine& health = requireRun()._player.getHealthStateMachine();
            (void)health.heal( health.getSettings()._maxHealth );
            refillTool();
        }
        _listEnemy.push_back( std::move( *enemy ) );
    }

    void MetroidvaniaGameModeComponent::stepRush()
    {
        if ( _bRushRoundWon == SW_FALSE )
            return;
        _bRushRoundWon                   = SW_FALSE;
        const MetroidvaniaRushDef* pRush = _pCatalog->findRush( _rush );
        if ( pRush == nullptr )
            return;
        _listEnemy.pop_back(); // 도전 상대는 늘 끝에 있다
        _tools.clear();
        if ( static_cast<size_t>( ++_rushRound ) < pRush->_listRound.size() )
        {
            startRushRound();
            return;
        }
        _wallet.add( _pCatalog->getRules()._currency, pRush->_reward );
        ++_rushClearCount;
        SW_LOG_INFO_ID( "Metroidvania.RushCleared", "[Metroidvania] rush '%#' cleared (+%#)", _rush.c_str(), pRush->_reward );
        _rush      = hashed_string{};
        _rushRound = 0;
    }

    void MetroidvaniaGameModeComponent::stepSideInputs( StepSeconds step )
    {
        if ( _thoughtShow.update( step ) )
            _thought.clear();
        if ( _command._bCrestPressed == SW_TRUE )
            switchCrest();
        if ( _command._bToolPressed == SW_TRUE )
            throwTool();
        if ( _command._bListenPressed == SW_TRUE )
            listen();
    }

    bool MetroidvaniaGameModeComponent::killPlayer()
    {
        const bool bInExplorePhase = isStarted() && _phase == MetroidvaniaPhase::Explore; // 콘솔 exec 는 판 밖에서도 부른다
        if ( bInExplorePhase == false )
            return false;
        // 죽음은 시체 · 되살아날 곳 · 물약 · 적 부활을 한 번에 정하고 체력을 되살린다(키트 계약) — 몸은 기다린 뒤 세운다.
        MetroidvaniaGameState&     run = requireRun();
        static const hashed_string s_deathPenaltyRule( "death_penalty" );
        const bool                 bDropCurrency = ContentRulesComponent::isRuleOn( getOwner().getManager(), s_deathPenaltyRule );
        (void)run._deathRest.die( _area, _motor.getPosition(), run._player.getHealthStateMachine(), bDropCurrency );
        respawnEnemies();
        refillTool();
        _tools.clear();
        _rush          = hashed_string{}; // 연속 도전은 죽으면 진다
        _bRushRoundWon = SW_FALSE;
        _rushRound     = 0;
        _phase         = MetroidvaniaPhase::Dead;
        ++_deathCount;
        _respawnDelay.start( _respawnDelayDuration );
        _heavyCharge.clear();
        _bChargingHeavy  = SW_FALSE;         // 모으던 강공은 부활 뒤에 나가지 않는다
        _focusedDuration = Duration::zero(); // 모으던 집중도 끊긴다(누른 채 죽으면 죽은 동안 걸음이 돌지 않아 모은 시간이 남는다)
        return true;
    }

    void MetroidvaniaGameModeComponent::respawnPlayer()
    {
        _phase = MetroidvaniaPhase::Explore;
        _motor.setPosition( findSitePosition( requireRun()._deathRest.getRespawnSite() ) );
        _motor.setVelocity( float2{ 0.0f, 0.0f } );
    }

    void MetroidvaniaGameModeComponent::finishDeath()
    {
        // 콘솔 exec 로 죽여도 죽음 알림(소리 · 로그)이 먼저 나가도록 지는 판정은 죽은 자리가 아니라 기다린 뒤에 한다.
        const optional<int32> deathsLeft = findDeathsLeft();
        if ( deathsLeft.has_value() == false || *deathsLeft > 0 )
        {
            respawnPlayer();
            return;
        }
        finishMatch( MatchResult::Lose );
        SW_LOG_INFO_ID( "Metroidvania.Lost", "[Metroidvania] %# 번 죽어 판을 졌다", _deathCount );
    }

    void MetroidvaniaGameModeComponent::stepExplore( StepSeconds step )
    {
        stepMovement( step );
        stepPlayerCombat( step );
        stepEnemies( step );
        stepSideInputs( step );
        stepTools( step );
        stepRush();
        MetroidvaniaGameState& run              = requireRun();
        const bool             bKilledByTerrain = _motor.getPosition()._y < _fallY || _motor.hasEvent( PlatformerEvent::kTouchedHazard );
        if ( bKilledByTerrain )
            run._player.getHealthStateMachine().kill();
        if ( run._player.getHealthStateMachine().isAlive() == false )
        {
            (void)killPlayer();
            return;
        }
        run._player.getHealthStateMachine().discardEvents();
        stepMarkers();
        if ( _command._bUsePressed == SW_TRUE && carveNearby() == false )
            interactWithSite();
        if ( _command._bCharmPressed == SW_TRUE || _command._bCharmNextPressed == SW_TRUE )
            stepCharms();
        if ( _flags.hasFlag( _goalFlag ) == false )
            return;
        finishMatch( MatchResult::Win );
        SW_LOG_INFO_ID( "Metroidvania.Won", "[Metroidvania] '%#' is set - won with %# currency, completion %# percent", _goalFlag.getString(), getCurrency(), run._mapState.computeCompletionPercent() );
    }

    void MetroidvaniaGameModeComponent::settle()
    {
        _listEvent.clear();
        requireRun()._deathRest.pollEvents( _listEvent );
        for ( const MetroidvaniaDeathRestEvent& event : _listEvent )
        {
            getSoundQueue().queueEvent( _arrEventSound[event._type] );
            if ( event._type == MetroidvaniaDeathRestEventKind::Rested )
                SW_LOG_INFO_ID( "Metroidvania.Rested", "[Metroidvania] rested at '%#'", event._id.c_str() );
            else if ( event._type == MetroidvaniaDeathRestEventKind::Died )
                SW_LOG_INFO_ID( "Metroidvania.Died", "[Metroidvania] died - back to '%#'", event._id.empty() ? "start" : event._id.c_str() );
            else if ( event._type == MetroidvaniaDeathRestEventKind::CorpseDropped )
                SW_LOG_INFO_ID( "Metroidvania.CorpseDropped", "[Metroidvania] dropped %# currency in '%#'", event._amount, event._id.c_str() );
            else if ( event._type == MetroidvaniaDeathRestEventKind::CurrencyLost )
                SW_LOG_INFO_ID( "Metroidvania.CurrencyLost", "[Metroidvania] %# currency left in '%#' is gone for good", event._amount, event._id.c_str() );
            else if ( event._type == MetroidvaniaDeathRestEventKind::CorpseRecovered )
                SW_LOG_INFO_ID( "Metroidvania.CorpseRecovered", "[Metroidvania] recovered %# currency", event._amount );
            else if ( event._type == MetroidvaniaDeathRestEventKind::EnemyKilled )
                SW_LOG_INFO_ID( "Metroidvania.EnemyKilled", "[Metroidvania] '%#' felled (+%#)", event._id.c_str(), event._amount );
        }
    }

    void MetroidvaniaGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        for ( const StepSeconds stepTime : _timer.consume( frameTime ) )
        {
            if ( isMatchEnded() )
                break;
            if ( _hitStop.consumeFrame() )
                continue;
            if ( _phase == MetroidvaniaPhase::Explore )
                stepExplore( stepTime );
            else if ( _respawnDelay.update( stepTime ) )
                finishDeath();
            MetroidvaniaPlayerCommand held; // 누름은 걸음 하나가 쓴다
            held._move       = _command._move;
            held._bJumpHeld  = _command._bJumpHeld;
            held._bGuardHeld = _command._bGuardHeld;
            held._bHeavyHeld = _command._bHeavyHeld;
            held._bFocusHeld = _command._bFocusHeld;
            _command         = held;
        }
        settle();
    }

    void MetroidvaniaGameModeComponent::collectExtraResult( vector<MinigameResultValue>& outListValue ) const
    {
        const optional<int32> currency = findCurrency();
        if ( currency.has_value() ) // 열리지 않은 판은 번 돈이 없다(0 을 내보내지 않는다)
            MinigameResultValue::addMoney( outListValue, *currency );
    }

    void MetroidvaniaGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( MetroidvaniaGameModeComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 열린 판(`_run`)만 쓰고 읽는다. 열리지 않은 판은 규칙 상태도 카탈로그도 없어 어느 쪽이든 거절이다.
        if ( io.validateFilled( _run ) == false )
            return;
        // 방 · 지형 · 배치는 씬 데이터로 `startGame` 이 이미 세웠다. 규칙 상태는 같은 카탈로그로 새로 만들어 읽고 끝까지 맞을 때만 갈아 끼운다(그래프 · 지갑은 이 디렉터의 것을 빌린다).
        AreaGraphProgress progress = _graph.captureProgress(); // 읽을 때는 아래 줄이 덮는다
        if ( io.optionalValue( _run, [this]()
        { return MetroidvaniaGameState::make( *_pCatalog, *_pItemCatalog, _graph, _wallet, _pLootCatalog.get() ); } ) == false )
            return;
        if ( io.isReading() && io.validate( populateEnemies( _listEnemy ) ) == false )
            return;
        io.value( _flags );
        progress.serializeLists( io );
        // 도는 연속 도전의 상대는 배치에 없으니 여기서 다시 세운다(`_rush` · `_rushRound` 는 앞에서 리플렉션이 읽었다).
        if ( io.isReading() && _rush.empty() == false )
        {
            optional<MetroidvaniaEnemy> rushEnemy = makeRushEnemy();
            if ( io.validate( rushEnemy.has_value() ) == false )
                return;
            _listEnemy.push_back( std::move( *rushEnemy ) );
        }
        io.expect( static_cast<uint32>( _listEnemy.size() ) ); // 적은 씬 배치가 정한다
        for ( MetroidvaniaEnemy& enemy : _listEnemy )
        {
            io.value( enemy._duelist );
            io.value( enemy._startup );
            io.value( enemy._cooldown );
            io.value( enemy._stagger );
            io.value( enemy._facing );
            io.value( enemy._position );
            io.validate( MathUtil::isFinite( enemy._position._x ) && MathUtil::isFinite( enemy._position._y ) );
            if ( enemy._brain.has_value() ) // 있고 없음은 카탈로그가 정한다
                io.value( *enemy._brain );
            io.reflected( enemy._strike );
            const StrikeRules& strikeRules = _pCatalog->findEnemy( enemy._enemyID )->_strike;
            io.validate( enemy._strike.getPartCount() == strikeRules._listPart.size() ); // 부위 수는 카탈로그가 정한다
            if ( io.isOk() == false )
                return;
        }
        io.end();
        if ( io.isWriting() || io.isOk() == false )
            return;
        (void)_run->_abilities.restoreFromFlags( _flags ); // 능력은 플래그에서 되살린다(상태 바이트에 없다)
        _run->_abilities.applyToMotor( _motor );           // 몸 설정은 얻은 능력에서 나온다
        _graph = *_pAreas;                                 // 다시 읽힌 방 정의가 이긴다
        _graph.restoreProgress( progress );
    }
} // namespace sw
