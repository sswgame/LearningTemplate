#include "pch.h"

#include "Engine/Object/GameObject/DerivedSpawnLedger.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/ScopedLock.h"

#include "Engine/Object/Component/Component.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectRegistry.h"

namespace sw
{
    DerivedSpawnLedger::DerivedSpawnLedger( const GameObjectRegistry& registry )
        : _registry{ registry }
        , _mapDerivedSpawn{}
        , _mapSpawnerDerived{}
        , _listRestored{}
        , _mutex{}
    {
    }

    void DerivedSpawnLedger::record( GameObject& derived, ComponentHandle spawner, DerivedKey key )
    {
        derived.setTransient( true );
        ScopedLock<mutex> lock{ _mutex };
        const auto        found    = _mapDerivedSpawn.find( derived.getObjectID() );
        const bool        bIndexed = found != _mapDerivedSpawn.end() && found->second._spawner == spawner; // 같은 주인이 풀에서 다시 꺼냈다
        if ( found != _mapDerivedSpawn.end() && bIndexed == false )
            removeFromSpawnerLocked( found->second._spawner, derived.getObjectID() ); // 다른 주인이 꺼냈다 — 앞 주인의 목록에서 뺀다
        _mapDerivedSpawn[derived.getObjectID()] = DerivedSpawnRecord{ derived.getHandle(), spawner, key };
        if ( bIndexed == false )
            _mapSpawnerDerived[spawner.componentID()].push_back( derived.getObjectID() );
        for ( RestoredState& restored : _listRestored )
        {
            if ( restored._spawner == spawner && restored._state._key == key )
                restored._object = derived.getHandle(); // 입히기는 다음 시작 단계 머리다(`takeMatchedStates`)
        }
    }

    void DerivedSpawnLedger::collectAll( vector<DerivedSpawnRecord>& outListRecord ) const
    {
        outListRecord.clear();
        ScopedLock<mutex> lock{ _mutex };
        for ( const auto& entry : _mapDerivedSpawn )
        {
            const GameObject* const pDerived     = _registry.resolveGameObject( entry.second._object );
            const Component* const  pSpawner     = pDerived != nullptr ? _registry.resolveComponent( entry.second._spawner ) : nullptr;
            const bool              bLive        = pDerived != nullptr && pDerived->isPendingDestroy() == false && pDerived->isActiveSelf();
            const bool              bSpawnerLive = pSpawner != nullptr && pSpawner->isPendingDestroy() == false;
            if ( bLive && bSpawnerLive )
                outListRecord.push_back( entry.second );
        }
    }

    void DerivedSpawnLedger::collectOf( ComponentHandle spawner, vector<DerivedSpawnRecord>& outListRecord ) const
    {
        outListRecord.clear();
        {
            ScopedLock<mutex> lock{ _mutex };
            const auto        found = _mapSpawnerDerived.find( spawner.componentID() );
            if ( found == _mapSpawnerDerived.end() )
                return;
            for ( const uint64 objectID : found->second )
            {
                const auto record = _mapDerivedSpawn.find( objectID );
                if ( record == _mapDerivedSpawn.end() || record->second._spawner != spawner )
                    continue; // 다른 주인이 다시 꺼냈다
                const GameObject* const pDerived = _registry.resolveGameObject( record->second._object );
                const bool              bLive    = pDerived != nullptr && pDerived->isPendingDestroy() == false && pDerived->isActiveSelf();
                if ( bLive )
                    outListRecord.push_back( record->second );
            }
        }
        VectorUtil::sort( outListRecord, []( const DerivedSpawnRecord& lhs, const DerivedSpawnRecord& rhs )
        { return lhs._key < rhs._key; } );
    }

    bool DerivedSpawnLedger::hasStateOf( ComponentHandle spawner ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        const auto        found = _mapSpawnerDerived.find( spawner.componentID() );
        if ( found != _mapSpawnerDerived.end() && found->second.empty() == false )
            return true;
        for ( const RestoredState& restored : _listRestored )
        {
            if ( restored._spawner == spawner )
                return true;
        }
        return false;
    }

    void DerivedSpawnLedger::restoreStates( ComponentHandle spawner, vector<DerivedBodyState>&& listState )
    {
        ScopedLock<mutex> lock{ _mutex };
        VectorUtil::removeIf( _listRestored, [spawner]( const RestoredState& restored )
        { return restored._spawner == spawner; } );
        for ( DerivedBodyState& body : listState )
        {
            RestoredState& restored = _listRestored.emplace_back();
            restored._spawner       = spawner;
            restored._state         = std::move( body );
        }
    }

    bool DerivedSpawnLedger::hasRestoredState( ComponentHandle spawner, DerivedKey key ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        for ( const RestoredState& restored : _listRestored )
        {
            if ( restored._spawner == spawner && restored._state._key == key )
                return true;
        }
        return false;
    }

    void DerivedSpawnLedger::collectRestoredStates( ComponentHandle spawner, vector<DerivedBodyState>& outListState ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        for ( const RestoredState& restored : _listRestored )
        {
            if ( restored._spawner == spawner )
                outListState.push_back( restored._state );
        }
    }

    void DerivedSpawnLedger::takeMatchedStates( vector<MatchedState>& outListMatched )
    {
        ScopedLock<mutex> lock{ _mutex };
        size_t            keptCount = 0;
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

    void DerivedSpawnLedger::removeObjects( span<const uint64> listObjectID )
    {
        ScopedLock<mutex> lock{ _mutex };
        for ( const uint64 objectID : listObjectID )
        {
            const auto found = _mapDerivedSpawn.find( objectID );
            if ( found == _mapDerivedSpawn.end() )
                continue;
            removeFromSpawnerLocked( found->second._spawner, objectID );
            _mapDerivedSpawn.erase( found );
        }
    }

    void DerivedSpawnLedger::removeFromSpawnerLocked( ComponentHandle spawner, uint64 objectID )
    {
        const auto spawnerIt = _mapSpawnerDerived.find( spawner.componentID() );
        if ( spawnerIt == _mapSpawnerDerived.end() )
            return;
        (void)VectorUtil::removeValue( spawnerIt->second, objectID );
        if ( spawnerIt->second.empty() )
            _mapSpawnerDerived.erase( spawnerIt );
    }

    void DerivedSpawnLedger::clear()
    {
        ScopedLock<mutex> lock{ _mutex };
        _mapDerivedSpawn.clear();
        _mapSpawnerDerived.clear();
        _listRestored.clear(); // 읽은 몸 상태의 주인이 지워졌다 — 다음 복원이 새로 둔다
    }
} // namespace sw
