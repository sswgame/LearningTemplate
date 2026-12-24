#include "pch.h"

#include "Game/Samples/Hub/Shooter3D/ShooterBodyMovementComponent.h"

#include "Core/Delegate/Delegate.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Field/ForceFieldSubsystem.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterDeployComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterGameModeComponent.h"

namespace sw
{
    ShooterBodyMovementComponent::ShooterBodyMovementComponent( GameObject& owner )
        : Component{ owner }
        , _displayOffset{ 0.0f, 0.0f, 0.0f }
        , _bOnGround{ SW_TRUE }
        , _bNetDriven{ SW_FALSE }
        , _reserved{ 0 }
        , _suspensionCounter{}
    {
    }

    SpawnStateReset ShooterBodyMovementComponent::resetToSpawnState()
    {
        _moveVelocity  = float3{ 0.0f, 0.0f, 0.0f };
        _displayOffset = float3{ 0.0f, 0.0f, 0.0f };
        _verticalSpeed = 0.0f;
        _bOnGround     = SW_TRUE;
        return SpawnStateReset::Reset;
    }

    void ShooterBodyMovementComponent::copyTuning( const ShooterBodyMovementComponent& source )
    {
        // 튜닝 칸은 선언이 정한다 — 새 칸도 서버가 세운 몸에 함께 실린다.
        if ( PropertySerializer::copyAuthoredProperties( *StaticType(), ObjectAddress{ &source }, MutableObjectAddress{ this } ) == false )
            SW_LOG_ERROR_ID( "ShooterBodyMovement.TuningCopyFailed", "[Shooter] 이동 설정 칸을 서버가 세운 몸에 옮기지 못했다" );
    }

    bool ShooterBodyMovementComponent::stepMovement( const vector<ShooterArenaBox>& listBox, const vector<ShooterFloorStep>& listFloor, float32 deltaTime )
    {
        if ( deltaTime <= 0.0f || _bNetDriven == SW_TRUE )
            return false;
        const PawnComponent* pPawn = getOwner().getComponent<PawnComponent>();
        ShooterMoveInput     input = pPawn != nullptr && isSuspended() == false ? makeInput( pPawn->getIntent() ) : ShooterMoveInput{};
        // 무중력 · 반중력 구역은 캐릭터 · 강체와 같은 중력 필드를 읽는다
        const GameObjectManager* pManager = findManager();
        if ( pManager != nullptr )
            input._gravityScale = pManager->getSubsystem<ForceFieldSubsystem>().computeGravityScale( _position );
        const float3           before  = _position;
        bool                   bLanded = false;
        const ShooterMoveState next    = simulate( listBox, listFloor, getState(), input, deltaTime, bLanded );
        setState( next, float3{ next._position._x - before._x, 0.0f, next._position._z - before._z } * ( 1.0f / deltaTime ) );
        return bLanded;
    }

    ShooterMoveInput ShooterBodyMovementComponent::makeInput( const ControlIntent& intent ) const
    {
        ShooterMoveInput     input;
        const PawnComponent* pPawn = getOwner().getComponent<PawnComponent>();
        if ( pPawn == nullptr )
            return input;
        // 이동 축은 조종 요 기준이다 — 월드 XZ 로 돌리고 길이는 1 에서 자른다(아날로그 스틱 · AI 경로 속도는 그 비율로 느리다).
        const float3  world = intent.computeWorldMove();
        float3        move{ world._x, 0.0f, world._z };
        const float32 length = move.getLength();
        if ( length > 1.0f )
            move = move * ( 1.0f / length );
        input._move                                 = move;
        input._bSprint                              = _sprintButton.empty() == false && intent.isDown( pPawn->findButton( _sprintButton ) ) ? SW_TRUE : SW_FALSE;
        input._bJump                                = _jumpButton.empty() == false && intent.wasTriggered( pPawn->findButton( _jumpButton ) ) ? SW_TRUE : SW_FALSE;
        const ShooterDeployComponent* const pDeploy = getOwner().getComponent<ShooterDeployComponent>();
        if ( pDeploy != nullptr && pDeploy->isCarryingBody() )
        {
            input._speedScale = pDeploy->getCarrySpeedScale();
            input._bSprint    = SW_FALSE;
        }
        return input;
    }

    ShooterMoveState ShooterBodyMovementComponent::simulate( const vector<ShooterArenaBox>& listBox, const vector<ShooterFloorStep>& listFloor, const ShooterMoveState& state, const ShooterMoveInput& input, float32 deltaTime,
                                                             bool& outbLanded ) const
    {
        outbLanded             = false;
        ShooterMoveState next  = state;
        const float32    speed = ( input._bSprint == SW_TRUE ? _sprintSpeed : _walkSpeed ) * input._speedScale;
        const float3     start = ShooterFloorStep::carryStanding( listFloor, state._position, state._bOnGround == SW_TRUE ); // 딛은 바닥이 먼저 실어 나른다
        float3           feet  = start + input._move * ( speed * deltaTime );
        if ( input._bJump == SW_TRUE && next._bOnGround == SW_TRUE )
        {
            next._verticalSpeed = _jumpSpeed;
            next._bOnGround     = SW_FALSE;
        }
        next._verticalSpeed -= _gravity * input._gravityScale * deltaTime;
        feet._y += next._verticalSpeed * deltaTime;
        const float32 ground = ShooterFloorStep::computeGround( listFloor, feet, start._y );
        if ( feet._y <= ground )
        {
            outbLanded          = next._bOnGround == SW_FALSE;
            feet._y             = ground;
            next._verticalSpeed = 0.0f;
            next._bOnGround     = SW_TRUE;
        }
        else
        {
            next._bOnGround = SW_FALSE; // 뛰었거나 바닥 끝에서 내려섰다
        }
        next._position = ShooterArenaMath::resolveCircle( listBox, feet, _radius );
        return next;
    }

    ShooterMoveState ShooterBodyMovementComponent::getState() const
    {
        ShooterMoveState state;
        state._position      = _position;
        state._verticalSpeed = _verticalSpeed;
        state._bOnGround     = _bOnGround == SW_TRUE ? SW_TRUE : SW_FALSE;
        return state;
    }

    void ShooterBodyMovementComponent::setState( const ShooterMoveState& state, const float3& moveVelocity )
    {
        _position      = state._position;
        _verticalSpeed = state._verticalSpeed;
        _bOnGround     = state._bOnGround == SW_TRUE ? SW_TRUE : SW_FALSE;
        _moveVelocity  = moveVelocity;
    }

    void ShooterBodyMovementComponent::teleport( const AbsolutePosition& feet )
    {
        _position      = feet._value;
        _moveVelocity  = float3{ 0.0f, 0.0f, 0.0f };
        _verticalSpeed = 0.0f;
        _bOnGround     = SW_TRUE;
        ++_teleportCount;
    }
} // namespace sw

namespace sw
{
    float3 ShooterFloorStep::toAbsolute( const float3& position, float32 yaw, const float3& local )
    {
        // 요 0 이 +Z, 요 90° 가 +X 다(`ControlIntent::computeWorldMove` 와 같다).
        const float32 sinYaw = MathUtil::sin( yaw );
        const float32 cosYaw = MathUtil::cos( yaw );
        return position + float3{ local._x * cosYaw + local._z * sinYaw, local._y, -local._x * sinYaw + local._z * cosYaw };
    }

    float3 ShooterFloorStep::toLocal( const float3& position, float32 yaw, const float3& absolute )
    {
        return toAbsolute( float3{}, -yaw, absolute - position );
    }

    bool ShooterFloorStep::isOver( const float3& position, float32 yaw, const float3& feet ) const
    {
        const float3 local = toLocal( position, yaw, feet );
        return _halfSize._x > 0.0f && MathUtil::abs( local._x ) <= _halfSize._x && MathUtil::abs( local._z ) <= _halfSize._z;
    }

    bool ShooterFloorStep::isStandingAfter( const float3& feet ) const
    {
        return isOver( _toPosition, _toYaw, feet ) && MathUtil::abs( feet._y - ( _toPosition._y + _halfSize._y ) ) <= kStandingTolerance;
    }

    float3 ShooterFloorStep::carry( const float3& feet ) const
    {
        return toAbsolute( _toPosition, _toYaw, toLocal( _fromPosition, _fromYaw, feet ) );
    }

    float3 ShooterFloorStep::carryStanding( const vector<ShooterFloorStep>& listFloor, const float3& feet, bool bOnGround )
    {
        if ( bOnGround == false )
            return feet;
        for ( const ShooterFloorStep& floor : listFloor )
        {
            const bool bStanding = floor.isOver( floor._fromPosition, floor._fromYaw, feet ) && MathUtil::abs( feet._y - ( floor._fromPosition._y + floor._halfSize._y ) ) <= kStandingTolerance;
            if ( bStanding )
                return floor.carry( feet );
        }
        return feet;
    }

    float32 ShooterFloorStep::computeGround( const vector<ShooterFloorStep>& listFloor, const float3& feet, float32 startHeight )
    {
        float32 ground = 0.0f;
        for ( const ShooterFloorStep& floor : listFloor )
        {
            const float32 top = floor._toPosition._y + floor._halfSize._y;
            if ( startHeight >= top - kStepHeight && floor.isOver( floor._toPosition, floor._toYaw, feet ) )
                ground = MathUtil::max( ground, top );
        }
        return ground;
    }

    uint8 ShooterFloorStep::findNumber( const vector<ShooterFloorStep>& listFloor, const float3& feet )
    {
        for ( size_t floorIndex = 0; floorIndex < listFloor.size(); ++floorIndex )
        {
            if ( listFloor[floorIndex].isStandingAfter( feet ) )
                return static_cast<uint8>( floorIndex + 1u );
        }
        return 0;
    }
} // namespace sw
