#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Party/CoopPawnNetSessionComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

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
#include "Game/Framework/Runtime/Gameplay/Inventory/PickupComponent.h"

namespace sw
{
    CoopPawnNetSessionComponent::CoopPawnNetSessionComponent( GameObject& owner )
        : SeatNetSessionComponent{ owner }
    {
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
        const int32 seatCount = getSeatCount();
        _feed.beginUpdate( server.takeActions(), seatCount );
        _listCoopSeat.assign( static_cast<size_t>( seatCount ), CoopPawnNetState::kNoSeat );
        for ( int32 seat = kHostSeat + 1; seat < seatCount; ++seat )
        {
            const optional<int32>            connectionID = server.findConnection( seat );
            const optional<uint32>           coopSeat     = connectionID.has_value() ? pGroup->findSeatOf( *connectionID ) : nullopt;
            RemoteControllerComponent* const pRemote      = coopSeat.has_value() ? pGroup->findRemoteController( *coopSeat ) : nullptr;
            const PawnComponent* const       pPawn        = coopSeat.has_value() ? pGroup->findPawn( *coopSeat ) : nullptr;
            _listCoopSeat[static_cast<size_t>( seat )]    = coopSeat.value_or( CoopPawnNetState::kNoSeat );
            _feed.driveSeat( seat, pRemote, pPawn, server.findInput( seat ), 0u );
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
        state._inputAck   = _feed.getAppliedInput( seat );
        state._ownSeat    = slot < _listCoopSeat.size() ? _listCoopSeat[slot] : CoopPawnNetState::kNoSeat;
        state._listBody.resize( pGroup->getSeatCount() );
        for ( uint32 coopSeat = 0; coopSeat < pGroup->getSeatCount(); ++coopSeat )
        {
            const PawnComponent* const  pPawn  = pGroup->findPawn( coopSeat );
            const SceneComponent* const pScene = pPawn != nullptr ? pPawn->getOwner().getPrimarySceneComponent() : nullptr;
            if ( pScene == nullptr )
                continue;
            CoopPawnNetBody& body = state._listBody[coopSeat];
            body._position        = pScene->getWorldPosition();
            body._yaw             = OrientationUtil::computeYawFromWorld( pScene->getWorldMatrix() );
            body._bPresent        = SW_TRUE;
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
            if ( record._key != CoopPickupNetState::kRecordKey )
                continue;
            CoopPickupNetState pickups;
            if ( StateIO::readBytes( record._bytes.data(), record._bytes.size(), pickups ) )
                removePickups( manager, pickups );
            else
                SW_LOG_WARNING_ID( "Coop.PickupStateRejected", "협동 파티 픽업 상태 %# 바이트가 검사를 지나지 못해 버렸습니다", record._bytes.size() );
        }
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
            _replica.sendLocal( manager, client, *pOwnBody, *pOwnPawn );
        }
        _replica.advanceClock( manager );
        for ( size_t seat = 0; seat < _listBodyID.size(); ++seat )
        {
            GameObject* const pBody = findBody( manager, seat );
            if ( seat != _ownSeat && pBody != nullptr )
                _replica.placeRemote( seat, *pBody );
        }
    }

    void CoopPawnNetSessionComponent::applyState( GameObjectManager& manager, const CoopGroupComponent& group, const CoopPawnNetState& state )
    {
        _replica.observeState( manager, state._serverTick );
        _ownSeat               = state._ownSeat;
        const string_view path = group.getPawnPrefab().path();
        _listBodyID.resize( MathUtil::min( static_cast<size_t>( group.getSeatCount() ), state._listBody.size() ), 0u );
        for ( size_t seat = 0; seat < _listBodyID.size(); ++seat )
        {
            const CoopPawnNetBody& served = state._listBody[seat];
            GameObject*            pBody  = findBody( manager, seat );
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
                _replica.reconcileLocal( *pBody, served._position, state._inputAck );
            else
                _replica.observeRemote( seat, state._serverTick, served._position, served._yaw );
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
            const GameObject& object = pPickup->getOwner();
            _listPickupID.push_back( NetObjectTableSubsystem::computeSceneID( object ) );
            _listPickupObjectID.push_back( object.getObjectID() );
        }
        if ( _listPickupID.size() > CoopPickupNetState::kMaxPickups )
            SW_LOG_ERROR_ID( "Coop.TooManyPickups", "씬 픽업 %# 개가 상한 %# 를 넘어 픽업 소멸을 복제하지 않습니다", _listPickupID.size(), CoopPickupNetState::kMaxPickups );
    }

    GameObject* CoopPawnNetSessionComponent::findPickup( GameObjectManager& manager, size_t index ) const
    {
        GameObject* const pObject = manager.findGameObjectByID( _listPickupObjectID[index] );
        const bool        bAlive  = pObject != nullptr && pObject->isPendingDestroy() == false && pObject->getComponent<PickupComponent>() != nullptr;
        return bAlive ? pObject : nullptr;
    }

    void CoopPawnNetSessionComponent::publishPickups( GameObjectManager& manager, SeatSessionServer& server ) const
    {
        // 상한을 넘으면 잘라 보내지 않는다 — 빠진 픽업을 클라이언트가 지운다
        if ( _listPickupID.size() > CoopPickupNetState::kMaxPickups )
            return;
        CoopPickupNetState state;
        for ( size_t index = 0; index < _listPickupID.size(); ++index )
        {
            if ( findPickup( manager, index ) != nullptr )
                state._listAliveID.push_back( _listPickupID[index] );
        }
        vector<uint8> bytes;
        if ( StateIO::writeBytes( state, bytes ) )
            server.publishRecord( CoopPickupNetState::kRecordKey, bytes );
    }

    void CoopPawnNetSessionComponent::removePickups( GameObjectManager& manager, const CoopPickupNetState& state ) const
    {
        for ( size_t index = 0; index < _listPickupID.size(); ++index )
        {
            GameObject* const pObject = findPickup( manager, index );
            if ( pObject != nullptr && VectorUtil::contains( state._listAliveID, _listPickupID[index] ) == false )
                manager.destroyGameObject( pObject );
        }
    }
} // namespace sw
