#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/HideSeekNetSessionComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/fixed_string.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Controller/RemoteControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/HideSeekAvatarComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/HideSeekComponent.h"

namespace sw
{
    namespace
    {
        struct HideSeekNetSessionComponentInternal
        {
            static constexpr uint32      kClonePerPlayerCount = 3;                             ///< 복제 레코드 키가 드는 참가자당 칸
            static constexpr uint32      kCloneKeyBase        = HideSeekNetState::kMaxPlayers; ///< 키 0.. 은 참가자, 그 뒤는 복제
            static constexpr float32     kLocalTolerance      = 0.5f;                          ///< 내 폰은 이보다 어긋날 때만 서버 자리로 옮긴다(m)
            static constexpr float32     kOtherTolerance      = 0.05f;                         ///< 남의 폰(m)
            static constexpr const utf8* kArrHostOnlyButton[] = { "HS.SaveMap", "HS.LoadMap" };

            static bool isHostOnlyButton( const hashed_string& name )
            {
                for ( const utf8* pHostOnly : kArrHostOnlyButton )
                {
                    if ( name == hashed_string( pHostOnly ) )
                        return true;
                }
                return false;
            }

            static void placeAt( GameObject& object, const HideSeekNetBody& body, float32 tolerance )
            {
                SceneComponent* pScene = object.getPrimarySceneComponent();
                if ( pScene == nullptr )
                    return;
                const float3 gap = body._position - pScene->getWorldPosition();
                if ( gap.getLength() > tolerance )
                    pScene->teleportTo( body._position );
            }

            static void readBody( const GameObject& object, HideSeekNetBody& outBody )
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
            static void syncObjects( GameObjectManager& manager, const AssetRef<PrefabAsset>& prefab, const utf8* pName, const vector<HideSeekNetBody>& listBody,
                                     vector<uint64>& inoutListID )
            {
                while ( inoutListID.size() > listBody.size() )
                {
                    manager.destroyGameObject( manager.findGameObjectByID( inoutListID.back() ) );
                    inoutListID.pop_back();
                }
                for ( size_t index = 0; index < listBody.size(); ++index )
                {
                    const HideSeekNetBody& body    = listBody[index];
                    GameObject*            pObject = index < inoutListID.size() ? manager.findGameObjectByID( inoutListID[index] ) : nullptr;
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
                    placeAt( *pObject, body, kOtherTolerance );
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
        _listButtonMask.resize( SeatSessionMessage::kMaxSeatCount, 0u );
        _listIntentTick.resize( SeatSessionMessage::kMaxSeatCount, 0u );
        _listConnectionKey.resize( SeatSessionMessage::kMaxSeatCount, 0 );
        const int32 seatCount = MathUtil::min( _seatCount, SeatSessionMessage::kMaxSeatCount );
        for ( int32 seat = kHostSeat + 1; seat < seatCount; ++seat )
        {
            driveRemoteSeat( manager, *pGame, server, seat );
        }
        // 행동 메시지는 이 게임이 쓰지 않는다(버튼이 입력에 실린다). 받은 것은 비운다.
        (void)server.takeActions();
        if ( server.getRemoteMask() != 0 )
            publishPaint( manager, *pGame, server );
    }

    void HideSeekNetSessionComponent::driveRemoteSeat( GameObjectManager& manager, const HideSeekComponent& game, SeatSessionServer& server, int32 seat )
    {
        using Internal                     = HideSeekNetSessionComponentInternal;
        const size_t          slot         = static_cast<size_t>( seat );
        GameObject*           pPlayer      = slot < game._listPlayer.size() ? game._listPlayer[slot] : nullptr;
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
        if ( bReady == false )
            return;
        if ( pRemote == nullptr )
        {
            pRemote                  = RemoteControllerComponent::spawnForConnection( manager, name, *connectionID, *pPawn );
            _listConnectionKey[slot] = key;
            _listButtonMask[slot]    = 0;
        }
        if ( pRemote == nullptr )
            return;

        ControlIntent intent{};
        intent._move                            = pInput->_move;
        intent._controlYaw                      = pInput->_yaw;
        intent._controlPitch                    = pInput->_pitch;
        const vector<hashed_string>& listButton = pPawn->getButtonNames();
        const int32                  count      = MathUtil::min( static_cast<int32>( listButton.size() ), ControlIntent::kButtonCount );
        for ( int32 button = 0; button < count; ++button )
        {
            const uint32 bit      = 1u << button;
            const bool   bPressed = ( pInput->_buttonMask & bit ) != 0;
            if ( bPressed == false || Internal::isHostOnlyButton( listButton[static_cast<size_t>( button )] ) )
                continue;
            intent.setButton( button, true );
            if ( ( _listButtonMask[slot] & bit ) == 0 )
                (void)intent.addTrigger( button, pInput->_yaw, pInput->_pitch, ControlViewTick::makePresent() ); // 누름이 6 개를 넘으면 나머지는 누름만 남는다
        }
        _listButtonMask[slot] = pInput->_buttonMask;
        pRemote->receiveIntent( ++_listIntentTick[slot], intent );
    }

    void HideSeekNetSessionComponent::publishPaint( GameObjectManager& manager, const HideSeekComponent& game, SeatSessionServer& server )
    {
        using Internal           = HideSeekNetSessionComponentInternal;
        const size_t playerCount = MathUtil::min( game._listPlayer.size(), static_cast<size_t>( HideSeekNetState::kMaxPlayers ) );
        const uint32 keyCount    = Internal::kCloneKeyBase + static_cast<uint32>( playerCount ) * Internal::kClonePerPlayerCount;
        for ( uint32 key = 0; key < keyCount; ++key )
        {
            const PaintColorComponent* pPaint = findPaintTarget( manager, game, key );
            if ( pPaint == nullptr )
                continue;
            HideSeekNetPaint paint;
            paint._base       = pPaint->getBaseColor();
            paint._listStroke = pPaint->getStrokes();
            vector<uint8> bytes;
            if ( StateIO::writeBytes( paint, bytes ) )
                server.publishRecord( key, bytes );
        }
    }

    PaintColorComponent* HideSeekNetSessionComponent::findPaintTarget( GameObjectManager& manager, const HideSeekComponent& game, uint32 key ) const
    {
        using Internal = HideSeekNetSessionComponentInternal;
        if ( key < Internal::kCloneKeyBase )
        {
            const GameObject* pPlayer = key < game._listPlayer.size() ? game._listPlayer[key] : nullptr;
            return pPlayer != nullptr ? pPlayer->getComponent<PaintColorComponent>() : nullptr;
        }
        const uint32                   offset      = key - Internal::kCloneKeyBase;
        const size_t                   playerIndex = offset / Internal::kClonePerPlayerCount;
        const size_t                   cloneIndex  = offset % Internal::kClonePerPlayerCount;
        const GameObject*              pPlayer     = playerIndex < game._listPlayer.size() ? game._listPlayer[playerIndex] : nullptr;
        const HideSeekAvatarComponent* pAvatar     = pPlayer != nullptr ? pPlayer->getComponent<HideSeekAvatarComponent>() : nullptr;
        if ( pAvatar == nullptr || cloneIndex >= pAvatar->_listClone.size() )
            return nullptr;
        const GameObject* pClone = manager.findGameObjectByID( pAvatar->_listClone[cloneIndex] );
        return pClone != nullptr ? pClone->getComponent<PaintColorComponent>() : nullptr;
    }

    void HideSeekNetSessionComponent::writeSeatState( GameObjectManager& manager, int32 /*seat*/, vector<uint8>& outBytes )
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
        for ( const GameObject* pPlayer : pGame->_listPlayer )
        {
            if ( state._listPlayer.size() >= HideSeekNetState::kMaxPlayers )
                break;
            HideSeekNetBody body;
            Internal::readBody( *pPlayer, body );
            body._bSeeker = pGame->isSeeker( pPlayer->getObjectID() ) ? SW_TRUE : SW_FALSE;
            if ( const HideSeekAvatarComponent* pAvatar = pPlayer->getComponent<HideSeekAvatarComponent>() )
            {
                body._color     = pAvatar->_brush;
                body._pose      = pAvatar->_pose;
                body._bRevealed = pAvatar->_revealLeft > 0.0f ? SW_TRUE : SW_FALSE;
                for ( const uint64 cloneID : pAvatar->_listClone )
                {
                    const GameObject* pClone = manager.findGameObjectByID( cloneID );
                    if ( pClone == nullptr || state._listClone.size() >= HideSeekNetState::kMaxCloneTotal )
                        continue;
                    HideSeekNetBody clone;
                    Internal::readBody( *pClone, clone );
                    clone._owner = static_cast<uint32>( state._listPlayer.size() );
                    if ( const PaintColorComponent* pPaint = pClone->getComponent<PaintColorComponent>() )
                        clone._color = pPaint->getBaseColor();
                    state._listClone.push_back( clone );
                }
            }
            state._listPlayer.push_back( body );
        }
        for ( const uint64 propID : pGame->_listPlaced )
        {
            const GameObject*          pProp  = manager.findGameObjectByID( propID );
            const PaintColorComponent* pPaint = pProp != nullptr ? pProp->getComponent<PaintColorComponent>() : nullptr;
            if ( pPaint == nullptr || state._listProp.size() >= HideSeekUserMap::kMaxProps )
                continue;
            HideSeekNetBody body;
            Internal::readBody( *pProp, body );
            body._color = pPaint->getBaseColor();
            state._listProp.push_back( body );
        }
        if ( StateIO::writeBytes( state, outBytes ) == false )
            outBytes.clear();
    }

    void HideSeekNetSessionComponent::updateClientGame( GameObjectManager& manager, SeatSessionClient& client )
    {
        HideSeekComponent* pGame = getOwner().getComponent<HideSeekComponent>();
        if ( pGame == nullptr )
            return;
        const int32    seat    = client.getSeat();
        const bool     bSeated = seat != SeatSessionMessage::kNoSeat && static_cast<size_t>( seat ) < pGame->_listPlayer.size();
        GameObject*    pLocal  = bSeated ? pGame->_listPlayer[static_cast<size_t>( seat )] : nullptr;
        PawnComponent* pPawn   = pLocal != nullptr ? pLocal->getComponent<PawnComponent>() : nullptr;
        if ( pPawn != nullptr )
        {
            (void)ControlSystem::returnPawnToPlayer( manager, *pPawn, GameObjectHandle{} ); // 남이 쥔 폰이면 그대로 둔다
            const ControlIntent& intent = pPawn->getIntent();
            SeatInput            input;
            input._move       = intent._move;
            input._yaw        = intent._controlYaw;
            input._pitch      = intent._controlPitch;
            const int32 count = MathUtil::min( static_cast<int32>( pPawn->getButtonNames().size() ), ControlIntent::kButtonCount );
            for ( int32 button = 0; button < count; ++button )
            {
                if ( intent.isDown( button ) || intent.wasTriggered( button ) )
                    input._buttonMask |= 1u << button;
            }
            client.sendInput( input );
        }

        for ( SeatRecord& record : client.takeRecords() )
        {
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
            PaintColorComponent* pPaint = findPaintTarget( manager, *pGame, record._key );
            HideSeekNetPaint     paint;
            if ( pPaint == nullptr || StateIO::readBytes( record._bytes.data(), record._bytes.size(), paint ) == false )
                continue;
            const bool bSame = pPaint->getBaseColor() == paint._base && pPaint->getStrokes() == paint._listStroke;
            if ( bSame == false )
                pPaint->setPaint( paint._base, std::move( paint._listStroke ) );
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
        const size_t playerCount = MathUtil::min( state._listPlayer.size(), game._listPlayer.size() );
        for ( size_t index = 0; index < playerCount; ++index )
        {
            const HideSeekNetBody& body   = state._listPlayer[index];
            GameObject&            player = *game._listPlayer[index];
            const bool             bLocal = static_cast<int32>( index ) == localSeat;
            Internal::placeAt( player, body, bLocal ? Internal::kLocalTolerance : Internal::kOtherTolerance );
            SceneComponent* pScene = player.getPrimarySceneComponent();
            if ( bLocal == false && pScene != nullptr )
            {
                float3 rotation = pScene->getLocalRotation();
                rotation._y     = body._yaw;
                pScene->setLocalRotation( rotation );
            }
            if ( body._bSeeker == SW_TRUE )
                game._listSeeker.push_back( player.getObjectID() );
            HideSeekAvatarComponent* pAvatar = player.getComponent<HideSeekAvatarComponent>();
            if ( pAvatar == nullptr )
                continue;
            pAvatar->_brush       = body._color;
            pAvatar->_revealLeft  = body._bRevealed == SW_TRUE ? 1.0f : 0.0f; // 클라이언트는 걸음을 돌리지 않아 줄지 않는다
            const int32 poseCount = static_cast<int32>( pAvatar->_listPoseScale.size() );
            HideSeekComponent::lockPose( player, *pAvatar, MathUtil::clamp( body._pose, 0, poseCount ) );
            vector<HideSeekNetBody> listClone;
            for ( const HideSeekNetBody& clone : state._listClone )
            {
                if ( clone._owner == index )
                    listClone.push_back( clone );
            }
            Internal::syncObjects( manager, game._clonePrefab, "HideSeekClone", listClone, pAvatar->_listClone );
        }
        game._seekerCount = static_cast<int32>( game._listSeeker.size() );
        Internal::syncObjects( manager, game._propPrefab, "HideSeekProp", state._listProp, game._listPlaced );
    }
} // namespace sw
