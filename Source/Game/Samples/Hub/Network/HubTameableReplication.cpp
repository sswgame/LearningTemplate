#include "pch.h"

#include "Game/Samples/Hub/Network/HubTameableReplication.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Data/Serialization/Layout/ReplicatedLayout.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/PawnNetSession.h"
#include "Game/Framework/Runtime/Character/Movement/CharacterMovementComponent.h"
#include "Game/Samples/Hub/Network/HubNetTypeTable.h"

namespace sw
{
    void HubTameableReplication::publish( GameObjectManager& manager, PawnNetSession& session, const vector<HubWildCreatureDef>& listCreature, const vector<HubAvatarBody>& listBody )
    {
        const WorldOrigin& origin = manager.getWorldOrigin();
        _listSlot.resize( listCreature.size() ); // 수는 `startRole` 이 id 범위 안으로 확인했다
        for ( size_t slotIndex = 0; slotIndex < _listSlot.size(); ++slotIndex )
        {
            ServerSlot&              slot      = _listSlot[slotIndex];
            GameObject*              pObject   = manager.resolveGameObject( slot._object );
            const TameableComponent* pTameable = pObject != nullptr ? pObject->getComponent<TameableComponent>() : nullptr;
            const HubAvatarBody*     pOwner    = pTameable != nullptr && pTameable->isTamed() ? VectorUtil::findBy<&HubAvatarBody::_object>( listBody, pTameable->getTamer() ) : nullptr;
            const bool               bLeft     = pTameable != nullptr && pTameable->isTamed() && pOwner == nullptr;
            if ( bLeft )
                manager.destroyGameObject( pObject );
            const bool bGone = pTameable == nullptr || pObject->isDestroyed();
            if ( bGone && slot._bRefused == SW_FALSE )
            {
                slot._object   = spawnBody( manager, listCreature[slotIndex], "HubCreature", origin.toLocal( listCreature[slotIndex]._position ), false );
                slot._bRefused = slot._object.isValid() ? SW_FALSE : SW_TRUE;
                ++slot._teleportCount;
                pObject   = manager.resolveGameObject( slot._object );
                pTameable = pObject != nullptr ? pObject->getComponent<TameableComponent>() : nullptr;
                pOwner    = nullptr;
            }
            const uint32                            netObjectID = kHubNetIDRanges._tameables._first + static_cast<uint32>( slotIndex );
            const SceneComponent* const             pRoot       = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            const CharacterMovementComponent* const pMovement   = pObject != nullptr ? pObject->getComponent<CharacterMovementComponent>() : nullptr;
            const bool                              bHasBody    = pRoot != nullptr && pMovement != nullptr;
            if ( pTameable == nullptr || bHasBody == false )
                continue;
            HubTameableState state;
            state._position      = origin.toAbsolute( pRoot->getWorldPosition() );
            state._yaw           = MathUtil::wrapAngle( pMovement->getFacingYaw() );
            state._tamed         = pTameable->makeRecord( pTameable->findHealthRatio().value_or( 1.0f ) ); // 어트리뷰트가 열리기 전의 야생은 온전하다
            state._ownerAvatarID = pOwner != nullptr ? pOwner->_avatarID : 0;
            state._teleportCount = slot._teleportCount;
            if ( ReplicatedLayout::writeFullBytes( state, _bytesScratch ) == false )
                continue; // 월드 범위 밖으로 떨어졌다
            session.getServer().setNetObject( netObjectID, HubNetTypeTable::get<HubTameableNetType>(), _bytesScratch );
            session.getInterest().setNetObjectPosition( netObjectID, AbsolutePosition{ state._position } );
        }
    }

    void HubTameableReplication::applyVisible( GameObjectManager& manager, const ReplicationClient& client, const vector<HubWildCreatureDef>& listCreature, const vector<HubAvatarBody>& listBody,
                                               const vector<uint32>& listVisibleNetObjectID )
    {
        _remoteTable.retainVisible( listVisibleNetObjectID, [&manager]( const RemoteCreature& remote )
        { manager.destroyGameObject( remote._object ); } );
        for ( const uint32 netObjectID : listVisibleNetObjectID )
        {
            const size_t slotIndex = static_cast<size_t>( netObjectID ) - kHubNetIDRanges._tameables._first;
            if ( kHubNetIDRanges._tameables.contains( netObjectID ) == false || slotIndex >= listCreature.size() )
                continue;
            const optional<ReplicationClient::NetStateSample<HubTameableState>> sample = client.sampleState<HubTameableState>( netObjectID, HubNetTypeTable::get<HubTameableNetType>() );
            if ( sample.has_value() == false )
                continue;
            const HubTameableState shown    = sample->_ratio.choose( sample->_from, sample->_to );
            const float3           position = manager.getWorldOrigin().toLocal( sample->_ratio.interpolate( sample->_from._position, sample->_to._position ) );
            const auto             spawn    = [&manager, &listCreature, &shown, &position, slotIndex]( RemoteCreature& remote )
            {
                remote._object        = spawnBody( manager, listCreature[slotIndex], "HubRemoteCreature", position, true );
                remote._teleportCount = shown._teleportCount;
            };
            RemoteCreature& remote = _remoteTable.getOrCreate( netObjectID, spawn );
            if ( remote._teleportCount != shown._teleportCount )
            {
                manager.destroyGameObject( remote._object ); // 같은 자리에 다시 선 다른 생물이다
                spawn( remote );
            }
            GameObject* const pObject = manager.resolveGameObject( remote._object );
            if ( pObject == nullptr )
                continue; // 세우지 못했다(오류는 `spawnBody` 가 알렸다)
            pObject->getPrimarySceneComponent()->setWorldPosition( position );
            pObject->getComponent<CharacterMovementComponent>()->setFacingYaw( sample->_ratio.interpolateAngle( sample->_from._yaw, sample->_to._yaw ) );
            const HubAvatarBody* const pOwner = VectorUtil::findBy<&HubAvatarBody::_avatarID>( listBody, shown._ownerAvatarID );
            pObject->getComponent<TameableComponent>()->applyReplicated( pOwner != nullptr ? pOwner->_object : GameObjectHandle{}, shown._tamed, shown._ownerAvatarID != 0 );
        }
    }

    GameObjectHandle HubTameableReplication::spawnBody( GameObjectManager& manager, const HubWildCreatureDef& def, const utf8* pName, const float3& localPosition, bool bNetDriven )
    {
        GameObject* const                 pObject   = PrefabCache::spawnInScene( manager, def._prefab.path(), SpawnLifetime::Derived, pName );
        SceneComponent* const             pRoot     = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
        CharacterMovementComponent* const pMovement = pObject != nullptr ? pObject->getComponent<CharacterMovementComponent>() : nullptr;
        const bool                        bTameable = pObject != nullptr && pObject->getComponent<TameableComponent>() != nullptr;
        const bool                        bHasBody  = pRoot != nullptr && pMovement != nullptr;
        if ( bTameable == false || bHasBody == false )
        {
            SW_LOG_ERROR_ID( "Hub.CreaturePrefabInvalid", "[Hub] 생물 프리팹 '%#' 에 루트 · CharacterMovementComponent · TameableComponent 가 모두 있어야 한다 - 그 생물을 세우지 않는다", def._prefab.path().c_str() );
            manager.destroyGameObject( pObject );
            return GameObjectHandle{};
        }
        pObject->setAlwaysLoaded( true ); // 존재는 서버가 정한다
        pMovement->setNetDriven( bNetDriven );
        pRoot->teleportTo( localPosition );
        return pObject->getHandle();
    }

    void HubTameableReplication::stop( GameObjectManager& manager )
    {
        for ( const ServerSlot& slot : _listSlot )
        {
            manager.destroyGameObject( slot._object );
        }
        _remoteTable.clear( [&manager]( const RemoteCreature& remote )
        { manager.destroyGameObject( remote._object ); } );
        clear();
    }

    void HubTameableReplication::clear()
    {
        _remoteTable.clear( []( const RemoteCreature& ) {} );
        _listSlot.clear();
    }
} // namespace sw
