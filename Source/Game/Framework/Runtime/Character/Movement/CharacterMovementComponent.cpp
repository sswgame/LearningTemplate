#include "pch.h"

#include "Game/Framework/Runtime/Character/Movement/CharacterMovementComponent.h"

#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Animation/Rig/RigInstance.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/Component/SceneLinkTransform.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Collision/PhysicsCastHit.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsSubsystem.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Character/Movement/ClimbZoneComponent.h"
#include "Game/Framework/Runtime/Character/Movement/MovementConstraint.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct CharacterPawnMovementComponentInternal
        {
            /** @brief 이보다 느리면 "서 있다" 로 봅니다(움직이는 쪽을 볼 때 방향을 바꾸지 않는다). */
            static constexpr float32 kMinFacingSpeed = 0.05f;
            /** @brief 몸 요가 이보다 덜 바뀌면 트랜스폼을 쓰지 않습니다(라디안). */
            static constexpr float32 kMinYawChange = 1.0e-5f;
            /** @brief 왼손 접점을 받는 리그의 점 대상 이름입니다(`knight_traversal.rig.xml`). 넣는 쪽과 감시 값이 같이 읽는다. */
            static const hashed_string& getLeftHandTarget()
            {
                static const hashed_string kName( "TraversalHandL" );
                return kName;
            }

            /** @brief @p current 를 @p target 으로 최대 @p maxDelta 만큼 옮긴 수평 속도입니다. */
            static float3 moveTowards( const float3& current, const float3& target, float32 maxDelta )
            {
                const float32 deltaX = target._x - current._x;
                const float32 deltaZ = target._z - current._z;
                const float32 length = MathUtil::sqrt( deltaX * deltaX + deltaZ * deltaZ );
                if ( length <= maxDelta || length <= 0.0f )
                    return float3{ target._x, 0.0f, target._z };
                const float32 scale = maxDelta / length;
                return float3{ current._x + deltaX * scale, 0.0f, current._z + deltaZ * scale };
            }

            /** @brief 물리 씬의 광선을 이동 방식 계산의 세계로 보입니다. 제 오브젝트의 바디와 걷지 못하는 층은 보지 않는다. */
            class SceneTraversalWorld final : public ITraversalWorld
            {
            public:
                SceneTraversalWorld( const IPhysicsScene3D* pScene, uint64 ownerObjectID )
                    : _pScene{ pScene }
                    , _ownerObjectID{ ownerObjectID }
                    , _layerMask{ PhysicsSubsystem::getGroundQueryLayerMask() }
                {
                }

                [[nodiscard]] bool tryRaycast( const float3& origin, const float3& direction, float32 maxDistance, TraversalHit& outHit ) const override
                {
                    PhysicsQueryFilter filter{};
                    filter._ignoreUserData = _ownerObjectID;
                    filter._layerMask      = _layerMask;
                    PhysicsCastHit3D hit{};
                    if ( _pScene == nullptr || _pScene->raycast( origin, direction, maxDistance, filter, hit ) == false )
                        return false;
                    outHit = TraversalHit{ hit._point, hit._normal, hit._distance, hit._material };
                    return true;
                }

            private:
                const IPhysicsScene3D* _pScene;
                uint64                 _ownerObjectID;
                uint32                 _layerMask;
            };

            /** @brief 고정한 점(로프 · 벽 · 난간)에 기대는 방식인지입니다. 링크를 넘으면 놓는다. */
            static bool isHolding( TraversalMode mode )
            {
                switch ( mode )
                {
                    case TraversalMode::ZoneClimb:
                    case TraversalMode::Swing:
                    case TraversalMode::Zip:
                    case TraversalMode::WallRun:
                    case TraversalMode::WallClimb:
                    case TraversalMode::LedgeHang:
                    case TraversalMode::Mantle:
                    case TraversalMode::Vault:
                    {
                        return true;
                    }
                    case TraversalMode::None:
                    case TraversalMode::FreeFall:
                    case TraversalMode::Parachute:
                    case TraversalMode::Glide:
                    case TraversalMode::Slide:
                    case TraversalMode::Ride:
                    case TraversalMode::Grind:
                    case TraversalMode::Fallen:
                    {
                        break;
                    }
                }
                return false;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    CharacterMovementComponent::CharacterMovementComponent( GameObject& owner )
        : Component{ owner }
        , _teleport{}
        , _sprintIndex{}
        , _jumpIndex{}
        , _ropeIndex{}
        , _zipIndex{}
        , _slideIndex{}
        , _rideIndex{}
        , _bNetDriven{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void CharacterMovementComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        resolveButtons();
        const SceneComponent* pScene = findOwnerScene();
        if ( pScene != nullptr )
            _facingYaw = pScene->getLocalRotation()._y;
    }

    void CharacterMovementComponent::resolveButtons()
    {
        _sprintIndex = PawnComponent::findOwnerButton( *this, _sprintButton );
        _jumpIndex   = PawnComponent::findOwnerButton( *this, _jumpButton );
        _ropeIndex   = PawnComponent::findOwnerButton( *this, _ropeButton );
        _zipIndex    = PawnComponent::findOwnerButton( *this, _zipButton );
        _slideIndex  = PawnComponent::findOwnerButton( *this, _slideButton );
        _rideIndex   = PawnComponent::findOwnerButton( *this, _rideButton );
    }

    void CharacterMovementComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        applyTraversalContacts( context.getDeltaTime().count() ); // 넷 걸음이 움직이는 몸(`_bNetDriven`)도 표시는 여기서 한다
        if ( _bNetDriven == SW_TRUE )
            return;
        GameObject&                   owner       = getOwner();
        const PawnComponent*          pPawn       = getOwner().getComponent<PawnComponent>();
        CharacterControllerComponent* pController = getOwner().getComponent<CharacterControllerComponent>();
        if ( pPawn == nullptr || pController == nullptr )
            return;
        // 멈춰 둔 몸(탑승 · 래그돌)은 걷지 않는다 — 다시 걸을 때 옛 속도로 나가지 않게 이어 오던 것을 지운다.
        if ( pController->isSuspended() )
        {
            _velocity  = float3{};
            _traversal = CharacterTraversalState{};
            pController->setMoveVelocity( float3{} );
            pController->setVerticalMoveSpeed( 0.0f );
            return;
        }
        // 운동을 지우는 순간이동(리스폰 · 문)은 컨트롤러의 것만이 아니라 여기서 잇는 걷는 속도 · 매달림도 지운다 — 남기면 옛 걸음으로 미끄러져 나간다.
        if ( _teleport.consume( *pController ) == TeleportType::ResetPhysics )
        {
            _velocity = float3{};
            _climbReleaseLeft.clear();
            _traversal = CharacterTraversalState{};
        }
        // 이펙트의 이동 제약(둔화 배율 · 속박/기절 · 점프 차단) — 이동기는 이 한 곳에서 읽는다(`MovementConstraint`).
        CharacterMoveState state         = makeState( pController );
        state._facingYaw                 = _facingYaw; // 트랜스폼에 쓴 값 그대로 — 감은 값과 견주면 저작한 각이 ±π 밖일 때 다시 쓴다
        const CharacterMotionInput input = advance( state, pPawn->getIntent(), MovementConstraint::read( owner ), *pController, context.getDeltaTime().count() );
        _velocity                        = state._velocity;
        _climbReleaseLeft                = state._climbReleaseLeft;
        _traversal                       = state._traversal;
        pController->applyMotionInput( input );
        applyFacingYaw( state._facingYaw );
    }

    CharacterMotionInput CharacterMovementComponent::advance( CharacterMoveState& inoutState, const ControlIntent& intent, const MovementConstraint& constraint,
                                                              const CharacterControllerComponent& controller, float32 deltaTime ) const
    {
        using Internal = CharacterPawnMovementComponentInternal;
        CharacterMotionInput input;
        if ( advanceClimb( inoutState, intent, constraint, deltaTime, input ) )
            return input;
        if ( advanceTraversal( inoutState, intent, constraint, controller, deltaTime, input ) )
            return input;
        // 목표 수평 속도 — 의도의 월드 이동(길이 1 이하) × 걸음 · 달리기 속도.
        const bool    bSwimming = inoutState._motion.getMovementMode() == CharacterMovementMode::Swimming;
        const float3  worldMove = constraint._bMoveBlocked == SW_TRUE ? float3{} : intent.computeWorldMove();
        const bool    bSprint   = intent.isDown( _sprintIndex ) && constraint._bSprintBlocked == SW_FALSE;
        const float32 landSpeed = bSprint ? _sprintSpeed : _walkSpeed;
        const float32 speed     = bSwimming ? _swimSpeed : landSpeed;
        const float3  target{ worldMove._x * speed, 0.0f, worldMove._z * speed };
        const bool    bHasTarget = target._x != 0.0f || target._z != 0.0f;
        inoutState._velocity     = Internal::moveTowards( inoutState._velocity, target, ( bHasTarget ? _acceleration : _deceleration ) * deltaTime );
        input._moveVelocity      = inoutState._velocity;
        // 둔화 배율은 컨트롤러의 이동 계수로 넘긴다 — 표면 · 지역 입구(`ZoneContactComponent`)가 같은 계약을 넘겨도 최솟값이라 두 번 곱하지 않는다.
        input._moveScale = constraint._speedScale;
        // 헤엄의 위아래 — 위아래 의도와 점프 누름(언리얼은 물에서 점프가 위로 헤엄친다). 물 밖에서는 0 이라 컨트롤러가 쓰지 않는다.
        const bool bJumpAllowed = constraint._bJumpBlocked == SW_FALSE;
        float32    swimUp       = worldMove._y;
        if ( bJumpAllowed && intent.isDown( _jumpIndex ) )
            swimUp = 1.0f;
        input._verticalMoveSpeed = bSwimming ? MathUtil::clamp( swimUp, -1.0f, 1.0f ) * _swimSpeed : 0.0f;
        // 점프는 디뎠거나 몸이 다 잠기지 않은 채(수면) 헤엄칠 때다 — 깊은 물속의 점프 누름은 위로 헤엄치기뿐이다.
        const bool bAtSurface     = bSwimming && controller.getPhysicsField()._immersion < 1.0f;
        const bool bJumpRequested = intent.wasTriggered( _jumpIndex ) && bJumpAllowed;
        const bool bCanPushOff    = inoutState._motion._bGrounded == SW_TRUE || bAtSurface;
        if ( bJumpRequested && bCanPushOff )
            input._jumpSpeed = _jumpSpeed;

        // 몸 방향 — 조종 요, 또는 움직이는 쪽.
        float32       targetYaw   = inoutState._facingYaw;
        const float32 movingSpeed = inoutState._velocity.getHorizontal().getLength();
        if ( _facingMode == PawnFacingMode::ControlYaw )
            targetYaw = intent._controlYaw;
        else if ( movingSpeed > Internal::kMinFacingSpeed )
            targetYaw = OrientationUtil::computeYaw( inoutState._velocity );
        inoutState._facingYaw = turnToward( inoutState._facingYaw, targetYaw, deltaTime );
        return input;
    }

    bool CharacterMovementComponent::advanceClimb( CharacterMoveState& inoutState, const ControlIntent& intent, const MovementConstraint& constraint, float32 deltaTime,
                                                   CharacterMotionInput& outInput ) const
    {
        const bool bWasClimbing = inoutState._traversal._mode == TraversalMode::ZoneClimb;
        const bool bFree        = bWasClimbing || inoutState._traversal._mode == TraversalMode::None; // 로프 · 활강 중에는 구역을 잡지 않는다
        if ( bWasClimbing )
            inoutState._traversal._mode = TraversalMode::None;
        (void)inoutState._climbReleaseLeft.update( GameSeconds{ deltaTime } ); // 남았는지는 아래 isActive 로 본다
        if ( inoutState._climbReleaseLeft.isActive() || bFree == false )
            return false;
        const GameObject&               owner    = getOwner();
        const GameObjectManager* const  pManager = findManager();
        const ClimbZoneComponent* const pZone    = pManager != nullptr ? ClimbZoneComponent::findClimbZone( *pManager, owner.getHandle() ) : nullptr;
        if ( pZone == nullptr )
            return false;
        const float3  facing    = pZone->computeFacing();
        const float3  worldMove = constraint._bMoveBlocked == SW_TRUE ? float3{} : intent.computeWorldMove();
        const float32 into      = worldMove._x * facing._x + worldMove._z * facing._z;
        const float32 climb     = MathUtil::clamp( worldMove._y + into, -1.0f, 1.0f );
        // 땅에서는 올라가는 쪽으로만 잡는다. 공중에서는 어느 쪽이든 누르면 잡고(발판 끝에서 뒷걸음쳐 내려가기), 매달린 뒤에는 놓아도 그 자리에 머문다.
        const bool bGrab = inoutState._motion._bGrounded == SW_TRUE ? climb > 0.0f : ( climb != 0.0f || bWasClimbing );
        if ( bGrab == false )
            return false;
        inoutState._velocity  = float3{};
        const bool bClimbJump = bWasClimbing && intent.wasTriggered( _jumpIndex );
        if ( bClimbJump && constraint._bJumpBlocked == SW_FALSE )
        {
            const float3 flatMove{ worldMove._x, 0.0f, worldMove._z };
            const bool   bAlongMove  = pZone->isSwing() && flatMove.getLengthSquared() > 0.0f;
            const float3 away        = bAlongMove ? flatMove.normalize() : facing * -1.0f;
            outInput._launchVelocity = away * _climbPushOffSpeed + float3{ 0.0f, _jumpSpeed, 0.0f };
            inoutState._climbReleaseLeft.start( _climbRelease );
            return true;
        }
        const float3 right{ facing._z, 0.0f, -facing._x };
        const float3 along   = pZone->computeAxis() * ( climb * pZone->getClimbSpeed() );
        const float3 lateral = right * ( ( worldMove._x * right._x + worldMove._z * right._z ) * pZone->getLateralSpeed() );
        // 벽 쪽으로 미는 몫은 걷는 속도로 함께 민다 — 벽이 막는 동안은 붙어 있게 하고, 꼭대기에서는 발판 위로 걸어 나가게 한다. 밧줄은 뒤에 벽이 없어 밀면 놓친다.
        const float3 toward         = pZone->isSwing() ? float3{} : facing * ( MathUtil::max( into, 0.0f ) * _walkSpeed );
        outInput._climbVelocity     = ( along + lateral + toward ) * constraint._speedScale;
        outInput._bClimb            = SW_TRUE;
        inoutState._traversal._mode = TraversalMode::ZoneClimb;
        inoutState._facingYaw       = turnToward( inoutState._facingYaw, OrientationUtil::computeYaw( facing ), deltaTime );
        return true;
    }

    bool CharacterMovementComponent::advanceTraversal( CharacterMoveState& inoutState, const ControlIntent& intent, const MovementConstraint& constraint,
                                                       const CharacterControllerComponent& controller, float32 deltaTime, CharacterMotionInput& outInput ) const
    {
        const GameObjectManager* const pManager = findManager();
        if ( pManager == nullptr )
            return false;
        const bool     bMoveBlocked = constraint._bMoveBlocked == SW_TRUE;
        const bool     bJumpBlocked = constraint._bJumpBlocked == SW_TRUE;
        TraversalInput input;
        input._worldMove    = bMoveBlocked ? float3{} : intent.computeWorldMove();
        input._localMove    = bMoveBlocked ? float2{ 0.0f, 0.0f } : intent._move;
        input._yaw          = intent._controlYaw;
        input._pitch        = intent._controlPitch;
        input._bJumpPressed = bJumpBlocked == false && intent.wasTriggered( _jumpIndex );
        input._bRopePressed = intent.wasTriggered( _ropeIndex );
        input._bRopeHeld    = intent.isDown( _ropeIndex );
        input._bZipPressed  = intent.wasTriggered( _zipIndex );
        input._bSlideHeld   = intent.isDown( _slideIndex );
        input._bRidePressed = intent.wasTriggered( _rideIndex );

        // 몸은 상태(`_motion`)에서만 읽는다 — 되감아 다시 돌리는 걸음이 같은 답을 내야 한다.
        const CharacterMotionState& motion = inoutState._motion;
        const PhysicsFieldSample&   field  = controller.getPhysicsField();
        TraversalBody               body;
        body._position  = motion._position;
        body._velocity  = motion._walkVelocity + motion._airVelocity + float3{ 0.0f, motion._verticalSpeed, 0.0f };
        body._wind      = field._flowVelocity;
        body._facingYaw = inoutState._facingYaw;
        body._radius    = controller.getRadius();
        body._friction  = field._friction;
        body._gravity   = PhysicsSubsystem::getConfiguredGravityMagnitude();
        body._jumpSpeed = _jumpSpeed;
        body._walkSpeed = _walkSpeed;
        body._bGrounded = motion._bGrounded == SW_TRUE;

        const ScenePhysicsSubsystem&                                      physics = pManager->getSubsystem<ScenePhysicsSubsystem>();
        const CharacterPawnMovementComponentInternal::SceneTraversalWorld world{ physics.findScene3D(), getOwner().getObjectID() };
        const TraversalOutput                                             output = _traversalDef.step( world, input, body, inoutState._traversal, deltaTime );
        if ( output._bDrive == false )
            return false;
        outInput._bDrive        = SW_TRUE;
        outInput._driveVelocity = output._velocity;
        if ( output._bFaceYaw )
            inoutState._facingYaw = MathUtil::wrapAngle( output._facingYaw );
        // 땅에서 방식을 끝내면(슬라이드 · 보드에서 내림) 걷는 속도가 그 운동량을 잇는다. 공중에서는 컨트롤러의 공중 관성이 잇는다.
        const bool bLandedExit = inoutState._traversal._mode == TraversalMode::None && body._bGrounded && output._velocity._y <= 0.0f;
        inoutState._velocity   = bLandedExit ? output._velocity.getHorizontal() : float3{};
        return true;
    }

    string CharacterMovementComponent::describeTraversalMode() const
    {
        return string{ getEnumName( _traversal._mode ) };
    }

    void CharacterMovementComponent::applyTraversalContacts( float32 deltaTime )
    {
        using Internal                                  = CharacterPawnMovementComponentInternal;
        PoseModifierComponent*              pModifier   = getOwner().getComponent<PoseModifierComponent>();
        const CharacterControllerComponent* pController = getOwner().getComponent<CharacterControllerComponent>();
        if ( pModifier == nullptr || pController == nullptr )
            return;
        // 상태는 지난 걸음의 것이다 — 벽 · 보드 접점은 몸을 따라가므로 이번 걸음만큼 앞당긴다.
        float3 feet = pController->getMotionState()._position;
        if ( _traversal._mode != TraversalMode::None )
            feet += _traversal._velocity * deltaTime;
        const TraversalContacts    contacts = _traversalDef.computeContacts( _traversal, feet, _facingYaw );
        static const hashed_string kRightHandTarget( "TraversalHandR" );
        static const hashed_string kLeftFootTarget( "TraversalFootL" );
        static const hashed_string kRightFootTarget( "TraversalFootR" );
        pModifier->setTargetPoint( Internal::getLeftHandTarget(), contacts._leftHand, contacts._bHands );
        pModifier->setTargetPoint( kRightHandTarget, contacts._rightHand, contacts._bHands );
        pModifier->setTargetPoint( kLeftFootTarget, contacts._leftFoot, contacts._bFeet );
        pModifier->setTargetPoint( kRightFootTarget, contacts._rightFoot, contacts._bFeet );
        if ( pModifier->isRigReady() )
        {
            const bool bRiding = _traversal._mode == TraversalMode::Ride || _traversal._mode == TraversalMode::Grind;
            pModifier->getRigInstance().getBodyInput().setRideFootLift( bRiding ? _traversalDef._rideGear._footLift : 0.0f );
        }
    }

    float32 CharacterMovementComponent::getTraversalHandContact() const
    {
        const PoseModifierComponent* pModifier = getOwner().getComponent<PoseModifierComponent>();
        return pModifier != nullptr ? pModifier->getTargetPointWeight( CharacterPawnMovementComponentInternal::getLeftHandTarget() ) : 0.0f;
    }

    float32 CharacterMovementComponent::getTraversalFootLift() const
    {
        const PoseModifierComponent* pModifier = getOwner().getComponent<PoseModifierComponent>();
        return pModifier != nullptr && pModifier->isRigReady() ? pModifier->getRigInstance().getBodyInput().getFootLift() : 0.0f;
    }

    void CharacterMovementComponent::onWorldOriginShifted( const float3& delta )
    {
        Component::onWorldOriginShifted( delta );
        if ( _traversal._mode != TraversalMode::None )
            _traversal._anchor += delta;
    }

    void CharacterMovementComponent::setFacingYaw( float32 facingYaw )
    {
        _facingYaw             = facingYaw;
        SceneComponent* pScene = findOwnerScene();
        if ( pScene == nullptr )
            return;
        float3 rotation = pScene->getLocalRotation();
        rotation._y     = _facingYaw;
        pScene->setLocalRotation( rotation );
    }

    void CharacterMovementComponent::onLinkTraversed( const GameObject& traveler, const SceneLinkTransform& link )
    {
        if ( &traveler != &getOwner() )
            return;
        const float3 velocity = link.mapDirection( _velocity );
        _velocity             = float3{ velocity._x, 0.0f, velocity._z };
        _traversal._velocity  = link.mapDirection( _traversal._velocity );
        if ( CharacterPawnMovementComponentInternal::isHolding( _traversal._mode ) )
            _traversal.release( Duration::zero() );
        setFacingYaw( link.mapYaw( _facingYaw ) );
    }

    float32 CharacterMovementComponent::turnToward( float32 facingYaw, float32 targetYaw, float32 deltaTime ) const
    {
        using Internal       = CharacterPawnMovementComponentInternal;
        const float32 newYaw = OrientationUtil::turnTowardAngle( facingYaw, targetYaw, _turnRate * deltaTime );
        return MathUtil::abs( MathUtil::wrapAngle( newYaw - facingYaw ) ) <= Internal::kMinYawChange ? facingYaw : MathUtil::wrapAngle( newYaw );
    }

    void CharacterMovementComponent::applyFacingYaw( float32 facingYaw )
    {
        if ( facingYaw != _facingYaw )
            setFacingYaw( facingYaw );
    }

    void CharacterMovementComponent::setNetDriven( bool bNetDriven )
    {
        _bNetDriven                               = bNetDriven ? SW_TRUE : SW_FALSE;
        CharacterControllerComponent* pController = getOwner().getComponent<CharacterControllerComponent>();
        if ( pController != nullptr )
            pController->setManualSimulation( bNetDriven );
    }

    CharacterMoveState CharacterMovementComponent::getState() const
    {
        return makeState( getOwner().getComponent<CharacterControllerComponent>() );
    }

    CharacterMoveState CharacterMovementComponent::makeState( const CharacterControllerComponent* pController ) const
    {
        CharacterMoveState state;
        if ( pController != nullptr )
            state._motion = pController->getMotionState();
        state._velocity         = _velocity;
        state._climbReleaseLeft = _climbReleaseLeft;
        state._facingYaw        = MathUtil::wrapAngle( _facingYaw );
        state._traversal        = _traversal;
        return state;
    }

    void CharacterMovementComponent::setState( const CharacterMoveState& state )
    {
        _velocity                                 = state._velocity;
        _climbReleaseLeft                         = state._climbReleaseLeft;
        _traversal                                = state._traversal;
        CharacterControllerComponent* pController = getOwner().getComponent<CharacterControllerComponent>();
        if ( pController != nullptr )
            pController->setMotionState( state._motion );
        applyFacingYaw( state._facingYaw );
    }

    CharacterMoveState CharacterMovementComponent::simulate( const CharacterMoveState& state, const ControlIntent& intent, float32 deltaTime, CharacterMotionPass pass )
    {
        GameObject&                   owner       = getOwner();
        CharacterControllerComponent* pController = getOwner().getComponent<CharacterControllerComponent>();
        if ( pController == nullptr || pController->getCharacterHandle().isValid() == false )
            return state; // 몸이 아직 서지 않았다(첫 물리 프레임 전 · 탑승 중) — 입력은 썼고 자리는 그대로다
        CharacterMoveState         next  = state;
        const CharacterMotionInput input = advance( next, intent, MovementConstraint::read( owner ), *pController, deltaTime );
        next._motion                     = pController->simulateMotion( next._motion, input, deltaTime, pass );
        return next;
    }

    void CharacterMovementComponent::copyTuning( const CharacterMovementComponent& source )
    {
        // 튜닝 칸은 선언이 정한다 — 새 칸도 서버가 세운 몸에 함께 실린다.
        if ( PropertySerializer::copyAuthoredProperties( *StaticType(), ObjectAddress{ &source }, MutableObjectAddress{ this } ) == false )
            SW_LOG_ERROR_ID( "CharacterMovement.TuningCopyFailed", "CharacterMovementComponent: 이동 설정 칸을 사본 몸에 옮기지 못했다" );
        resolveButtons();
    }
} // namespace sw
