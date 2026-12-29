#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/BattleSoldierComponent.h"

#include "Core/Algorithm/NearestList.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/KillStreak.h"
#include "Game/Framework/Runtime/Gameplay/Match/SquadSpawnMember.h"
#include "Game/Framework/Runtime/World/Query/SpatialLayerUtil.h"

namespace sw
{
    namespace
    {
        constexpr const utf8* kBattleDamageType = "bullet";
        /** @brief 분대원과 겹쳐 서지 않게 비켜서는 거리(m)입니다. */
        constexpr float32 kSquadSpawnOffset = 1.0f;

        const SpatialGridLayerDesc kSoldierLayer{ "BattleSoldier", WorldPlane::XZ, 0 };
    } // namespace

    BattleSoldierComponent::BattleSoldierComponent( GameObject& owner )
        : Component{ owner }
        , _bHasOrder{ SW_FALSE }
    {
    }

    void BattleSoldierComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        SpatialLayerUtil::syncEntry( *this, kSoldierLayer, 0.0f, _spatialEntry );
    }

    void BattleSoldierComponent::onPostLoad()
    {
        Component::onPostLoad();
        SpatialLayerUtil::syncEntry( *this, kSoldierLayer, 0.0f, _spatialEntry ); // 씬 컴포넌트가 뒤에 붙는 프리팹은 등록 때 자리가 없다
    }

    void BattleSoldierComponent::onUnregister( GameObjectManager& manager )
    {
        SpatialLayerUtil::removeEntry( manager, _spatialEntry );
        Component::onUnregister( manager );
    }

    void BattleSoldierComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _basePosition = getPosition();

        RespawnPolicyEntry entry;
        entry._type = RespawnPolicyType::NearestSpawnPoint;
        RespawnRules rules;
        rules._listPolicy.push_back( entry );
        rules._delay            = _respawnDelay;
        rules._invulnerableTime = _spawnProtection;
        (void)_respawn.initialize( rules ); // 거절되면 initialize 가 까닭을 남긴다
        (void)_health.initialize( _healthRules );

        const LoadoutPreset* const pPreset = findPreset( _classID );
        if ( pPreset == nullptr )
        {
            SW_LOG_ERROR_ID( "BattleSoldier.UnknownClass", "BattleSoldierComponent: class '%#' is not in the class list", _classID.c_str() );
            return;
        }
        grantItems( *pPreset );
    }

    void BattleSoldierComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &BattleSoldierComponent::queueStep );
        context.deferPostTickOnComponent( *this, []( BattleSoldierComponent& soldier, GameObjectManager& manager )
        { soldier.advance( manager ); } );
    }

    void BattleSoldierComponent::advance( GameObjectManager& manager )
    {
        for ( ; _pendingStepCount > 0; --_pendingStepCount )
        {
            advanceStep( manager );
        }
        spawnRewards( manager );
    }

    void BattleSoldierComponent::advanceStep( GameObjectManager& manager )
    {
        const float32     stepSeconds = kTickInterval.toSecondsFloat32();
        const GameSeconds stepTime{ stepSeconds };
        if ( _health.isDead() )
        {
            respawn( manager );
            return;
        }
        if ( _health.isDowned() )
        {
            advanceDowned( manager, stepTime );
            return;
        }
        _health.update( stepTime );
        if ( _fireWait.isActive() )
            (void)_fireWait.update( stepTime );

        const LoadoutPreset* const pPreset = findPreset( _classID );
        if ( pPreset == nullptr )
            return;

        if ( BattleSoldierComponent* const pTarget = findNearest( manager, pPreset->_range, false ) )
        {
            if ( _fireWait.isActive() == false )
            {
                GimmickUtil::applyDamage( pTarget->getOwner(), &getOwner(), hashed_string{ kBattleDamageType }, pPreset->_damage );
                _fireWait.start( pPreset->_fireInterval );
            }
            return;
        }
        if ( _bHasOrder == SW_FALSE )
            return;
        const float3 position  = getPosition();
        float3       offset    = _orderPosition - position;
        offset._y              = 0.0f;
        const float32 distance = offset.getLength();
        if ( distance <= MathUtil::kCoarseEpsilon )
        {
            _bHasOrder = SW_FALSE;
            return;
        }
        const float32 moved = MathUtil::min( distance, pPreset->_moveSpeed * stepSeconds );
        setPosition( position + offset * ( moved / distance ) );
    }

    void BattleSoldierComponent::receiveHit( const HitInfo& hit )
    {
        if ( _health.isAlive() == false )
            return;
        BattleSoldierComponent* const pAttacker = hit._pInstigator != nullptr ? hit._pInstigator->getComponent<BattleSoldierComponent>() : nullptr;
        if ( pAttacker != nullptr && pAttacker->_team == _team )
            return; // 같은 편의 총알은 지나간다
        applyHit( hit._damage, pAttacker );
    }

    void BattleSoldierComponent::applyHit( float32 damage, BattleSoldierComponent* pAttacker )
    {
        const HealthStateMachine::DamageResult result = _health.applyDamage( damage );
        if ( result._bDied )
            die( pAttacker );
        else if ( result._bDowned )
            fall( pAttacker );
        else
            IHealthSource::notifyHealthChanged( _healthSourcePort, &getOwner(), false );
    }

    void BattleSoldierComponent::fall( BattleSoldierComponent* pKiller )
    {
        IHealthSource::notifyHealthChanged( _healthSourcePort, &getOwner(), false ); // 쓰러짐 태그 — 포탑 · 거점이 뺀다
        (void)KillStreak::endStreak( _streak );
        _bHasOrder = SW_FALSE;
        if ( pKiller != nullptr )
            pKiller->creditKill( getPosition() ); // 처치는 쓰러뜨린 때 센다(살아나도 남는다 — 배틀필드)
    }

    void BattleSoldierComponent::die( BattleSoldierComponent* pKiller )
    {
        _health.kill();
        fall( pKiller );
        ++_deaths;
        (void)_respawn.notifyDied( getPosition(), 0.0f );
        GimmickUtil::setBodyActive( getOwner(), false, this );
    }

    void BattleSoldierComponent::advanceDowned( GameObjectManager& manager, GameSeconds stepTime )
    {
        if ( findNearest( manager, _reviveRadius, true ) != nullptr )
            (void)_health.startRevive( 0 );
        else
            _health.stopRevive();
        _health.update( stepTime );
        if ( _health.isDead() )
        {
            die( nullptr ); // 출혈사 — 처치는 쓰러뜨릴 때 이미 셌다
        }
        else if ( _health.isAlive() )
        {
            ++_revives;
            IHealthSource::notifyHealthChanged( _healthSourcePort, &getOwner(), true );
        }
    }

    void BattleSoldierComponent::creditKill( const float3& victimPosition )
    {
        ++_kills;
        const int32 streak = KillStreak::addKill( _streak );
        for ( int32 index = 0; index < static_cast<int32>( _listReward.size() ); ++index )
        {
            const KillStreakReward& reward = _listReward[static_cast<size_t>( index )];
            if ( reward._kills != streak )
                continue;
            _listPendingReward.push_back( index );
            _listPendingRewardPosition.push_back( reward._bAtTarget ? victimPosition : getPosition() );
        }
    }

    void BattleSoldierComponent::spawnRewards( GameObjectManager& manager )
    {
        for ( size_t index = 0; index < _listPendingReward.size(); ++index )
        {
            const KillStreakReward& reward  = _listReward[static_cast<size_t>( _listPendingReward[index] )];
            GameObject* const       pObject = PrefabCache::spawnInScene( manager, reward._prefab.path(), SpawnLifetime::Persistent );
            SceneComponent* const   pScene  = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            if ( pScene != nullptr )
                pScene->setWorldPosition( _listPendingRewardPosition[index] );
        }
        _listPendingReward.clear();
        _listPendingRewardPosition.clear();
    }

    void BattleSoldierComponent::respawn( GameObjectManager& manager )
    {
        const GameSeconds stepTime{ kTickInterval.toSecondsFloat32() };
        if ( _respawn.isWaitingAfter( stepTime ) )
        {
            (void)_respawn.update( stepTime, RespawnContext{} ); // 대기만 흐른다 — 분대 자리는 나올 걸음에만 모은다
            return;
        }
        vector<SquadSpawnMember> listSoldier;
        int32                    selfIndex = 0;
        manager.forEachActiveRegistered<BattleSoldierComponent>( _listSoldierScratch, [this, &listSoldier, &selfIndex]( BattleSoldierComponent& other )
        {
            if ( &other == this )
                selfIndex = static_cast<int32>( listSoldier.size() );
            SquadSpawnMember state;
            state._position = other.getPosition();
            state._team     = other._team;
            state._squad    = other._squad;
            state._bAlive   = other.isAlive();
            listSoldier.push_back( state );
        } );

        vector<int32> listCandidate;
        SquadSpawnMember::collectSpawnCandidates( listSoldier, selfIndex, _engagedRadius, listCandidate );

        // 분대원이 있으면 그 곁만, 없으면 시작 자리(본진)다
        vector<RespawnSpawnPoint> listPoint;
        for ( const int32 candidate : listCandidate )
        {
            RespawnSpawnPoint point;
            point._position = listSoldier[static_cast<size_t>( candidate )]._position + float3{ kSquadSpawnOffset, 0.0f, 0.0f };
            point._team     = _team;
            listPoint.push_back( point );
        }
        if ( listPoint.empty() )
        {
            RespawnSpawnPoint base;
            base._position = _basePosition;
            base._team     = _team;
            listPoint.push_back( base );
        }

        RespawnContext context;
        context._pListSpawnPoint                  = &listPoint;
        context._pHealth                          = &_health;
        context._team                             = _team;
        const optional<RespawnFlow::Result> spawn = _respawn.update( stepTime, context );
        if ( spawn.has_value() == false )
            return;
        setPosition( spawn->_position );
        GimmickUtil::setBodyActive( getOwner(), true, this );
        IHealthSource::notifyHealthChanged( _healthSourcePort, &getOwner(), true );
        if ( listCandidate.empty() == false )
            ++_squadSpawns;
        const LoadoutPreset* const pPreset = findPreset( _classID );
        if ( pPreset != nullptr )
        {
            takeItems( *pPreset );
            grantItems( *pPreset );
        }
    }

    HealthReading BattleSoldierComponent::getHealthReading() const
    {
        return HealthReading::fromState( _health );
    }

    bool BattleSoldierComponent::selectClass( const string& classID )
    {
        const LoadoutPreset* const pNext = findPreset( hashed_string{ classID.c_str() } );
        if ( pNext == nullptr )
            return false;
        const LoadoutPreset* const pPrevious = findPreset( _classID );
        if ( pPrevious != nullptr )
            takeItems( *pPrevious );
        _classID = pNext->_id;
        grantItems( *pNext );
        return true;
    }

    bool BattleSoldierComponent::eliminate()
    {
        if ( _health.isDead() )
            return false;
        die( nullptr );
        return true;
    }

    bool BattleSoldierComponent::wound()
    {
        if ( _health.isAlive() == false || _health.shouldIgnoreDamage() )
            return false;
        applyHit( _health.getSettings()._maxHealth + _health.getSettings()._maxShield, nullptr );
        return true;
    }

    void BattleSoldierComponent::orderMove( const float3& position )
    {
        _orderPosition = position;
        _bHasOrder     = SW_TRUE;
    }

    void BattleSoldierComponent::grantItems( const LoadoutPreset& preset )
    {
        InventoryComponent* const pBag = getOwner().getComponent<InventoryComponent>();
        if ( pBag == nullptr )
            return; // 가방이 없는 병사는 병과의 수치만 쓴다
        for ( const ItemStackParams& item : preset._listItem )
        {
            if ( pBag->receiveItem( item._item.key(), item._count ) != ItemGrantResult::Granted )
                SW_LOG_WARNING_ID( "BattleSoldier.LoadoutRefused", "BattleSoldierComponent: the bag refused %# x %#", item._item.c_str(), item._count );
        }
    }

    void BattleSoldierComponent::takeItems( const LoadoutPreset& preset )
    {
        InventoryComponent* const pBag = getOwner().getComponent<InventoryComponent>();
        if ( pBag == nullptr || pBag->isOpen() == false )
            return;
        for ( const ItemStackParams& item : preset._listItem )
        {
            const int32 held = MathUtil::min( item._count, pBag->countItem( item._item.key() ) );
            (void)pBag->requireInventory().consumeItem( item._item.key(), held );
        }
    }

    const LoadoutPreset* BattleSoldierComponent::findPreset( const hashed_string& classID ) const
    {
        return VectorUtil::findBy<&LoadoutPreset::_id>( _listPreset, classID );
    }

    BattleSoldierComponent* BattleSoldierComponent::findNearest( const GameObjectManager& manager, float32 radius, bool bSameTeam )
    {
        const float3                                              position = getPosition();
        NearestList<BattleSoldierComponent*, 1, NearestTie::Last> nearest{ radius };
        SpatialLayerUtil::collectNear( manager, kSoldierLayer, position, radius, _listNearScratch );
        for ( Component* pKey : _listNearScratch )
        {
            BattleSoldierComponent* pOther = static_cast<BattleSoldierComponent*>( pKey );
            const bool              bPick  = pOther != this && ( pOther->_team == _team ) == bSameTeam && pOther->isAlive();
            if ( bPick == false || pOther->isPendingDestroy() )
                continue;
            nearest.offer( float3::getHorizontalDistance( position, pOther->getPosition() ), pOther );
        }
        return nearest.getBest().value_or( nullptr );
    }

    float3 BattleSoldierComponent::getPosition() const
    {
        const SceneComponent* const pScene = getOwner().getPrimarySceneComponent();
        return pScene != nullptr ? pScene->getWorldPosition() : float3{};
    }

    void BattleSoldierComponent::setPosition( const float3& position )
    {
        SceneComponent* const pScene = getOwner().getPrimarySceneComponent();
        if ( pScene != nullptr )
            pScene->setWorldPosition( position );
    }
} // namespace sw
