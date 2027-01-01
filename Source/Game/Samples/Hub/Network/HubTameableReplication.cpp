#include "pch.h"

#include "Game/Samples/Hub/Network/HubTameableReplication.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Feature/Network/NetClientServer/PawnNetSession.h"
#include "Game/Framework/Runtime/Base/Random/WorldSeed.h"
#include "Game/Framework/Runtime/Character/Movement/CharacterMovementComponent.h"
#include "Game/Framework/Runtime/Gameplay/Character/CharacterSpawner.h"
#include "Game/Samples/Hub/Network/HubNetTypeTable.h"

namespace sw
{
    void HubTameableReplication::publish( const Component& world, GameObjectManager& manager, PawnNetSession& session, const AssetRef<CharacterCatalog>& catalog, const vector<HubWildCreatureDef>& listCreature,
                                          const vector<HubAvatarBody>& listBody )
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
                // 서버 월드라 부를 때마다 새 난수가 나온다. 고정 씨앗은 혼자 하는 판의 몫이고 여기서는 쓰이지 않는다.
                const uint32                    seed   = WorldSeed::makeForWorld( world, static_cast<uint32>( slotIndex ) + 1u ).getValue();
                const optional<CharacterRecord> record = CharacterRecord::tryRoll( catalog, listCreature[slotIndex]._character, seed );
                slot._object                           = record.has_value() ? spawnBody( manager, *record, "HubCreature", origin.toLocal( listCreature[slotIndex]._position ), false ) : GameObjectHandle{};
                slot._bRefused                         = slot._object.isValid() ? SW_FALSE : SW_TRUE;
                ++slot._teleportCount;
                pObject   = manager.resolveGameObject( slot._object );
                pTameable = pObject != nullptr ? pObject->getComponent<TameableComponent>() : nullptr;
                pOwner    = nullptr;
            }
            const SceneComponent* const             pRoot     = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            const CharacterMovementComponent* const pMovement = pObject != nullptr ? pObject->getComponent<CharacterMovementComponent>() : nullptr;
            const bool                              bHasBody  = pRoot != nullptr && pMovement != nullptr;
            if ( pTameable == nullptr || bHasBody == false )
                continue;
            HubTameableState state;
            state._position      = origin.toAbsolute( pRoot->getWorldPosition() );
            state._yaw           = MathUtil::wrapAngle( pMovement->getFacingYaw() );
            state._look          = CharacterLookState::capture( *pObject );
            state._tamed         = pTameable->makeState( pTameable->findHealthRatio().value_or( 1.0f ) ); // 어트리뷰트가 열리기 전의 야생은 온전하다
            state._ownerAvatarID = pOwner != nullptr ? pOwner->_avatarID : 0;
            state._teleportCount = slot._teleportCount;
            // 월드 범위 밖으로 떨어진 것은 싣지 않는다
            (void)session.publishNetObject( kHubNetIDRanges._tameables._first + static_cast<uint32>( slotIndex ), HubNetTypeTable::get<HubTameableNetType>(), state, AbsolutePosition{ state._position } );
        }
    }

    void HubTameableReplication::applyVisible( GameObjectManager& manager, const ReplicationClient& client, const AssetRef<CharacterCatalog>& catalog, const vector<HubWildCreatureDef>& listCreature,
                                               const vector<HubAvatarBody>& listBody, const vector<uint32>& listVisibleNetObjectID )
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
            const auto             spawn    = [&manager, &catalog, &listCreature, &shown, &position, slotIndex]( RemoteCreature& remote )
            {
                remote._object = spawnBody( manager, shown._look.makeRecord( catalog, listCreature[slotIndex]._character ), "HubRemoteCreature", position, true );
                remote._appliedWorn.reset();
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
            const bool bSameWorn = remote._appliedWorn.has_value() && *remote._appliedWorn == shown._look._listWorn;
            if ( bSameWorn == false && shown._look.wearOn( *pObject ) )
                remote._appliedWorn = shown._look._listWorn;
            const HubAvatarBody* const pOwner = VectorUtil::findBy<&HubAvatarBody::_avatarID>( listBody, shown._ownerAvatarID );
            pObject->getComponent<TameableComponent>()->applyReplicated( pOwner != nullptr ? pOwner->_object : GameObjectHandle{}, shown._tamed, shown._ownerAvatarID != 0 );
        }
    }

    GameObjectHandle HubTameableReplication::spawnBody( GameObjectManager& manager, const CharacterRecord& record, const utf8* pName, const float3& localPosition, bool bNetDriven )
    {
        GameObject* const pObject = record.spawn( manager, localPosition, SpawnLifetime::Derived, pName );
        if ( pObject == nullptr )
            return GameObjectHandle{}; // 까닭은 스포너가 알렸다
        CharacterMovementComponent* const pMovement = pObject->getComponent<CharacterMovementComponent>();
        if ( pMovement == nullptr || pObject->getComponent<TameableComponent>() == nullptr )
        {
            SW_LOG_ERROR_ID( "Hub.CreaturePrefabInvalid", "[Hub] 생물 '%#' 의 몸에 CharacterMovementComponent · TameableComponent 가 모두 있어야 한다 - 그 생물을 세우지 않는다", record._identity._characterID.c_str() );
            manager.destroyGameObject( pObject );
            return GameObjectHandle{};
        }
        pObject->setAlwaysLoaded( true ); // 존재는 서버가 정한다
        pMovement->setNetDriven( bNetDriven );
        pObject->getPrimarySceneComponent()->teleportTo( localPosition ); // 지나온 길이 아니라 새로 선 자리다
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
