// VFXEffectPoolTest — 한 번 터지는 효과의 풀: 효과마다 상한까지 오브젝트를 만들고, 모두 재생 중이면 가장 오래 전에 튼 것을 다시 튼다(nogpu).
#include "pch.h"

#include "Core/Base/BuildConfig.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Rendering/VFX/VFXEffectPoolSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestVFXEffectPoolSubsystem )

using namespace sw;

/**
 * @brief [VFXEffectPoolTest] 같은 효과를 잇달아 틀면 상한까지만 오브젝트가 늘고, 그 뒤로는 돌려 쓴다 — 효과마다 풀이 따로다. 전용 서버는 틀지 않는다
 */
SW_TEST_CASE( VFXEffectPoolTest, PlaysUpToTheLimitThenReusesTheOldest )
{
    GameObjectManager       manager;
    VFXEffectPoolSubsystem& pool = manager.getSubsystem<VFXEffectPoolSubsystem>();
    const hashed_string     splashKey( "engine/vfx/footstep/splash.vfx.xml" );
    const hashed_string     otherKey( "engine/vfx/footstep/dust.vfx.xml" );
    constexpr uint32        kLimit = 2;
    if constexpr ( build::kWithClientCode == false )
    {
        SW_EXPECT_FALSE( pool.play( splashKey, float3{ 0.0f, 0.0f, 0.0f }, kLimit ) );
        SW_EXPECT_EQUAL( 0u, pool.getPoolSize( splashKey ) );
        return;
    }
    SW_EXPECT_FALSE( pool.play( splashKey, float3{ 0.0f, 0.0f, 0.0f }, 0 ) ); // 상한 0 은 틀 자리가 없다
    for ( uint32 index = 0; index < 4; ++index )
    {
        SW_EXPECT_TRUE( pool.play( splashKey, float3{ static_cast<float32>( index ), 0.0f, 0.0f }, kLimit ) );
    }
    SW_EXPECT_EQUAL( 4u, pool.getPlayCount( splashKey ) );
    SW_EXPECT_EQUAL( kLimit, pool.getPoolSize( splashKey ) );
    SW_EXPECT_TRUE( pool.play( otherKey, float3{ 0.0f, 0.0f, 0.0f }, kLimit ) );
    SW_EXPECT_EQUAL( 1u, pool.getPoolSize( otherKey ) );
    SW_EXPECT_EQUAL( 4u, pool.getPlayCount( splashKey ) );
    pool.onSceneCleared();
    SW_EXPECT_EQUAL( 0u, pool.getPlayCount( splashKey ) );
}

/**
 * @brief [VFXEffectPoolTest] 낸 쪽의 시계를 따르고, 돌려 쓰는 칸에 앞 시계가 남지 않는다
 */
SW_TEST_CASE( VFXEffectPoolTest, FollowsTheGivenClockAndResetsItOnReuse )
{
    if constexpr ( build::kWithClientCode == false )
        SW_TEST_SKIP( "a server build plays no effects" );
    GameObjectManager       manager;
    VFXEffectPoolSubsystem& pool  = manager.getSubsystem<VFXEffectPoolSubsystem>();
    const uint16            clock = manager.getTimeClocks().addClock( SceneTimeClocks::kDefaultGroupClock );
    const hashed_string     effect( "engine/vfx/footstep/splash.vfx.xml" );
    SW_EXPECT_TRUE( pool.play( effect, float3{ 0.0f, 0.0f, 0.0f }, 1, clock ) );
    GameObject* pObject = manager.findGameObjectByName( hashed_string( "VFXPooledEffect" ) );
    SW_REQUIRE_TRUE( pObject != nullptr );
    SW_EXPECT_EQUAL( clock, pObject->getTimeClock() );
    SW_EXPECT_TRUE( pool.play( effect, float3{ 0.0f, 0.0f, 0.0f }, 1 ) );
    SW_EXPECT_EQUAL( SceneTimeClocks::kDefaultGroupClock, pObject->getTimeClock() );
}

SW_TEST_FILE_END()
