#include "pch.h"

#include "GameFramework/Runtime/Gameplay/Gimmick/Movement/LaunchPadComponent.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Physics/Component/CharacterController2DComponent.h"
#include "Engine/Physics/Component/CharacterControllerComponent.h"
#include "Engine/Physics/Component/RigidBody2DComponent.h"
#include "Engine/Physics/Component/RigidBodyComponent.h"

namespace sw
{
    LaunchPadComponent::LaunchPadComponent()
        : TriggerComponent( TriggerAuthority::Local ) // 쏘기는 이동 시뮬레이션이라 월드마다 같이 돈다
        , _launchVelocity{ 0.0f, 12.0f, 0.0f }
    {
        setOnce( false ); // 발사대는 들어올 때마다 쏜다
    }

    bool LaunchPadComponent::onVolumeActivated( const GameObject& activator )
    {
        GameObject* const pTarget = resolveMutableActivator( activator );
        return pTarget != nullptr && launch( *pTarget );
    }

    bool LaunchPadComponent::launch( GameObject& target )
    {
        // 받는 쪽은 쏜 대상 하나라 이벤트를 거치지 않고 그 몸을 직접 부른다(언리얼 LaunchCharacter · AddImpulse(bVelChange) 자리).
        // 캐릭터 컨트롤러는 쏜 속도를 그대로 받는다. 수직 속도는 덮어쓰고, 수평 속도는 다시 디딜 때까지 유지한다.
        CharacterControllerComponent* pController = target.getComponent<CharacterControllerComponent>();
        if ( pController != nullptr )
        {
            pController->launch( _launchVelocity );
            return true;
        }
        CharacterController2DComponent* pController2D = target.getComponent<CharacterController2DComponent>();
        if ( pController2D != nullptr )
        {
            pController2D->launch( float2{ _launchVelocity._x, _launchVelocity._y } );
            return true;
        }
        // 동적 강체는 질량과 상관없이 같은 속도로 쏜다(속도 변경, 언리얼 AddImpulse 의 bVelChange). 정적 · 키네마틱은 움직이지 않는다.
        RigidBodyComponent* pBody = target.getComponent<RigidBodyComponent>();
        if ( pBody != nullptr && pBody->getBodyType() == PhysicsBodyType::Dynamic )
        {
            pBody->setLinearVelocity( _launchVelocity );
            pBody->wake();
            return true;
        }
        RigidBody2DComponent* pBody2D = target.getComponent<RigidBody2DComponent>();
        if ( pBody2D != nullptr && pBody2D->getBodyType() == PhysicsBodyType::Dynamic )
        {
            pBody2D->setLinearVelocity( float2{ _launchVelocity._x, _launchVelocity._y } );
            pBody2D->wake();
            return true;
        }
        return false;
    }
} // namespace sw
