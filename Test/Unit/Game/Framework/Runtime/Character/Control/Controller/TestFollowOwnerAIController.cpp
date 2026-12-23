// FollowOwnerAIControllerTest — 주인을 따르는 조종자를 주인 쪽 역색인으로 찾아 부르는 길: 시작 때 심기 · 부르기 · 조종자가 사라질 때 정리(nogpu).
#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Control/Controller/FollowOwnerAIControllerComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestFollowOwnerAIController )

using namespace sw;

namespace
{
    struct FollowOwnerTestUtil
    {
        static constexpr const utf8*         kOwnerField = "_ownerObject";
        static constexpr BlackboardKey<bool> kCalledKey{ "Called" };

        /** @brief 주인 칸을 @p owner 로 쓴 조종자를 둡니다(씬 데이터가 시작 전에 정하는 칸). */
        static FollowOwnerAIControllerComponent* spawnFollower( GameObjectManager& manager, const utf8* pName, const GameObjectHandle& owner )
        {
            FollowOwnerAIControllerComponent* pFollower = manager.createGameObject( hashed_string( pName ) )->addComponent<FollowOwnerAIControllerComponent>();
            test::ReflectedFieldRead::write( *pFollower, kOwnerField, owner );
            return pFollower;
        }

        static bool isCalled( FollowOwnerAIControllerComponent& follower ) { return follower.getBlackboard().get( kCalledKey ) == sw::optional<bool>( true ); }
    };
    using Util = FollowOwnerTestUtil;
} // namespace

/** @brief [FollowOwnerAIControllerTest] 휘파람은 그 주인을 따르는 조종자만 부르고, 사라진 조종자는 더 부르지 않는다 */
SW_TEST_CASE( FollowOwnerAIControllerTest, RecallReachesOnlyTheFollowersOfThatOwner )
{
    GameObjectManager                 manager;
    const GameObjectHandle            ownerA   = manager.createGameObject( hashed_string( "A" ) )->getHandle();
    const GameObjectHandle            ownerB   = manager.createGameObject( hashed_string( "B" ) )->getHandle();
    FollowOwnerAIControllerComponent* pFirst   = Util::spawnFollower( manager, "First", ownerA );
    FollowOwnerAIControllerComponent* pSecond  = Util::spawnFollower( manager, "Second", ownerA );
    FollowOwnerAIControllerComponent* pOther   = Util::spawnFollower( manager, "Other", ownerB );
    manager.beginPlay();

    SW_EXPECT_TRUE( FollowOwnerAIControllerComponent::recallFollowers( manager, ownerA ) == 2 );
    SW_EXPECT_TRUE( Util::isCalled( *pFirst ) );
    SW_EXPECT_TRUE( Util::isCalled( *pSecond ) );
    SW_EXPECT_FALSE( Util::isCalled( *pOther ) );

    manager.destroyGameObject( &pSecond->getOwner() );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( FollowOwnerAIControllerComponent::recallFollowers( manager, ownerA ) == 1 );
    SW_EXPECT_TRUE( FollowOwnerAIControllerComponent::recallFollowers( manager, ownerB ) == 1 );
}

/** @brief [FollowOwnerAIControllerTest] 따르는 조종자가 하나도 없어 색인이 없어도 0 을 돌려준다 */
SW_TEST_CASE( FollowOwnerAIControllerTest, NoFollowerRecallsNothing )
{
    GameObjectManager      manager;
    const GameObjectHandle owner = manager.createGameObject( hashed_string( "Owner" ) )->getHandle();
    manager.beginPlay();
    SW_EXPECT_TRUE( FollowOwnerAIControllerComponent::recallFollowers( manager, owner ) == 0 );
}

SW_TEST_FILE_END()
