// LinkAttackTrackerTest — 아레나 연계 공격 판정(nogpu).
#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/LinkAttackTracker.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestLinkAttackTracker )

using namespace sw;

/** @brief [LinkAttackTrackerTest] 다른 일원이 시간 안에 치면 연계가 한 번 서고, 같은 일원 · 늦은 타격은 서지 않는다 */
SW_TEST_CASE( LinkAttackTrackerTest, LinkNeedsAnotherAttackerInTime )
{
    constexpr uint32  first  = 1;
    constexpr uint32  second = 2;
    constexpr uint32  target = 3;
    LinkAttackTracker tracker;
    SW_EXPECT_FALSE( tracker.record( target, first ) );
    SW_EXPECT_FALSE( tracker.record( target, first ) );
    SW_EXPECT_TRUE( tracker.record( target, second ) );
    SW_EXPECT_FALSE( tracker.record( target, first ) );
    tracker.advance( 2.0f, 1.5f );
    SW_EXPECT_FALSE( tracker.record( target, second ) );
}

SW_TEST_FILE_END()
