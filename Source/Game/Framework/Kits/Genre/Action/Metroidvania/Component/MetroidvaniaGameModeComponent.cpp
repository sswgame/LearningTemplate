#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/Component/MetroidvaniaGameModeComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Base/Presentation/GameSound.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemStackList.h"

namespace sw
{
    namespace
    {
        struct MetroidvaniaGameModeComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "MVGM" };

            static constexpr const utf8* kDamageStat = "damage"; ///< 부적 능력치 이름 — 플레이어 공격력에 더한다(부적 아이템의 `<Stats damage>`)

            /** @brief 칸 한 변(m)입니다. 씬의 자리와 방 사각형이 이 격자의 월드 좌표다. */
            static constexpr float32 kTileSize = 1.0f;
        };
    } // namespace

    MetroidvaniaGameModeComponent::MetroidvaniaGameModeComponent()
        : _pCatalog{}
        , _pItemCatalog{}
        , _pAreas{}
        , _pLootCatalog{}
        , _graph{}
        , _terrain{}
        , _run{}
        , _flags{}
        , _listEnemy{}
        , _listEvent{}
        , _cameraFocusPort{}
    {
    }

    MetroidvaniaGameModeComponent::~MetroidvaniaGameModeComponent() = default;

    MetroidvaniaRun::MetroidvaniaRun( MetroidvaniaAbilitySet&& abilities, MetroidvaniaMapState&& mapState, MetroidvaniaDeathRestState&& deathRest, MetroidvaniaTrinketLoadout&& loadout, MetroidvaniaDuelist&& player )
        : _abilities{ std::move( abilities ) }
        , _mapState{ std::move( mapState ) }
        , _deathRest{ std::move( deathRest ) }
        , _loadout{ std::move( loadout ) }
        , _player{ std::move( player ) }
    {
    }

    optional<MetroidvaniaRun> MetroidvaniaRun::make( const MetroidvaniaCatalog& catalog, const ItemCatalog& items, AreaGraph& graph, Wallet& wallet, const LootCatalog* pLoot )
    {
        // 하나라도 못 만들면 아무것도 돌려주지 않는다 — 까닭은 그 상태가 오류로 남겼다.
        optional<MetroidvaniaDuelist> player = MetroidvaniaDuelist::make( catalog );
        if ( player.has_value() == false )
            return nullopt;
        optional<MetroidvaniaDeathRestState> deathRest = MetroidvaniaDeathRestState::make( catalog, wallet, pLoot ); // 적이 표를 적었는데 @p pLoot 가 없거나 표가 없으면 여기서 멈춘다
        if ( deathRest.has_value() == false )
            return nullopt;
        optional<MetroidvaniaTrinketLoadout> loadout = MetroidvaniaTrinketLoadout::make( catalog, items );
        if ( loadout.has_value() == false )
            return nullopt;
        return optional<MetroidvaniaRun>{
            MetroidvaniaRun{ MetroidvaniaAbilitySet{ catalog }, MetroidvaniaMapState{ catalog, graph }, std::move( *deathRest ), std::move( *loadout ), std::move( *player ) }
        };
    }

    void MetroidvaniaRun::serializeState( StateIO& io )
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
        return bAllFound;
    }

    bool MetroidvaniaGameModeComponent::populateTerrain()
    {
        string text;
        for ( const string& row : _listTerrainRow )
        {
            text += row;
            text += '\n';
        }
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
            spawnID.assignFormat( "enemy%#", index );
            optional<MetroidvaniaDuelist> duelist = MetroidvaniaDuelist::make( *_pCatalog );
            if ( duelist.has_value() == false )
                return false;
            MetroidvaniaEnemy enemy{ std::move( *duelist ) };
            enemy._spawnID  = hashed_string( spawnID.view() );
            enemy._enemyID  = _listEnemyPlacement[index]._enemyID.key();
            enemy._position = _listEnemyPlacement[index]._position;
            enemy._bBoss    = _pCatalog->findEnemy( enemy._enemyID )->_bBoss ? SW_TRUE : SW_FALSE; // 있는지는 `validatePlacement` 가 보았다
            if ( enemy._bBoss == SW_TRUE )
                enemy._duelist.setDamageTakenScale( _bossDamageTakenScale );
            outListEnemy.push_back( std::move( enemy ) );
        }
        return true;
    }

    bool MetroidvaniaGameModeComponent::needsLootCatalog() const
    {
        for ( const MetroidvaniaEnemyDef& enemy : _pCatalog->getEnemies() )
        {
            if ( enemy._lootTable.empty() == false )
                return true;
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
        _wallet.clear();
        _flags.clear();
        optional<MetroidvaniaRun> run = MetroidvaniaRun::make( *_pCatalog, *_pItemCatalog, _graph, _wallet, _pLootCatalog.get() );
        if ( run.has_value() == false )
            return false;
        _run.emplace( std::move( *run ) );
        _motor = PlatformerMotor2D{};
        _run->_abilities.applyToMotor( _motor );
        _motor.setPosition( _startPosition );
        _random = DeterministicRandom32( _seed );
        _timer.reset();
        _attackCooldown.clear();
        _respawnDelay.clear();
        _command = MetroidvaniaPlayerCommand{};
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
        _command._bJumpPressed                 = static_cast<uint8>( command._bJumpPressed | queued._bJumpPressed );
        _command._bDashPressed                 = static_cast<uint8>( command._bDashPressed | queued._bDashPressed );
        _command._bAttackPressed               = static_cast<uint8>( command._bAttackPressed | queued._bAttackPressed );
        _command._bParryPressed                = static_cast<uint8>( command._bParryPressed | queued._bParryPressed );
        _command._bUsePressed                  = static_cast<uint8>( command._bUsePressed | queued._bUsePressed );
        _command._bFlaskPressed                = static_cast<uint8>( command._bFlaskPressed | queued._bFlaskPressed );
        _command._bCharmPressed                = static_cast<uint8>( command._bCharmPressed | queued._bCharmPressed );
        return true;
    }

    bool MetroidvaniaGameModeComponent::CameraFocusPort::readCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        return getPortOwner<const MetroidvaniaGameModeComponent>( *this, offsetof( MetroidvaniaGameModeComponent, _cameraFocusPort ) ).readCameraFocus( outFocusObject, outFocusPosition );
    }

    bool MetroidvaniaGameModeComponent::readCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        return answerCameraFocus( toAbsolute( _motor.getPosition() )._value, outFocusObject, outFocusPosition );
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
        input._move          = _command._move;
        input._bJumpHeld     = _command._bJumpHeld;
        input._bJumpPressed  = _command._bJumpPressed;
        input._bDashPressed  = _command._bDashPressed;
        MetroidvaniaRun& run = requireRun();
        input                = run._abilities.filterInput( input );
        if ( run._player.canDodge() == false )
            input._bDashPressed = SW_FALSE; // 스태미나가 모자라면 대시하지 못한다
        _motor.update( _terrain, input, step );
        // 몸이 대시를 거절하면(쿨다운 · 대시 중 · 공중 대시 0) 스태미나를 쓰지 않는다.
        if ( _motor.hasEvent( PlatformerEvent::kDashed ) )
            (void)run._player.tryDodge();
    }

    void MetroidvaniaGameModeComponent::hitEnemy( MetroidvaniaEnemy& enemy )
    {
        MetroidvaniaRun& run = requireRun();
        StatBlock        stats;
        run._loadout.mergeStats( stats );
        const float32 damage = run._player.applyRiposteMultiplier( _playerDamage + stats.getValue( hashed_string( MetroidvaniaGameModeComponentInternal::kDamageStat ) ), enemy._duelist );
        (void)enemy._duelist.receiveAttack( damage, _playerPoiseDamage ); // 막지 않는 적이라 결과는 체력으로 본다
        getSoundQueue().queueEvent( _enemyHitSound );
        if ( enemy._duelist.getHealthMachine().isAlive() )
            return;
        ItemStackList drops;
        (void)run._deathRest.recordKill( enemy._spawnID, enemy._enemyID, _flags, _random, drops );
        for ( const ItemStack& stack : drops.getItems() )
        {
            (void)grantCharm( stack._itemID ); // 부적이 아닌 전리품은 이 키트가 쓰지 않는다
        }
    }

    bool MetroidvaniaGameModeComponent::grantCharm( const hashed_string& itemID )
    {
        MetroidvaniaRun& run = requireRun();
        if ( run._loadout.grantCharm( itemID ) == false )
            return false;
        (void)run._loadout.equip( itemID ); // 슬롯이 모자라면 가방에 남는다
        return true;
    }

    void MetroidvaniaGameModeComponent::toggleCharms()
    {
        const optional<int32> found = findSiteInReach();
        if ( found.has_value() == false )
            return;
        const MetroidvaniaSiteDef* const pSite = _pCatalog->findSite( _listSitePlacement[static_cast<size_t>( *found )]._siteID.key() );
        if ( pSite != nullptr && pSite->_bRest )
            requireRun()._loadout.toggleAll(); // shortcut: 부적 고르기 UI 가 없어 한 키로 전부 끼고 벗는다
    }

    void MetroidvaniaGameModeComponent::swing()
    {
        const MetroidvaniaRun& run      = requireRun();
        const float2           position = _motor.getPosition();
        const float32          facing   = static_cast<float32>( _motor.getFacing() );
        for ( MetroidvaniaEnemy& enemy : _listEnemy )
        {
            const float2 offset        = enemy._position - position;
            const bool   bInFront      = offset._x * facing >= 0.0f;
            const bool   bAliveInFront = run._deathRest.isSpawnAlive( enemy._spawnID ) && bInFront;
            if ( bAliveInFront && offset.getLengthSquared() <= _playerReach * _playerReach )
                hitEnemy( enemy );
        }
    }

    void MetroidvaniaGameModeComponent::stepPlayerCombat( StepSeconds step )
    {
        MetroidvaniaRun& run = requireRun();
        run._player.setDamageTakenScale( run._loadout.computeDamageTakenScale() ); // 넘겨 낀 부적의 대가(아니면 1)
        run._player.setGuarding( _command._bGuardHeld == SW_TRUE );
        if ( _command._bParryPressed == SW_TRUE )
            run._player.pressParry();
        run._player.update( step );
        (void)_attackCooldown.update( step ); // 끝났는지는 아래 isActive 로 본다
        const bool bCanSwing = _command._bAttackPressed == SW_TRUE && _attackCooldown.isActive() == false && run._player.tryAttack();
        if ( bCanSwing )
        {
            _attackCooldown.start( _playerAttackInterval );
            getSoundQueue().queueEvent( _swingSound );
            swing();
        }
        if ( _command._bFlaskPressed == SW_TRUE )
            (void)run._deathRest.drinkFlask( run._player.getHealthMachine() ); // 충전이 없으면 할 일이 없다
    }

    void MetroidvaniaGameModeComponent::stepEnemies( StepSeconds step )
    {
        MetroidvaniaRun& run = requireRun();
        for ( MetroidvaniaEnemy& enemy : _listEnemy )
        {
            if ( run._deathRest.isSpawnAlive( enemy._spawnID ) == false )
                continue;
            enemy._duelist.update( step );
            enemy._duelist.getHealthMachine().discardEvents();
            (void)enemy._cooldown.update( step ); // 끝났는지는 아래 isActive 로 본다
            const bool bStaggered = enemy._duelist.getHealthMachine().isPoiseBroken();
            const bool bInReach   = float2::getDistanceSquared( enemy._position, _motor.getPosition() ) <= _enemyReach * _enemyReach;
            if ( bStaggered )
            {
                enemy._startup.clear(); // 무너진 적의 준비 동작은 끊긴다
                continue;
            }
            const bool bReadyInReach = bInReach && enemy._cooldown.isActive() == false; // 쿨다운은 아래 갈래의 조건이 바꾸지 않는다
            if ( enemy._startup.update( step ) )
            {
                enemy._cooldown.start( _enemyInterval );
                if ( bInReach == false )
                    continue;
                // 패리 · 막기는 전투원이 정한다.
                const MetroidvaniaDefenseResult defense = run._player.receiveAttack( enemy._bBoss == SW_TRUE ? _bossDamage : _enemyDamage, 0.0f );
                getSoundQueue().queueEvent( _arrDefenseSound[defense._result] );
            }
            else if ( bReadyInReach && enemy._startup.isActive() == false )
            {
                enemy._startup.start( _enemyStartup );
            }
        }
    }

    void MetroidvaniaGameModeComponent::collectPickup( const hashed_string& pickupID )
    {
        MetroidvaniaRun&                   run     = requireRun();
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
        MetroidvaniaRun&     run      = requireRun();
        const float2         position = _motor.getPosition();
        const AreaDef* const pArea    = _graph.findAreaAt( position );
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
        MetroidvaniaRun& run = requireRun();
        if ( run._deathRest.rest( site._id, run._player.getHealthMachine() ) == false )
            return;
        // 쉬면 보스가 아닌 적이 다시 나온다 — 전투원도 처음 상태로 세운다(보스의 처치 기록은 남는다).
        (void)populateEnemies( _listEnemy ); // 카탈로그 규칙은 판을 열 때 받아들여졌다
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
        MetroidvaniaRun& run     = requireRun();
        const bool       bOpened = run._mapState.activateSite( siteID );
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

    void MetroidvaniaGameModeComponent::killPlayer()
    {
        // 죽음은 시체 · 되살아날 곳 · 물약 · 적 부활을 한 번에 정하고 체력을 되살린다(키트 계약) — 몸은 기다린 뒤 세운다.
        MetroidvaniaRun& run = requireRun();
        (void)run._deathRest.die( _area, _motor.getPosition(), run._player.getHealthMachine() );
        (void)populateEnemies( _listEnemy ); // 카탈로그 규칙은 판을 열 때 받아들여졌다
        _phase = MetroidvaniaPhase::Dead;
        _respawnDelay.start( _respawnDelayDuration );
    }

    void MetroidvaniaGameModeComponent::respawnPlayer()
    {
        _phase = MetroidvaniaPhase::Explore;
        _motor.setPosition( findSitePosition( requireRun()._deathRest.getRespawnSite() ) );
        _motor.setVelocity( float2{ 0.0f, 0.0f } );
    }

    void MetroidvaniaGameModeComponent::stepExplore( StepSeconds step )
    {
        stepMovement( step );
        stepPlayerCombat( step );
        stepEnemies( step );
        MetroidvaniaRun& run              = requireRun();
        const bool       bKilledByTerrain = _motor.getPosition()._y < _fallY || _motor.hasEvent( PlatformerEvent::kTouchedHazard );
        if ( bKilledByTerrain )
            run._player.getHealthMachine().kill();
        if ( run._player.getHealthMachine().isAlive() == false )
        {
            killPlayer();
            return;
        }
        run._player.getHealthMachine().discardEvents();
        stepMarkers();
        if ( _command._bUsePressed == SW_TRUE )
            interactWithSite();
        if ( _command._bCharmPressed == SW_TRUE )
            toggleCharms();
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
        const int32 stepCount = _timer.consume( frameTime );
        for ( int32 step = 0; step < stepCount && isMatchEnded() == false; ++step )
        {
            if ( _phase == MetroidvaniaPhase::Explore )
                stepExplore( _timer.getStep() );
            else if ( _respawnDelay.update( _timer.getStep() ) )
                respawnPlayer();
            MetroidvaniaPlayerCommand held; // 누름은 걸음 하나가 쓴다
            held._move       = _command._move;
            held._bJumpHeld  = _command._bJumpHeld;
            held._bGuardHeld = _command._bGuardHeld;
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
        vector<hashed_string> listVisited;
        vector<hashed_string> listDiscovered;
        if ( io.isWriting() )
        {
            _graph.fillVisitedAreas( listVisited );
            _graph.fillDiscoveredAreas( listDiscovered );
            io.value( *_run );
        }
        else
        {
            // `StateIO::valueInitialized` 는 기본 생성을 요구해 못 쓴다 — 기본 생성자가 없는 묶음이라 만들기 도우미를 직접 쓴다.
            optional<MetroidvaniaRun> made = MetroidvaniaRun::make( *_pCatalog, *_pItemCatalog, _graph, _wallet, _pLootCatalog.get() );
            if ( io.check( made.has_value() ) == false )
                return;
            io.value( *made );
            if ( io.isOk() == false )
                return;
            _run.emplace( std::move( *made ) );
        }
        if ( io.isReading() && io.check( populateEnemies( _listEnemy ) ) == false )
            return;
        io.value( _flags );
        io.list( listVisited );
        io.list( listDiscovered );
        io.expect( static_cast<uint32>( _listEnemy.size() ) ); // 적은 씬 배치가 정한다
        for ( MetroidvaniaEnemy& enemy : _listEnemy )
        {
            io.value( enemy._duelist );
            io.value( enemy._startup );
            io.value( enemy._cooldown );
            if ( io.isOk() == false )
                return;
        }
        io.end();
        if ( io.isWriting() || io.isOk() == false )
            return;
        (void)_run->_abilities.restoreFromFlags( _flags ); // 능력은 플래그에서 되살린다(상태 바이트에 없다)
        _run->_abilities.applyToMotor( _motor );           // 몸 설정은 얻은 능력에서 나온다
        _graph = *_pAreas;                                 // 다시 읽힌 방 정의가 이긴다
        _graph.restoreState( listVisited, listDiscovered );
    }
} // namespace sw
