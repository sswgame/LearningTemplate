#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/BattleSoldierComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/KillStreak.h"
#include "Game/Framework/Runtime/Gameplay/Match/SquadSpawnMember.h"

namespace sw
{
    namespace
    {
        constexpr const utf8* kBattleDamageKind = "bullet";
        /** @brief 분대원과 겹쳐 서지 않게 비켜서는 거리(m)입니다. */
        constexpr float32 kSquadSpawnOffset = 1.0f;
    } // namespace

    BattleSoldierComponent::BattleSoldierComponent( GameObject& owner )
        : Component{ owner }
        , _bHasOrder{ SW_FALSE }
    {
    }

    void BattleSoldierComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _basePosition = getPosition();

        RespawnPolicyEntry entry;
        entry._kind = RespawnPolicyKind::NearestSpawnPoint;
        RespawnRules rules;
        rules._listPolicy.push_back( entry );
        rules._delay            = _respawnDelay;
        rules._invulnerableTime = _spawnProtection;
        (void)_respawn.initialize( rules ); // 거절되면 initialize 가 까닭을 남긴다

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
        if ( _health.isAlive() == false )
        {
            respawn( manager );
            return;
        }
        _health.update( stepTime );
        if ( _fireWait.isActive() )
            (void)_fireWait.update( stepTime );

        const LoadoutPreset* const pPreset = findPreset( _classID );
        if ( pPreset == nullptr )
            return;

        const float3            position = getPosition();
        BattleSoldierComponent* pTarget  = nullptr;
        float32                 nearest  = pPreset->_range;
        manager.forEachActiveRegistered<BattleSoldierComponent>( _listSoldierScratch, [this, &position, &pTarget, &nearest]( BattleSoldierComponent& other )
        {
            if ( other._team == _team || other.isAlive() == false )
                return;
            float3 offset = other.getPosition() - position;
            offset._y     = 0.0f;
            if ( offset.getLength() <= nearest )
            {
                nearest = offset.getLength();
                pTarget = &other;
            }
        } );

        if ( pTarget != nullptr )
        {
            if ( _fireWait.isActive() == false )
            {
                GimmickUtil::applyDamage( pTarget->getOwner(), &getOwner(), hashed_string{ kBattleDamageKind }, pPreset->_damage );
                _fireWait.start( pPreset->_fireInterval );
            }
            return;
        }
        if ( _bHasOrder == SW_FALSE )
            return;
        float3 offset          = _orderPosition - position;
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
        (void)_health.applyDamage( hit._damage );
        if ( _health.isAlive() )
            IHealthSource::notifyHealthChanged( _healthSourcePort, &getOwner(), false );
        else
            die( pAttacker );
    }

    void BattleSoldierComponent::die( BattleSoldierComponent* pKiller )
    {
        _health.kill();                                                              // 기절 규칙을 두지 않는다
        IHealthSource::notifyHealthChanged( _healthSourcePort, &getOwner(), false ); // 쓰러짐 태그 — 포탑 · 거점이 뺀다
        ++_deaths;
        (void)KillStreak::endStreak( _streak );
        _bHasOrder = SW_FALSE;
        (void)_respawn.notifyDied( getPosition(), 0.0f );
        GimmickUtil::setBodyActive( getOwner(), false, this );
        if ( pKiller != nullptr )
            pKiller->creditKill( getPosition() );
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
        context._pSpawnPoints              = &listPoint;
        context._pHealth                   = &_health;
        context._team                      = _team;
        const optional<RespawnSpawn> spawn = _respawn.update( GameSeconds{ kTickInterval.toSecondsFloat32() }, context );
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
        HealthReading reading;
        reading._health    = _health.getHealth();
        reading._maxHealth = _health.getSettings()._maxHealth;
        reading._bDead     = _health.isAlive() ? SW_FALSE : SW_TRUE;
        return reading;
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
        if ( _health.isAlive() == false )
            return false;
        die( nullptr );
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
        for ( const LoadoutItem& item : preset._listItem )
        {
            if ( pBag->receiveItem( item._item, item._count ) != ItemGrantResult::Granted )
                SW_LOG_WARNING_ID( "BattleSoldier.LoadoutRefused", "BattleSoldierComponent: the bag refused %# x %#", item._item.c_str(), item._count );
        }
    }

    void BattleSoldierComponent::takeItems( const LoadoutPreset& preset )
    {
        InventoryComponent* const pBag = getOwner().getComponent<InventoryComponent>();
        if ( pBag == nullptr || pBag->isOpen() == false )
            return;
        for ( const LoadoutItem& item : preset._listItem )
        {
            const int32 held = MathUtil::min( item._count, pBag->countItem( item._item ) );
            (void)pBag->requireInventory().consumeItem( item._item, held );
        }
    }

    const LoadoutPreset* BattleSoldierComponent::findPreset( const hashed_string& classID ) const
    {
        for ( const LoadoutPreset& preset : _listPreset )
        {
            if ( preset._id == classID )
                return &preset;
        }
        return nullptr;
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
