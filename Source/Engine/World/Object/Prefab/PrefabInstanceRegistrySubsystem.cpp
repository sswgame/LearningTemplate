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
            static vector<uint64> collectInSpawnOrder( const TMap& mapNestedPart, SelectFunction&& bSelect )
            {
                vector<pair<uint64, uint64>> listOrdered;
                for ( const auto& [objectID, part] : mapNestedPart )
                {
                    if ( bSelect( part ) )
                        listOrdered.emplace_back( part._registrationOrder, objectID );
                }
                VectorUtil::sort( listOrdered );
                vector<uint64> listObjectID;
                listObjectID.reserve( listOrdered.size() );
                for ( const pair<uint64, uint64>& entry : listOrdered )
                {
                    listObjectID.push_back( entry.second );
                }
                return listObjectID;
            }
        };
    } // namespace

    SW_SCENE_SUBSYSTEM( PrefabInstanceRegistrySubsystem, DestroyPost, SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{} ) )

    PrefabInstanceRegistrySubsystem::PrefabInstanceRegistrySubsystem( GameObjectManager& manager )
        : _pManager{ &manager }
        , _mapNestedPart{}
        , _nextRegistration{ 0 }
    {
    }

    void PrefabInstanceRegistrySubsystem::onSceneCleared()
    {
        _mapNestedPart.clear();
    }

    void PrefabInstanceRegistrySubsystem::onObjectsDestroyed( span<const uint64> listObjectID )
    {
        for ( const uint64 objectID : listObjectID )
        {
            _mapNestedPart.erase( objectID );
        }
    }

    void PrefabInstanceRegistrySubsystem::registerNestedPart( uint64 objectID, uint64 ownerObjectID, string_view prefabPath, string_view partKey, uint64 sourceHash )
    {
        PrefabNestedPart& part  = _mapNestedPart[objectID];
        part._ownerObjectID     = ownerObjectID;
        part._registrationOrder = _nextRegistration;
        part._prefabPath        = string{ prefabPath };
        part._partKey           = string{ partKey };
        part._sourceHash        = sourceHash;
        ++_nextRegistration;
    }

    void PrefabInstanceRegistrySubsystem::restoreNestedPart( uint64 objectID, const PrefabNestedPart& part )
    {
        _mapNestedPart[objectID] = part;
        // 복원한 순서보다 뒤에 기록하는 부품이 늘 뒤에 오게 한다.
        _nextRegistration = MathUtil::max( _nextRegistration, part._registrationOrder + 1 );
    }

    bool PrefabInstanceRegistrySubsystem::tryMakePartPath( uint64 objectID, uint64 rootObjectID, string& outPath ) const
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
        outListObjectID = PrefabInstanceRegistrySubsystemInternal::collectInSpawnOrder( _mapNestedPart, [ownerObjectID]( const PrefabNestedPart& part )
        { return part._ownerObjectID == ownerObjectID; } );
    }

    void PrefabInstanceRegistrySubsystem::collectPartTreeOf( uint64 rootObjectID, vector<uint64>& outListObjectID ) const
    {
        outListObjectID.clear();
        // 부품마다 `collectNestedPartsOf` 를 부르면 표를 부품 수만큼 훑고 정렬한다. 한 번 정렬해 소유자별로 나눠 둔다.
        unordered_map<uint64, vector<uint64>> mapOwnerToPart;
        const vector<uint64>                  listSpawned = PrefabInstanceRegistrySubsystemInternal::collectInSpawnOrder( _mapNestedPart, []( const PrefabNestedPart& /*part*/ )
        { return true; } );
        for ( const uint64 objectID : listSpawned )
        {
            mapOwnerToPart[_mapNestedPart.find( objectID )->second._ownerObjectID].push_back( objectID );
        }
        uint64 ownerObjectID = rootObjectID;
        for ( size_t index = 0;; ++index )
        {
            const auto partIt = mapOwnerToPart.find( ownerObjectID );
            if ( partIt != mapOwnerToPart.end() )
                outListObjectID.insert( outListObjectID.end(), partIt->second.begin(), partIt->second.end() );
            if ( index >= outListObjectID.size() )
                break;
            ownerObjectID = outListObjectID[index];
        }
    }

    void PrefabInstanceRegistrySubsystem::collectAttachedPartsOf( unordered_set<uint64>& inoutUniqueObjectID, vector<uint64>& inoutListObjectID ) const
    {
        // 스폰 순서로 돈다 — 부모 부품이 먼저 들어가야 그 부품의 부품을 알아본다.
        const vector<uint64> listObjectID = PrefabInstanceRegistrySubsystemInternal::collectInSpawnOrder( _mapNestedPart, []( const PrefabNestedPart& /*part*/ )
        { return true; } );
        for ( const uint64 objectID : listObjectID )
        {
            const PrefabNestedPart& part    = _mapNestedPart.find( objectID )->second;
            const bool              bPartOf = ContainerUtil::contains( inoutUniqueObjectID, part._ownerObjectID ) && ContainerUtil::contains( inoutUniqueObjectID, objectID ) == false;
            if ( bPartOf == false || isAttachedNestedPart( _pManager->findGameObjectByID( objectID ) ) == false )
                continue;
            inoutUniqueObjectID.insert( objectID );
            inoutListObjectID.push_back( objectID );
        }
    }
} // namespace sw
