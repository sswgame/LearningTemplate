#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/HideSeek/Component/HideSeekNetSessionComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/fixed_string.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Kits/Genre/Casual/HideSeek/Component/HideSeekComponent.h"
#include "Game/Framework/Kits/Genre/Casual/HideSeek/Component/HideSeekViewComponent.h"
#include "Game/Framework/Kits/Genre/Casual/HideSeek/HideSeekNetState.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Controller/RemoteControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    namespace
    {
        struct HideSeekNetSessionComponentInternal
        {
            static constexpr uint32 kClonePerPlayerCount = static_cast<uint32>( HideSeekState::kMaxClonePerPlayer ); ///< 복제 레코드 키가 드는 참가자당 칸
            static constexpr uint32 kCloneKeyBase        = HideSeekNetState::kMaxPlayers;                            ///< 키 0.. 은 참가자, 그 뒤는 복제
            static constexpr uint32 kPropKey             = kCloneKeyBase + HideSeekNetState::kMaxCloneTotal;         ///< 놓은 소품 목록(`HideSeekUserMap`)
            static_assert( kPropKey < SeatSessionMessage::kMaxRecordKeys );
            static constexpr float32     kCloneTolerance      = 0.05f;                                                              ///< 놓인 복제(m)
            static constexpr const utf8* kArrHostOnlyButton[] = { CommonInputActions::kHSSaveMap, CommonInputActions::kHSLoadMap }; ///< 호스트만 누르는 버튼. 원격 입력에서 이 이름의 비트를 뺀다

            static bool isHostOnlyButton( const hashed_string& name )
            {
                for ( const utf8* pHostOnly : kArrHostOnlyButton )
                {
                    if ( name == hashed_string( pHostOnly ) )
                        return true;
                }
                return false;
            }

            /** @brief 원격 입력에서 빼는 폰 버튼 비트입니다. */
            static uint32 makeHostOnlyMask( const PawnComponent& pawn )
            {
                const vector<hashed_string>& listName = pawn.getButtonNames();
                const int32                  count    = pawn.getButtonCount();
                uint32                       mask     = 0;
                for ( int32 button = 0; button < count; ++button )
                {
                    if ( isHostOnlyButton( listName[static_cast<size_t>( button )] ) )
                        mask |= 1u << button;
                }
                return mask;
            }

            static void placeAt( GameObject& object, const HideSeekNetState::Body& body, float32 tolerance )
            {
                SceneComponent* pScene = object.getPrimarySceneComponent();
                if ( pScene == nullptr )
                    return;
                const float3 gap = body._position - pScene->getWorldPosition();
                if ( gap.getLength() > tolerance )
                    pScene->teleportTo( body._position );
            }

            static void readBody( const GameObject& object, HideSeekNetState::Body& outBody )
            {
                if ( const SceneComponent* pScene = object.getPrimarySceneComponent() )
                {
                    outBody._position = pScene->getWorldPosition();
                    outBody._yaw      = OrientationUtil::computeYawFromWorld( pScene->getWorldMatrix() );
                }
                if ( const MeshComponent* pMesh = object.getComponent<MeshComponent>() )
                    outBody._scale = pMesh->getLocalScale();
            }

            /** @brief @p inoutListID 의 오브젝트를 @p listBody 와 같은 수로 맞추고 자리 · 크기 · 색을 겁니다. */
            static void syncObjects( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const utf8* pName, const vector<HideSeekNetState::Body>& listBody,
                                     vector<uint64>& inoutListID )
            {
                while ( inoutListID.size() > listBody.size() )
                {
                    manager.destroyGameObject( manager.findGameObjectByID( inoutListID.back() ) );
                    inoutListID.pop_back();
                }
                for ( size_t index = 0; index < listBody.size(); ++index )
                {
                    const HideSeekNetState::Body& body    = listBody[index];
                    GameObject*                   pObject = index < inoutListID.size() ? manager.findGameObjectByID( inoutListID[index] ) : nullptr;
                    if ( pObject == nullptr )
                    {
                        pObject = prefab.path().empty() ? nullptr : PrefabCache::spawnInScene( manager, prefab.path(), SpawnLifetime::Persistent, pName );
                        if ( pObject == nullptr )
                            return;
                        if ( index < inoutListID.size() )
                            inoutListID[index] = pObject->getObjectID();
                        else
                            inoutListID.push_back( pObject->getObjectID() );
                    }
                    placeAt( *pObject, body, kCloneTolerance );
                    if ( MeshComponent* pMesh = pObject->getComponent<MeshComponent>() )
                        pMesh->setLocalScale( body._scale );
                    PaintColorComponent* pPaint = pObject->getComponent<PaintColorComponent>();
                    // 붓 자국이 있는 몸은 레코드가 바탕색을 건다.
                    if ( pPaint != nullptr && pPaint->getStrokes().empty() )
                        pPaint->setColor( body._color );
                }
            }
        };
    } // namespace

    HideSeekNetSessionComponent::HideSeekNetSessionComponent( GameObject& owner )
        : SeatNetSessionComponent{ owner }
    {
    }

    void HideSeekNetSessionComponent::updateServerGame( GameObjectManager& manager, SeatSessionServer& server )
    {
        const HideSeekComponent* pGame = getOwner().getComponent<HideSeekComponent>();
        if ( pGame == nullptr )
            return;
        updateRoster( *pGame );
        _listConnectionKey.resize( SeatSessionMessage::kMaxSeatCount, 0 );
        const int32 seatCount = MathUtil::min( _seatCount, SeatSessionMessage::kMaxSeatCount );
        _replicationServer.beginUpdate( server.takeActions(), seatCount );
        // 접속한 사람이 있으면 호스트는 0 번 자리의 폰을 쥔다(원격 자리의 폰을 쥐고 있었어도 원격 조종자가 가져간다).
        GameObject*    pHost     = server.getRemoteMask() != 0 ? findSeatPlayer( manager, kHostSeat ) : nullptr;
        PawnComponent* pHostPawn = pHost != nullptr ? pHost->getComponent<PawnComponent>() : nullptr;
        if ( pHostPawn != nullptr )
            (void)ControlSystem::returnPawnToPlayer( manager, *pHostPawn, GameObjectHandle{} );
        for ( int32 seat = kHostSeat + 1; seat < seatCount; ++seat )
        {
            driveRemoteSeat( manager, server, seat );
        }
        if ( server.getRemoteMask() != 0 )
            publishRecords( manager, *pGame, server );
    }

    void HideSeekNetSessionComponent::updateRoster( const HideSeekComponent& game )
    {
        for ( const GameObject* pPlayer : game._listPlayer )
        {
            const uint64 id = pPlayer->getObjectID();
            if ( VectorUtil::contains( _listRoster, id ) )
                continue;
            if ( _listRoster.size() < HideSeekNetState::kMaxPlayers )
                _listRoster.push_back( id );
            else
                SW_LOG_ERROR_ONCE_ID( "HideSeek.TooManyNetPlayers", "숨바꼭질 참가자가 상한 %# 명을 넘어, 넘은 참가자는 접속한 사람에게 보이지 않습니다", HideSeekNetState::kMaxPlayers );
        }
    }

    GameObject* HideSeekNetSessionComponent::findSeatPlayer( GameObjectManager& manager, size_t seat ) const
    {
        return seat < _listRoster.size() ? manager.findGameObjectByID( _listRoster[seat] ) : nullptr;
    }

    void HideSeekNetSessionComponent::driveRemoteSeat( GameObjectManager& manager, SeatSessionServer& server, int32 seat )
    {
        using Internal                     = HideSeekNetSessionComponentInternal;
        const size_t          slot         = static_cast<size_t>( seat );
        GameObject*           pPlayer      = findSeatPlayer( manager, slot );
        PawnComponent*        pPawn        = pPlayer != nullptr ? pPlayer->getComponent<PawnComponent>() : nullptr;
        const SeatInput*      pInput       = server.findInput( seat );
        const optional<int32> connectionID = server.findConnection( seat );
        const int32           key          = connectionID.has_value() ? *connectionID + 1 : 0;

        fixed_string<constant::buffer::kMax64> nameText;
        formatstring( nameText, "HideSeekRemote%#", seat );
        const hashed_string        name( nameText.c_str() );
        GameObject*                pControllerObject = manager.findGameObjectByName( name );
        RemoteControllerComponent* pRemote           = pControllerObject != nullptr ? pControllerObject->getComponent<RemoteControllerComponent>() : nullptr;
        const bool                 bReady            = pPawn != nullptr && pInput != nullptr && key != 0;
        const bool                 bStale            = bReady == false || _listConnectionKey[slot] != key;
        if ( pRemote != nullptr && bStale )
        {
            manager.destroyGameObject( pControllerObject );
            _listConnectionKey[slot] = 0;
            return; // 새 조종자는 다음 프레임에 세운다(같은 이름의 오브젝트가 지워진 뒤)
        }
        if ( bReady && pRemote == nullptr )
        {
            pRemote                  = RemoteControllerComponent::spawnForConnection( manager, name, *connectionID, *pPawn );
            _listConnectionKey[slot] = key;
        }
        const uint32 blockedMask = pPawn != nullptr ? Internal::makeHostOnlyMask( *pPawn ) : 0u;
        _replicationServer.driveSeat( seat, pRemote, pPawn, bReady ? pInput : nullptr, blockedMask );
    }

    void HideSeekNetSessionComponent::publishRecords( GameObjectManager& manager, const HideSeekComponent& game, SeatSessionServer& server )
    {
        using Internal        = HideSeekNetSessionComponentInternal;
        const uint32 keyCount = Internal::kCloneKeyBase + static_cast<uint32>( _listRoster.size() ) * Internal::kClonePerPlayerCount;
        for ( uint32 key = 0; key < keyCount; ++key )
        {
            const PaintColorComponent* pPaint = findPaintTarget( manager, key );
            if ( pPaint == nullptr )
                continue;
            HideSeekNetPaint paint;
            paint._base       = pPaint->getBaseColor();
            paint._listStroke = pPaint->getStrokes();
            vector<uint8> bytes;
            if ( StateIO::writeBytes( paint, bytes ) )
                server.publishRecord( key, bytes );
        }

        const SceneComponent* pOrigin = getOwner().getPrimarySceneComponent();
        if ( pOrigin == nullptr )
            return;
        HideSeekUserMap props;
        for ( const uint64 propID : game._listPlaced )
        {
            const GameObject*          pProp  = manager.findGameObjectByID( propID );
            const PaintColorComponent* pPaint = pProp != nullptr ? pProp->getComponent<PaintColorComponent>() : nullptr;
            const SceneComponent*      pScene = pProp != nullptr ? pProp->getPrimarySceneComponent() : nullptr;
            const bool                 bWhole = pPaint != nullptr && pScene != nullptr;
            if ( bWhole == false || props._listProp.size() >= HideSeekUserMap::kMaxProps )
                continue;
            props._listProp.push_back( HideSeekUserMap::Prop{ pScene->getWorldPosition() - pOrigin->getWorldPosition(), pPaint->getBaseColor() } );
        }
        vector<uint8> bytes;
        if ( StateIO::writeBytes( props, bytes ) )
            server.publishRecord( Internal::kPropKey, bytes );
    }

    PaintColorComponent* HideSeekNetSessionComponent::findPaintTarget( GameObjectManager& manager, uint32 key ) const
    {
        using Internal = HideSeekNetSessionComponentInternal;
        if ( key < Internal::kCloneKeyBase )
        {
            const GameObject* pPlayer = findSeatPlayer( manager, key );
            return pPlayer != nullptr ? pPlayer->getComponent<PaintColorComponent>() : nullptr;
        }
        const uint32                 offset      = key - Internal::kCloneKeyBase;
        const size_t                 playerIndex = offset / Internal::kClonePerPlayerCount;
        const size_t                 cloneIndex  = offset % Internal::kClonePerPlayerCount;
        const GameObject*            pPlayer     = findSeatPlayer( manager, playerIndex );
        const HideSeekViewComponent* pAvatar     = pPlayer != nullptr ? pPlayer->getComponent<HideSeekViewComponent>() : nullptr;
        if ( pAvatar == nullptr || cloneIndex >= pAvatar->_listClone.size() )
            return nullptr;
        const GameObject* pClone = manager.findGameObjectByID( pAvatar->_listClone[cloneIndex] );
        return pClone != nullptr ? pClone->getComponent<PaintColorComponent>() : nullptr;
    }

    void HideSeekNetSessionComponent::writeSeatState( GameObjectManager& manager, int32 seat, vector<uint8>& outBytes )
    {
        using Internal                 = HideSeekNetSessionComponentInternal;
        const HideSeekComponent* pGame = getOwner().getComponent<HideSeekComponent>();
        if ( pGame == nullptr )
            return;
        HideSeekNetState state;
        state._elapsed        = pGame->_elapsed;
        state._round          = pGame->_round;
        state._winner         = pGame->_winner;
        state._wrongPickCount = pGame->_wrongPickCount;
        state._serverTick     = manager.getSubsystem<SceneNetContextSubsystem>().getServerTick();
        state._inputAck       = _replicationServer.getAppliedInput( seat );
        for ( size_t index = 0; index < _listRoster.size(); ++index )
        {
            HideSeekNetState::Body body;
            const GameObject*      pPlayer = findSeatPlayer( manager, index );
            if ( pPlayer == nullptr )
            {
                body._bAbsent = SW_TRUE;
                state._listPlayer.push_back( body );
                continue;
            }
            Internal::readBody( *pPlayer, body );
            body._bSeeker = pGame->isSeeker( pPlayer->getObjectID() ) ? SW_TRUE : SW_FALSE;
            if ( const HideSeekViewComponent* pAvatar = pPlayer->getComponent<HideSeekViewComponent>() )
            {
                body._color     = pAvatar->_brush;
                body._pose      = pAvatar->_pose;
                body._bRevealed = pAvatar->_revealLeft > 0.0f ? SW_TRUE : SW_FALSE;
                for ( const uint64 cloneID : pAvatar->_listClone )
                {
                    const GameObject* pClone = manager.findGameObjectByID( cloneID );
                    if ( pClone == nullptr || state._listClone.size() >= HideSeekNetState::kMaxCloneTotal )
                        continue;
                    HideSeekNetState::Body clone;
                    Internal::readBody( *pClone, clone );
                    clone._owner = static_cast<uint32>( state._listPlayer.size() );
                    if ( const PaintColorComponent* pPaint = pClone->getComponent<PaintColorComponent>() )
                        clone._color = pPaint->getBaseColor();
                    state._listClone.push_back( clone );
                }
            }
            state._listPlayer.push_back( body );
        }
        if ( StateIO::writeBytes( state, outBytes ) == false )
            outBytes.clear();
    }

    void HideSeekNetSessionComponent::updateClientGame( GameObjectManager& manager, SeatSessionClient& client )
    {
        using Internal           = HideSeekNetSessionComponentInternal;
        HideSeekComponent* pGame = getOwner().getComponent<HideSeekComponent>();
        if ( pGame == nullptr )
            return;
        updateRoster( *pGame );
        const int32    seat   = client.getSeat();
        GameObject*    pLocal = seat != SeatSessionMessage::kNoSeat ? findSeatPlayer( manager, static_cast<size_t>( seat ) ) : nullptr;
        PawnComponent* pPawn  = pLocal != nullptr ? pLocal->getComponent<PawnComponent>() : nullptr;
        if ( pPawn != nullptr )
        {
            (void)ControlSystem::returnPawnToPlayer( manager, *pPawn, GameObjectHandle{} ); // 남이 쥔 폰이면 그대로 둔다
            _replicationClient.sendLocal( manager, client, *pLocal, *pPawn );
        }

        for ( SeatRecord& record : client.takeRecords() )
        {
            if ( record._key == Internal::kPropKey )
            {
                HideSeekUserMap props;
                if ( StateIO::readBytes( record._bytes.data(), record._bytes.size(), props ) )
                    pGame->_loadedMap = std::move( props ); // 다음 `advancePending` 이 놓은 소품을 이것으로 바꾼다
                continue;
            }
            SeatRecord* pKept = VectorUtil::findBy<&SeatRecord::_key>( _listPaintRecord, record._key );
            if ( pKept != nullptr )
                *pKept = std::move( record );
            else if ( _listPaintRecord.size() < SeatSessionMessage::kMaxRecordKeys )
                _listPaintRecord.push_back( std::move( record ) );
        }
        vector<uint8> bytes;
        if ( client.takeState( bytes ) )
        {
            HideSeekNetState state;
            if ( StateIO::readBytes( bytes.data(), bytes.size(), state ) )
                applyState( manager, *pGame, state, seat );
            else
                SW_LOG_WARNING_ID( "HideSeek.NetStateRejected", "숨바꼭질 상태 %# 바이트가 검사를 지나지 못해 버렸습니다", bytes.size() );
        }
        for ( const SeatRecord& record : _listPaintRecord )
        {
            PaintColorComponent* pPaint = findPaintTarget( manager, record._key );
            HideSeekNetPaint     paint;
            if ( pPaint == nullptr || StateIO::readBytes( record._bytes.data(), record._bytes.size(), paint ) == false )
                continue;
            const bool bSame = pPaint->getBaseColor() == paint._base && pPaint->getStrokes() == paint._listStroke;
            if ( bSame == false )
                pPaint->setPaint( paint._base, std::move( paint._listStroke ) );
        }
        _replicationClient.advanceClock( manager );
        for ( size_t index = 0; index < _listRoster.size(); ++index )
        {
            GameObject* pPlayer = findSeatPlayer( manager, index );
            if ( static_cast<int32>( index ) != seat && pPlayer != nullptr )
                _replicationClient.placeRemote( index, *pPlayer );
        }
    }

    void HideSeekNetSessionComponent::applyState( GameObjectManager& manager, HideSeekComponent& game, const HideSeekNetState& state, int32 localSeat )
    {
        using Internal       = HideSeekNetSessionComponentInternal;
        game._elapsed        = state._elapsed;
        game._round          = state._round;
        game._winner         = state._winner;
        game._wrongPickCount = state._wrongPickCount;
        game._listSeeker.clear();
        _replicationClient.observeState( state._serverTick );
        const size_t playerCount = MathUtil::min( state._listPlayer.size(), _listRoster.size() );
        for ( size_t index = 0; index < playerCount; ++index )
        {
            const HideSeekNetState::Body& body    = state._listPlayer[index];
            GameObject*                   pPlayer = findSeatPlayer( manager, index );
            if ( pPlayer == nullptr || body._bAbsent == SW_TRUE )
                continue;
            GameObject& player = *pPlayer;
            if ( static_cast<int32>( index ) == localSeat )
                _replicationClient.reconcileLocal( player, body._position, state._inputAck );
            else
                _replicationClient.observeRemote( index, body._position, body._yaw );
            if ( body._bSeeker == SW_TRUE )
                game._listSeeker.push_back( player.getObjectID() );
            HideSeekViewComponent* pAvatar = player.getComponent<HideSeekViewComponent>();
            if ( pAvatar == nullptr )
                continue;
            pAvatar->_brush       = body._color;
            pAvatar->_revealLeft  = body._bRevealed == SW_TRUE ? 1.0f : 0.0f; // 클라이언트는 걸음을 돌리지 않아 줄지 않는다
            const int32 poseCount = static_cast<int32>( pAvatar->_listPoseScale.size() );
            HideSeekComponent::lockPose( player, *pAvatar, MathUtil::clamp( body._pose, 0, poseCount ) );
            vector<HideSeekNetState::Body> listClone;
            for ( const HideSeekNetState::Body& clone : state._listClone )
            {
                if ( clone._owner == index )
                    listClone.push_back( clone );
            }
            Internal::syncObjects( manager, game._clonePrefab, HideSeekComponent::kCloneObjectName, listClone, pAvatar->_listClone );
        }
        game._seekerCount = static_cast<int32>( game._listSeeker.size() );
    }
} // namespace sw
