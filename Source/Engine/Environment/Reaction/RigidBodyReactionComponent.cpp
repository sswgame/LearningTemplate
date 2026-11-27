#include "pch.h"

#include "Engine/Environment/Reaction/RigidBodyReactionComponent.h"

#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    namespace
    {
        struct RigidBodyReactionComponentInternal
        {
            /** @brief 유지를 켜는 몫만 한다 — 끌림 · 구름은 시스템이 같은 프레임 사건 목록에서 모든 몸을 한 차례로 판정한다(컴포넌트마다 부르지 않는다). */
            static void onCollisionStay( Component& /*self*/, const CollisionInfo& /*collision*/ ) {}
        };
    } // namespace

    RigidBodyReactionComponent::RigidBodyReactionComponent()
        : _staySubscription{}
    {
        setCanEverTick( false );
    }

    void RigidBodyReactionComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        ContactStayListener listener;
        listener._pOnCollisionStay = &RigidBodyReactionComponentInternal::onCollisionStay;
        _staySubscription          = manager.getSubsystem<ScenePhysicsSubsystem>().registerContactStayListener( *this, listener );
    }

    void RigidBodyReactionComponent::onUnregister( GameObjectManager& manager )
    {
        _staySubscription.reset();
        Component::onUnregister( manager );
    }
} // namespace sw
