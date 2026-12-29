#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Party/CoopPawnNetSessionComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/NetObjectTableSubsystem.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Controller/RemoteControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractorComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/PickupComponent.h"

namespace sw
{
    CoopPawnNetSessionComponent::CoopPawnNetSessionComponent( GameObject& owner )
        : SeatNetSessionComponent{ owner }
    {
    }

    int32 CoopPawnNetSessionComponent::getHiddenPickupCount() const
    {
        int32 count = 0;
        for ( const ScenePickup& pickup : _listPickup )
        {
            count += pickup._bHidden == SW_TRUE ? 1 : 0;
        }
        return count;
    }

    int32 CoopPawnNetSessionComponent::getSeatCount() const
    {
        // 넷 자리 0 은 호스트 몫이라 협동 자리보다 하나 많다
        const CoopGroupComponent* const pGroup = getOwner().getComponent<CoopGroupComponent>();
        const int32                     count  = pGroup != nullptr ? static_cast<int32>( pGroup->getSeatCount() ) + 1 : 1;
        return MathUtil::min( count, SeatSessionMessage::kMaxSeatCount );
    }

    void CoopPawnNetSessionComponent::updateServerGame( GameObjectManager& manager, SeatSessionServer& server )
    {
        const CoopGroupComponent* const pGroup = getOwner().getComponent<CoopGroupComponent>();
        if ( pGroup == nullptr )
            return;
        capturePickups( manager );
        publishPickups( manager, server );
        publishDroppedPickups( manager, server );
        const int32 seatCount = getSeatCount();
        _replicationServer.beginUpdate( server.takeActions(), seatCount );
        _listCoopSeat.assign( static_cast<size_t>( seatCount ), CoopPawnNetState::kNoSeat );
        for ( int32 seat = kHostSeat + 1; seat < seatCount; ++seat )
        {
            const optional<int32>            connectionID = server.findConnection( seat );
            const optional<uint32>           coopSeat     = connectionID.has_value() ? pGroup->findSeatOf( *connectionID ) : nullopt;
            RemoteControllerComponent* const pRemote      = coopSeat.has_value() ? pGroup->findRemoteController( *coopSeat ) : nullptr;
            const PawnComponent* const       pPawn        = coopSeat.has_value() ? pGroup->findPawn( *coopSeat ) : nullptr;
            _listCoopSeat[static_cast<size_t>( seat )]    = coopSeat.value_or( CoopPawnNetState::kNoSeat );
            _replicationServer.driveSeat( seat, pRemote, pPawn, server.findInput( seat ), 0u );
        }
    }

    void CoopPawnNetSessionComponent::writeSeatState( GameObjectManager& manager, int32 seat, vector<uint8>& outBytes )
    {
        const CoopGroupComponent* const pGroup = getOwner().getComponent<CoopGroupComponent>();
        if ( pGroup == nullptr )
            return;
        const size_t     slot = static_cast<size_t>( seat );
        CoopPawnNetState state;
        state._serverTick = manager.getSubsystem<SceneNetContextSubsystem>().getServerTick();
        state._inputAck   = _replicationServer.getAppliedInput( seat );
        state._ownSeat    = slot < _listCoopSeat.size() ? _listCoopSeat[slot] : CoopPawnNetState::kNoSeat;
        state._listBody.resize( pGroup->getSeatCount() );
        for ( uint32 coopSeat = 0; coopSeat < pGroup->getSeatCount(); ++coopSeat )
        {
            const PawnComponent* const  pPawn  = pGroup->findPawn( coopSeat );
            const SceneComponent* const pScene = pPawn != nullptr ? pPawn->getOwner().getPrimarySceneComponent() : nullptr;
            if ( pScene == nullptr )
                continue;
            CoopPawnNetState::Body& body = state._listBody[coopSeat];
            body._position               = pScene->getWorldPosition();
            body._yaw                    = OrientationUtil::computeYawFromWorld( pScene->getWorldMatrix() );
            body._bPresent               = SW_TRUE;
        }
        if ( StateIO::writeBytes( state, outBytes ) == false )
            outBytes.clear();
    }

    void CoopPawnNetSessionComponent::updateClientGame( GameObjectManager& manager, SeatSessionClient& client )
    {
        const CoopGroupComponent* const pGroup = getOwner().getComponent<CoopGroupComponent>();
        if ( pGroup == nullptr )
            return;
        capturePickups( manager );
        for ( const SeatRecord& record : client.takeRecords() )
        {
            // 앞 번호(0)는 뺄셈이 감겨 상한 밖이 된다
            const uint32 slot  = record._key - CoopDroppedPickupNetState::kFirstRecordKey;
            bool         bRead = false;
            if ( record._key == CoopPickupNetState::kRecordKey )
            {
                CoopPickupNetState pickups;
                bRead = StateIO::readBytes( record._bytes.data(), record._bytes.size(), pickups );
                if ( bRead )
                    applyPickups( manager, pickups );
            }
            else if ( slot < CoopDroppedPickupNetState::kMaxDropped )
            {
                CoopDroppedPickupNetState dropped;
                bRead = StateIO::readBytes( record._bytes.data(), record._bytes.size(), dropped );
                if ( bRead )
                    applyDroppedPickup( manager, slot, dropped );
            }
            if ( bRead == false )
                SW_LOG_WARNING_ID( "Coop.PickupStateRejected", "협동 파티 픽업 상태(레코드 %#) %# 바이트가 검사를 지나지 못해 버렸습니다", record._key, record._bytes.size() );
        }
        hideGonePickups( manager );
        vector<uint8> bytes;
        if ( client.takeState( bytes ) )
        {
            CoopPawnNetState state;
            if ( StateIO::readBytes( bytes.data(), bytes.size(), state ) )
                applyState( manager, *pGroup, state );
            else
                SW_LOG_WARNING_ID( "Coop.PawnStateRejected", "협동 파티 폰 상태 %# 바이트가 검사를 지나지 못해 버렸습니다", bytes.size() );
        }
        GameObject* const    pOwnBody = findBody( manager, _ownSeat );
        PawnComponent* const pOwnPawn = pOwnBody != nullptr ? pOwnBody->getComponent<PawnComponent>() : nullptr;
        if ( pOwnPawn != nullptr )
        {
            (void)ControlSystem::returnPawnToPlayer( manager, *pOwnPawn, GameObjectHandle{} );
            _replicationClient.sendLocal( manager, client, *pOwnBody, *pOwnPawn );
        }
        _replicationClient.advanceClock( manager );
        for ( size_t seat = 0; seat < _listBodyID.size(); ++seat )
        {
            GameObject* const pBody = findBody( manager, seat );
            if ( seat != _ownSeat && pBody != nullptr )
                _replicationClient.placeRemote( seat, *pBody );
        }
    }

    void CoopPawnNetSessionComponent::applyState( GameObjectManager& manager, const CoopGroupComponent& group, const CoopPawnNetState& state )
    {
        _replicationClient.observeState( state._serverTick );
        _ownSeat               = state._ownSeat;
        const string_view path = group.getPawnPrefab().path();
        _listBodyID.resize( MathUtil::min( static_cast<size_t>( group.getSeatCount() ), state._listBody.size() ), 0u );
        for ( size_t seat = 0; seat < _listBodyID.size(); ++seat )
        {
            const CoopPawnNetState::Body& served = state._listBody[seat];
            GameObject*                   pBody  = findBody( manager, seat );
            if ( served._bPresent == SW_FALSE )
            {
                if ( pBody != nullptr )
                    manager.destroyGameObject( pBody );
                _listBodyID[seat] = 0;
                continue;
            }
            if ( pBody == nullptr )
            {
                const hashed_string name = CoopGroupComponent::makePawnName( static_cast<uint32>( seat ) );
                pBody                    = path.empty() ? nullptr : PrefabCache::spawnInScene( manager, path, SpawnLifetime::Persistent, name.c_str() );
                if ( pBody == nullptr )
                    continue;
                pBody->setTransient( true ); // 존재는 서버가 정한다
                _listBodyID[seat] = pBody->getObjectID();
                if ( InteractorComponent* const pInteractor = pBody->getComponent<InteractorComponent>() )
                    pInteractor->setActive( false ); // 완료 판정은 서버 — 클라이언트가 끝내면 일지 · 쿨다운이 갈린다
                if ( SceneComponent* const pScene = pBody->getPrimarySceneComponent() )
                    pScene->teleportTo( served._position );
            }
            if ( seat == _ownSeat )
                _replicationClient.reconcileLocal( *pBody, served._position, state._inputAck );
            else
                _replicationClient.observeRemote( seat, served._position, served._yaw );
        }
    }

    GameObject* CoopPawnNetSessionComponent::findBody( GameObjectManager& manager, size_t seat ) const
    {
        const bool bSpawned = seat < _listBodyID.size() && _listBodyID[seat] != 0;
        return bSpawned ? manager.findGameObjectByID( _listBodyID[seat] ) : nullptr;
    }

    void CoopPawnNetSessionComponent::capturePickups( GameObjectManager& manager )
    {
        if ( _bPickupCaptured == SW_TRUE )
            return;
        _bPickupCaptured = SW_TRUE;
        for ( const PickupComponent* pPickup : manager.getComponentRegistry().getAll<PickupComponent>() )
        {
            if ( pPickup->getSpawnPrefab().empty() == false )
                continue; // 세이브에서 되살린 떨군 것 — 클라이언트의 씬에는 없다
            const GameObject& object = pPickup->getOwner();
            ScenePickup       pickup;
            pickup._sceneID  = NetObjectTableSubsystem::computeSceneID( object );
            pickup._objectID = object.getObjectID();
            _listPickup.push_back( pickup );
        }
        if ( _listPickup.size() > CoopPickupNetState::kMaxPickups )
            SW_LOG_ERROR_ID( "Coop.TooManyPickups", "씬 픽업 %# 개가 상한 %# 를 넘어 픽업 소멸을 복제하지 않습니다", _listPickup.size(), CoopPickupNetState::kMaxPickups );
    }

    GameObject* CoopPawnNetSessionComponent::findPickup( GameObjectManager& manager, const ScenePickup& pickup )
    {
        GameObject* const pObject = manager.findGameObjectByID( pickup._objectID );
        const bool        bAlive  = pObject != nullptr && pObject->isDestroyed() == false && pObject->getComponent<PickupComponent>() != nullptr;
        return bAlive ? pObject : nullptr;
    }

    void CoopPawnNetSessionComponent::publishPickups( GameObjectManager& manager, SeatSessionServer& server ) const
    {
        // 상한을 넘으면 잘라 보내지 않는다 — 빠진 픽업을 클라이언트가 감춘다
        if ( _listPickup.size() > CoopPickupNetState::kMaxPickups )
            return;
        CoopPickupNetState state;
        for ( const ScenePickup& pickup : _listPickup )
        {
            if ( findPickup( manager, pickup ) != nullptr )
                state._listAliveID.push_back( pickup._sceneID );
        }
        vector<uint8> bytes;
        if ( StateIO::writeBytes( state, bytes ) )
            server.publishRecord( CoopPickupNetState::kRecordKey, bytes );
    }

    void CoopPawnNetSessionComponent::applyPickups( GameObjectManager& manager, const CoopPickupNetState& state )
    {
        for ( ScenePickup& pickup : _listPickup )
        {
            pickup._bGone = VectorUtil::contains( state._listAliveID, pickup._sceneID ) ? SW_FALSE : SW_TRUE;
            if ( pickup._bGone == SW_TRUE || pickup._bHidden == SW_FALSE )
                continue;
            pickup._bHidden = SW_FALSE;
            if ( GameObject* const pObject = findPickup( manager, pickup ) )
                pObject->setActive( true );
        }
    }

    void CoopPawnNetSessionComponent::hideGonePickups( GameObjectManager& manager )
    {
        for ( ScenePickup& pickup : _listPickup )
        {
            GameObject* const pObject = pickup._bGone == SW_TRUE ? findPickup( manager, pickup ) : nullptr;
            if ( pObject == nullptr || pObject->isActiveSelf() == false )
                continue;
            pObject->setActive( false );
            pickup._bHidden = SW_TRUE;
        }
    }

    void CoopPawnNetSessionComponent::publishDroppedPickups( GameObjectManager& manager, SeatSessionServer& server )
    {
        const auto publish = [&server]( size_t slot, const CoopDroppedPickupNetState& state )
        {
            vector<uint8> bytes;
            if ( StateIO::writeBytes( state, bytes ) )
                server.publishRecord( CoopDroppedPickupNetState::kFirstRecordKey + static_cast<uint32>( slot ), bytes );
        };
        // 사라진 것의 칸을 먼저 비운다 — 이번에 떨군 것이 그 칸을 이어 쓴다
        for ( size_t slot = 0; slot < _listDropped.size(); ++slot )
        {
            uint64&                 objectID = _listDropped[slot]._serverObjectID;
            const GameObject* const pObject  = objectID != 0 ? manager.findGameObjectByID( objectID ) : nullptr;
            const bool              bGone    = pObject == nullptr || pObject->isDestroyed();
            if ( objectID == 0 || bGone == false )
                continue;
            objectID = 0;
            publish( slot, CoopDroppedPickupNetState{} );
        }
        for ( const PickupComponent* pPickup : manager.getComponentRegistry().getAll<PickupComponent>() )
        {
            const GameObject& object   = pPickup->getOwner();
            const bool        bDropped = pPickup->getSpawnPrefab().empty() == false && pPickup->getItem().isEmpty() == false;
            const bool        bKnown   = VectorUtil::findBy<&DroppedSlot::_serverObjectID>( _listDropped, object.getObjectID() ) != nullptr;
            const bool        bNew     = bDropped && bKnown == false;
            if ( bNew == false || object.isDestroyed() )
                continue;
            size_t slot = 0;
            while ( slot < _listDropped.size() && _listDropped[slot]._serverObjectID != 0 )
            {
                ++slot;
            }
            if ( slot == CoopDroppedPickupNetState::kMaxDropped )
            {
                if ( _bDroppedOverflowReported == SW_FALSE )
                    SW_LOG_ERROR_ID( "Coop.TooManyDroppedPickups", "떨군 픽업이 상한 %# 개를 넘어, 칸이 빌 때까지 넘은 것을 클라이언트에 보이지 않습니다", CoopDroppedPickupNetState::kMaxDropped );
                _bDroppedOverflowReported = SW_TRUE;
                return;
            }
            if ( slot == _listDropped.size() )
                _listDropped.emplace_back();
            _listDropped[slot]._serverObjectID = object.getObjectID();
            const SceneComponent* const pScene = object.getPrimarySceneComponent();
            CoopDroppedPickupNetState   state;
            state._serverObjectID = object.getObjectID();
            state._prefabPath     = pPickup->getSpawnPrefab();
            state._item           = pPickup->getItem();
            if ( pScene != nullptr )
                state._position = manager.getWorldOrigin().toAbsolute( pScene->getWorldPosition() );
            publish( slot, state );
        }
    }

    void CoopPawnNetSessionComponent::applyDroppedPickup( GameObjectManager& manager, size_t slot, const CoopDroppedPickupNetState& state )
    {
        if ( slot >= _listDropped.size() )
            _listDropped.resize( slot + 1 );
        DroppedSlot& entry = _listDropped[slot];
        if ( entry._serverObjectID == state._serverObjectID )
            return;
        GameObject* const pOld = entry._localObjectID != 0 ? manager.findGameObjectByID( entry._localObjectID ) : nullptr;
        if ( pOld != nullptr )
            manager.destroyGameObject( pOld );
        entry = DroppedSlot{ state._serverObjectID, 0 };
        if ( state._serverObjectID == 0 )
            return;
        GameObject* const pObject = PickupComponent::spawn( manager, state._prefabPath, state._item, manager.getWorldOrigin().toLocal( state._position ) ); // 못 세우면 까닭을 남긴다
        if ( pObject == nullptr )
            return;
        pObject->setTransient( true ); // 존재는 서버가 정한다
        entry._localObjectID = pObject->getObjectID();
    }
} // namespace sw
