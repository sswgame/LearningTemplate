#include "pch.h"

#include "Game/Samples/Hub/Network/HubPickupReplication.h"

#include "Core/Algorithm/NearestTracker.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Layout/ReplicatedLayout.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/PickupComponent.h"
#include "Game/Samples/Hub/Network/HubNetTypeTable.h"
#include "Game/Samples/Hub/Network/HubPawnNetSession.h"

namespace sw
{
    HubPickupReplication::HubPickupReplication()
        : _listSlot{}
        , _remoteTable{}
        , _bytesScratch{}
        , _bOverflowReported{ SW_FALSE }
    {
    }

    void HubPickupReplication::publish( GameObjectManager& manager, HubPawnNetSession& session )
    {
        // 사라진 것의 칸을 먼저 비운다. 이번에 놓인 것이 그 칸을 이어 쓴다
        for ( size_t slotIndex = 0; slotIndex < _listSlot.size(); ++slotIndex )
        {
            ServerSlot&             slot    = _listSlot[slotIndex];
            const GameObject* const pObject = slot._objectID != 0 ? manager.findGameObjectByID( slot._objectID ) : nullptr;
            const bool              bGone   = pObject == nullptr || pObject->isDestroyed();
            if ( slot._objectID == 0 || bGone == false )
                continue;
            session.getInterest().removeNetObject( kHubNetIDRanges._pickups._first + static_cast<uint32>( slotIndex ) );
            slot._objectID = 0;
            ++slot._teleportCount;
        }
        assignSlots( manager );

        const WorldOrigin& origin = manager.getWorldOrigin();
        for ( size_t slotIndex = 0; slotIndex < _listSlot.size(); ++slotIndex )
        {
            const ServerSlot&            slot    = _listSlot[slotIndex];
            const GameObject* const      pObject = slot._objectID != 0 ? manager.findGameObjectByID( slot._objectID ) : nullptr;
            const PickupComponent* const pPickup = pObject != nullptr ? pObject->getComponent<PickupComponent>() : nullptr;
            const SceneComponent* const  pRoot   = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            if ( pPickup == nullptr || pRoot == nullptr )
                continue;
            HubPickupState state;
            state._position      = origin.toAbsolute( pRoot->getWorldPosition() );
            state._name          = pObject->getName().c_str();
            state._prefabPath    = pPickup->getSpawnPrefab();
            state._teleportCount = slot._teleportCount;
            if ( ReplicatedLayout::writeFullBytes( state, _bytesScratch ) == false )
                continue; // 월드 범위 밖으로 떨어졌다. 폰도 닿지 못하는 자리라 보이지 않아도 된다
            const uint32 netObjectID = kHubNetIDRanges._pickups._first + static_cast<uint32>( slotIndex );
            session.getServer().setNetObject( netObjectID, HubNetTypeTable::get<HubPickupNetType>(), _bytesScratch );
            session.getInterest().setNetObjectPosition( netObjectID, AbsolutePosition{ state._position } );
        }
    }

    void HubPickupReplication::assignSlots( GameObjectManager& manager )
    {
        for ( PickupComponent* const pPickup : manager.getComponentRegistry().getAll<PickupComponent>() )
        {
            GameObject& object   = pPickup->getOwner();
            const bool  bDropped = pPickup->getSpawnPrefab().empty() == false && pPickup->getItem().isEmpty() == false;
            const bool  bKnown   = VectorUtil::findBy<&ServerSlot::_objectID>( _listSlot, object.getObjectID() ) != nullptr;
            const bool  bNew     = bDropped && bKnown == false;
            if ( bNew == false || object.isDestroyed() )
                continue;
            ServerSlot* pSlot = VectorUtil::findBy<&ServerSlot::_objectID>( _listSlot, uint64{ 0 } );
            if ( pSlot == nullptr && _listSlot.size() < kHubNetIDRanges._pickups.getCount() )
                pSlot = &_listSlot.emplace_back();
            if ( pSlot == nullptr )
            {
                if ( _bOverflowReported == SW_FALSE )
                    SW_LOG_ERROR_ID( "Hub.TooManyPickups", "[Hub] 바닥에 놓인 것이 상한 %# 개를 넘어, 칸이 빌 때까지 넘은 것을 클라이언트에 보이지 않습니다", kHubNetIDRanges._pickups.getCount() );
                _bOverflowReported = SW_TRUE;
                return;
            }
            pSlot->_objectID = object.getObjectID();
            object.setAlwaysLoaded( true ); // 누가 볼지는 관심 영역이 정한다. 스트리밍 셀이 내리면 버린 아이템이 사라진다
        }
    }

    void HubPickupReplication::applyVisible( GameObjectManager& manager, const ReplicationClient& client, const vector<uint32>& listVisibleNetObjectID )
    {
        _remoteTable.retainVisible( listVisibleNetObjectID, [&manager]( const RemotePickup& remote )
        { manager.destroyGameObject( remote._object ); } );
        for ( const uint32 netObjectID : listVisibleNetObjectID )
        {
            if ( kHubNetIDRanges._pickups.contains( netObjectID ) == false )
                continue;
            const optional<ReplicationClient::NetStateSample<HubPickupState>> sample = client.sampleState<HubPickupState>( netObjectID, HubNetTypeTable::get<HubPickupNetType>() );
            if ( sample.has_value() == false )
                continue;
            const HubPickupState& state   = sample->_from; // 놓인 것은 서 있다. 사이를 보간하지 않는다
            RemotePickup&         remote  = _remoteTable.getOrCreate( netObjectID, [this, &manager, &state]( RemotePickup& added )
            { spawnRemote( manager, state, added ); } );
            const bool            bReused = remote._teleportCount != state._teleportCount || remote._name != state._name;
            if ( bReused )
            {
                manager.destroyGameObject( remote._object );
                spawnRemote( manager, state, remote );
            }
            GameObject* const     pObject = manager.resolveGameObject( remote._object );
            SceneComponent* const pRoot   = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            if ( pRoot != nullptr )
                pRoot->setWorldPosition( manager.getWorldOrigin().toLocal( state._position ) );
        }
    }

    void HubPickupReplication::spawnRemote( GameObjectManager& manager, const HubPickupState& state, RemotePickup& outRemote ) const
    {
        // 세우지 못해도 이름은 적는다. 그래야 프레임마다 다시 세우려 하지 않는다
        GameObject* const pObject = PrefabCache::spawnInScene( manager, state._prefabPath, SpawnLifetime::Derived, "HubRemotePickup" );
        outRemote._object         = pObject != nullptr ? pObject->getHandle() : GameObjectHandle{};
        outRemote._name           = state._name;
        outRemote._teleportCount  = state._teleportCount;
        if ( pObject == nullptr )
        {
            SW_LOG_ERROR_ID( "Hub.PickupNotShown", "[Hub] 서버가 놓은 '%#' 의 프리팹 '%#' 를 세우지 못해 보이지 않습니다", state._name.c_str(), state._prefabPath.c_str() );
            return;
        }
        pObject->setAlwaysLoaded( true ); // 존재는 서버가 정한다
    }

    const string* HubPickupReplication::findNearestName( const GameObjectManager& manager, const float3& localPosition ) const
    {
        NearestTracker<const string*, NearestTie::First> nearest;
        for ( const RemotePickup& remote : _remoteTable.getEntries() )
        {
            const GameObject* const     pObject = manager.resolveGameObject( remote._object );
            const SceneComponent* const pRoot   = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            if ( pRoot != nullptr )
                nearest.offer( float3::getDistance( localPosition, pRoot->getWorldPosition() ), &remote._name );
        }
        return nearest.getBest().value_or( nullptr );
    }

    void HubPickupReplication::stop( GameObjectManager& manager )
    {
        _remoteTable.clear( [&manager]( const RemotePickup& remote )
        { manager.destroyGameObject( remote._object ); } );
        clear();
    }

    void HubPickupReplication::clear()
    {
        _remoteTable.clear( []( const RemotePickup& ) {} );
        _listSlot.clear();
        _bOverflowReported = SW_FALSE;
    }
} // namespace sw
