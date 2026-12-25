#include "pch.h"

#include "Game/Framework/Runtime/Character/Control/SeatPawnReplicationClient.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneNetContextSubsystem.h"

#include "Game/Framework/Runtime/Base/Network/SeatNetSessionComponent.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Character/Movement/CharacterMovementComponent.h"

namespace sw
{
    namespace
    {
        struct SeatPawnReplicationClientInternal
        {
            static constexpr float32 kPredictionTolerance = 0.25f; ///< 확인된 입력 때의 예측이 이보다 어긋나면 내 몸을 고친다(m, 60 Hz 걷기 4 걸음)
            static constexpr float32 kLocalTolerance      = 0.5f;  ///< 예측 기록이 없는 내 몸은 이보다 어긋날 때만 서버 자리로 옮긴다(m)
            static constexpr float32 kJumpDistance        = 2.0f;  ///< 표본 사이가 이보다 멀면 순간 이동이다(m, 잇지 않는다)
            static constexpr int32   kSampleCapacity      = 16;    ///< 남의 몸 표본(약 1 초)
        };
    } // namespace

    void SeatPawnReplicationClient::sendLocal( const GameObjectManager& manager, SeatSessionClient& client, GameObject& body, const PawnComponent& pawn )
    {
        if ( CharacterMovementComponent* pMovement = body.getComponent<CharacterMovementComponent>() )
            pMovement->setNetDriven( false ); // 자리를 알기 전에는 남의 몸으로 보간했을 수 있다
        const ControlIntent& intent = pawn.getIntent();
        SeatInput            input;
        input._move       = intent._move;
        input._yaw        = intent._controlYaw;
        input._pitch      = intent._controlPitch;
        const int32 count = pawn.getButtonCount();
        for ( int32 button = 0; button < count; ++button )
        {
            if ( intent.isDown( button ) )
                input._buttonMask |= 1u << button;
        }
        recordPrediction( body, client.sendInput( input ) );
        // 눌린 순간은 조종 틱마다 한 번만 신뢰 채널로 보낸다(입력은 잃거나 순서가 바뀔 수 있다).
        const ControlSystem* pControl = manager.findFrameSystem<ControlSystem>();
        if ( pControl == nullptr || pControl->getTick() == _inputTick )
            return;
        _inputTick = pControl->getTick();
        for ( int32 button = 0; button < count; ++button )
        {
            if ( intent.wasTriggered( button ) )
                client.sendAction( static_cast<uint32>( button ), 0 );
        }
    }

    void SeatPawnReplicationClient::observeState( GameObjectManager& manager, uint32 serverTick )
    {
        if ( _renderClock.hasSample() && serverTick < _renderClock.getNewestTick() )
        {
            _listRemoteBody.clear();
            _renderClock.reset();
        }
        _renderClock.setSampleInterval( Duration::fromSeconds( static_cast<float64>( SeatNetSessionComponent::kStateStride ) * NetClock::kTickStep ) );
        _renderClock.observeSample( serverTick );
        SceneNetContextSubsystem& link = manager.getSubsystem<SceneNetContextSubsystem>();
        if ( link.isBound() )
            link.getServerClock().observe( serverTick );
    }

    void SeatPawnReplicationClient::recordPrediction( const GameObject& body, uint32 sequence )
    {
        const SceneComponent* pScene = body.getPrimarySceneComponent();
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

    void SeatPawnReplicationClient::reconcileLocal( GameObject& body, const float3& served, uint32 inputAck )
    {
        using Internal         = SeatPawnReplicationClientInternal;
        SceneComponent* pScene = body.getPrimarySceneComponent();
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

    void SeatPawnReplicationClient::observeRemote( size_t slot, uint32 serverTick, const float3& position, float32 yaw )
    {
        using Internal = SeatPawnReplicationClientInternal;
        if ( _listRemoteBody.size() <= slot )
            _listRemoteBody.resize( slot + 1 );
        RemoteBody& remote = _listRemoteBody[slot];
        if ( remote._bSampled == false )
            remote._buffer.initialize( Internal::kSampleCapacity );
        else if ( ( position - remote._newest._position ).getLength() > Internal::kJumpDistance )
            ++remote._newest._jumpCount;
        remote._newest._position = position;
        remote._newest._yaw      = yaw;
        remote._bSampled         = true;
        remote._buffer.insert( serverTick, remote._newest, true );
    }

    void SeatPawnReplicationClient::advanceClock( GameObjectManager& manager )
    {
        const SceneNetContextSubsystem& link = manager.getSubsystem<SceneNetContextSubsystem>();
        if ( link.isBound() )
            _renderClock.follow( link.getServerClock() );
        _renderTick = _renderClock.getRenderTick();
    }

    void SeatPawnReplicationClient::placeRemote( size_t slot, GameObject& body )
    {
        if ( slot >= _listRemoteBody.size() || _listRemoteBody[slot]._bSampled == false )
            return;
        RemoteBody&                                    remote = _listRemoteBody[slot];
        const InterpolationBuffer<BodySample>::Sample* pFrom  = nullptr;
        const InterpolationBuffer<BodySample>::Sample* pTo    = nullptr;
        NetSampleRatio                                 ratio  = NetSampleRatio::makeHeld();
        if ( remote._buffer.findBracket( _renderTick, pFrom, pTo, ratio ) == InterpolationBracketKind::Empty )
            return;
        ratio.breakAt( pFrom->_value._jumpCount, pTo->_value._jumpCount );
        const float3  position = ratio.interpolate( pFrom->_value._position, pTo->_value._position );
        const float32 yaw      = ratio.interpolateAngle( pFrom->_value._yaw, pTo->_value._yaw );
        remote._buffer.removeConsumed( _renderTick );

        CharacterMovementComponent* pMovement = body.getComponent<CharacterMovementComponent>();
        if ( pMovement != nullptr )
            pMovement->setNetDriven( true );
        SceneComponent* pScene = body.getPrimarySceneComponent();
        if ( pScene == nullptr )
            return;
        const float32 gap = ( position - pScene->getWorldPosition() ).getLength();
        if ( gap > SeatPawnReplicationClientInternal::kJumpDistance )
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
} // namespace sw
