#include "pch.h"

#include "Engine/World/Physics/Component/CharacterController2DComponent.h"

#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/SceneLinkTransform.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/PhysicsPoseStorageSubsystem.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    CharacterController2DComponent::CharacterController2DComponent( GameObject& owner )
        : CharacterControllerBaseComponent{ owner }
        , _state{}
        , _commandSlot{ this }
        , _previousPosition{}
        , _worldPosition{}
        , _worldRotation{}
        , _worldScale{ 1.0f, 1.0f, 1.0f }
        , _frameClimbVelocity{}
        , _frameSurfaceVelocity{ 0.0f }
        , _bFrameClimb{ SW_FALSE }
        , _bInnerBody{ SW_TRUE }
        , _bGrounded{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    CharacterController2DComponent::~CharacterController2DComponent() = default;

    float32 CharacterController2DComponent::getRequestedMoveVelocity() const
    {
        float32 velocity = 0.0f;
        _commandSlot.edit( [&velocity]( const CharacterCommand2D& command )
        { velocity = command._moveVelocity; } );
        return velocity;
    }

    void CharacterController2DComponent::setMoveVelocity( float32 velocity )
    {
        _commandSlot.edit( [velocity]( CharacterCommand2D& command )
        { command._moveVelocity = velocity; } );
    }

    void CharacterController2DComponent::jump( float32 speed )
    {
        _commandSlot.edit( [speed]( CharacterCommand2D& command )
        { command._pendingJumpSpeed = speed; } );
    }

    void CharacterController2DComponent::launch( const float2& velocity )
    {
        _commandSlot.edit( [&velocity]( CharacterCommand2D& command )
        { command._pendingLaunch = velocity; } );
    }

    void CharacterController2DComponent::applyClimbVelocity( const float2& velocity )
    {
        _commandSlot.edit( [&velocity]( CharacterCommand2D& command )
        {
            command._pendingClimbVelocity = velocity;
            command._bPendingClimb        = true;
        } );
    }

    void CharacterController2DComponent::addSurfaceVelocity( float32 velocity )
    {
        if ( getOwner().isSteppedOut() )
            return; // 물리 프레임마다 쌓는 값이다 — 배속 걸음이 곱하지 않는다
        _commandSlot.edit( [velocity]( CharacterCommand2D& command )
        { command._pendingSurfaceVelocity += velocity; } );
    }

    void CharacterController2DComponent::setRadius( float32 radius )
    {
        _radius = radius;
        requestRebuild();
    }

    void CharacterController2DComponent::setHalfHeight( float32 halfHeight )
    {
        _halfHeight = halfHeight;
        requestRebuild();
    }

    void CharacterController2DComponent::hashCombineState( Hasher& inoutBuilder ) const
    {
        PhysicsComponent::hashCombineState( inoutBuilder );
        inoutBuilder.add( getVelocity() );
        inoutBuilder.add( static_cast<uint8>( isGrounded() ? 1 : 0 ) );
    }

    void CharacterController2DComponent::resetMotion()
    {
        _commandSlot.edit( []( CharacterCommand2D& command )
        {
            command._bPendingStop     = true;
            command._pendingJumpSpeed = 0.0f;
            command._pendingLaunch    = float2{};
        } );
    }

    void CharacterController2DComponent::onRegister( GameObjectManager& manager )
    {
        PhysicsComponent::onRegister( manager );
        registerFixedStep<&CharacterController2DComponent::onPhysicsFrameBegin>( manager, FixedStepGroup::FrameBegin );
        registerFixedStep<&CharacterController2DComponent::onPrePhysicsStep>( manager, FixedStepGroup::PreStep );
        registerFixedStep<&CharacterController2DComponent::onPhysicsFrameEnd>( manager, FixedStepGroup::FrameEnd );
    }

    void CharacterController2DComponent::onPhysicsFrameBegin( const FixedStepContext& context )
    {
        ScenePhysicsSubsystem& physics = context.getPhysics();
        if ( isSimulated() == false )
        {
            releasePhysics( physics );
            // 꺼진 동안의 충격(점프 · 발사 · 오르기)은 버린다 — 켜진 첫 걸음에 몰아 나가지 않는다(3D 와 같다). 시작 전 · 스트리밍이 붙잡은 동안의 것은 첫 걸음의 것이라 남긴다.
            if ( hasBegunPlay() && isActiveInHierarchy() == false )
            {
                _commandSlot.edit( []( CharacterCommand2D& command )
                { command.discardPending(); } );
            }
            return;
        }
        IPhysicsScene2D* pScene = physics.getScene2D();
        if ( pScene == nullptr )
            return;
        // 이번 게임 프레임의 오르기 요청을 이 물리 프레임의 것으로 옮긴다 — 부르지 않은 프레임은 오르지 않는다(3D 와 같다).
        float2  climbVelocity{};
        bool    bClimb          = false;
        float32 surfaceVelocity = 0.0f;
        _commandSlot.edit( [&climbVelocity, &bClimb, &surfaceVelocity]( CharacterCommand2D& command )
        {
            climbVelocity                   = command._pendingClimbVelocity;
            bClimb                          = command._bPendingClimb;
            command._bPendingClimb          = false;
            surfaceVelocity                 = command._pendingSurfaceVelocity;
            command._pendingSurfaceVelocity = 0.0f;
        } );
        _frameClimbVelocity   = climbVelocity;
        _frameSurfaceVelocity = surfaceVelocity;
        _bFrameClimb          = bClimb ? SW_TRUE : SW_FALSE;
        if ( consumeRebuild() )
            releasePhysics( physics );

        // 트랜스폼의 바깥 변화는 칸의 변경 번호로 안다 — 같으면 월드 행렬을 풀지 않는다(3D 컨트롤러와 같은 규칙).
        const PhysicsTransformChange change      = consumeTransformChange();
        const bool                   bCreate     = _character.isValid() == false;
        const bool                   bTeleported = consumeTeleport();
        // 배율은 끝 훅(`onPhysicsFrameEnd`)이 먼저 읽었을 수 있다 — 변경 번호만이 아니라 지은 배율과의 값 비교로도 본다(3D 컨트롤러와 같다).
        const bool bUnchanged = bCreate == false && change.hasChanged() == false && bTeleported == false && isShapeScaleStale( _worldScale ) == false;
        if ( bUnchanged )
            return;
        if ( PhysicsComponent::readWorldPose( *this, _worldPosition, _worldRotation, _worldScale ) == false )
        {
            releasePhysics( physics ); // 배율 0 — 캡슐을 지을 수 없다(`readWorldPose` 가 알렸다). 배율이 돌아오면 다시 만든다
            return;
        }
        const float2 position{ _worldPosition._x, _worldPosition._y };
        // 캡슐은 지을 때 배율을 굽는다. 배율이 바뀌면 캐릭터는 두고 크기만 간다(이동 상태 · 세로 속도가 이어진다. 3D 컨트롤러와 같다).
        if ( bCreate == false && isShapeScaleStale( _worldScale ) )
        {
            const PhysicsShapeDesc2D capsule = getScaledCapsule();
            if ( pScene->setCharacterSize( _character, capsule._radius, capsule._halfHeight ) == false )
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
                return; // 캐릭터 없이 남는다 — 다음 물리 프레임이 다시 본다(`resolveLayer` 가 알렸다, 3D 와 같다)
            const PhysicsShapeDesc2D capsule = getScaledCapsule();
            PhysicsCharacterDesc2D   desc;
            desc._position      = position;
            desc._userData      = getOwner().getObjectID();
            desc._radius        = capsule._radius;
            desc._halfHeight    = capsule._halfHeight;
            desc._maxSlopeAngle = _maxSlopeAngle.radians();
            desc._layer         = *layer;
            desc._bInnerBody    = _bInnerBody;
            _character          = pScene->createCharacter( desc );
            if ( _character.isValid() )
                markBodyCreated();
            markShapeScale( _worldScale );
            // 이어받는 운동은 지우지 않는다 — 스냅샷에서 돌아온 값이면 잇고, 앞 캐릭터를 놓은 것이면 놓을 때 지웠다(`releasePhysics`, 3D 와 같다).
            _state            = PhysicsCharacterState2D{};
            _state._bGrounded = _bGrounded;
            _state._position  = position;
            _previousPosition = position;
            return;
        }
        // 깊이(Z) · 회전 · 배율만 바뀌었으면 자리는 시뮬레이션의 것이다 — 그린 자리로 옮기면 걸은 만큼이 되돌아간다(3D 와 같다).
        if ( bTeleported == false && change.hasPlanePosition() == false )
            return;
        pScene->setCharacterPosition( _character, position );
        _state._position  = position;
        _previousPosition = position;
    }

    void CharacterController2DComponent::onWorldOriginShifted( const float3& delta )
    {
        // 맞춰 두지 않으면 다음 프레임이 옮긴 트랜스폼(두 스텝 사이를 그린 자리)으로 캐릭터를 순간이동해 걸은 만큼이 되돌아간다.
        if ( _character.isValid() == false || absorbWorldOriginShift( delta ) == false )
            return;
        const float2 shift{ delta._x, delta._y };
        _state._position += shift;
        _previousPosition += shift;
        _worldPosition += delta;
    }

    void CharacterController2DComponent::onLinkTraversed( const GameObject& traveler, const SceneLinkTransform& link )
    {
        if ( &traveler != &getOwner() )
            return;
        // 캡슐은 늘 곧게 선다 — 링크가 돌린 몸 회전에서 요만 남긴다(3D 와 같다).
        float3     bodyPosition{};
        float3     bodyScale{};
        quaternion bodyRotation{};
        if ( decomposeWorldMatrix( bodyPosition, bodyRotation, bodyScale ) )
            setLocalRotation( float3{ 0.0f, SceneLinkTransform::computeUprightYaw( bodyRotation ), 0.0f } );

        const float3 velocity = link.transformDirection( float3{ _airVelocity, _verticalSpeed, 0.0f } );
        _airVelocity          = velocity._x;
        _verticalSpeed        = velocity._y;
        _frameSurfaceVelocity = link.transformDirection( float3{ _frameSurfaceVelocity, 0.0f, 0.0f } )._x;
        if ( link.isTilted() )
        {
            _bGrounded        = SW_FALSE;
            _state._bGrounded = false;
        }
        _commandSlot.edit( [&link]( CharacterCommand2D& command )
        {
            command._moveVelocity  = link.transformDirection( float3{ command._moveVelocity, 0.0f, 0.0f } )._x;
            const float3 launch    = link.transformDirection( float3{ command._pendingLaunch._x, command._pendingLaunch._y, 0.0f } );
            command._pendingLaunch = float2{ launch._x, launch._y };
        } );

        ScenePhysicsSubsystem* const pPhysics = findScenePhysics();
        IPhysicsScene2D* const       pScene   = pPhysics != nullptr ? pPhysics->findScene2D() : nullptr;
        if ( pScene == nullptr || _character.isValid() == false )
            return;
        // 물리 프레임 사이에 불려도 이번 프레임 끝이 옛 자리를 쓰지 않게 보간하는 두 자리를 함께 놓는다.
        const float3 arrival = getWorldPosition();
        _state._position     = float2{ arrival._x, arrival._y };
        _previousPosition    = _state._position;
        _worldPosition       = arrival;
        pScene->setCharacterPosition( _character, _state._position );
    }

    void CharacterController2DComponent::onPrePhysicsStep( const FixedStepContext& context )
    {
        ScenePhysicsSubsystem& physics = context.getPhysics();
        IPhysicsScene2D*       pScene  = physics.findScene2D();
        if ( pScene == nullptr || _character.isValid() == false )
            return;
        // 이 캐릭터의 스텝 시간은 오브젝트 배속만큼이다(3D 와 같다). 멈춘 시계는 스텝을 돌지 않고 입력 칸을 남긴다.
        const float32 fixedDeltaTime = context.getFixedDeltaTime().count() * getOwner().computePhysicsTimeScale();
        if ( fixedDeltaTime <= 0.0f )
        {
            _previousPosition = _state._position;
            return;
        }
        float32 moveVelocity = 0.0f;
        float32 jumpSpeed    = 0.0f;
        float2  launch{};
        bool    bStop = false;
        _commandSlot.edit( [&moveVelocity, &jumpSpeed, &launch, &bStop]( CharacterCommand2D& command )
        {
            bStop                     = command._bPendingStop;
            command._bPendingStop     = false;
            moveVelocity              = command._moveVelocity;
            jumpSpeed                 = command._pendingJumpSpeed;
            launch                    = command._pendingLaunch;
            command._pendingJumpSpeed = 0.0f;
            command._pendingLaunch    = float2{};
        } );
        if ( bStop )
        {
            _verticalSpeed = 0.0f;
            _airVelocity   = 0.0f;
        }
        const bool bLaunched = launch.getLengthSquared() > 0.0f;
        if ( _state._bGrounded && _verticalSpeed < 0.0f )
            _verticalSpeed = 0.0f;
        _verticalSpeed += pScene->getGravity()._y * _gravityScale * fixedDeltaTime;
        if ( bLaunched )
        {
            _verticalSpeed = launch._y;
            _airVelocity   = launch._x;
        }
        else if ( jumpSpeed > 0.0f )
        {
            _verticalSpeed = jumpSpeed;
        }
        // 오르기: 중력 · 공중 관성 없이 이동기가 준 속도만 쓴다. 이 스텝의 점프 · 발사는 매달림을 놓는 것이라 이긴다(3D 와 같다).
        const bool bClimb = _bFrameClimb == SW_TRUE && jumpSpeed <= 0.0f && bLaunched == false;
        if ( bClimb )
        {
            _airVelocity   = 0.0f;
            moveVelocity   = _frameClimbVelocity._x;
            _verticalSpeed = _frameClimbVelocity._y;
        }

        _previousPosition                   = _state._position;
        const float32 surfaceVelocity       = bClimb ? 0.0f : _frameSurfaceVelocity;
        _state                              = pScene->moveCharacter( _character, float2{ moveVelocity + _airVelocity + surfaceVelocity, _verticalSpeed }, fixedDeltaTime );
        _bGrounded                          = _state._bGrounded;
        const CharacterMovementMode walking = _state._bGrounded ? CharacterMovementMode::Walking : CharacterMovementMode::Falling;
        _movementMode                       = bClimb ? CharacterMovementMode::Climbing : walking;
        if ( bClimb )
            _verticalSpeed = 0.0f; // 오르던 속도는 잇지 않는다
        inheritStepMotion( _state, _state._carriedVelocity._x, _airVelocity );
    }

    void CharacterController2DComponent::onPhysicsFrameEnd( const FixedStepContext& context )
    {
        ScenePhysicsSubsystem& physics = context.getPhysics();
        const float32          alpha   = context.getAlpha();
        if ( _character.isValid() == false )
            return;
        const float2 position = float2::lerp( _previousPosition, _state._position, alpha );
        // Z · 회전 · 배율은 트랜스폼의 것이다. 이 프레임 시작 뒤에 누가 옮겼을 때만 다시 읽는다.
        if ( consumeTransformChange().hasChanged() && PhysicsComponent::readWorldPose( *this, _worldPosition, _worldRotation, _worldScale ) == false )
            return; // 배율 0 — 트랜스폼을 덮어쓰지 않는다(다음 프레임 시작 훅이 캐릭터를 놓는다)
        // 강체와 같이 모아 한 번에 쓴다 — 적용 · 변경 번호 맞추기는 `ScenePhysicsSubsystem::queuePoseWrite` 가 한다.
        physics.queuePoseWrite( *this, float3{ position._x, position._y, _worldPosition._z }, _worldRotation, _worldScale );
    }

    void CharacterController2DComponent::serializeStepState( StateIO& io )
    {
        if ( io.isWriting() && _character.isValid() == false )
            return; // 캐릭터가 없으면 보간할 두 자리도 걸음 결과도 없다
        float2 previousPosition = _previousPosition;
        float2 position         = _state._position;
        float2 velocity         = _state._velocity;
        float2 groundNormal     = _state._groundNormal;
        io.value( previousPosition );
        io.value( position );
        io.value( velocity );
        io.value( groundNormal );
        if ( io.isWriting() || io.isOk() == false )
            return;
        // 캐릭터를 지을 때 두 자리를 트랜스폼(두 스텝 사이를 그린 자리)으로 잡는다 — 걸음 자리가 그것과 다르면 백엔드 캐릭터부터 옮긴다(2D 씬은 상태를 되돌리지 못한다).
        ScenePhysicsSubsystem* const pPhysics = findScenePhysics();
        IPhysicsScene2D* const       pScene   = pPhysics != nullptr ? pPhysics->findScene2D() : nullptr;
        const bool                   bMoved   = _character.isValid() && ( position == _state._position ) == false;
        if ( pScene != nullptr && bMoved )
            pScene->setCharacterPosition( _character, position );
        _previousPosition    = previousPosition;
        _state._position     = position;
        _state._velocity     = velocity;
        _state._groundNormal = groundNormal;
    }

    void CharacterController2DComponent::serializeInputState( StateIO& io )
    {
        CharacterCommand2D command{};
        _commandSlot.edit( [&command]( const CharacterCommand2D& pending )
        { command = pending; } );
        command.serializeCommand( io );
        if ( io.isWriting() || io.isOk() == false )
            return;
        _commandSlot.edit( [&command]( CharacterCommand2D& pending )
        { pending = command; } );
    }

    PhysicsShapeDesc2D CharacterController2DComponent::getScaledCapsule() const
    {
        PhysicsShapeDesc2D capsule;
        capsule._type       = PhysicsShapeType2D::Capsule;
        capsule._radius     = _radius;
        capsule._halfHeight = _halfHeight;
        return PhysicsComponent::makeScaledShape( capsule, _worldScale );
    }

    void CharacterController2DComponent::releasePhysics( ScenePhysicsSubsystem& physics )
    {
        if ( _character.isValid() == false )
            return;
        IPhysicsScene2D* pScene = physics.findScene2D();
        if ( pScene != nullptr )
            pScene->destroyCharacter( _character );
        _character     = PhysicsCharacterHandle{};
        _verticalSpeed = 0.0f;
        _airVelocity   = 0.0f;
        _bGrounded     = false;
    }
} // namespace sw
