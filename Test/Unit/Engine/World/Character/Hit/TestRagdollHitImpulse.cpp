// RagdollHitImpulseTest: 죽인 맞음 하나는 래그돌에 충격을 한 번 준다 — 맞음 사건과 치명 사건이 어느 차례로 와도(nogpu, 에셋 없음. 충격은 쌓인 채 본다).
#include "pch.h"

#include "Engine/World/Character/Hit/CharacterHitResult.h"
#include "Engine/World/Character/Hit/RagdollComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestRagdollHitImpulse )

using namespace sw;

namespace
{
    /** @brief 래그돌의 충격 대기 목록을 `PROPERTY( NoSave )` 칸으로 읽습니다. */
    struct RagdollTestAccess
    {
        static constexpr const utf8* kPendingImpulseField = "_listPendingImpulse";

        /** @brief 다음 물리 프레임에 줄 충격의 Z 성분 합입니다(테스트의 맞음은 +Z 로 민다). */
        static float32 sumPendingImpulseZ( const RagdollComponent& ragdoll )
        {
            float32 sum = 0.0f;
            for ( const RagdollComponent::PendingImpulse& impulse : test::ReflectedFieldRead::readReference<vector<RagdollComponent::PendingImpulse>>( ragdoll, kPendingImpulseField ) )
            {
                sum += impulse._impulse._z;
            }
            return sum;
        }
    };

    struct RagdollHitImpulseTestUtil
    {
        static HitInfo makeFatalHit()
        {
            HitInfo hit;
            hit._bodyIndex = 0u;
            hit._direction = float3{ 0.0f, 0.0f, 1.0f };
            hit._damage    = 100.0f;
            hit._impulse   = 40.0f;
            return hit;
        }
    };
    using Util = RagdollHitImpulseTestUtil;
} // namespace

/** @brief [RagdollHitImpulseTest] 결함: 체력 원천이 맞음 안에서 쓰러짐을 내면(치명 → 맞음) 치명 전환과 맞음 반응이 같은 충격을 두 번 쌓았다 */
SW_TEST_CASE( RagdollHitImpulseTest, FatalThenHitGivesOneImpulse )
{
    SW_EXPECT_LOG( "Ragdoll.RagdollNoSkeletalMeshComponentObject" );
    GameObjectManager manager;
    GameObject*       pObject  = manager.createGameObject( hashed_string( "Target" ) );
    RagdollComponent* pRagdoll = pObject->addComponent<RagdollComponent>();
    SW_REQUIRE_NOT_NULL( pRagdoll );
    manager.beginPlay();
    const HitInfo hit = Util::makeFatalHit();
    CharacterHitResult::deliverFatalHit( *pObject, hit ); // 체력 원천이 receiveHit 안에서 바로 쓰러뜨린 차례
    CharacterHitResult::deliverHit( *pObject, hit );
    SW_EXPECT_TRUE( pRagdoll->getState() == RagdollState::Ragdoll );
    SW_EXPECT_NEAR( 40.0f, RagdollTestAccess::sumPendingImpulseZ( *pRagdoll ), 1.0e-4f );
    manager.endPlay();
}

/** @brief [RagdollHitImpulseTest] 체력 원천이 피해를 틱 뒤로 미루면(맞음 → 치명) 맞음이 준 충격 하나만 남는다 */
SW_TEST_CASE( RagdollHitImpulseTest, HitThenFatalGivesOneImpulse )
{
    SW_EXPECT_LOG( "Ragdoll.RagdollNoSkeletalMeshComponentObject" );
    GameObjectManager manager;
    GameObject*       pObject  = manager.createGameObject( hashed_string( "Target" ) );
    RagdollComponent* pRagdoll = pObject->addComponent<RagdollComponent>();
    SW_REQUIRE_NOT_NULL( pRagdoll );
    manager.beginPlay();
    const HitInfo hit = Util::makeFatalHit();
    CharacterHitResult::deliverHit( *pObject, hit );
    CharacterHitResult::deliverFatalHit( *pObject, hit );
    SW_EXPECT_TRUE( pRagdoll->getState() == RagdollState::Ragdoll );
    SW_EXPECT_NEAR( 40.0f, RagdollTestAccess::sumPendingImpulseZ( *pRagdoll ), 1.0e-4f );
    manager.endPlay();
}

SW_TEST_FILE_END()
