/** @file TestSignificanceSubsystem.cpp @brief 중요도 단계 배정(`SignificanceSubsystem`) — 히스테리시스 · 주기 · 건너뛴 시간 · 수 제한입니다. */
#include "pch.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Significance/Component/SignificanceComponent.h"
#include "Engine/World/Significance/Component/SignificanceSourceComponent.h"
#include "Engine/World/Significance/SignificanceSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSignificanceSubsystem )

using namespace sw;

namespace
{
    struct SignificanceTestInternal
    {
        static constexpr float32 kFrameSeconds = 0.1f;

        static SignificanceTable makeTable( uint32 nearMaxCount )
        {
            SignificanceTable table;
            table._listTier.push_back( SignificanceTier{} );
            table._listTier.push_back( SignificanceTier{} );
            table._listTier[0]._maxDistance = 10.0f;
            table._listTier[0]._maxCount    = nearMaxCount;
            table._listTier[1]._maxDistance = 100.0f;
            table._listTier[1]._framePeriod = 4;
            table._hysteresis               = 2.0f;
            return table;
        }

        static SceneComponent* createAt( GameObjectManager& manager, const utf8* pName, float32 x )
        {
            GameObject* const     pObject = manager.createGameObject( hashed_string( pName ) );
            SceneComponent* const pRoot   = pObject->addComponent<SceneComponent>();
            pRoot->setLocalPosition( float3{ x, 0.0f, 0.0f } );
            return pRoot;
        }
    };
} // namespace

/** @brief [SignificanceTest] 경계를 히스테리시스 넘게 벗어날 때만 단계가 바뀐다 */
SW_TEST_CASE( SignificanceTest, TierChangesOnlyPastTheHysteresis )
{
    const SignificanceTable table = SignificanceTestInternal::makeTable( 0 );
    SW_EXPECT_EQUAL( 0u, table.classify( 11.0f, 0u ) );
    SW_EXPECT_EQUAL( 1u, table.classify( 13.0f, 0u ) );
    SW_EXPECT_EQUAL( 1u, table.classify( 9.0f, 1u ) );
    SW_EXPECT_EQUAL( 0u, table.classify( 7.0f, 1u ) );
    SW_EXPECT_EQUAL( 0u, SignificanceTable{}.classify( 1000.0f, 3u ) );
}

/** @brief [SignificanceTest] 먼 오브젝트는 4 프레임에 한 번 차례가 오고, 가까워진 프레임에 모인 시간을 받는다. 차례에 건넨 시간의 합은 흐른 시간이다 */
SW_TEST_CASE( SignificanceTest, TurnsCarryTheSkippedTime )
{
    GameObjectManager manager;
    SceneComponent*   pSource = SignificanceTestInternal::createAt( manager, "Source", 0.0f );
    SW_REQUIRE_TRUE( pSource->getOwner().addComponent<SignificanceSourceComponent>() != nullptr );
    SceneComponent*        pRoot   = SignificanceTestInternal::createAt( manager, "Far", 50.0f );
    SignificanceComponent* pTarget = pRoot->getOwner().addComponent<SignificanceComponent>();
    SW_REQUIRE_TRUE( pTarget != nullptr );
    pTarget->setTable( hashed_string( "crowd" ), SignificanceTestInternal::makeTable( 0 ) );
    SignificanceSubsystem& significance = manager.getSubsystem<SignificanceSubsystem>();

    float32 given     = 0.0f;
    uint32  turnCount = 0;
    for ( uint32 frame = 0; frame < 16; ++frame )
    {
        significance.update( GameSeconds{ SignificanceTestInternal::kFrameSeconds } );
        given += pTarget->getTurnDuration().toSecondsFloat32();
        turnCount += pTarget->getTurnDuration() > Duration::zero() ? 1u : 0u;
    }
    SW_EXPECT_EQUAL( 1u, pTarget->getTier() );
    SW_EXPECT_TRUE( pTarget->isSimplified() );
    SW_EXPECT_TRUE( 3u <= turnCount && turnCount <= 5u );

    pRoot->setLocalPosition( float3{ 1.0f, 0.0f, 0.0f } );
    significance.update( GameSeconds{ SignificanceTestInternal::kFrameSeconds } );
    given += pTarget->getTurnDuration().toSecondsFloat32();
    SW_EXPECT_EQUAL( 0u, pTarget->getTier() );
    SW_EXPECT_TRUE( pTarget->getTurnDuration() > Duration::zero() );
    SW_EXPECT_NEAR( 17.0f * SignificanceTestInternal::kFrameSeconds, given, 1.0e-4f );
}

/** @brief [SignificanceTest] 원천이 없으면 모두 0 단계이고, 단계의 수 제한은 가까운 것부터 채운다 */
SW_TEST_CASE( SignificanceTest, TierLimitKeepsTheNearest )
{
    GameObjectManager      manager;
    SceneComponent*        pNear    = SignificanceTestInternal::createAt( manager, "Near", 3.0f );
    SceneComponent*        pFarther = SignificanceTestInternal::createAt( manager, "Farther", 6.0f );
    SignificanceComponent* pFirst   = pFarther->getOwner().addComponent<SignificanceComponent>();
    SignificanceComponent* pSecond  = pNear->getOwner().addComponent<SignificanceComponent>();
    SW_REQUIRE_TRUE( pFirst != nullptr && pSecond != nullptr );
    pFirst->setTable( hashed_string( "crowd" ), SignificanceTestInternal::makeTable( 1 ) );
    pSecond->setTable( hashed_string( "crowd" ), SignificanceTestInternal::makeTable( 1 ) );
    SignificanceSubsystem& significance = manager.getSubsystem<SignificanceSubsystem>();

    significance.update( GameSeconds{ SignificanceTestInternal::kFrameSeconds } );
    SW_EXPECT_EQUAL( 0u, pFirst->getTier() );
    SW_EXPECT_EQUAL( 0u, pSecond->getTier() );

    SceneComponent* pSource = SignificanceTestInternal::createAt( manager, "Source", 0.0f );
    SW_REQUIRE_TRUE( pSource->getOwner().addComponent<SignificanceSourceComponent>() != nullptr );
    significance.update( GameSeconds{ SignificanceTestInternal::kFrameSeconds } );
    SW_EXPECT_EQUAL( 1u, pFirst->getTier() );
    SW_EXPECT_EQUAL( 0u, pSecond->getTier() );
}

SW_TEST_FILE_END()
