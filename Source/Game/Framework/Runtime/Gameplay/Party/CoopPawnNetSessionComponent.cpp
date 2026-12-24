#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Party/CoopPawnNetSessionComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetLinkSubsystem.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Controller/RemoteControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractorComponent.h"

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

    void CoopPawnNetSessionComponent::updateServerGame( GameObjectManager& /*manager*/, SeatSessionServer& server )
    {
        const CoopGroupComponent* const pGroup = getOwner().getComponent<CoopGroupComponent>();
        if ( pGroup == nullptr )
            return;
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
        state._serverTick = manager.getSubsystem<SceneNetLinkSubsystem>().getServerTick();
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
} // namespace sw
