// SmokeCloudTest — 연막이 시야를 막고, 탄도(가는 원통) · 폭발(구) 구멍으로만 보이며, 구멍이 다시 차고 상한에서 버려지는지 본다(nogpu).
#include "pch.h"

#include "Core/Time/TimeSeconds.h"

#include "Engine/World/Character/Hit/CharacterHitResult.h"
#include "Engine/World/Environment/Fog/SmokeCloudComponent.h"
#include "Engine/World/Environment/Fog/SmokeCloudSubsystem.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Physics/Smoke/SmokeHoleQueueSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"

SW_TEST_FILE_BEGIN( TestSmokeCloud )

using namespace sw;

namespace
{
    struct SmokeCloudTestUtil
    {
        static constexpr float32 kDensity = 2.0f;

        /** @brief (0, 0, 5)에 지름 4 m 인 다 핀 연막 하나를 세웁니다. */
        static SmokeCloudComponent* addCloud( GameObjectManager& manager )
        {
            GameObject*          pObject = manager.createGameObject( hashed_string( "Smoke" ) );
            SmokeCloudComponent* pCloud  = pObject->addComponent<SmokeCloudComponent>();
            pCloud->setLocalPosition( float3{ 0.0f, 0.0f, 5.0f } );
            pCloud->setLocalScale( float3{ 4.0f, 4.0f, 4.0f } );
            pCloud->setTiming( 0.0f, 0.1f, 0.0f, 0.0f );
            (void)PropertyTestUtil::write( *pCloud, "_density", kDensity );
            step( manager, 0.2f );
            return pCloud;
        }

        static void step( GameObjectManager& manager, float32 seconds ) { manager.getSubsystem<SmokeCloudSubsystem>().update( GameSeconds{ seconds } ); }

        /** @brief x = @p offset 의 앞뒤 10 m 선분을 지나는 투과율입니다. */
        static float32 look( const GameObjectManager& manager, float32 offset )
        {
            return SmokeCloudComponent::computeTransmittance( manager, float3{ offset, 0.0f, 0.0f }, float3{ offset, 0.0f, 10.0f } );
        }
    };
    using Util = SmokeCloudTestUtil;
} // namespace

/** @brief [SmokeCloudTest] 연막은 지나는 시선을 막고 비껴가는 시선은 막지 않는다 */
SW_TEST_CASE( SmokeCloudTest, CloudBlocksSightThroughIt )
{
    GameObjectManager manager;
    SW_REQUIRE_NOT_NULL( Util::addCloud( manager ) );

    SW_EXPECT_TRUE( Util::look( manager, 0.0f ) < SmokeCloudComponent::kBlockingTransmittance );
    SW_EXPECT_NEAR( 1.0f, Util::look( manager, 6.0f ), 1.0e-4f );
}

/** @brief [SmokeCloudTest] 광선 사격은 탄도를 따라서만 걷고(1 m 옆은 여전히 가림), 구멍은 시간이 지나면 다시 찬다 */
SW_TEST_CASE( SmokeCloudTest, ShotOpensAThinTunnelThatRefills )
{
    GameObjectManager    manager;
    SmokeCloudComponent* pCloud = Util::addCloud( manager );
    SW_REQUIRE_NOT_NULL( pCloud );

    HitInfo hit;
    (void)CharacterHitResult::traceWeaponHit( manager, float3{}, float3{ 0.0f, 0.0f, 1.0f }, 10.0f, PhysicsLayerMask::makeAll(), nullptr, 1.0f, 0.0f, false, hit );
    Util::step( manager, 0.01f );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( pCloud->getHoles().size() ) );
    SW_EXPECT_TRUE( Util::look( manager, 0.0f ) > 0.9f );
    SW_EXPECT_TRUE( Util::look( manager, 1.0f ) < SmokeCloudComponent::kBlockingTransmittance );

    Util::step( manager, 3.0f );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( pCloud->getHoles().size() ) );
    SW_EXPECT_TRUE( Util::look( manager, 0.0f ) < SmokeCloudComponent::kBlockingTransmittance );
}

/** @brief [SmokeCloudTest] 폭발은 구 모양으로 넓게 걷고 4 초 뒤에는 다시 가린다 */
SW_TEST_CASE( SmokeCloudTest, BlastOpensASphereThatRefills )
{
    GameObjectManager    manager;
    SmokeCloudComponent* pCloud = Util::addCloud( manager );
    SW_REQUIRE_NOT_NULL( pCloud );

    SmokeHoleQueueSubsystem::addHole( manager, SmokeHole::makeBlast( float3{ 0.0f, 0.0f, 5.0f }, 3.0f ) );
    Util::step( manager, 0.01f );
    SW_EXPECT_TRUE( Util::look( manager, 0.0f ) > 0.5f );
    SW_EXPECT_TRUE( Util::look( manager, 1.0f ) > 0.5f );

    Util::step( manager, 5.0f );
    SW_EXPECT_TRUE( Util::look( manager, 0.0f ) < SmokeCloudComponent::kBlockingTransmittance );
}

/** @brief [SmokeCloudTest] 구멍은 상한을 넘지 않고(오래된 것부터 버림), 구름에 닿지 않는 것은 싣지 않는다 */
SW_TEST_CASE( SmokeCloudTest, HoleListIsBounded )
{
    GameObjectManager    manager;
    SmokeCloudComponent* pCloud = Util::addCloud( manager );
    SW_REQUIRE_NOT_NULL( pCloud );

    SmokeHoleQueueSubsystem::addHole( manager, SmokeHole::makeBlast( float3{ 100.0f, 0.0f, 0.0f }, 1.0f ) );
    Util::step( manager, 0.01f );
    SW_EXPECT_EQUAL( 0u, static_cast<uint32>( pCloud->getHoles().size() ) );

    for ( uint32 index = 0; index < SmokeCloudComponent::kMaxHoleCount + 8u; ++index )
    {
        SmokeHoleQueueSubsystem::addHole( manager, SmokeHole::makeBlast( float3{ 0.0f, 0.0f, 5.0f }, 1.0f + static_cast<float32>( index ) * 0.001f ) );
    }
    Util::step( manager, 0.01f );
    SW_REQUIRE_EQUAL( SmokeCloudComponent::kMaxHoleCount, static_cast<uint32>( pCloud->getHoles().size() ) );
    SW_EXPECT_NEAR( 1.008f, pCloud->getHoles().front()._radius, 1.0e-4f );
}

/** @brief [SmokeCloudTest] 같은 걸음에 낸 구멍은 낸 차례가 달라도 같은 목록이 된다(병렬 틱의 순서와 무관) */
SW_TEST_CASE( SmokeCloudTest, HoleOrderDoesNotDependOnSubmitOrder )
{
    constexpr uint32  kCount = SmokeCloudComponent::kMaxHoleCount + 8u;
    GameObjectManager arrManager[2];
    float32           arrFrontRadius[2]{};
    float32           arrBackRadius[2]{};
    for ( uint32 order = 0; order < 2u; ++order )
    {
        SmokeCloudComponent* pCloud = Util::addCloud( arrManager[order] );
        SW_REQUIRE_NOT_NULL( pCloud );
        for ( uint32 index = 0; index < kCount; ++index )
        {
            const uint32 step = order == 0u ? index : kCount - 1u - index;
            SmokeHoleQueueSubsystem::addHole( arrManager[order], SmokeHole::makeBlast( float3{ 0.0f, 0.0f, 5.0f }, 1.0f + static_cast<float32>( step ) * 0.001f ) );
        }
        Util::step( arrManager[order], 0.01f );
        SW_REQUIRE_EQUAL( SmokeCloudComponent::kMaxHoleCount, static_cast<uint32>( pCloud->getHoles().size() ) );
        arrFrontRadius[order] = pCloud->getHoles().front()._radius;
        arrBackRadius[order]  = pCloud->getHoles().back()._radius;
    }
    SW_EXPECT_EQUAL( arrFrontRadius[0], arrFrontRadius[1] );
    SW_EXPECT_EQUAL( arrBackRadius[0], arrBackRadius[1] );
}

SW_TEST_FILE_END()
