#include "pch.h"

#include "Engine/World/Object/Prefab/PrefabInstanceRegistrySubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/pair.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Object/Prefab/Serialization/PrefabOverrides.h"

namespace sw
{
    namespace
    {
        struct PrefabInstanceRegistrySubsystemInternal
        {
            /** @brief @p bSelect 가 고른 부품의 오브젝트 id 를 스폰(기록) 순서로 돌려줍니다 — 해시 표의 순회 순서는 정해져 있지 않다. */
            template <typename TMap, typename SelectFunction>
            static vector<uint64> collectInSpawnOrder( const TMap& nestedPartMap, SelectFunction&& bSelect )
            {
                vector<pair<uint64, uint64>> orderedList;
                for ( const auto& [objectID, part] : nestedPartMap )
                {
                    if ( bSelect( part ) )
                        orderedList.emplace_back( part._registrationOrder, objectID );
                }
                VectorUtil::sort( orderedList );
                vector<uint64> objectIDs;
                objectIDs.reserve( orderedList.size() );
                for ( const pair<uint64, uint64>& entry : orderedList )
                {
                    objectIDs.push_back( entry.second );
                }
                return objectIDs;
            }
        };
    } // namespace

    SW_SCENE_SUBSYSTEM( PrefabInstanceRegistrySubsystem, DestroyPost, SceneFrameAccess::make( SceneDataKindSet{}, SceneDataKindSet{}, SceneDataKindSet{} ) )

    PrefabInstanceRegistrySubsystem::PrefabInstanceRegistrySubsystem( GameObjectManager& manager )
        : _pManager{ &manager }
        , _nestedPartMap{}
        , _nextRegistration{ 0 }
    {
    }

    void PrefabInstanceRegistrySubsystem::onSceneCleared()
    {
        _nestedPartMap.clear();
    }

    void PrefabInstanceRegistrySubsystem::onObjectsDestroyed( span<const uint64> objectIDs )
    {
        for ( const uint64 objectID : objectIDs )
        {
            _nestedPartMap.erase( objectID );
        }
    }

    void PrefabInstanceRegistrySubsystem::registerNestedPart( uint64 objectID, uint64 ownerObjectID, string_view prefabPath, string_view partKey, uint64 sourceHash )
    {
        PrefabNestedPart& part  = _nestedPartMap[objectID];
        part._ownerObjectID     = ownerObjectID;
        part._registrationOrder = _nextRegistration;
        part._prefabPath        = string{ prefabPath };
        part._partKey           = string{ partKey };
        part._sourceHash        = sourceHash;
        ++_nextRegistration;
    }

    void PrefabInstanceRegistrySubsystem::restoreNestedPart( uint64 objectID, const PrefabNestedPart& part )
    {
        _nestedPartMap[objectID] = part;
        // 복원한 순서보다 뒤에 기록하는 부품이 늘 뒤에 오게 한다.
        _nextRegistration = MathUtil::max( _nextRegistration, part._registrationOrder + 1 );
    }

    bool PrefabInstanceRegistrySubsystem::makePartPath( uint64 objectID, uint64 rootObjectID, string& outPath ) const
    {
        outPath.clear();
        vector<const string*> keys;
        uint64                currentID = objectID;
        // 기록 수보다 깊게 올라가면 고리다(기록을 손으로 고친 경우) — 멈춘다.
        for ( size_t depth = 0; depth <= _nestedPartMap.size(); ++depth )
        {
            if ( currentID == rootObjectID )
            {
                for ( auto keyIt = keys.rbegin(); keyIt != keys.rend(); ++keyIt )
                {
                    outPath = PrefabPartOverride::joinPath( outPath, **keyIt );
                }
                return keys.empty() == false;
            }
            const PrefabNestedPart* pPart = findNestedPart( currentID );
            if ( pPart == nullptr || pPart->_partKey.empty() )
                return false;
            keys.push_back( &pPart->_partKey );
            currentID = pPart->_ownerObjectID;
        }
        return false;
    }

    const PrefabNestedPart* PrefabInstanceRegistrySubsystem::findNestedPart( uint64 objectID ) const
    {
        const auto partIt = _nestedPartMap.find( objectID );
        return ( partIt != _nestedPartMap.end() ) ? &partIt->second : nullptr;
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

    void PrefabInstanceRegistrySubsystem::collectNestedPartsOf( uint64 ownerObjectID, vector<uint64>& outObjectIDs ) const
    {
        outObjectIDs = PrefabInstanceRegistrySubsystemInternal::collectInSpawnOrder( _nestedPartMap, [ownerObjectID]( const PrefabNestedPart& part )
        { return part._ownerObjectID == ownerObjectID; } );
    }

    void PrefabInstanceRegistrySubsystem::collectPartTreeOf( uint64 rootObjectID, vector<uint64>& outObjectIDs ) const
    {
        outObjectIDs.clear();
        // 부품마다 `collectNestedPartsOf` 를 부르면 표를 부품 수만큼 훑고 정렬한다. 한 번 정렬해 소유자별로 나눠 둔다.
        unordered_map<uint64, vector<uint64>> ownerToPart;
        const vector<uint64>                  spawnedList = PrefabInstanceRegistrySubsystemInternal::collectInSpawnOrder( _nestedPartMap, []( const PrefabNestedPart& /*part*/ )
        { return true; } );
        for ( const uint64 objectID : spawnedList )
        {
            ownerToPart[_nestedPartMap.find( objectID )->second._ownerObjectID].push_back( objectID );
        }
        uint64 ownerObjectID = rootObjectID;
        for ( size_t index = 0;; ++index )
        {
            const auto partIt = ownerToPart.find( ownerObjectID );
            if ( partIt != ownerToPart.end() )
                outObjectIDs.insert( outObjectIDs.end(), partIt->second.begin(), partIt->second.end() );
            if ( index >= outObjectIDs.size() )
                break;
            ownerObjectID = outObjectIDs[index];
        }
    }

    void PrefabInstanceRegistrySubsystem::collectAttachedPartsOf( unordered_set<uint64>& inoutObjectIDSet, vector<uint64>& inoutObjectIDs ) const
    {
        // 스폰 순서로 돈다 — 부모 부품이 먼저 들어가야 그 부품의 부품을 알아본다.
        const vector<uint64> objectIDs = PrefabInstanceRegistrySubsystemInternal::collectInSpawnOrder( _nestedPartMap, []( const PrefabNestedPart& /*part*/ )
        { return true; } );
        for ( const uint64 objectID : objectIDs )
        {
            const PrefabNestedPart& part    = _nestedPartMap.find( objectID )->second;
            const bool              bPartOf = inoutObjectIDSet.find( part._ownerObjectID ) != inoutObjectIDSet.end() && inoutObjectIDSet.find( objectID ) == inoutObjectIDSet.end();
            if ( bPartOf == false || isAttachedNestedPart( _pManager->findGameObjectByID( objectID ) ) == false )
                continue;
            inoutObjectIDSet.insert( objectID );
            inoutObjectIDs.push_back( objectID );
        }
    }
} // namespace sw
