// HittableTest — 맞음 전달이 피해 받는 쪽(IHittable)을 한 번 먼저 부르고 그 다음 반응(맞음 사건)에 알리는지 본다(nogpu, 헤드리스).
#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Delegate/Subscription.h"

#include "Engine/World/Character/Hit/CharacterHitResult.h"
#include "Engine/World/Character/Hit/IHittable.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Framework/TestCaseRegistration.h"

namespace sw
{
    REFLECT( HideInMenu )
    struct HittableTestComponent : public Component
    {
        REFLECT_BODY();
        string       _order;
        Subscription _hitSubscription;
        PROPERTY( Interface = IHittable )
        HitReceiverPort<HittableTestComponent> _hitReceiverPort{ *this };

        explicit HittableTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        /** @brief 피해를 받으면 `R` 을 적습니다(포트가 넘긴다). */
        void receiveHit( const HitInfo& /*hit*/ ) { _order.push_back( 'R' ); }

        /** @brief 반응(맞음 사건)을 받으면 `E` 를 적습니다. */
        void handleHit( const HitInfo& /*hit*/ ) { _order.push_back( 'E' ); }

    protected:
        void onRegister( GameObjectManager& manager ) override
        {
            Component::onRegister( manager );
            _hitSubscription = GameObjectEvents::listen<&HittableTestComponent::handleHit>( *this, &GameObjectEvents::_hitReceived );
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestHittable )

using namespace sw;

/**
 * @brief [HittableTest] 피해는 받는 쪽이 반응보다 먼저 한 번 받는다(언리얼 TakeDamage → OnTakeAnyDamage)
 */
SW_TEST_CASE( HittableTest, ReceiverTakesTheHitBeforeReactions )
{
    GameObjectManager      manager;
    GameObject*            pTarget    = manager.createGameObject( hashed_string( "Target" ) );
    HittableTestComponent* pComponent = pTarget->addComponent<HittableTestComponent>();
    manager.beginPlay();
    HitInfo hit;
    hit._damage = 5.0f;
    CharacterHitResult::deliverHit( *pTarget, hit );
    SW_EXPECT_TRUE( pComponent->_order == "RE" );
}

SW_TEST_FILE_END()

#include "TestHittable.cpp.gen.inl"
