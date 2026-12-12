#include "pch.h"

#include "Engine/Object/GameObject/Subsystem/NetObjectTableSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Hash/Hash.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/SceneIterationKey.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"

#include <algorithm>

namespace sw
{
    SW_SCENE_SUBSYSTEM( NetObjectTableSubsystem, FlushEnd, SceneFrameAccess::make( SceneDataKindSet{}, SceneDataKindSet{}, SceneDataKindSet{ SceneDataKind::Structure } ) )

    NetObjectTableSubsystem::NetObjectTableSubsystem( GameObjectManager& manager )
        : _pManager{ &manager }
        , _listScene{}
        , _listSpawned{}
        , _mapSpawnedNetID{}
        , _spawnedSerialAllocator{}
        , _spawnedRevision{ 0 }
    {
    }

    void NetObjectTableSubsystem::onSceneCleared()
    {
        _listScene.clear();
        _listSpawned.clear();
        _mapSpawnedNetID.clear();
        _spawnedSerialAllocator = {};
        ++_spawnedRevision;
    }

    NetObjectID NetObjectTableSubsystem::computeSceneID( const GameObject& object )
    {
        const hashed_string name    = object.getName();
        const uint64        hash    = Hash::compute( name.c_str(), name.size(), TextCase::IgnoreCase );
        const NetObjectID   sceneID = ( hash >> 2 ) << 1; // 맨 아래(생성 비트)를 비우고 위 두 비트를 버려 9 바이트 가변 길이 정수에 든다
        return sceneID != 0 ? sceneID : NetObjectID{ 2 };
    }

    void NetObjectTableSubsystem::captureSceneObjects( const SceneIterationKey& key )
    {
        // 지워진 오브젝트의 씬 번호는 놓는다. 같은 이름으로 다시 선 오브젝트(하위 레벨 · 셀 재입장)가 그 번호를 받아야 하고, 남겨 두면 겹침으로 보고 둘 다 복제를 잃는다.
        // 지우는 길(셀 · 하위 레벨 내리기, destroyGameObject)마다 알리지 않고 잡는 자리 하나에서 거른다. 겹친 번호는 이름을 고칠 때까지 남긴다.
        (void)VectorUtil::removeIf( _listScene, [this]( const Entry& entry )
        {
            const GameObject* pObject = _pManager->resolveGameObject( entry._object );
            return entry._bAmbiguous == SW_FALSE && ( pObject == nullptr || pObject->isPendingDestroy() );
        } );

        vector<GameObject*> listObject;
        _pManager->getAllGameObjects( key, listObject );
        // 이미 번호가 있는 오브젝트(씬 · 생성)를 한 번 모아 정렬한다 — 오브젝트마다 두 목록을 선형으로 훑지 않는다(오브젝트 N 개에 O(N log N)).
        vector<GameObjectHandle> listKnown;
        listKnown.reserve( _listScene.size() + _listSpawned.size() );
        for ( const Entry& entry : _listScene )
        {
            listKnown.push_back( entry._object );
        }
        for ( const Entry& entry : _listSpawned )
        {
            listKnown.push_back( entry._object );
        }
        VectorUtil::sort( listKnown );

        // 새 씬 번호는 모았다가 정렬해 한 번에 끼운다(하나씩 끼우면 목록 뒤쪽을 매번 옮겨 O(N²)). 이 호출 안에서 새로 잡은 번호끼리 겹치면 해시 표로 가린다.
        // 겹친 번호는 먼저 만난 오브젝트의 항목이 모호 표시를 달고 남는다(하나씩 끼울 때와 같다).
        vector<Entry>                      listNew;
        unordered_map<NetObjectID, uint32> mapNewIndex;
        for ( GameObject* pObject : listObject )
        {
            const GameObjectHandle handle = pObject->getHandle();
            const bool             bKnown = std::binary_search( listKnown.begin(), listKnown.end(), handle );
            if ( bKnown || pObject->isPendingDestroy() )
                continue;
            const NetObjectID sceneID = computeSceneID( *pObject );
            const auto        it      = std::lower_bound( _listScene.begin(), _listScene.end(), sceneID, []( const Entry& entry, NetObjectID id )
                        { return entry._netID < id; } );
            if ( it != _listScene.end() && it->_netID == sceneID )
            {
                // 같은 번호(같은 이름 또는 해시 충돌) — 어느 쪽에도 주지 않는다. 다른 오브젝트에 조용히 묶이면 복제가 엉뚱한 오브젝트를 움직인다.
                if ( it->_bAmbiguous == SW_FALSE )
                    SW_LOG_ERROR_ID( "NetObjectTableSubsystem.NetObjectSharesScene", "Net object '%#' shares its scene id %# with another object - give replicated scene objects unique names", pObject->getName().c_str(), sceneID );
                it->_bAmbiguous = SW_TRUE;
                continue;
            }
            const auto itNew = mapNewIndex.find( sceneID );
            if ( itNew != mapNewIndex.end() )
            {
                Entry& earlier = listNew[itNew->second];
                if ( earlier._bAmbiguous == SW_FALSE )
                    SW_LOG_ERROR_ID( "NetObjectTableSubsystem.NetObjectSharesScene", "Net object '%#' shares its scene id %# with another object - give replicated scene objects unique names", pObject->getName().c_str(), sceneID );
                earlier._bAmbiguous = SW_TRUE;
                continue;
            }
            Entry entry{};
            entry._netID  = sceneID;
            entry._object = handle;
            mapNewIndex.emplace( sceneID, static_cast<uint32>( listNew.size() ) );
            listNew.push_back( entry );
        }
        if ( listNew.empty() )
            return;
        const auto byNetID = []( const Entry& left, const Entry& right )
        { return left._netID < right._netID; };
        VectorUtil::sort( listNew, byNetID );
        const size_t oldCount = _listScene.size();
        _listScene.reserve( oldCount + listNew.size() );
        for ( const Entry& entry : listNew )
        {
            _listScene.push_back( entry );
        }
        std::inplace_merge( _listScene.begin(), _listScene.begin() + oldCount, _listScene.end(), byNetID );
    }

    const NetObjectTableSubsystem::Entry* NetObjectTableSubsystem::findSceneEntry( NetObjectID netID ) const
    {
        const auto it = std::lower_bound( _listScene.begin(), _listScene.end(), netID, []( const Entry& entry, NetObjectID id )
        { return entry._netID < id; } );
        return ( it != _listScene.end() && it->_netID == netID ) ? &*it : nullptr;
    }

    const NetObjectTableSubsystem::Entry* NetObjectTableSubsystem::findSpawnedEntryByObject( GameObjectHandle object ) const
    {
        const auto itNetID = _mapSpawnedNetID.find( object );
        if ( itNetID == _mapSpawnedNetID.end() )
            return nullptr;
        const NetObjectID netID = itNetID->second;
        const auto        it    = std::lower_bound( _listSpawned.begin(), _listSpawned.end(), netID, []( const Entry& entry, NetObjectID id )
                  { return entry._netID < id; } );
        return ( it != _listSpawned.end() && it->_netID == netID ) ? &*it : nullptr;
    }

    NetObjectID NetObjectTableSubsystem::findID( const GameObject& object ) const
    {
        const Entry* pSpawned = findSpawnedEntryByObject( object.getHandle() );
        if ( pSpawned != nullptr )
            return pSpawned->_netID;
        const Entry* pScene  = findSceneEntry( computeSceneID( object ) );
        const bool   bIsThis = pScene != nullptr && pScene->_bAmbiguous == SW_FALSE && pScene->_object == object.getHandle();
        return bIsThis ? pScene->_netID : NetObjectID{ 0 };
    }

    GameObject* NetObjectTableSubsystem::findObject( NetObjectID netID ) const
    {
        if ( netID == 0 )
            return nullptr;
        if ( ( netID & kSpawnedBit ) != 0 )
        {
            const auto it = std::lower_bound( _listSpawned.begin(), _listSpawned.end(), netID, []( const Entry& entry, NetObjectID id )
            { return entry._netID < id; } );
            return ( it != _listSpawned.end() && it->_netID == netID ) ? _pManager->resolveGameObject( it->_object ) : nullptr;
        }
        const Entry* pScene = findSceneEntry( netID );
        if ( pScene == nullptr || pScene->_bAmbiguous == SW_TRUE )
            return nullptr;
        return _pManager->resolveGameObject( pScene->_object );
    }

    NetObjectID NetObjectTableSubsystem::registerSpawned( GameObject& object )
    {
        const Entry* pExisting = findSpawnedEntryByObject( object.getHandle() );
        if ( pExisting != nullptr )
            return pExisting->_netID;
        Entry entry{};
        entry._netID  = ( _spawnedSerialAllocator.allocate() << 1 ) | kSpawnedBit;
        entry._object = object.getHandle();
        const auto it = std::lower_bound( _listSpawned.begin(), _listSpawned.end(), entry._netID, []( const Entry& other, NetObjectID id )
        { return other._netID < id; } );
        (void)_listSpawned.insert( it, entry );
        _mapSpawnedNetID.emplace( entry._object, entry._netID );
        ++_spawnedRevision;
        return entry._netID;
    }

    bool NetObjectTableSubsystem::registerSpawnedWithID( NetObjectID netID, GameObject& object )
    {
        if ( ( netID & kSpawnedBit ) == 0 || netID == kSpawnedBit )
        {
            SW_LOG_ERROR_ID( "NetObjectTableSubsystem.NetObjectCannotBound", "Net object '%#' cannot be bound to %# - it is not a spawned id", object.getName().c_str(), netID );
            return false;
        }
        const Entry* pOwn = findSpawnedEntryByObject( object.getHandle() );
        if ( pOwn != nullptr )
        {
            if ( pOwn->_netID == netID )
                return true;
            SW_LOG_ERROR_ID( "NetObjectTableSubsystem.NetObjectAlreadySpawned", "Net object '%#' already has spawned id %# - cannot bind it to %#", object.getName().c_str(), pOwn->_netID, netID );
            return false;
        }
        const auto it = std::lower_bound( _listSpawned.begin(), _listSpawned.end(), netID, []( const Entry& entry, NetObjectID id )
        { return entry._netID < id; } );
        if ( it != _listSpawned.end() && it->_netID == netID )
        {
            // 묶였던 오브젝트가 지워졌으면 새 오브젝트로 바꾼다(서버가 같은 번호를 다시 알린다 — 늦은 참가 · 재접속).
            if ( _pManager->resolveGameObject( it->_object ) != nullptr )
            {
                SW_LOG_ERROR_ID( "NetObjectTableSubsystem.SpawnedNetIdAlready", "Spawned net id %# is already bound to another object - '%#' was not bound", netID, object.getName().c_str() );
                return false;
            }
            (void)_mapSpawnedNetID.erase( it->_object );
            it->_object = object.getHandle();
            _mapSpawnedNetID.emplace( it->_object, netID );
            ++_spawnedRevision;
            return true;
        }
        Entry entry{};
        entry._netID  = netID;
        entry._object = object.getHandle();
        (void)_listSpawned.insert( it, entry );
        _mapSpawnedNetID.emplace( entry._object, entry._netID );
        ++_spawnedRevision;
        return true;
    }

    void NetObjectTableSubsystem::unregisterSpawned( const GameObject& object )
    {
        const GameObjectHandle handle = object.getHandle();
        const Entry*           pEntry = findSpawnedEntryByObject( handle );
        if ( pEntry == nullptr )
            return;
        _listSpawned.erase( _listSpawned.begin() + ( pEntry - _listSpawned.data() ) );
        (void)_mapSpawnedNetID.erase( handle );
        ++_spawnedRevision;
    }

    void NetObjectTableSubsystem::collectObjects( vector<GameObject*>& outListObject ) const
    {
        outListObject.clear();
        for ( const vector<Entry>* pList : { &_listScene, &_listSpawned } )
        {
            for ( const Entry& entry : *pList )
            {
                GameObject* pObject = entry._bAmbiguous == SW_TRUE ? nullptr : _pManager->resolveGameObject( entry._object );
                if ( pObject != nullptr )
                    outListObject.push_back( pObject );
            }
        }
    }
} // namespace sw
