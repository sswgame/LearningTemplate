#include "pch.h"

#include "Engine/World/Physics/Component/CharacterControllerComponent.h"

#include "Core/Base/atomic.h"
#include "Core/Container/array.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/SceneLinkTransform.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/World/Physics/Field/ForceFieldSubsystem.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"
#include "Engine/World/Significance/Component/SignificanceComponent.h"

namespace sw
{
    namespace
    {
        /** @brief 캡슐의 전체 높이(원기둥과 반구 둘)입니다. */
        float32 computeCapsuleHeight( const PhysicsShapeDesc3D& capsule )
        {
            return 2.0f * ( capsule._halfHeight + capsule._radius );
        }
    } // namespace

    CharacterControllerComponent::CharacterControllerComponent( GameObject& owner )
        : CharacterControllerBaseComponent{ owner }
        , _state{}
        , _frameMoveScale{ 1.0f }
        , _commandSlot{ this, engine::EngineScopeUtil::getSubsystem<PhysicsBodyStorageSubsystem>() }
        , _frameRootMotionVelocity{}
        , _frameSurfaceVelocity{}
        , _reportedMoveScale{ 1.0f }
        , _frameField{}
        , _frameClimbVelocity{}
        , _frameDriveVelocity{}
        , _queuedStepVelocity{}
        , _queuedStepSeconds{ 0.0f }
        , _olderPosition{}
        , _previousPosition{}
        , _worldScale{ 1.0f, 1.0f, 1.0f }
        , _worldRotation{}
        , _pendingGroundYaw{ 0.0f }
        , _arrRequestedHeight{}
        , _appliedHeightOffset{ 0.0f }
        , _motionDisplayOffset{}
        , _motionDisplayAlpha{ 1.0f }
        , _bFrameClimb{ SW_FALSE }
        , _bStepClimb{ SW_FALSE }
        , _bFrameDrive{ SW_FALSE }
        , _bManualSimulation{ SW_FALSE }
        , _bInnerBody{ SW_TRUE }
        , _bGrounded{ SW_FALSE }
        , _bSignificanceMove{ SW_FALSE }
        , _reserved{ 0 }
        , _moveSpan{}
        , _suspensionTarget{}
    {
    }

    CharacterControllerComponent::~CharacterControllerComponent() = default;

    float3 CharacterControllerComponent::getRequestedMoveVelocity() const
    {
        float3 velocity{};
        _commandSlot.edit( [&velocity]( const CharacterCommand3D& command )
        { velocity = command._moveVelocity; } );
        return velocity;
    }

    float3 CharacterControllerComponent::getRequestedStepVelocity() const
    {
        _physicsStep.assertHeld(); // 게임 스레드, 물리 스텝 밖 — 스텝 훅과 겹치지 않는다
        return _queuedStepVelocity;
    }

    void CharacterControllerComponent::setMoveVelocity( const float3& velocity )
    {
        _commandSlot.edit( [&velocity]( CharacterCommand3D& command )
        { command._moveVelocity = float3{ velocity._x, 0.0f, velocity._z }; } );
    }

    void CharacterControllerComponent::setVerticalMoveSpeed( float32 speed )
    {
        _commandSlot.edit( [speed]( CharacterCommand3D& command )
        { command._verticalMoveSpeed = speed; } );
    }

    void CharacterControllerComponent::applyClimbVelocity( const float3& velocity )
    {
        _commandSlot.edit( [&velocity]( CharacterCommand3D& command )
        {
            command._pendingClimbVelocity = velocity;
            command._bPendingClimb        = true;
        } );
    }

    void CharacterControllerComponent::jump( float32 speed )
    {
        _commandSlot.edit( [speed]( CharacterCommand3D& command )
        { command._pendingJumpSpeed = speed; } );
    }

    void CharacterControllerComponent::addRootMotionDisplacement( const float3& worldDisplacement )
    {
        _commandSlot.edit( [&worldDisplacement]( CharacterCommand3D& command )
        { command._pendingRootMotion += worldDisplacement; } ); // Y 는 걸음이 중력 좌표로 옮긴 뒤 버린다
    }

    void CharacterControllerComponent::launch( const float3& velocity )
    {
        _commandSlot.edit( [&velocity]( CharacterCommand3D& command )
        { command._pendingLaunch = velocity; } );
    }

    void CharacterControllerComponent::stopMovementImmediately()
    {
        // 운동 상태(`_walkVelocity` · `_airVelocity` …)는 물리 스텝만 만진다 — 대기로 넘기고, 그 전에 쌓인 충격 대기는 여기서 지운다.
        _commandSlot.edit( []( CharacterCommand3D& command )
        {
            command._bPendingStop      = true;
            command._pendingJumpSpeed  = 0.0f;
            command._pendingLaunch     = float3{};
            command._pendingRootMotion = float3{};
        } );
    }

    void CharacterControllerComponent::discardPendingCommands()
    {
        _commandSlot.edit( []( CharacterCommand3D& command )
        { command.discardPending(); } );
    }

    void CharacterControllerComponent::addSurfaceVelocity( const float3& velocity )
    {
        if ( getOwner().isSteppedOut() )
            return; // 물리 프레임마다 쌓는 값이다 — 배속 걸음이 곱하지 않는다
        _commandSlot.edit( [&velocity]( CharacterCommand3D& command )
        { command._pendingSurfaceVelocity += velocity; } );
    }

    void CharacterControllerComponent::applyMoveScale( float32 scale )
    {
        _commandSlot.edit( [scale]( CharacterCommand3D& command )
        { command._pendingMoveScale = MathUtil::min( command._pendingMoveScale, MathUtil::max( scale, 0.0f ) ); } );
    }

    void CharacterControllerComponent::applyPhysicsField( const PhysicsFieldSample& sample )
    {
        if ( getOwner().isSteppedOut() )
            return; // 가속 · 흐름은 합이다(`PhysicsFieldSample::combine`)
        _commandSlot.edit( [&sample]( CharacterCommand3D& command )
        { command._pendingField.combine( sample ); } );
    }

    void CharacterControllerComponent::setRadius( float32 radius )
    {
        _radius = radius;
        requestRebuild();
    }

    void CharacterControllerComponent::hashCombineState( Hasher& inoutBuilder ) const
    {
        PhysicsComponent::hashCombineState( inoutBuilder );
        inoutBuilder.add( getVelocity() );
        inoutBuilder.add( static_cast<uint8>( isGrounded() ? 1 : 0 ) );
    }

    void CharacterControllerComponent::onRegister( GameObjectManager& manager )
    {
        PhysicsComponent::onRegister( manager );
        registerFixedStepFunction( manager, FixedStepGroup::FrameBegin, &CharacterControllerComponent::runFrameBeginBatch );
        registerFixedStep<&CharacterControllerComponent::onPrePhysicsStep>( manager, FixedStepGroup::PreStep );
        registerFixedStep<&CharacterControllerComponent::onPostPhysicsStep>( manager, FixedStepGroup::PostStep );
        registerFixedStep<&CharacterControllerComponent::onPhysicsFrameEnd>( manager, FixedStepGroup::FrameEnd );
    }

    void CharacterControllerComponent::onUnregister( GameObjectManager& manager )
    {
        // 핸들(창구가 캐릭터를 가리는 열쇠)이 아직 유효한 지금 알린다.
        ICharacterMoveListener* const pStepListener = engine::EngineScopeUtil::findSubsystem<ICharacterMoveListener>();
        if ( pStepListener != nullptr )
            pStepListener->onCharacterUnregistered( *this );
        PhysicsComponent::onUnregister( manager );
    }

    void CharacterControllerComponent::onWorldOriginShifted( const float3& delta )
    {
        ScenePhysicsSubsystem* const pPhysics     = findScenePhysics();
        IPhysicsScene3D* const       pScene       = pPhysics != nullptr ? pPhysics->findScene3D() : nullptr;
        const bool                   bNoCharacter = pScene == nullptr || _character.isValid() == false;
        if ( bNoCharacter || absorbWorldOriginShift( delta ) == false )
            return;
        _state._position += delta;
        _olderPosition += delta;
        _previousPosition += delta;
        pScene->setCharacterPosition( _character, _state._position ); // 캐릭터는 바디가 아니라 물리 씬이 옮기지 않는다
    }

    void CharacterControllerComponent::onLinkTraversed( const GameObject& traveler, const SceneLinkTransform& link )
    {
        if ( &traveler != &getOwner() )
            return;
        _physicsStep.assertHeld(); // 게임 스레드, 틱 밖 — 스텝 훅과 겹치지 않는다(`setMotionState` 와 같다)
        ScenePhysicsSubsystem* const pPhysics = findScenePhysics();
        if ( pPhysics != nullptr )
            pPhysics->loadDeferredStep(); // 이번 프레임이 미룬 스텝은 링크 앞 속도로 넣은 이동이다 — 끝낸 결과를 돌린다

        // 캡슐은 늘 곧게 선다 — 링크가 돌린 몸 회전에서 요만 남긴다.
        float3     position{};
        float3     scale{};
        quaternion rotation{};
        if ( decomposeWorldMatrix( position, rotation, scale ) )
            setLocalRotation( float3{ 0.0f, SceneLinkTransform::computeUprightYaw( rotation ), 0.0f } );

        const float3 walkVelocity  = link.transformDirection( _walkVelocity );
        const float3 fieldVelocity = link.transformDirection( _fieldVelocity );
        const float3 total         = link.transformDirection( _walkVelocity + _fieldVelocity + _airVelocity + float3{ 0.0f, _verticalSpeed, 0.0f } );
        _walkVelocity              = float3{ walkVelocity._x, 0.0f, walkVelocity._z };
        _fieldVelocity             = float3{ fieldVelocity._x, 0.0f, fieldVelocity._z };
        _airVelocity               = float3{ total._x, 0.0f, total._z } - _walkVelocity - _fieldVelocity;
        _verticalSpeed             = total._y;
        if ( link.isTilted() )
        {
            _bGrounded        = false;
            _state._bGrounded = false;
        }
        const float3 rootMotion  = link.transformDirection( _frameRootMotionVelocity );
        const float3 surface     = link.transformDirection( _frameSurfaceVelocity );
        _frameRootMotionVelocity = float3{ rootMotion._x, 0.0f, rootMotion._z };
        _frameSurfaceVelocity    = float3{ surface._x, 0.0f, surface._z };
        _pendingGroundYaw        = 0.0f;
        _commandSlot.edit( [&link]( CharacterCommand3D& command )
        {
            command._moveVelocity      = link.transformDirection( command._moveVelocity );
            command._pendingRootMotion = link.transformDirection( command._pendingRootMotion );
            command._pendingLaunch     = link.transformDirection( command._pendingLaunch );
        } );

        IPhysicsScene3D* const pScene = pPhysics != nullptr ? pPhysics->findScene3D() : nullptr;
        if ( pScene == nullptr || _character.isValid() == false )
            return;
        // 물리 프레임 사이(겹침 사건)에 불려도 이번 프레임 끝이 옛 자리를 쓰지 않게 보간하는 두 자리를 함께 놓는다.
        const float3 arrival = getWorldPosition();
        pScene->setCharacterPosition( _character, arrival );
        _state._position     = arrival;
        _olderPosition       = arrival;
        _previousPosition    = arrival;
        _motionDisplayOffset = float3{};
    }

    void CharacterControllerComponent::onPhysicsFrameBegin( const FixedStepContext& context )
    {
        ScenePhysicsSubsystem& physics = context.getPhysics();
        if ( isSimulated() == false || isSuspended() )
        {
            releasePhysics( physics );
            const bool bStoppedAfterBegin = hasBegunPlay() && ( isActiveInHierarchy() == false || isSuspended() );
            if ( bStoppedAfterBegin )
                discardPendingCommands(); // 시작 전 · 스트리밍이 붙잡은 동안의 요청은 첫 걸음의 것이라 남긴다
            return;
        }
        IPhysicsScene3D* pScene = physics.getScene3D();
        if ( pScene == nullptr )
            return;
        gatherFrameInput( context );
        if ( isBodySyncPending() )
            syncCharacterBody( physics, *pScene );
    }

    void CharacterControllerComponent::runFrameBeginBatch( const FixedStepContext& context, Component* const* ppComponent, uint32 count )
    {
        ScenePhysicsSubsystem& physics = context.getPhysics();
        // 3D 씬이 아직 없으면 모두 `Whole` 로 남는다 — 씬을 만드는 것은 게임 스레드다(`getScene3D`).
        vector<FrameBeginRemainder> listRemainder( count, FrameBeginRemainder::Whole );
        if ( physics.findScene3D() != nullptr )
        {
            // 작업자는 제 칸의 캐릭터 하나만 만진다 — 읽는 것은 그 캐릭터의 깨끗한 트랜스폼 · 씬의 힘 필드(읽기 전용), 쓰는 것은 그 캐릭터의
            // 입력 칸(칸마다 잠금) · 프레임 입력 멤버와 `listRemainder[index]` 다.
            EngineThreadAccess::parallelFor( span<FrameBeginRemainder>( listRemainder ), ParallelSchedule::byCost(), [&context, ppComponent]( uint32 index, FrameBeginRemainder& outRemainder )
            { outRemainder = static_cast<CharacterControllerComponent*>( ppComponent[index] )->beginFrameOnWorker( context ); } );
        }
        // 백엔드 캐릭터를 만들고 놓고 옮기는 일은 게임 스레드가 등록 차례로 한다(직렬과 같은 결과).
        for ( uint32 index = 0; index < count; ++index )
        {
            if ( listRemainder[index] == FrameBeginRemainder::None )
                continue;
            CharacterControllerComponent& character = *static_cast<CharacterControllerComponent*>( ppComponent[index] );
            if ( listRemainder[index] == FrameBeginRemainder::Body )
                character.syncCharacterBody( physics, *physics.findScene3D() );
            else
                character.onPhysicsFrameBegin( context );
        }
    }

    CharacterControllerComponent::FrameBeginRemainder CharacterControllerComponent::beginFrameOnWorker( const FixedStepContext& context )
    {
        // 시뮬레이션 밖이면 백엔드 객체를 놓고, 더티 트랜스폼을 읽으면 조상 사슬을 합성해 형제와 겹친다 — 둘 다 게임 스레드 몫이다.
        const bool bOutOfSimulation = isSimulated() == false || isSuspended();
        if ( bOutOfSimulation || isTransformDirty() )
            return FrameBeginRemainder::Whole;
        gatherFrameInput( context );
        return isBodySyncPending() ? FrameBeginRemainder::Body : FrameBeginRemainder::None;
    }

    bool CharacterControllerComponent::isBodySyncPending() const
    {
        return _character.isValid() == false || hasPendingPhysicsChange() || computeRequestedHeight() != _appliedHeightOffset || isShapeScaleStale( _worldScale );
    }

    float32 CharacterControllerComponent::computeRequestedHeight() const
    {
        float32 meters = 0.0f;
        for ( const atomic<float32>& requested : _arrRequestedHeight )
        {
            meters += requested.load( std::memory_order_relaxed );
        }
        return meters;
    }

    void CharacterControllerComponent::gatherFrameInput( const FixedStepContext& context )
    {
        _physicsStep.assertHeld(); // 프레임 시작 훅은 스텝 훅과 겹치지 않는다(`onPrePhysicsStep` 과 같은 규칙)
        // 이번 게임 프레임에 모인 필드를 이 물리 프레임의 것으로 옮긴다 — 스텝이 없는 프레임이 끼어도 한 프레임의 필드가 두 번 쌓이지 않는다.
        PhysicsFieldSample field{};
        float3             climbVelocity{};
        bool               bClimb = false;
        float3             driveVelocity{};
        bool               bDrive = false;
        float3             surfaceVelocity{};
        float32            moveScale = 1.0f;
        float3             rootMotion{};
        const bool         bManual = _bManualSimulation == SW_TRUE;
        _commandSlot.edit( [&field, &climbVelocity, &bClimb, &driveVelocity, &bDrive, &surfaceVelocity, &moveScale, &rootMotion, bManual]( CharacterCommand3D& command )
        {
            field                  = command._pendingField;
            command._pendingField  = PhysicsFieldSample{};
            climbVelocity          = command._pendingClimbVelocity;
            bClimb                 = command._bPendingClimb;
            command._bPendingClimb = false;
            driveVelocity          = command._pendingDriveVelocity;
            bDrive                 = command._bPendingDrive;
            command._bPendingDrive = false;
            // 면 속도는 속도라 필드처럼 프레임마다 옮긴다 — 스텝 프레임까지 두면 스텝이 없는 프레임마다 더해져 컨베이어 위의 속도가 프레임률을 탄다(240 fps 에서 네 배).
            surfaceVelocity                 = command._pendingSurfaceVelocity;
            command._pendingSurfaceVelocity = float3{};
            if ( bManual == false )
                return;
            // 손으로 돌리는 걸음은 프레임과 걸음 크기가 다르다 — 이동 계수 · 루트 모션도 프레임마다 옮겨 두고 걸음이 그 값을 쓴다(걸음 없는 프레임에 쌓이지 않게).
            moveScale                  = command._pendingMoveScale;
            rootMotion                 = command._pendingRootMotion;
            command._pendingMoveScale  = 1.0f;
            command._pendingRootMotion = float3{};
        } );
        // 바람 · 방사형 충격(지역 필드는 `applyPhysicsField` 로 이미 받았다).
        if ( const GameObjectManager* const pManager = findManager() )
            field.combine( pManager->getSubsystem<ForceFieldSubsystem>().computeBodySample( getWorldPosition() ) );
        _frameField           = field;
        _frameClimbVelocity   = climbVelocity;
        _bFrameClimb          = bClimb ? SW_TRUE : SW_FALSE;
        _frameDriveVelocity   = driveVelocity;
        _bFrameDrive          = bDrive ? SW_TRUE : SW_FALSE;
        _frameSurfaceVelocity = surfaceVelocity;
        if ( bManual )
        {
            const float32 frameSeconds = context.getFrameDeltaTime().count();
            _frameMoveScale            = moveScale;
            _frameRootMotionVelocity   = frameSeconds > 0.0f ? rootMotion * ( 1.0f / frameSeconds ) : float3{}; // 시간이 서면 걸음도 없다
            _reportedMoveScale.store( moveScale, std::memory_order_relaxed );
        }
    }

    void CharacterControllerComponent::syncCharacterBody( ScenePhysicsSubsystem& physics, IPhysicsScene3D& scene )
    {
        if ( consumeRebuild() )
            releasePhysics( physics );

        // 트랜스폼의 바깥 변화는 칸의 변경 번호로 안다 — 같으면 월드 행렬을 풀지 않는다.
        const PhysicsTransformChange change      = consumeTransformChange();
        const bool                   bCreate     = _character.isValid() == false;
        const bool                   bTeleported = consumeTeleport();
        // 배율은 끝 훅(`onPhysicsFrameEnd`)이 먼저 읽었을 수 있다 — 변경 번호만이 아니라 지은 배율과의 값 비교로도 본다.
        const float32 requestedHeight = computeRequestedHeight();
        const bool    bResize         = bCreate == false && requestedHeight != _appliedHeightOffset;
        const bool    bUnchanged      = bCreate == false && change.hasChanged() == false && bTeleported == false && bResize == false && isShapeScaleStale( _worldScale ) == false;
        if ( bUnchanged )
            return;
        float3 position{};
        if ( PhysicsComponent::readWorldPose( *this, position, _worldRotation, _worldScale ) == false )
        {
            releasePhysics( physics ); // 배율 0 — 캡슐을 지을 수 없다(`readWorldPose` 가 알렸다). 배율이 돌아오면 다시 만든다
            return;
        }
        stripGravityFrame( _worldRotation );
        // 캡슐은 지을 때 배율을 굽는다. 배율이 바뀌면 캐릭터는 두고 크기만 간다(속 바디의 접촉 · 세로 속도가 이어진다. 강체 `applyScaledShape` 와 같다, 감사 S-4).
        // 높이 조정도 같은 길이다 — 캐릭터를 두고 크기만 바꾼다(언리얼 `SetCapsuleHalfHeight`).
        _appliedHeightOffset     = requestedHeight;
        const bool bShapeChanged = bCreate == false && ( isShapeScaleStale( _worldScale ) || bResize );
        if ( bShapeChanged )
        {
            const PhysicsShapeDesc3D capsule = getScaledCapsule();
            if ( scene.setCharacterSize( _character, capsule._radius, capsule._halfHeight ) == false )
            {
                releasePhysics( physics );
                return;
            }
            markShapeScale( _worldScale );
        }
        if ( bCreate )
        {
            const optional<uint8> layer = physics.resolveLayer( _layer );
            if ( layer.has_value() == false )
                return; // 캐릭터 없이 남는다 — 다음 물리 프레임이 다시 본다(`resolveLayer` 가 알렸다)
            const PhysicsShapeDesc3D capsule = getScaledCapsule();
            PhysicsCharacterDesc3D   desc;
            desc._position      = position;
            desc._userData      = getOwner().getObjectID();
            desc._radius        = capsule._radius;
            desc._halfHeight    = capsule._halfHeight;
            desc._maxSlopeAngle = _maxSlopeAngle.radians();
            desc._stepHeight    = _stepHeight;
            desc._mass          = _mass;
            desc._layer         = *layer;
            desc._bInnerBody    = _bInnerBody;
            _character          = scene.createCharacter( desc );
            if ( _character.isValid() )
                markBodyCreated();
            markShapeScale( _worldScale );
            // 이어받는 운동(`_verticalSpeed` · `_airVelocity` …)은 지우지 않는다 — 스냅샷에서 돌아온 값이면 그대로 잇고, 앞 캐릭터를 놓은 것이면 놓을 때 지웠다(`releasePhysics`).
            _state            = PhysicsCharacterState3D{};
            _state._bGrounded = _bGrounded;
            _state._position  = position;
            _olderPosition    = position;
            _previousPosition = position;
            _moveSpan         = CharacterMoveSpan{};
            return;
        }
        // 회전 · 배율만 바뀌었으면 자리는 시뮬레이션의 것이다 — 그린 자리는 두 스텝 사이(`getAlpha`)라, 그것으로 옮기면 몸을 돌리는 프레임마다 걸은 만큼이 되돌아간다.
        if ( bTeleported == false && change.hasPosition() == false )
            return;
        scene.setCharacterPosition( _character, position );
        _state._position     = position;
        _olderPosition       = position;
        _previousPosition    = position;
        _motionDisplayOffset = float3{};
    }

    void CharacterControllerComponent::onPrePhysicsStep( const FixedStepContext& context )
    {
        ScenePhysicsSubsystem& physics        = context.getPhysics();
        const float32          fixedDeltaTime = context.getFixedDeltaTime().count();
        const uint32           stepIndex      = context.getStepIndex();
        const uint32           stepCount      = context.getStepCount();
        _physicsStep.assertHeld(); // 물리 스텝은 이 컴포넌트마다 한 번에 한 스레드가 돈다
        IPhysicsScene3D* pScene       = physics.findScene3D();
        const bool       bNoCharacter = pScene == nullptr || _character.isValid() == false;
        if ( bNoCharacter || _bManualSimulation == SW_TRUE )
            return;
        // 씬의 고정 스텝을 나눠 쓰므로 오브젝트 배속은 이 캐릭터의 적분 시간에 곱하고 큐에 넣는 속도에 곱한다. 멈춘 시계(0)는 스텝을 돌지 않고, 입력 칸은
        // 남아 다시 흐를 때 쓴다.
        const float32 timeScale = getOwner().computePhysicsTimeScale();
        const bool    bResting  = _moveSpan.advance(); // 앞 이동이 이 스텝까지 이미 갔다 — 입력은 칸에 남아 다음 이동이 꺼낸다
        if ( timeScale > 0.0f && bResting )
            return;
        _olderPosition                  = _previousPosition;
        const bool   bSignificanceTimed = _bSignificanceMove == SW_TRUE && timeScale > 0.0f;
        const uint32 period             = bSignificanceTimed ? SignificanceComponent::findFramePeriod( getOwner() ) : 1u;
        _moveSpan.begin( period, getOwner().getName().getHash() );
        if ( timeScale <= 0.0f )
        {
            _previousPosition  = _state._position;
            _queuedStepSeconds = 0.0f;
            return;
        }
        // 입력 칸에서 꺼낸다(잠금 안에서는 복사 · 비우기만). 루트 모션 · 이동 계수는 프레임의 첫 스텝에만 꺼낸다(면 속도는 프레임 시작이 이미 옮겼다).
        // 여러 스텝을 한 번에 가는 이동은 프레임의 어느 스텝에 와도 그 사이 쌓인 것을 다 꺼내 한 번에 쓴다.
        const uint32       moveStepCount  = _moveSpan._stepCount;
        const bool         bLongMove      = moveStepCount > 1;
        const bool         bTakeFrameMove = bLongMove || stepIndex == 0;
        CharacterCommand3D command{};
        _commandSlot.edit( [&command, bTakeFrameMove]( CharacterCommand3D& pending )
        {
            command                   = pending;
            pending._pendingJumpSpeed = 0.0f;
            pending._pendingLaunch    = float3{};
            pending._bPendingStop     = false;
            if ( bTakeFrameMove )
            {
                pending._pendingRootMotion = float3{};
                pending._pendingMoveScale  = 1.0f;
            }
        } );
        // 루트 모션은 프레임의 첫 스텝에 꺼내 이 프레임의 스텝 수로 나눈다 — 프레임이 끝날 때 다 간다.
        // 멈춤 요청은 앞 프레임에서 남은 루트 모션을 지운다 — 이번에 꺼내는 것은 멈춤 뒤에 쌓인 것이다.
        if ( command._bPendingStop )
            _frameRootMotionVelocity = float3{};
        if ( bTakeFrameMove )
        {
            const uint32  sharedStepCount = bLongMove ? moveStepCount : MathUtil::max( stepCount, 1u );
            const float32 frameSeconds    = fixedDeltaTime * static_cast<float32>( sharedStepCount );
            // 루트 모션은 애니메이션이 이미 오브젝트 시간으로 낸 거리다 — 아래에서 속도에 배속을 곱하므로 여기서 나눠 둔다.
            _frameRootMotionVelocity = command._pendingRootMotion * ( 1.0f / ( frameSeconds * timeScale ) );
            _frameMoveScale          = command._pendingMoveScale;
            _reportedMoveScale.store( _frameMoveScale, std::memory_order_relaxed );
        }
        const float32 moveSeconds = fixedDeltaTime * static_cast<float32>( moveStepCount );
        _previousPosition         = _state._position;
        _queuedStepVelocity       = beginStep( command, _frameMoveScale, pScene->getGravity()._y, moveSeconds * timeScale ) * timeScale;
        _queuedStepSeconds        = moveSeconds;
        if ( bLongMove )
            _frameRootMotionVelocity = float3{}; // 이 이동이 다 갔다
        pScene->setCharacterUp( _character, getUpDirection() );
        // 옮기기는 씬이 모든 캐릭터를 모아 한 번에 한다(이 스텝의 모든 `onPrePhysicsStep` 뒤, 월드 스텝 앞) — 결과는 `onPostPhysicsStep` 이 잇는다.
        physics.queueCharacterMove( _character, _queuedStepVelocity, moveStepCount );
    }

    float3 CharacterControllerComponent::beginStep( const CharacterCommand3D& command, float32 moveScale, float32 gravityY, float32 fixedDeltaTime )
    {
        _physicsStep.assertHeld(); // 부르는 쪽(물리 스텝 · 게임 스레드의 손 걸음)은 서로 겹치지 않는다
        if ( command._bPendingStop )
        {
            _verticalSpeed = 0.0f;
            _walkVelocity  = float3{};
            _fieldVelocity = float3{};
            _airVelocity   = float3{};
        }
        turnGravityFrame( _frameField._gravityUp, fixedDeltaTime );
        float32 jumpSpeed = command._pendingJumpSpeed;
        bool    bLaunched = false;
        if ( command._pendingLaunch.getLengthSquared() > 0.0f )
        {
            const float3 launch = toGravityLocal( command._pendingLaunch );
            jumpSpeed           = launch._y;
            _airVelocity        = float3{ launch._x, 0.0f, launch._z };
            bLaunched           = true;
        }
        // 이동 계수는 걷는 몫(요청 · 루트 모션)에만 든다 — 면이 나르는 속도와 공중 관성은 환경 저항과 상관없다.
        const PhysicsFieldSample& field         = _frameField;
        const float3              rootMotion    = toGravityLocal( _frameRootMotionVelocity );
        const float3              surface       = toGravityLocal( _frameSurfaceVelocity );
        const float3              acceleration  = toGravityLocal( field._acceleration );
        const float3              flow          = toGravityLocal( field._flowVelocity );
        const float3              requestedWalk = ( command._moveVelocity + float3{ rootMotion._x, 0.0f, rootMotion._z } ) * moveScale;
        // 접지(빙판): 디딘 채로 접지가 보통보다 낮으면 걷는 속도가 요청으로 천천히 간다(미끄러진다). 보통 접지 · 공중은 요청 그대로다(필드가 없을 때와 같다).
        const bool bSlippery = _state._bGrounded && field._friction < 1.0f;
        _walkVelocity        = bSlippery ? float3::lerp( _walkVelocity, requestedWalk, MathUtil::saturate( field._friction * kFrictionResponse * fixedDeltaTime ) ) : requestedWalk;
        // 필드의 가속 · 흐름이 쌓는 수평 속도(당김 · 해류). 저항은 흐름으로 끌고, 디디면 접지만큼 줄어든다.
        _fieldVelocity = _fieldVelocity + float3{ acceleration._x, 0.0f, acceleration._z } * fixedDeltaTime;
        if ( field._drag > 0.0f )
            _fieldVelocity = _fieldVelocity + ( float3{ flow._x, 0.0f, flow._z } - _fieldVelocity ) * MathUtil::saturate( field._drag * fixedDeltaTime );
        if ( _state._bGrounded )
            _fieldVelocity = _fieldVelocity * ( 1.0f - MathUtil::saturate( kFieldGroundDamping * field._friction * fixedDeltaTime ) );
        // 직전 스텝을 디딘 채 끝냈으면 이번 스텝은 바닥이 실어 나른다(`moveCharacter` 가 바닥 속도를 더한다) — 떠날 때 이은 공중 관성을 함께 쓰면 두 번 실린다.
        // 흔들리는 갑판에서 떴다 내렸다 할 때마다 그렇게 앞서 나가 선원이 배보다 빨리 가 떨어졌다(boat). 이번 스텝의 발사만 남긴다.
        if ( _state._bGrounded && bLaunched == false )
            _airVelocity = float3{};
        // 서 있으면 떨어지는 속도를 지우고, 떠 있으면 중력을 쌓는다(필드의 중력 배율 · 부력 · 가속 · 저항). 점프는 그 위에 덮는다.
        if ( _state._bGrounded && _verticalSpeed < 0.0f )
            _verticalSpeed = 0.0f;
        // 중력은 몸이 아직 도는 중이어도 필드의 아래로 바로 든다(언리얼 CMC 의 중력 방향). 몸의 아래를 따르면 도는 동안 옆으로 밀려 행성 아랫면에 내려앉지 못한다.
        const float32 gravityStep = gravityY * _gravityScale * field._gravityScale * fixedDeltaTime;
        if ( _gravityFrame == quaternion{} )
        {
            _verticalSpeed += gravityStep;
        }
        else
        {
            const bool   bNoFieldUp   = field._gravityUp.getLengthSquared() <= MathUtil::kEpsilon;
            const float3 worldUp      = bNoFieldUp ? float3{ 0.0f, 1.0f, 0.0f } : field._gravityUp.normalized();
            const float3 localGravity = toGravityLocal( worldUp * gravityStep );
            _verticalSpeed += localGravity._y;
            if ( _state._bGrounded == false )
                _airVelocity = _airVelocity + float3{ localGravity._x, 0.0f, localGravity._z };
        }
        float3 moveVelocity = _walkVelocity + _fieldVelocity + surface + _airVelocity;
        _verticalSpeed += ( field.computeBuoyancy( MathUtil::abs( gravityY ), kBodyDensity ) + acceleration._y ) * fixedDeltaTime;
        if ( field._drag > 0.0f )
            _verticalSpeed += ( flow._y - _verticalSpeed ) * MathUtil::saturate( field._drag * fixedDeltaTime );
        // 헤엄: 손발이 낼 수 있는 속도까지만 끈다 — 부력 · 흐름 · 뛰어오름이 이미 더 빠르면 그대로다(걷기 요청과 같이 바로 든다).
        if ( _movementMode == CharacterMovementMode::Swimming && command._verticalMoveSpeed != 0.0f )
            _verticalSpeed = command._verticalMoveSpeed > 0.0f ? MathUtil::max( _verticalSpeed, command._verticalMoveSpeed ) : MathUtil::min( _verticalSpeed, command._verticalMoveSpeed );
        if ( jumpSpeed > 0.0f )
            _verticalSpeed = jumpSpeed;
        // 오르기: 중력 · 필드 · 공중 관성 없이 이동기가 준 속도만 쓴다. 이 스텝의 점프 · 발사는 매달림을 놓는 것이라 이긴다.
        const bool bClimb = _bFrameClimb == SW_TRUE && bLaunched == false && jumpSpeed <= 0.0f;
        _bStepClimb       = bClimb ? SW_TRUE : SW_FALSE;
        if ( bClimb )
        {
            _walkVelocity      = float3{};
            _fieldVelocity     = float3{};
            _airVelocity       = float3{};
            const float3 climb = toGravityLocal( _frameClimbVelocity );
            moveVelocity       = float3{ climb._x, 0.0f, climb._z };
            _verticalSpeed     = climb._y;
        }
        // 이동기 지정 속도: 걷기 · 필드 없이 준 속도만 쓴다. 공중 관성 · 수직 속도에 넣어 두므로 그 상태를 놓으면 운동량이 그대로 이어진다(두 칸은 복제 상태다).
        const bool bImpulse = bLaunched || jumpSpeed > 0.0f;
        const bool bDrive   = _bFrameDrive == SW_TRUE && bImpulse == false;
        if ( bDrive && bClimb == false )
        {
            _walkVelocity      = float3{};
            _fieldVelocity     = float3{};
            const float3 drive = toGravityLocal( _frameDriveVelocity );
            _airVelocity       = float3{ drive._x, 0.0f, drive._z };
            _verticalSpeed     = drive._y;
            moveVelocity       = _airVelocity + surface;
        }
        return toGravityWorld( float3{ moveVelocity._x, _verticalSpeed, moveVelocity._z } );
    }

    void CharacterControllerComponent::turnGravityFrame( const float3& fieldUp, float32 fixedDeltaTime )
    {
        const bool bNoFieldUp = fieldUp.getLengthSquared() <= MathUtil::kEpsilon;
        if ( bNoFieldUp && _gravityFrame == quaternion{} )
            return; // 평지
        const float3     targetUp = bNoFieldUp ? float3{ 0.0f, 1.0f, 0.0f } : fieldUp.normalized();
        const quaternion full     = quaternion::fromToRotation( getUpDirection(), targetUp );
        const quaternion turn     = quaternion::rotateTowards( quaternion{}, full, kGravityTurnRate * fixedDeltaTime );
        if ( turn == quaternion{} )
            return;
        const float3 airWorld = toGravityWorld( float3{ _airVelocity._x, _verticalSpeed, _airVelocity._z } );
        _gravityFrame         = quaternion::concatenate( _gravityFrame, turn ).normalized();
        if ( _bGrounded )
            return; // 디딘 걸음은 새 바닥면을 따라 그대로 걷는다
        const float3 air = toGravityLocal( airWorld );
        _airVelocity     = float3{ air._x, 0.0f, air._z };
        _verticalSpeed   = air._y;
    }

    void CharacterControllerComponent::stripGravityFrame( quaternion& inoutRotation ) const
    {
        constexpr float32 kSameUpDot = 0.999f;
        if ( _writtenGravityFrame == quaternion{} )
            return;
        const float3 up = float3{ 0.0f, 1.0f, 0.0f };
        if ( float3::transform( up, inoutRotation ).dot( float3::transform( up, _writtenGravityFrame ) ) > kSameUpDot )
            inoutRotation = quaternion::concatenate( inoutRotation, _writtenGravityFrame.inverse() ).normalized();
    }

    void CharacterControllerComponent::onPostPhysicsStep( const FixedStepContext& context )
    {
        ScenePhysicsSubsystem& physics = context.getPhysics();
        _physicsStep.assertHeld(); // `onPrePhysicsStep` 과 같은 스레드 규칙이다
        const float32 fixedDeltaTime   = _queuedStepSeconds;
        _queuedStepSeconds             = 0.0f;
        const IPhysicsScene3D* pScene  = physics.findScene3D();
        const bool             bNoStep = fixedDeltaTime <= 0.0f || pScene == nullptr;
        if ( bNoStep || pScene->tryGetCharacterState( _character, _state ) == false )
            return; // 이번 스텝에 넣은 이동이 없다
        finishStep( fixedDeltaTime );
    }

    void CharacterControllerComponent::finishStep( float32 fixedDeltaTime )
    {
        _physicsStep.assertHeld(); // `beginStep` 과 같다
        ICharacterMoveListener* const pStepListener = engine::EngineScopeUtil::findSubsystem<ICharacterMoveListener>();
        if ( pStepListener != nullptr )
            pStepListener->onCharacterStep( *this, _queuedStepVelocity, _state );
        _movementMode = _bStepClimb == SW_TRUE ? CharacterMovementMode::Climbing : _frameField.selectMovementMode( _state._bGrounded, kBodyDensity );
        // 결정: 바닥이 돌면 위치만이 아니라 방향(yaw)도 같이 돈다 — 이번 스텝에 바닥이 돈 각을 모아 두고 트랜스폼을 쓸 때 얹는다.
        _pendingGroundYaw += _state._groundYawRate * fixedDeltaTime;
        _bGrounded = _state._bGrounded;
        if ( _bStepClimb == SW_TRUE )
            _verticalSpeed = 0.0f;              // 오르던 속도는 잇지 않는다 — 구역을 벗어나면 그 자리에서 떨어지기 시작한다
        PhysicsCharacterState3D local = _state; // 천장 · 바닥 판정은 중력 좌표의 Y 를 본다
        local._velocity               = toGravityLocal( _state._velocity );
        local._carriedVelocity        = toGravityLocal( _state._carriedVelocity );
        inheritStepMotion( local, float3{ local._carriedVelocity._x, 0.0f, local._carriedVelocity._z }, _airVelocity );
    }

    void CharacterControllerComponent::onPhysicsFrameEnd( const FixedStepContext& context )
    {
        ScenePhysicsSubsystem& physics = context.getPhysics();
        const bool             bManual = _bManualSimulation == SW_TRUE;
        if ( _character.isValid() == false )
            return;
        // 미룬 스텝은 `onPrePhysicsStep` 이 두 자리를 이미 밀었고 결과(`_state`)는 아직 없거나(Armed) 이번 프레임에 스텝이 없다(Loaded) — 어느 쪽이든 그림은 한 스텝 뒤에 선다.
        const bool bStepBehind = bManual == false && physics.getDeferredStep() != PhysicsDeferredStep::None;
        // 손으로 돌리는 걸음은 구간을 쓰지 않는다 — 부른 쪽이 준 비로 마지막 두 자리 사이를 그린다.
        const bool    bOlderSpan = _moveSpan.isDrawnInOlderSpan( bStepBehind );
        const float32 alpha      = bManual ? _motionDisplayAlpha : _moveSpan.computeDrawnAlpha( bStepBehind, context.getAlpha() );
        const float3& from       = bOlderSpan ? _olderPosition : _previousPosition;
        const float3& to         = bOlderSpan ? _previousPosition : _state._position;
        const float3  position   = float3::lerp( from, to, alpha ) + ( bManual ? _motionDisplayOffset : float3{} );
        // 회전 · 배율은 트랜스폼의 것이다. 이 프레임 시작 뒤에 누가 옮겼을 때만 다시 읽는다(자리는 아래에서 캐릭터 자리로 덮는다 — 전에도 그랬다).
        float3 current{};
        if ( consumeTransformChange().hasChanged() )
        {
            if ( PhysicsComponent::readWorldPose( *this, current, _worldRotation, _worldScale ) == false )
                return; // 배율 0 — 트랜스폼을 덮어쓰지 않는다(다음 프레임 시작 훅이 캐릭터를 놓는다)
            stripGravityFrame( _worldRotation );
        }
        if ( _pendingGroundYaw != 0.0f )
        {
            _worldRotation    = quaternion::concatenate( _worldRotation, quaternion::makeFromAxisAngle( float3{ 0.0f, 1.0f, 0.0f }, _pendingGroundYaw ) ).normalized();
            _pendingGroundYaw = 0.0f;
        }
        // 강체와 같이 모아 한 번에 쓴다 — 적용 · 변경 번호 맞추기는 `ScenePhysicsSubsystem::PoseWriteBatch` 가 한다.
        _writtenGravityFrame = _gravityFrame;
        physics.getPoseWrites().queue( *this, position, _gravityFrame == quaternion{} ? _worldRotation : quaternion::concatenate( _worldRotation, _gravityFrame ), _worldScale );
    }

    void CharacterControllerComponent::onSimulationStateRestored( ScenePhysicsSubsystem& physics )
    {
        const IPhysicsScene3D* const pScene       = physics.findScene3D();
        const bool                   bNoCharacter = pScene == nullptr || _character.isValid() == false;
        if ( bNoCharacter || pScene->tryGetCharacterState( _character, _state ) == false )
            return;                     // 캐릭터가 서지 않았다 — 되돌릴 걸음 결과가 없다
        _state._bGrounded = _bGrounded; // 걸음 계산의 "디딤" 은 앞 걸음의 결과다(`setMotionState` 와 같다)
        _previousPosition = _state._position;
    }

    void CharacterControllerComponent::serializeStepState( StateIO& io )
    {
        if ( io.isWriting() && _character.isValid() == false )
            return;                // 캐릭터가 없으면 보간할 두 자리도 걸음 결과도 없다
        _physicsStep.assertHeld(); // 게임 스레드, 물리 스텝 밖 — 스텝 훅과 겹치지 않는다
        float3            previousPosition = _previousPosition;
        float3            position         = _state._position;
        float3            velocity         = _state._velocity;
        float3            groundNormal     = _state._groundNormal;
        float3            stepVelocity     = _queuedStepVelocity;
        CharacterMoveSpan moveSpan         = _moveSpan;
        io.value( previousPosition );
        io.value( position );
        io.value( velocity );
        io.value( groundNormal );
        io.value( stepVelocity );
        io.value( moveSpan._period );
        io.value( moveSpan._stepCount );
        io.value( moveSpan._elapsedStep );
        const bool bBadSpan    = moveSpan._period == 0 || moveSpan._stepCount == 0; // 나누는 값이다
        const bool bUnreadable = io.isOk() == false || bBadSpan;
        if ( io.isWriting() || bUnreadable )
            return;
        _moveSpan = moveSpan;
        // 캐릭터를 지을 때 두 자리를 트랜스폼(두 스텝 사이를 그린 자리)으로 잡는다 — 그대로 두면 스텝이 없는 프레임의 프레임 끝이 그린 자리끼리 다시 보간해 기록과 갈린다.
        _previousPosition    = previousPosition;
        _state._position     = position;
        _state._velocity     = velocity;
        _state._groundNormal = groundNormal;
        _queuedStepVelocity  = stepVelocity;
    }

    void CharacterControllerComponent::serializeInputState( StateIO& io )
    {
        CharacterCommand3D command{};
        _commandSlot.edit( [&command]( const CharacterCommand3D& pending )
        { command = pending; } );
        PhysicsFieldSample frameField = _frameField;
        command.serializeCommand( io );
        frameField.serializeSample( io );
        array<float32, kEnumCount<CharacterHeightSource>> arrHeight{};
        for ( size_t index = 0; index < arrHeight.size(); ++index )
        {
            arrHeight[index] = _arrRequestedHeight[index].load( std::memory_order_relaxed );
            io.value( arrHeight[index] );
        }
        if ( io.isWriting() || io.isOk() == false )
            return;
        // 입력 칸 · 높이 조정 요청은 틱이 쓰고 물리 프레임이 꺼낸다. 지난 프레임의 필드는 이동기가 다음 물리 프레임 앞에 읽는다(`getPhysicsField`).
        _commandSlot.edit( [&command]( CharacterCommand3D& pending )
        { pending = command; } );
        _frameField = frameField;
        for ( size_t index = 0; index < arrHeight.size(); ++index )
        {
            _arrRequestedHeight[index].store( arrHeight[index], std::memory_order_relaxed );
        }
    }

    void CharacterControllerComponent::setManualSimulation( bool bManual )
    {
        const uint8 bNewManual = bManual ? SW_TRUE : SW_FALSE;
        if ( _bManualSimulation == bNewManual )
            return;
        _bManualSimulation = bNewManual;
        // 걸음의 주인이 바뀐다 — 앞 주인이 쓰지 않은 한 번짜리 요청(점프 · 발사 · 루트 모션 · 멈춤 …)과 프레임 값은 다음 주인의 것이 아니다. 유지하는 이동 요청만 남긴다.
        discardPendingCommands();
        _physicsStep.assertHeld(); // 게임 스레드, 틱 밖 — 스텝 훅과 겹치지 않는다
        _frameRootMotionVelocity = float3{};
        _frameSurfaceVelocity    = float3{};
        _frameMoveScale          = 1.0f;
        _previousPosition        = _state._position;
        _motionDisplayOffset     = float3{};
        _motionDisplayAlpha      = 1.0f;
    }

    CharacterMotionState CharacterControllerComponent::getMotionState() const
    {
        CharacterMotionState state;
        state._position      = _character.isValid() ? _state._position : getWorldPosition();
        state._walkVelocity  = _walkVelocity;
        state._fieldVelocity = _fieldVelocity;
        state._airVelocity   = _airVelocity;
        state._verticalSpeed = _verticalSpeed;
        state._movementMode  = _movementMode;
        state._bGrounded     = _bGrounded ? SW_TRUE : SW_FALSE;
        state._gravityFrame  = _gravityFrame;
        return state;
    }

    void CharacterControllerComponent::setMotionState( const CharacterMotionState& state )
    {
        _walkVelocity                         = state._walkVelocity;
        _fieldVelocity                        = state._fieldVelocity;
        _airVelocity                          = state._airVelocity;
        _verticalSpeed                        = state._verticalSpeed;
        _movementMode                         = state.getMovementMode();
        _bGrounded                            = state._bGrounded == SW_TRUE;
        _gravityFrame                         = state._gravityFrame.normalized();
        ScenePhysicsSubsystem* const pPhysics = findScenePhysics();
        IPhysicsScene3D* const       pScene   = pPhysics != nullptr ? pPhysics->findScene3D() : nullptr;
        if ( pScene == nullptr || _character.isValid() == false )
        {
            teleportTo( state._position );
            return;
        }
        pScene->setCharacterPosition( _character, state._position );
        pScene->setCharacterUp( _character, getUpDirection() );
        pScene->refreshCharacterContacts( _character );
        (void)pScene->tryGetCharacterState( _character, _state ); // 핸들은 위에서 살아 있음을 봤다
        _state._bGrounded = _bGrounded;                           // 걸음 계산의 "디딤" 은 앞 걸음의 결과다(찾은 접촉은 백엔드의 붙기 · 바닥 속도만 쓴다)
    }

    CharacterMotionState CharacterControllerComponent::simulateMotion( const CharacterMotionState& state, const CharacterMotionInput& input, float32 deltaTime, CharacterMotionPass pass )
    {
        SW_ASSERT( _bManualSimulation == SW_TRUE ); // 고정 스텝이 함께 옮기면 한 프레임에 두 번 걷는다
        _physicsStep.assertHeld();                  // 게임 스레드, 물리 스텝 밖 — 스텝 훅과 겹치지 않는다
        ScenePhysicsSubsystem* const pPhysics     = findScenePhysics();
        IPhysicsScene3D* const       pScene       = pPhysics != nullptr ? pPhysics->findScene3D() : nullptr;
        const bool                   bNoCharacter = pScene == nullptr || _character.isValid() == false;
        if ( bNoCharacter || deltaTime <= 0.0f )
            return state;
        setMotionState( state );
        CharacterCommand3D command{};
        const float3       frameRootMotion = _frameRootMotionVelocity; // 프레임의 값이다 — 한 프레임에 실제 걸음이 여럿이면 저마다 쓰고, 다시 돌리는 걸음은 보지 않는다
        if ( pass == CharacterMotionPass::Live )
        {
            // 밖에서 쌓은 충격은 실제 걸음이 한 번 쓴다 — 다시 돌리는 걸음은 보지 않는다.
            _commandSlot.edit( [&command]( CharacterCommand3D& pending )
            {
                command._pendingJumpSpeed = pending._pendingJumpSpeed;
                command._pendingLaunch    = pending._pendingLaunch;
                command._bPendingStop     = pending._bPendingStop;
                pending._pendingJumpSpeed = 0.0f;
                pending._pendingLaunch    = float3{};
                pending._bPendingStop     = false;
            } );
            _previousPosition = state._position;
        }
        // 멈춤 요청은 이미 옮겨 둔 루트 모션도 지운다(물리 스텝과 같다).
        if ( pass != CharacterMotionPass::Live || command._bPendingStop )
            _frameRootMotionVelocity = float3{};
        command._moveVelocity      = float3{ input._moveVelocity._x, 0.0f, input._moveVelocity._z };
        command._verticalMoveSpeed = input._verticalMoveSpeed;
        if ( input._jumpSpeed > 0.0f )
            command._pendingJumpSpeed = input._jumpSpeed;
        if ( input._launchVelocity.getLengthSquared() > 0.0f )
            command._pendingLaunch = input._launchVelocity;
        _bFrameClimb             = input._bClimb;
        _frameClimbVelocity      = input._climbVelocity;
        _bFrameDrive             = input._bDrive;
        _frameDriveVelocity      = input._driveVelocity;
        _queuedStepVelocity      = beginStep( command, MathUtil::min( _frameMoveScale, MathUtil::max( input._moveScale, 0.0f ) ), pScene->getGravity()._y, deltaTime );
        _frameRootMotionVelocity = frameRootMotion;
        pScene->setCharacterUp( _character, getUpDirection() );
        _state = pScene->moveCharacter( _character, _queuedStepVelocity, deltaTime, pass );
        finishStep( deltaTime );
        return getMotionState();
    }

    void CharacterControllerComponent::applyMotionInput( const CharacterMotionInput& input )
    {
        _commandSlot.edit( [&input]( CharacterCommand3D& command )
        {
            command._moveVelocity      = float3{ input._moveVelocity._x, 0.0f, input._moveVelocity._z };
            command._verticalMoveSpeed = input._verticalMoveSpeed;
            command._pendingMoveScale  = MathUtil::min( command._pendingMoveScale, MathUtil::max( input._moveScale, 0.0f ) );
            if ( input._jumpSpeed > 0.0f )
                command._pendingJumpSpeed = input._jumpSpeed;
            if ( input._launchVelocity.getLengthSquared() > 0.0f )
                command._pendingLaunch = input._launchVelocity;
            if ( input._bClimb == SW_TRUE )
            {
                command._pendingClimbVelocity = input._climbVelocity;
                command._bPendingClimb        = true;
            }
            if ( input._bDrive == SW_TRUE )
            {
                command._pendingDriveVelocity = input._driveVelocity;
                command._bPendingDrive        = true;
            }
        } );
    }

    void CharacterControllerComponent::setMotionDisplay( const float3& previousPosition, float32 alpha, const float3& offset )
    {
        _previousPosition    = previousPosition;
        _motionDisplayAlpha  = alpha;
        _motionDisplayOffset = offset;
    }

    bool CharacterControllerComponent::isSpotFree( const float3& feet ) const
    {
        vector<PhysicsBodyHandle> listBody;
        return isSpotFree( feet, listBody );
    }

    bool CharacterControllerComponent::isSpotFree( const float3& feet, vector<PhysicsBodyHandle>& listScratch ) const
    {
        const ScenePhysicsSubsystem* const pPhysics = findScenePhysics();
        const IPhysicsScene3D* const       pScene   = pPhysics != nullptr ? pPhysics->findScene3D() : nullptr;
        if ( pScene == nullptr )
            return true;
        const PhysicsShapeDesc3D capsule = getScaledCapsule();
        const float3             center{ feet._x, feet._y + kSpotGroundClearance + capsule._radius + capsule._halfHeight, feet._z };
        PhysicsQueryFilter       filter{ PhysicsLayerMask::makeAll() }; // 다른 캐릭터가 선 자리도 빈 자리가 아니다
        filter._ignoreUserData = getOwner().getObjectID();              // 제 속 바디
        listScratch.clear();
        return pScene->overlapShape( capsule, center, quaternion{}, filter, listScratch ) == 0;
    }

    optional<float3> CharacterControllerComponent::findFreeSpot( const float3& feet, float32 searchRadius ) const
    {
        vector<PhysicsBodyHandle> listBody; // 고리 탐색의 자리마다 새로 할당하지 않는다
        if ( isSpotFree( feet, listBody ) )
            return feet;
        const float32 spacing = 2.0f * ( getScaledCapsule()._radius + kSpotGroundClearance );
        for ( int32 distanceIndex = 0; spacing + static_cast<float32>( distanceIndex ) * spacing <= searchRadius; ++distanceIndex )
        {
            const float32 distance = spacing + static_cast<float32>( distanceIndex ) * spacing;
            for ( int32 direction = 0; direction < kSpotDirectionCount; ++direction )
            {
                const float32 angle = MathUtil::kTwoPi * static_cast<float32>( direction ) / static_cast<float32>( kSpotDirectionCount );
                const float3  spot{ feet._x + MathUtil::sin( angle ) * distance, feet._y, feet._z + MathUtil::cos( angle ) * distance };
                if ( isSpotFree( spot, listBody ) )
                    return spot;
            }
        }
        return nullopt;
    }

    void CharacterControllerComponent::copyTuning( const CharacterControllerComponent& source )
    {
        // 튜닝 칸은 선언이 정한다 — 새 칸도 사본 몸에 함께 실린다. 기반(PhysicsComponent)에는 저작 칸이 없다.
        if ( PropertySerializer::copyAuthoredProperties( *StaticType(), ObjectAddress{ &source }, MutableObjectAddress{ this } ) == false )
            SW_LOG_ERROR_ID( "CharacterController.TuningCopyFailed", "CharacterControllerComponent: 캡슐 설정 칸을 사본 몸에 옮기지 못했다" );
        requestRebuild();
    }

    void CharacterControllerComponent::collectStreamingFloorShapes( const float3& scale, vector<PhysicsShapeDesc3D>& outListShape ) const
    {
        PhysicsShapeDesc3D capsule = makeScaledCapsule( _halfHeight, scale );
        capsule._localPosition._y  = capsule._halfHeight + capsule._radius; // 자리가 발이다
        outListShape.push_back( std::move( capsule ) );
    }

    PhysicsShapeDesc3D CharacterControllerComponent::makeScaledCapsule( float32 halfHeight, const float3& scale ) const
    {
        PhysicsShapeDesc3D capsule;
        capsule._type       = PhysicsShapeType3D::Capsule;
        capsule._radius     = _radius;
        capsule._halfHeight = halfHeight;
        return PhysicsComponent::makeScaledShape( capsule, scale );
    }

    PhysicsShapeDesc3D CharacterControllerComponent::getScaledCapsule() const
    {
        const float32 halfHeight = MathUtil::max( 0.0f, _halfHeight + _appliedHeightOffset * 0.5f ); // 발 기준 캡슐이라 반 높이를 바꾸면 머리만 움직인다
        return makeScaledCapsule( halfHeight, _worldScale );
    }

    float32 CharacterControllerComponent::getScaledCapsuleHeight() const
    {
        return computeCapsuleHeight( getScaledCapsule() );
    }

    float32 CharacterControllerComponent::getScaledStandingHeight() const
    {
        return computeCapsuleHeight( makeScaledCapsule( _halfHeight, _worldScale ) );
    }

    void CharacterControllerComponent::releasePhysics( ScenePhysicsSubsystem& physics )
    {
        if ( _character.isValid() == false )
            return;
        IPhysicsScene3D* pScene = physics.findScene3D();
        if ( pScene != nullptr )
            pScene->destroyCharacter( _character );
        _character     = PhysicsCharacterHandle{};
        _walkVelocity  = float3{};
        _fieldVelocity = float3{};
        _airVelocity   = float3{};
        _verticalSpeed = 0.0f;
        _bGrounded     = false;
        _gravityFrame  = quaternion{};
    }

    SW_ENGINE_SUBSYSTEM_SLOT( ICharacterMoveListener );
} // namespace sw
