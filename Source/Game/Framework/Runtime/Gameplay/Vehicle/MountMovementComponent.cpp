#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/MountMovementComponent.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"

#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    namespace
    {
        struct MountMovementComponentInternal
        {
            static constexpr float32 kMountMass = 500.0f;

            /** @brief 이동 크기가 이 값 안이면 서 있는 것으로 봅니다. 스틱 떨림을 무시하기 위한 값입니다. */
            static constexpr float32 kMoveDeadzone = 0.05f;
            /** @brief 이동 크기가 이 값 아래이면 걷기이고, 이 값 위이면 속보입니다. */
            static constexpr float32 kTrotThreshold = 0.5f;
            /** @brief 이동 크기가 이 값 위이면 구보입니다. */
            static constexpr float32 kCanterThreshold = 0.95f;
        };
    } // namespace

    MountMovementComponent::MountMovementComponent( GameObject& owner )
        : Component{ owner }
        , _netPosition{}
        , _bGallopAllowed{ SW_TRUE }
        , _bNetDriven{ SW_FALSE }
        , _bUseRootMotion{ SW_FALSE }
        , _reserved{ 0 }
    {
        _inertia._mass                   = MountMovementComponentInternal::kMountMass;
        _inertia._rollingResistanceScale = 0.0f; // 표면은 걷는 이동 계수가 이미 줄인다
    }

    void MountMovementComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        const SceneComponent* pRoot = findOwnerScene();
        if ( pRoot != nullptr )
            _facingYaw = pRoot->getLocalRotation()._y;
    }

    MountGait MountMovementComponent::computeRequestedGait( float32 moveAmount, bool bSprint )
    {
        using Internal = MountMovementComponentInternal;
        if ( moveAmount <= Internal::kMoveDeadzone )
            return MountGait::Idle;
        if ( bSprint && moveAmount >= Internal::kTrotThreshold )
            return MountGait::Gallop;
        if ( moveAmount < Internal::kTrotThreshold )
            return MountGait::Walk;
        return moveAmount < Internal::kCanterThreshold ? MountGait::Trot : MountGait::Canter;
    }

    struct MountMovementComponent::GaitTuning
    {
        MountGait _gait;
        float32 MountMovementComponent::* _pSpeed; ///< 목표 속도 칸. 서 있는 걸음새는 nullptr(0 m/s)
        float32 MountMovementComponent::* _pTurnRate;
    };

    const MountMovementComponent::GaitTuning* MountMovementComponent::findGaitTuning( MountGait gait )
    {
        static constexpr GaitTuning kArrTuning[] = {
            {  MountGait::Idle,                               nullptr,   &MountMovementComponent::_idleTurnRate},
            {  MountGait::Walk,   &MountMovementComponent::_walkSpeed,   &MountMovementComponent::_walkTurnRate},
            {  MountGait::Trot,   &MountMovementComponent::_trotSpeed,   &MountMovementComponent::_trotTurnRate},
            {MountGait::Canter, &MountMovementComponent::_canterSpeed, &MountMovementComponent::_canterTurnRate},
            {MountGait::Gallop, &MountMovementComponent::_gallopSpeed, &MountMovementComponent::_gallopTurnRate},
        };
        for ( const GaitTuning& tuning : kArrTuning )
        {
            if ( tuning._gait == gait )
                return &tuning;
        }
        return nullptr;
    }

    float32 MountMovementComponent::computeGaitSpeed( MountGait gait ) const
    {
        const GaitTuning* pTuning = findGaitTuning( gait );
        return pTuning != nullptr && pTuning->_pSpeed != nullptr ? this->*pTuning->_pSpeed : 0.0f;
    }

    float32 MountMovementComponent::computeGaitTurnRate( MountGait gait ) const
    {
        const GaitTuning* pTuning = findGaitTuning( gait );
        return pTuning != nullptr ? this->*pTuning->_pTurnRate : 0.0f;
    }

    static_assert( static_cast<uint8>( MountGait::Gallop ) == 4, "MountMoveState 의 걸음새 Max 를 열거의 끝 값과 맞춘다" );

    void MountMovementComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _bNetDriven == SW_TRUE )
            return;
        GameObject&          owner = getOwner();
        const PawnComponent* pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr )
            return;
        MountMoveState state;
        state._facingYaw      = _facingYaw;
        state._forwardSpeed   = _forwardSpeed;
        state._maxGait        = static_cast<uint8>( _maxGait );
        state._bGallopAllowed = _bGallopAllowed;
        // 디딘 면이 진행 방향으로 오르면 법선이 뒤로 눕는다(오르막 사인 = −법선·진행). 진행 방향은 이번 걸음이 돌린 요라 조향을 먼저 한 번 구한다. 디딘 데가 없으면 경사 없음.
        CharacterControllerComponent* pController = owner.getComponent<CharacterControllerComponent>();
        float32                       turn        = 0.0f;
        float32                       slopeSin    = 0.0f;
        if ( pController != nullptr && pController->isGrounded() )
        {
            MountMoveState turned = state;
            advance( turned, pPawn->getIntent(), 0.0f, context.getDeltaTime().count(), turn );
            slopeSin = -pController->getGroundNormal().dot( OrientationUtil::computeLookDirection( turned._facingYaw, 0.0f ) );
        }
        advance( state, pPawn->getIntent(), slopeSin, context.getDeltaTime().count(), turn );
        _gait         = state.getGait();
        _facingYaw    = state._facingYaw;
        _forwardSpeed = state._forwardSpeed;

        // 자기 요 방향으로 간다. 요가 0 이면 +Z 쪽이고 +X 쪽으로 돈다. 루트 모션이면 애니메이션이 옮긴다.
        const float3    velocity          = OrientationUtil::computeLookDirection( _facingYaw, 0.0f ) * _forwardSpeed;
        SceneComponent* pRoot             = owner.getPrimarySceneComponent();
        const bool      bMoveRootDirectly = pRoot != nullptr && _bUseRootMotion == false && _forwardSpeed != 0.0f;
        if ( pController != nullptr )
            pController->setMoveVelocity( _bUseRootMotion ? float3{} : velocity );
        else if ( bMoveRootDirectly )
            pRoot->setWorldPosition( pRoot->getWorldPosition() + velocity * context.getDeltaTime().count() );
        applyAnimatorParameters( turn );
        if ( pRoot != nullptr && turn != 0.0f )
        {
            float3 rotation = pRoot->getLocalRotation();
            rotation._y     = _facingYaw;
            pRoot->setLocalRotation( rotation );
        }
    }

    void MountMovementComponent::advance( MountMoveState& inoutState, const ControlIntent& intent, float32 slopeSin, float32 deltaTime, float32& outTurn ) const
    {
        using Internal           = MountMovementComponentInternal;
        const float3  worldMove  = intent.computeWorldMove();
        const float32 moveAmount = MathUtil::min( 1.0f, worldMove.getHorizontal().getLength() );

        // 걸음새: 요청에 질주 허용과 상한을 적용한다.
        MountGait gait = computeRequestedGait( moveAmount, intent.isDown( PawnComponent::findOwnerButton( *this, _sprintButton ) ) );
        if ( gait == MountGait::Gallop && inoutState._bGallopAllowed == SW_FALSE )
            gait = MountGait::Canter;
        if ( static_cast<uint8>( gait ) > inoutState._maxGait )
            gait = static_cast<MountGait>( inoutState._maxGait );
        inoutState._gait = static_cast<uint8>( gait );

        // 의도의 월드 방향으로 몸을 돌린다. 걸음새마다 조향 속도가 다르다. 서 있으면 돌지 않는다.
        outTurn = 0.0f;
        if ( moveAmount > Internal::kMoveDeadzone )
        {
            const float32 wantYaw = OrientationUtil::computeYaw( worldMove );
            const float32 newYaw  = OrientationUtil::turnTowardAngle( inoutState._facingYaw, wantYaw, computeGaitTurnRate( gait ) * deltaTime );
            outTurn               = MathUtil::clamp( MathUtil::wrapAngle( wantYaw - inoutState._facingYaw ), -1.0f, 1.0f );
            inoutState._facingYaw = MathUtil::wrapAngle( newYaw );
        }
        // 바깥 힘(경사 중력 · 공기 저항)을 먼저 더하고 걸음새 속도로 다가간다 — 다리가 미는 힘(가속 · 감속)이 당김보다 크면 걸음새를 지키고, 서 있는 말이 비탈에서 밀려 내려가지 않는다.
        inoutState._forwardSpeed += _inertia.computeAlongAcceleration( inoutState._forwardSpeed, slopeSin, 0.0f, deltaTime ) * deltaTime;
        const float32 targetSpeed = computeGaitSpeed( gait );
        // 다리가 미는 가속은 출력 한계(일률)로 자른다 — 출력이 모자라면 가파른 오르막에서 걸음새 속도를 잃는다.
        const float32 rate       = targetSpeed > inoutState._forwardSpeed ? _inertia.limitDriveAcceleration( _acceleration, inoutState._forwardSpeed ) : _deceleration;
        inoutState._forwardSpeed = MathUtil::moveToward( inoutState._forwardSpeed, targetSpeed, rate * deltaTime );
    }

    void MountMovementComponent::applyAnimatorParameters( float32 turn ) const
    {
        SkeletalAnimatorComponent* pAnimator = getOwner().getComponent<SkeletalAnimatorComponent>();
        if ( pAnimator == nullptr )
            return;
        if ( _gaitParameter.empty() == false )
            (void)pAnimator->getParameters().setNumberByName( _gaitParameter, static_cast<float32>( static_cast<uint8>( _gait ) ) );
        if ( _turnParameter.empty() == false )
            (void)pAnimator->getParameters().setNumberByName( _turnParameter, turn );
    }

    void MountMovementComponent::onWorldOriginShifted( const float3& delta )
    {
        _netPosition += delta;
    }

    bool MountMovementComponent::setNetDriven( bool bNetDriven )
    {
        const SceneComponent* pRoot           = findOwnerScene();
        const bool            bNetUnsupported = bNetDriven && ( pRoot == nullptr || _bUseRootMotion || getOwner().getComponent<CharacterControllerComponent>() != nullptr );
        if ( bNetUnsupported )
        {
            SW_LOG_ERROR_ID( "MountMovement.NotPredictable", "Mount '%#' cannot be driven by the network tick - it needs a root and no character controller or root motion",
                             getOwnerName().c_str() );
            return false;
        }
        if ( bNetDriven && _bNetDriven == SW_FALSE )
            _netPosition = pRoot->getWorldPosition();
        _bNetDriven = bNetDriven ? SW_TRUE : SW_FALSE;
        return true;
    }

    MountMoveState MountMovementComponent::getState() const
    {
        const SceneComponent* pRoot = findOwnerScene();
        MountMoveState        state;
        if ( _bNetDriven == SW_TRUE )
            state._position = _netPosition;
        else if ( pRoot != nullptr )
            state._position = pRoot->getWorldPosition();
        state._facingYaw      = MathUtil::wrapAngle( _facingYaw );
        state._forwardSpeed   = _forwardSpeed;
        state._gait           = static_cast<uint8>( _gait );
        state._maxGait        = static_cast<uint8>( _maxGait );
        state._bGallopAllowed = _bGallopAllowed;
        return state;
    }

    void MountMovementComponent::setState( const MountMoveState& state, const float3& displayPosition )
    {
        const float32   turn  = MathUtil::clamp( MathUtil::wrapAngle( state._facingYaw - _facingYaw ), -1.0f, 1.0f );
        SceneComponent* pRoot = findOwnerScene();
        _netPosition          = state._position;
        _facingYaw            = state._facingYaw;
        _forwardSpeed         = state._forwardSpeed;
        _gait                 = state.getGait();
        _maxGait              = static_cast<MountGait>( state._maxGait );
        _bGallopAllowed       = state._bGallopAllowed;
        if ( pRoot == nullptr )
            return;
        pRoot->setWorldPosition( displayPosition );
        float3 rotation = pRoot->getLocalRotation();
        rotation._y     = _facingYaw;
        pRoot->setLocalRotation( rotation );
        applyAnimatorParameters( turn );
    }

    MountMoveState MountMovementComponent::simulate( const MountMoveState& state, const ControlIntent& intent, float32 deltaTime ) const
    {
        MountMoveState next = state;
        float32        turn = 0.0f;
        advance( next, intent, 0.0f, deltaTime, turn ); // 컨트롤러 없는 탈것이라 디딘 면을 모른다(경사 없음) — 틱과 같다
        next._position += OrientationUtil::computeLookDirection( next._facingYaw, 0.0f ) * ( next._forwardSpeed * deltaTime );
        return next;
    }
} // namespace sw
