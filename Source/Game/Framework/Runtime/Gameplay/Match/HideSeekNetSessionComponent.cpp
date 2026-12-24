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
#include "Engine/World/Object/GameObject/Subsystem/SceneNetLinkSubsystem.h"
#include "Engine/World/Object/Prefab/PrefabCache.h"

#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Controller/RemoteControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Character/Movement/CharacterMovementComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/HideSeekAvatarComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/HideSeekComponent.h"

namespace sw
{
    namespace
    {
        struct HideSeekNetSessionComponentInternal
        {
            static constexpr uint32 kClonePerPlayerCount = 3;                                                    ///< 복제 레코드 키가 드는 참가자당 칸
            static constexpr uint32 kCloneKeyBase        = HideSeekNetState::kMaxPlayers;                        ///< 키 0.. 은 참가자, 그 뒤는 복제
            static constexpr uint32 kPropKey             = kCloneKeyBase + kCloneKeyBase * kClonePerPlayerCount; ///< 놓은 소품 목록(`HideSeekUserMap`)
            static_assert( kPropKey < SeatSessionMessage::kMaxRecordKeys );
            static constexpr float32     kPredictionTolerance = 0.25f; ///< 확인된 입력 때의 예측이 이보다 어긋나면 내 몸을 고친다(m, 60 Hz 걷기 4 걸음)
            static constexpr float32     kLocalTolerance      = 0.5f;  ///< 예측 기록이 없는 내 몸은 이보다 어긋날 때만 서버 자리로 옮긴다(m)
            static constexpr float32     kCloneTolerance      = 0.05f; ///< 놓인 복제(m)
            static constexpr float32     kJumpDistance        = 2.0f;  ///< 표본 사이가 이보다 멀면 순간 이동이다(m, 잇지 않는다)
            static constexpr int32       kSampleCapacity      = 16;    ///< 남의 몸 표본(약 1 초)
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

            /** @brief 보간한 자리 · 요로 남의 몸을 놓습니다. 이동기가 있는 몸은 물리 걸음을 끄고(손으로 돌리기) 캡슐만 따라가게 합니다. */
            static void driveRemoteBody( GameObject& object, const float3& position, float32 yaw )
            {
                CharacterMovementComponent* pMovement = object.getComponent<CharacterMovementComponent>();
                if ( pMovement != nullptr )
                    pMovement->setNetDriven( true );
                SceneComponent* pScene = object.getPrimarySceneComponent();
                if ( pScene == nullptr )
                    return;
                const float32 gap = ( position - pScene->getWorldPosition() ).getLength();
                if ( gap > kJumpDistance )
                    pScene->teleportTo( position );
                else if ( gap > 0.0f )
                    pScene->setWorldPosition( position );
                if ( pMovement != nullptr )
                {
                    pMovement->setFacingYaw( yaw );
                    return;
                }
                float3 rotation = pScene->getLocalRotation();
                rotation._y     = yaw;
                pScene->setLocalRotation( rotation );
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
        _listPendingButton.resize( SeatSessionMessage::kMaxSeatCount, 0u );
        _listIntentTick.resize( SeatSessionMessage::kMaxSeatCount, 0u );
        _listConnectionKey.resize( SeatSessionMessage::kMaxSeatCount, 0 );
        _listQueuedInput.resize( SeatSessionMessage::kMaxSeatCount, 0u );
        _listAppliedInput.resize( SeatSessionMessage::kMaxSeatCount, 0u );
        const int32 seatCount = MathUtil::min( _seatCount, SeatSessionMessage::kMaxSeatCount );
        for ( const SeatAction& action : server.takeActions() )
        {
            const bool bKnownSeat = kHostSeat < action._seat && action._seat < seatCount;
            if ( bKnownSeat && action._action < static_cast<uint32>( ControlIntent::kButtonCount ) )
                _listPendingButton[static_cast<size_t>( action._seat )] |= 1u << action._action;
        }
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
            if ( _listRoster.size() < HideSeekNetState::kMaxPlayers && VectorUtil::contains( _listRoster, id ) == false )
                _listRoster.push_back( id );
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
        // 지난 갱신에 넣은 입력이 이번 프레임의 틱에서 폰에 들었다 — 지금 몸 자리는 그 입력까지다
        _listAppliedInput[slot]  = _listQueuedInput[slot];
        _listQueuedInput[slot]   = 0;
        const uint32 pending     = _listPendingButton[slot];
        _listPendingButton[slot] = 0; // 조종할 수 없는 자리의 행동은 버린다
        if ( bReady == false )
            return;
        if ( pRemote == nullptr )
        {
            pRemote                  = RemoteControllerComponent::spawnForConnection( manager, name, *connectionID, *pPawn );
            _listConnectionKey[slot] = key;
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
            const uint32 bit = 1u << button;
            if ( Internal::isHostOnlyButton( listButton[static_cast<size_t>( button )] ) )
                continue;
            if ( ( pInput->_buttonMask & bit ) != 0 )
                intent.setButton( button, true );
            if ( ( pending & bit ) != 0 )
                (void)intent.addTrigger( button, pInput->_yaw, pInput->_pitch, ControlViewTick::makePresent() ); // 한 프레임에 6 개를 넘는 행동은 버린다
        }
        pRemote->receiveIntent( ++_listIntentTick[slot], intent );
        _listQueuedInput[slot] = pInput->_sequence;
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
            props._listProp.push_back( HideSeekUserMapProp{ pScene->getWorldPosition() - pOrigin->getWorldPosition(), pPaint->getBaseColor() } );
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
        const uint32                   offset      = key - Internal::kCloneKeyBase;
        const size_t                   playerIndex = offset / Internal::kClonePerPlayerCount;
        const size_t                   cloneIndex  = offset % Internal::kClonePerPlayerCount;
        const GameObject*              pPlayer     = findSeatPlayer( manager, playerIndex );
        const HideSeekAvatarComponent* pAvatar     = pPlayer != nullptr ? pPlayer->getComponent<HideSeekAvatarComponent>() : nullptr;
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
        state._serverTick     = manager.getSubsystem<SceneNetLinkSubsystem>().getServerTick();
        const size_t slot     = static_cast<size_t>( seat );
        state._inputAck       = slot < _listAppliedInput.size() ? _listAppliedInput[slot] : 0u;
        for ( size_t index = 0; index < _listRoster.size(); ++index )
        {
            HideSeekNetBody   body;
            const GameObject* pPlayer = findSeatPlayer( manager, index );
            if ( pPlayer == nullptr )
            {
                body._bAbsent = SW_TRUE;
                state._listPlayer.push_back( body );
                continue;
            }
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
            if ( CharacterMovementComponent* pMovement = pLocal->getComponent<CharacterMovementComponent>() )
                pMovement->setNetDriven( false ); // 자리를 알기 전에는 남의 몸으로 보간했다
            const ControlIntent& intent = pPawn->getIntent();
            SeatInput            input;
            input._move       = intent._move;
            input._yaw        = intent._controlYaw;
            input._pitch      = intent._controlPitch;
            const int32 count = MathUtil::min( static_cast<int32>( pPawn->getButtonNames().size() ), ControlIntent::kButtonCount );
            for ( int32 button = 0; button < count; ++button )
            {
                if ( intent.isDown( button ) )
                    input._buttonMask |= 1u << button;
            }
            recordPrediction( *pLocal, client.sendInput( input ) );
            // 눌린 순간은 조종 틱마다 한 번만 신뢰 채널로 보낸다(입력은 잃거나 순서가 바뀔 수 있다).
            const ControlSystem* pControl = manager.findFrameSystem<ControlSystem>();
            if ( pControl != nullptr && pControl->getTick() != _inputTick )
            {
                _inputTick = pControl->getTick();
                for ( int32 button = 0; button < count; ++button )
                {
                    if ( intent.wasTriggered( button ) )
                        client.sendAction( static_cast<uint32>( button ), 0 );
                }
            }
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
        placeRemoteBodies( manager, seat );
    }

    void HideSeekNetSessionComponent::recordPrediction( const GameObject& player, uint32 sequence )
    {
        const SceneComponent* pScene = player.getPrimarySceneComponent();
        if ( sequence == 0 || pScene == nullptr )
            return;
        const float3 position = pScene->getWorldPosition();
        const float3 step     = _predictedSequence + 1u == sequence ? position - _predictedPosition : float3{};
        if ( _prediction.record( sequence, step, position ) == false )
        {
            _prediction = ClientPrediction<float3, float3>{}; // 차례가 끊겼다(새 월드 · 새 자리) — 처음부터 다시 쌓는다
            (void)_prediction.record( sequence, float3{}, position );
        }
        _predictedPosition = position;
        _predictedSequence = sequence;
    }

    void HideSeekNetSessionComponent::reconcileLocal( GameObject& player, const float3& served, uint32 inputAck )
    {
        using Internal         = HideSeekNetSessionComponentInternal;
        SceneComponent* pScene = player.getPrimarySceneComponent();
        if ( pScene == nullptr )
            return;
        // 걸음을 다시 시뮬레이션하지 않고 그 프레임에 실제로 간 거리를 다시 더한다.
        // shortcut: 벽에 막힌 걸음도 그대로 더해지고 보정은 녹이지 않고 바로 옮긴다. 눈에 띄면 이동기의 `simulate` 로 다시 돌리고 `PredictionSmoother` 를 컨트롤러 표시에 건다
        float3                          current = pScene->getWorldPosition();
        const PredictionReconcileResult result  = _prediction.reconcile(
            inputAck, served, current, []( const float3& position, const float3& step )
        { return position + step; },
            []( const float3& predicted, const float3& confirmed )
        { return ( predicted - confirmed ).getLength() <= Internal::kPredictionTolerance; } );
        if ( result == PredictionReconcileResult::Matched )
            return;
        const bool bCorrected = result == PredictionReconcileResult::Corrected;
        if ( bCorrected || ( served - current ).getLength() > Internal::kLocalTolerance )
        {
            const float3 target = bCorrected ? current : served;
            pScene->teleportTo( target );
            _predictedPosition = target;
        }
    }

    void HideSeekNetSessionComponent::placeRemoteBodies( GameObjectManager& manager, int32 localSeat )
    {
        using Internal                    = HideSeekNetSessionComponentInternal;
        const SceneNetLinkSubsystem& link = manager.getSubsystem<SceneNetLinkSubsystem>();
        if ( link.isBound() )
            _renderClock.follow( link.getServerClock() );
        const float64 renderTick = _renderClock.getRenderTick();
        for ( size_t index = 0; index < _listRemoteBody.size(); ++index )
        {
            RemoteBody& remote  = _listRemoteBody[index];
            GameObject* pPlayer = findSeatPlayer( manager, index );
            const bool  bRemote = static_cast<int32>( index ) != localSeat && remote._bSampled;
            if ( bRemote == false || pPlayer == nullptr )
                continue;
            const InterpolationBuffer<BodySample>::Sample* pFrom = nullptr;
            const InterpolationBuffer<BodySample>::Sample* pTo   = nullptr;
            NetSampleRatio                                 ratio = NetSampleRatio::makeHeld();
            if ( remote._buffer.findBracket( renderTick, pFrom, pTo, ratio ) == InterpolationBracketKind::Empty )
                continue;
            ratio.breakAt( pFrom->_value._jumpCount, pTo->_value._jumpCount );
            Internal::driveRemoteBody( *pPlayer, ratio.interpolate( pFrom->_value._position, pTo->_value._position ),
                                       ratio.interpolateAngle( pFrom->_value._yaw, pTo->_value._yaw ) );
            remote._buffer.removeConsumed( renderTick );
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
        // 낡은 상태는 순번으로 이미 버렸다 — 서버 틱이 줄었으면 새 월드라 표본과 화면 시계를 비운다
        if ( _renderClock.hasSample() && state._serverTick < _renderClock.getNewestTick() )
        {
            _listRemoteBody.clear();
            _renderClock.reset();
        }
        _renderClock.setSampleInterval( Duration::fromSeconds( static_cast<float64>( kStateStride ) * NetClock::kTickStep ) );
        _renderClock.observeSample( state._serverTick );
        SceneNetLinkSubsystem& link = manager.getSubsystem<SceneNetLinkSubsystem>();
        if ( link.isBound() )
            link.getServerClock().observe( state._serverTick );
        const size_t playerCount = MathUtil::min( state._listPlayer.size(), _listRoster.size() );
        if ( _listRemoteBody.size() < playerCount )
            _listRemoteBody.resize( playerCount );
        for ( size_t index = 0; index < playerCount; ++index )
        {
            const HideSeekNetBody& body    = state._listPlayer[index];
            GameObject*            pPlayer = findSeatPlayer( manager, index );
            if ( pPlayer == nullptr || body._bAbsent == SW_TRUE )
                continue;
            GameObject& player = *pPlayer;
            if ( static_cast<int32>( index ) == localSeat )
            {
                reconcileLocal( player, body._position, state._inputAck );
            }
            else
            {
                RemoteBody& remote = _listRemoteBody[index];
                if ( remote._bSampled == false )
                    remote._buffer.initialize( Internal::kSampleCapacity );
                else if ( ( body._position - remote._newest._position ).getLength() > Internal::kJumpDistance )
                    ++remote._newest._jumpCount;
                remote._newest._position = body._position;
                remote._newest._yaw      = body._yaw;
                remote._bSampled         = true;
                remote._buffer.insert( state._serverTick, remote._newest, true );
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
    }
} // namespace sw
