// GameServiceTest — 게임 서비스 창구의 범위 전환: 지금 범위 → 상위 범위 → 호스트 순서로 찾고, 중첩한 테스트 범위가 가리고 되돌리는 것. 호스트 범위가 묶이지 않아도 호스트 전용 칸은 보이지 않는 것.
#include "pch.h"

#include "Engine/Base/Subsystem/EngineSubsystemHost.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/World/Scene/StateHashHistorySubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/AsyncFile/AsyncFileIOSubsystem.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestGameSubsystems )

namespace
{
    /** @brief 범위에 거는 시험 서비스입니다. */
    struct ScopeTestService
    {
        int32 _value;
    };

    /** @brief 바깥 범위에만 거는 시험 서비스입니다. */
    struct OuterOnlyTestService
    {
        int32 _value;
    };
} // namespace

using namespace sw;

/** @brief [GameServiceTest] 안 범위가 같은 타입을 가리고, 안 범위에 없는 타입은 바깥 범위에서 찾는다. 안 범위를 풀면 바깥 범위가 지금 범위로 돌아온다 */
SW_TEST_CASE( GameServiceTest, NestedScopesShadowAndRestore )
{
    SubsystemCollection* const pBefore = GameInstanceSubsystem::findGameScope();
    ScopeTestService           outerService{ 1 };
    OuterOnlyTestService       outerOnly{ 2 };
    ScopeTestService           innerService{ 3 };
    SubsystemCollection        outerScope;
    SubsystemCollection        innerScope;
    SW_REQUIRE_TRUE( outerScope.registerBorrowed( &outerService ) );
    SW_REQUIRE_TRUE( outerScope.registerBorrowed( &outerOnly ) );
    SW_REQUIRE_TRUE( innerScope.registerBorrowed( &innerService ) );
    {
        const game::ScopedGameScope outer{ outerScope };
        SW_EXPECT_TRUE( GameInstanceSubsystem::findGameScope() == &outerScope );
        SW_EXPECT_TRUE( GameInstanceSubsystem::findSubsystem<ScopeTestService>() == &outerService );
        {
            const game::ScopedGameScope inner{ innerScope };
            SW_EXPECT_TRUE( GameInstanceSubsystem::findGameScope() == &innerScope );
            SW_EXPECT_TRUE( GameInstanceSubsystem::findSubsystem<ScopeTestService>() == &innerService );  // 가린다
            SW_EXPECT_TRUE( GameInstanceSubsystem::findSubsystem<OuterOnlyTestService>() == &outerOnly ); // 상위로 찾는다
            SW_EXPECT_EQUAL( 3, GameInstanceSubsystem::getSubsystem<ScopeTestService>()._value );
        }
        SW_EXPECT_TRUE( GameInstanceSubsystem::findGameScope() == &outerScope );
        SW_EXPECT_TRUE( GameInstanceSubsystem::findSubsystem<ScopeTestService>() == &outerService );
    }
    SW_EXPECT_TRUE( GameInstanceSubsystem::findGameScope() == pBefore );
    SW_EXPECT_NULL( GameInstanceSubsystem::findSubsystem<OuterOnlyTestService>() );
}

/** @brief [GameServiceTest] 게임 범위에 없는 서비스는 호스트(엔진) 서비스에서 찾는다 — 지금 범위가 있든 없든 같다 */
SW_TEST_CASE( GameServiceTest, FallsThroughToHostServices )
{
    const ISubsystemLocator* const pHost = GameInstanceSubsystem::findHostSubsystems();
    SW_REQUIRE_NOT_NULL( pHost );
    SubsystemCollection         emptyScope;
    const game::ScopedGameScope scoped{ emptyScope };
    // 엔진이 서 있으면 호스트 표에 무엇이든 있다 — 범위에 없는 타입을 범위가 막지 않는지만 본다.
    SW_EXPECT_TRUE( GameInstanceSubsystem::findSubsystem<ScopeTestService>() == ISubsystemLocator::findSubsystemFrom<ScopeTestService>( pHost ) );
}

/**
 * @brief [GameServiceTest] 호스트 전용(`HostOnly`)으로 등록한 엔진 서비스는 게임 창구로 찾지 못한다 — 호스트 범위가 묶였든(게임 모듈 범위) 아니든(엔진 범위 폴백) 같다
 * @details 폴백이 엔진 범위를 그대로 보이면 묶인 게임 모듈은 nullptr 을 받는 서비스를 테스트 · 체인 단계 사이에서만 찾아 결함이 가려진다(작업 풀이 그랬다).
 *          해시 이력(`StateHashHistorySubsystem`)은 키트가 줄을 달므로 게임에 보인다.
 */
SW_TEST_CASE( GameServiceTest, HostOnlyServicesStayHiddenWithoutAHostBinding )
{
    SW_EXPECT_TRUE( engine::EngineScopeUtil::getRegistrationList().isHostOnlySubsystem( Hash::computeTypeKey<AsyncFileIOSubsystem>() ) );
    SW_EXPECT_FALSE( engine::EngineScopeUtil::getRegistrationList().isHostOnlySubsystem( Hash::computeTypeKey<StateHashHistorySubsystem>() ) );
    SW_EXPECT_FALSE( engine::EngineScopeUtil::getRegistrationList().isHostOnlySubsystem( Hash::computeTypeKey<ScopeTestService>() ) ); // 등록이 없는 타입은 거르지 않는다
    // `GameInstanceSubsystem::findSubsystem` 은 호스트 전용 칸을 컴파일에서 거절한다 — 형식을 지운 조회 길도 거르는지 본다.
    SW_EXPECT_NULL( ISubsystemLocator::findSubsystemFrom<AsyncFileIOSubsystem>( GameInstanceSubsystem::findHostSubsystems() ) );
}

SW_TEST_FILE_END()
