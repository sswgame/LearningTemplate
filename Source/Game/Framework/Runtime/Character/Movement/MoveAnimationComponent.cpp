#include "pch.h"

#include "Game/Framework/Runtime/Character/Movement/MoveAnimationComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Character/Movement/IBodyScaleSource.h"

namespace sw
{
    MoveAnimationComponent::MoveAnimationComponent( GameObject& owner )
        : Component{ owner }
        , _teleport{}
        , _lastPosition{ 0.0f, 0.0f, 0.0f }
        , _speed{ 0.0f }
        , _bHasLast{ SW_FALSE }
    {
    }

    void MoveAnimationComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _bHasLast = SW_FALSE;
        _speed    = 0.0f;
    }

    void MoveAnimationComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        GameObject&    owner = getOwner();
        MeshComponent* pBody = getOwner().getComponent<MeshComponent>();
        if ( pBody == nullptr )
            return;
        const float3  position = pBody->getWorldPosition();
        const float3  step{ position._x - _lastPosition._x, 0.0f, position._z - _lastPosition._z };
        const float32 stepDistance = step.getLength();
        const bool    bTeleported  = _teleport.consume( *pBody ).has_value();
        const bool    bCounts      = _bHasLast == SW_TRUE && bTeleported == false && stepDistance <= _teleportDistance; // 거리는 알리지 않고 옮긴 것(네트 보정)의 몫이다
        _lastPosition              = position;
        _bHasLast                  = SW_TRUE;
        if ( bCounts == false )
            return;
        _speed = smoothSpeed( _speed, stepDistance, context.getDeltaTime().count(), _smoothing );

        SkeletalAnimatorComponent* pAnimator = owner.getComponent<SkeletalAnimatorComponent>();
        if ( pAnimator != nullptr )
        {
            // 큰 몸은 같은 걸음으로 더 멀리 간다 — 클립이 아는 속도는 배율 1 의 것이라 나눠 준다(발 미끄러짐). 배율이 0 보다 큼은 카탈로그가 검사했다.
            const IBodyScaleSource* const pBodyScale = owner.findInterface<IBodyScaleSource>();
            const float32                 bodyScale  = pBodyScale != nullptr ? pBodyScale->getBodyScale() : 1.0f;
            (void)pAnimator->getParameters().setNumberByName( _speedParameter, _speed / bodyScale ); // 선언에 없는 이름은 오류를 남긴다
        }
        if ( context.getDeltaTime().count() > 0.0f && stepDistance / context.getDeltaTime().count() > _faceMinSpeed )
        {
            const float3  rotation  = pBody->getLocalRotation();
            const float32 targetYaw = OrientationUtil::computeYaw( step );
            const float32 maxStep   = _turnRate.radians() * context.getDeltaTime().count();
            pBody->setLocalRotation( float3{ rotation._x, OrientationUtil::turnTowardAngle( rotation._y, targetYaw, maxStep ), rotation._z } );
        }
    }

    void MoveAnimationComponent::onWorldOriginShifted( const float3& delta )
    {
        _lastPosition += delta;
    }

    float32 MoveAnimationComponent::smoothSpeed( float32 previousSpeed, float32 stepDistance, float32 deltaTime, Duration smoothingSeconds )
    {
        if ( deltaTime <= 0.0f )
            return previousSpeed;
        const float32 stepSpeed = stepDistance / deltaTime;
        if ( smoothingSeconds <= Duration::zero() )
            return stepSpeed;
        const float32 blend = 1.0f - MathUtil::exp( -deltaTime / smoothingSeconds.toSecondsFloat32() );
        return previousSpeed + ( stepSpeed - previousSpeed ) * blend;
    }
} // namespace sw
