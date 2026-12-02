#include "pch.h"

#include "Engine/Object/Prefab/PrefabInstanceRegistrySubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/pair.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/Object/Prefab/PrefabOverrides.h"

namespace sw
{
    // 키에 싣지 않는다: 프리팹 인스턴스 표는 오브젝트에서 다시 짓는다.
    SW_SCENE_SUBSYSTEM( PrefabInstanceRegistrySubsystem, DestroyPost, SceneFrameAccess::make( SceneDataKindSet{ SceneDataKind::Structure }, SceneDataKindSet{}, SceneDataKindSet{} ), SubsystemSimulationState::derived() )

    PrefabInstanceRegistrySubsystem::PrefabInstanceRegistrySubsystem( GameObjectManager& manager )
        : _pManager{ &manager }
        , _mapNestedPart{}
        , _nextRegistration{ 0 }
        , _lastPruneStructureGeneration{ kPruneNeeded }
    {
    }

    void PrefabInstanceRegistrySubsystem::update( float32 deltaTime )
    {
        (void)deltaTime;
        if ( _lastPruneStructureGeneration == _pManager->getStructureGeneration() )
            return;
        pruneDestroyedParts();
        _lastPruneStructureGeneration = _pManager->getStructureGeneration();
    }

    void PrefabInstanceRegistrySubsystem::pruneDestroyedParts()
    {
        for ( auto partIt = _mapNestedPart.begin(); partIt != _mapNestedPart.end(); )
        {
            if ( _pManager->findGameObjectByID( partIt->first ) == nullptr )
                partIt = _mapNestedPart.erase( partIt );
            else
                ++partIt;
        }
    }

    void PrefabInstanceRegistrySubsystem::onSceneCleared()
    {
        _mapNestedPart.clear();
    }

    void PrefabInstanceRegistrySubsystem::registerNestedPart( uint64 objectID, uint64 ownerObjectID, string_view prefabPath, string_view partKey )
    {
        PrefabNestedPart& part  = _mapNestedPart[objectID];
        part._ownerObjectID     = ownerObjectID;
        part._registrationOrder = _nextRegistration;
        part._prefabPath        = string{ prefabPath };
        part._partKey           = string{ partKey };
        ++_nextRegistration;
        _lastPruneStructureGeneration = kPruneNeeded;
    }

    void PrefabInstanceRegistrySubsystem::restoreNestedPart( uint64 objectID, const PrefabNestedPart& part )
    {
        _mapNestedPart[objectID]      = part;
        _lastPruneStructureGeneration = kPruneNeeded;
        // 복원한 순서보다 뒤에 기록하는 부품이 늘 뒤에 오게 한다.
        _nextRegistration = MathUtil::max( _nextRegistration, part._registrationOrder + 1 );
    }

    bool PrefabInstanceRegistrySubsystem::makePartPath( uint64 objectID, uint64 rootObjectID, string& outPath ) const
    {
        outPath.clear();
        vector<const string*> listKey;
        uint64                currentID = objectID;
        // 기록 수보다 깊게 올라가면 고리다(기록을 손으로 고친 경우) — 멈춘다.
        for ( size_t depth = 0; depth <= _mapNestedPart.size(); ++depth )
        {
            if ( currentID == rootObjectID )
            {
                for ( auto keyIt = listKey.rbegin(); keyIt != listKey.rend(); ++keyIt )
                {
                    outPath = PrefabPartOverride::joinPath( outPath, **keyIt );
                }
                return listKey.empty() == false;
            }
            const PrefabNestedPart* pPart = findNestedPart( currentID );
            if ( pPart == nullptr || pPart->_partKey.empty() )
                return false;
            listKey.push_back( &pPart->_partKey );
            currentID = pPart->_ownerObjectID;
        }
        return false;
    }

    void PrefabInstanceRegistrySubsystem::unregisterNestedPart( uint64 objectID )
    {
        _mapNestedPart.erase( objectID );
    }

    const PrefabNestedPart* PrefabInstanceRegistrySubsystem::findNestedPart( uint64 objectID ) const
    {
        const auto partIt = _mapNestedPart.find( objectID );
        return ( partIt != _mapNestedPart.end() ) ? &partIt->second : nullptr;
    }

    bool PrefabInstanceRegistrySubsystem::isAttachedNestedPart( const GameObject* pObject ) const
    {
        if ( pObject == nullptr )
            return false;
        const PrefabNestedPart* pPart = findNestedPart( pObject->getObjectID() );
        if ( pPart == nullptr )
            return false;
        const GameObject* pOwner = _pManager->findGameObjectByID( pPart->_ownerObjectID );
        if ( pOwner == nullptr || pOwner->isPendingDestroy() )
            return false;
        return pObject->getPrimarySceneComponent() == nullptr || pObject->isDescendantOf( pOwner );
    }

    void PrefabInstanceRegistrySubsystem::collectNestedPartsOf( uint64 ownerObjectID, vector<uint64>& outListObjectID ) const
    {
        outListObjectID.clear();
        // (기록 순서, 오브젝트 id) 로 모아 정렬한다 — 해시 표의 순회 순서는 정해져 있지 않다.
        vector<pair<uint64, uint64>> listOrdered;
        for ( const auto& [objectID, part] : _mapNestedPart )
        {
            if ( part._ownerObjectID == ownerObjectID )
                listOrdered.emplace_back( part._registrationOrder, objectID );
        }
        VectorUtil::sort( listOrdered );
        outListObjectID.reserve( listOrdered.size() );
        for ( const pair<uint64, uint64>& entry : listOrdered )
        {
            outListObjectID.push_back( entry.second );
        }
    }

    void PrefabInstanceRegistrySubsystem::collectAttachedPartsOf( unordered_set<uint64>& inoutUniqueObjectID, vector<uint64>& inoutListObjectID ) const
    {
        // 스폰 순서로 돈다 — 부모 부품이 먼저 들어가야 그 부품의 부품을 알아본다(해시 표의 순회 순서는 정해져 있지 않다).
        vector<pair<uint64, uint64>> listOrdered;
        listOrdered.reserve( _mapNestedPart.size() );
        for ( const auto& [objectID, part] : _mapNestedPart )
        {
            listOrdered.emplace_back( part._registrationOrder, objectID );
        }
        VectorUtil::sort( listOrdered );
        for ( const pair<uint64, uint64>& entry : listOrdered )
        {
            const PrefabNestedPart& part    = _mapNestedPart.find( entry.second )->second;
            const bool              bPartOf = inoutUniqueObjectID.find( part._ownerObjectID ) != inoutUniqueObjectID.end() && inoutUniqueObjectID.find( entry.second ) == inoutUniqueObjectID.end();
            if ( bPartOf == false || isAttachedNestedPart( _pManager->findGameObjectByID( entry.second ) ) == false )
                continue;
            inoutUniqueObjectID.insert( entry.second );
            inoutListObjectID.push_back( entry.second );
        }
    }
} // namespace sw
