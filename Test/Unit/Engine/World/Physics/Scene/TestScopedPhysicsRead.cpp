// PhysicsReadScopeTest — 물리 읽기 구간은 스텝 밖에서 열고, 닫아 받은 증표(`WorkerIdleKey`)가 있어야 씬을 고친다(nogpu).
#include "pch.h"

#include "Core/Base/PassKey.h"
#include "Core/Base/StdHeaders.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Physics/Scene/ScenePhysicsSubsystemTestAccess.h"
#include "Unit/Engine/World/Physics/Scene/ScenePhysicsTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestScopedPhysicsRead )

using namespace sw;

namespace
{
    /** @struct ScopedPhysicsReadTestAccess @brief `ScopedPhysicsRead` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ScopedPhysicsReadTestAccess
    {
        static constexpr const utf8* kQuery3DField = "_pQuery3D";

        static const IPhysicsScene3D* findQuery3D( const ScopedPhysicsRead& self ) { return test::ReflectedFieldRead::readReference<const IPhysicsScene3D*>( self, kQuery3DField ); }
    };
} // namespace

// 증표는 주인만 만든다 — 아무나 만들 수 있으면 워커를 기다리지 않고 씬을 고치는 길이 컴파일된다.
static_assert( std::is_default_constructible_v<WorkerIdleKey<ScenePhysicsSubsystem>> == false, "only ScenePhysicsSubsystem makes its write fence" );
static_assert( std::is_copy_constructible_v<ScopedPhysicsRead> == false, "a read scope is closed exactly once" );

/**
 * @brief [PhysicsReadScopeTest] 연 구간 수를 세고, 닫으면 줄어든다 — 씬이 아직 없으면 질의 창은 비고 씬을 만들지 않는다
 * @details 변이: `closeReadScope` 의 감소를 빼면 마지막 단언이 진다(스텝이 영영 막힌다).
 */
SW_TEST_CASE( PhysicsReadScopeTest, ScopesAreCountedUntilClosed )
{
    GameObjectManager      manager;
    ScenePhysicsSubsystem& physics = manager.getSubsystem<ScenePhysicsSubsystem>();
    SW_EXPECT_EQUAL( 0u, ScenePhysicsTestAccess::getOpenReadScopeCount( physics ) );

    ScopedPhysicsRead first  = ScenePhysicsSubsystemTestAccess::openReadScope( physics );
    ScopedPhysicsRead second = ScenePhysicsSubsystemTestAccess::openReadScope( physics );
    SW_EXPECT_EQUAL( 2u, ScenePhysicsTestAccess::getOpenReadScopeCount( physics ) );
    SW_EXPECT_NULL( ScopedPhysicsReadTestAccess::findQuery3D( first ) );
    SW_EXPECT_NULL( physics.findScene3D() );

    ScopedPhysicsRead moved = std::move( first );
    (void)ScenePhysicsSubsystemTestAccess::closeReadScope( physics, std::move( moved ) );
    (void)ScenePhysicsSubsystemTestAccess::closeReadScope( physics, std::move( second ) );
    SW_EXPECT_EQUAL( 0u, ScenePhysicsTestAccess::getOpenReadScopeCount( physics ) );
}

SW_TEST_FILE_END()
