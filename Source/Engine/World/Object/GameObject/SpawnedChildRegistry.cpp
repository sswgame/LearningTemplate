#include "pch.h"

#include "Engine/World/Object/GameObject/SpawnedChildRegistry.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/scoped_lock.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectRegistry.h"

namespace sw
{
    SpawnedChildRegistry::SpawnedChildRegistry( const GameObjectRegistry& registry )
        : _registry{ registry }
        , _mapDerivedSpawn{}
        , _mapSpawnerDerived{}
        , _listRestored{}
        , _mutex{}
    {
    }

    void SpawnedChildRegistry::record( GameObject& derived, ComponentHandle spawner, SpawnedChildKey key )
    {
        derived.setTransient( true );
        scoped_lock<mutex> lock{ _mutex };
        const auto         found    = _mapDerivedSpawn.find( derived.getObjectID() );
        const bool         bIndexed = found != _mapDerivedSpawn.end() && found->second._spawner == spawner; // 같은 주인이 풀에서 다시 꺼냈다
        if ( found != _mapDerivedSpawn.end() && bIndexed == false )
            removeFromSpawnerLocked( found->second._spawner, derived.getObjectID() ); // 다른 주인이 꺼냈다 — 앞 주인의 목록에서 뺀다
        _mapDerivedSpawn[derived.getObjectID()] = SpawnedChildRecord{ derived.getHandle(), spawner, key };
        if ( bIndexed == false )
            _mapSpawnerDerived[spawner.getComponentID()].push_back( derived.getObjectID() );
        for ( RestoredState& restored : _listRestored )
        {
            if ( restored._spawner == spawner && restored._state._key == key )
                restored._object = derived.getHandle(); // 입히기는 다음 시작 단계 머리다(`takeMatchedStates`)
        }
    }

    void SpawnedChildRegistry::collectAll( vector<SpawnedChildRecord>& outListRecord ) const
    {
        outListRecord.clear();
        scoped_lock<mutex> lock{ _mutex };
        for ( const auto& entry : _mapDerivedSpawn )
        {
            if ( findLiveSpawnedChild( entry.second ) == nullptr )
                continue;
            const Component* const pSpawner = _registry.resolveComponent( entry.second._spawner );
            if ( pSpawner != nullptr && pSpawner->isPendingDestroy() == false )
                outListRecord.push_back( entry.second );
        }
    }

    void SpawnedChildRegistry::collectOf( ComponentHandle spawner, vector<SpawnedChildRecord>& outListRecord ) const
    {
        outListRecord.clear();
        {
            scoped_lock<mutex> lock{ _mutex };
            const auto         found = _mapSpawnerDerived.find( spawner.getComponentID() );
            if ( found == _mapSpawnerDerived.end() )
                return;
            for ( const uint64 objectID : found->second )
            {
                const auto record = _mapDerivedSpawn.find( objectID );
                if ( record == _mapDerivedSpawn.end() || record->second._spawner != spawner )
                    continue; // 다른 주인이 다시 꺼냈다
                if ( findLiveSpawnedChild( record->second ) != nullptr )
                    outListRecord.push_back( record->second );
            }
        }
        VectorUtil::sort( outListRecord, []( const SpawnedChildRecord& lhs, const SpawnedChildRecord& rhs )
        { return lhs._key < rhs._key; } );
    }

    const GameObject* SpawnedChildRegistry::findLiveSpawnedChild( const SpawnedChildRecord& record ) const
    {
        const GameObject* const pDerived = _registry.resolveGameObject( record._object );
        const bool              bLive    = pDerived != nullptr && pDerived->isPendingDestroy() == false && pDerived->isActiveSelf();
        return bLive ? pDerived : nullptr;
    }

    bool SpawnedChildRegistry::hasStateOf( ComponentHandle spawner ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        const auto         found = _mapSpawnerDerived.find( spawner.getComponentID() );
        if ( found != _mapSpawnerDerived.end() && found->second.empty() == false )
            return true;
        return VectorUtil::containsBy<&RestoredState::_spawner>( _listRestored, spawner );
    }

    void SpawnedChildRegistry::restoreStates( ComponentHandle spawner, vector<SpawnedChildState> listState )
    {
        scoped_lock<mutex> lock{ _mutex };
        VectorUtil::removeIf( _listRestored, [spawner]( const RestoredState& restored )
        { return restored._spawner == spawner; } );
        for ( SpawnedChildState& body : listState )
        {
            RestoredState& restored = _listRestored.emplace_back();
            restored._spawner       = spawner;
            restored._state         = std::move( body );
        }
    }

    bool SpawnedChildRegistry::hasRestoredState( ComponentHandle spawner, SpawnedChildKey key ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        return ContainerUtil::containsIf( _listRestored, [spawner, key]( const RestoredState& restored )
        { return restored._spawner == spawner && restored._state._key == key; } );
    }

    void SpawnedChildRegistry::collectRestoredStates( ComponentHandle spawner, vector<SpawnedChildState>& outListState ) const
    {
        scoped_lock<mutex> lock{ _mutex };
        for ( const RestoredState& restored : _listRestored )
        {
            if ( restored._spawner == spawner )
                outListState.push_back( restored._state );
        }
    }

    void SpawnedChildRegistry::takeMatchedStates( vector<MatchedState>& outListMatched )
    {
        scoped_lock<mutex> lock{ _mutex };
        size_t             keptCount = 0;
        for ( size_t index = 0; index < _listRestored.size(); ++index )
        {
            RestoredState& restored = _listRestored[index];
            if ( restored._object.isValid() )
            {
                outListMatched.push_back( MatchedState{ restored._object, std::move( restored._state ) } );
                continue;
            }
            const Component* const pSpawner     = _registry.resolveComponent( restored._spawner );
            const bool             bSpawnerGone = pSpawner == nullptr || pSpawner->isPendingDestroy();
            if ( bSpawnerGone || pSpawner->hasBegunPlay() )
                continue; // 주인이 시작했는데 그 열쇠를 다시 세우지 않았다(저장 뒤 사라진 몸)
            if ( keptCount != index )
                _listRestored[keptCount] = std::move( restored );
            ++keptCount;
        }
        _listRestored.resize( keptCount );
    }

    void SpawnedChildRegistry::removeObjects( span<const uint64> listObjectID )
    {
        scoped_lock<mutex> lock{ _mutex };
        for ( const uint64 objectID : listObjectID )
        {
            const auto found = _mapDerivedSpawn.find( objectID );
            if ( found == _mapDerivedSpawn.end() )
                continue;
            removeFromSpawnerLocked( found->second._spawner, objectID );
            _mapDerivedSpawn.erase( found );
        }
    }

    void SpawnedChildRegistry::removeFromSpawnerLocked( ComponentHandle spawner, uint64 objectID )
    {
        const auto spawnerIt = _mapSpawnerDerived.find( spawner.getComponentID() );
        if ( spawnerIt == _mapSpawnerDerived.end() )
            return;
        (void)VectorUtil::removeValue( spawnerIt->second, objectID );
        if ( spawnerIt->second.empty() )
            _mapSpawnerDerived.erase( spawnerIt );
    }

    void SpawnedChildRegistry::clear()
    {
        scoped_lock<mutex> lock{ _mutex };
        _mapDerivedSpawn.clear();
        _mapSpawnerDerived.clear();
        _listRestored.clear(); // 읽은 몸 상태의 주인이 지워졌다 — 다음 복원이 새로 둔다
    }
} // namespace sw
