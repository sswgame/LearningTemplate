/**
 * @file TestScopedRollback.cpp
 * @brief ScopedRollback — commit 없이 범위를 나가면(일찍 return 포함) 앞 값으로 되돌리고, commit 하면 지금 값을 남긴다. ScopeExit — 범위 끝에서 선언 반대 차례로 부르고 release 하면 부르지 않는다.
 */
#include "pch.h"

#include "Core/Base/ScopedRollback.h"
#include "Core/Base/TypeAliases.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestScopedRollback )

namespace
{
    /** @brief 값을 고친 뒤 @p bSucceed 가 거짓이면 일찍 돌아오는 도우미입니다(커밋 없는 길이 되돌리는지 본다). */
    bool addUnlessFailed( int32& value, bool bSucceed )
    {
        sw::ScopedRollback<int32> rollback{ value };
        value += 10;
        if ( bSucceed == false )
            return false;
        rollback.commit();
        return true;
    }

    /** @brief 범위 끝에서 @p outExitCount 를 올리고 @p bReturnEarly 면 일찍 돌아오는 도우미입니다(어느 길로 나가도 한 번 부르는지 본다). */
    void countExit( int32& outExitCount, bool bReturnEarly )
    {
        const sw::ScopeExit countOnExit{ [&outExitCount]() { ++outExitCount; } };
        if ( bReturnEarly )
            return;
        outExitCount += 10;
    }
} // namespace

/**
 * @brief [ScopedRollbackTest] commit 없이 나가면 만들 때의 값으로 돌아간다
 */
SW_TEST_CASE( ScopedRollbackTest, RestoresWithoutCommit )
{
    int32 value = 5;
    SW_EXPECT_FALSE( addUnlessFailed( value, false ) );
    SW_EXPECT_EQUAL( 5, value );
}

/**
 * @brief [ScopedRollbackTest] commit 하면 고친 값이 남는다
 */
SW_TEST_CASE( ScopedRollbackTest, KeepsValueAfterCommit )
{
    int32 value = 5;
    SW_EXPECT_TRUE( addUnlessFailed( value, true ) );
    SW_EXPECT_EQUAL( 15, value );
}

/**
 * @brief [ScopedRollbackTest] 값을 받으면 범위 동안만 그 값이고, 겹치면 안쪽부터 제 앞 값으로 돌아간다
 */
SW_TEST_CASE( ScopedRollbackTest, SwapsValueForTheScopeAndNests )
{
    int32 value = 1;
    {
        const sw::ScopedRollback outer{ value, 2 };
        SW_EXPECT_EQUAL( 2, value );
        {
            const sw::ScopedRollback inner{ value, 3 };
            SW_EXPECT_EQUAL( 3, value );
        }
        SW_EXPECT_EQUAL( 2, value );
    }
    SW_EXPECT_EQUAL( 1, value );
}

/**
 * @brief [ScopeExitTest] 끝까지 가든 일찍 돌아오든 나갈 때 한 번 부른다
 */
SW_TEST_CASE( ScopeExitTest, RunsOnceOnEveryWayOut )
{
    int32 exitCount = 0;
    countExit( exitCount, true );
    SW_EXPECT_EQUAL( 1, exitCount );
    countExit( exitCount, false );
    SW_EXPECT_EQUAL( 12, exitCount );
}

/**
 * @brief [ScopeExitTest] 여럿이면 선언 반대 차례로 부르고, release 한 것은 부르지 않는다
 */
SW_TEST_CASE( ScopeExitTest, RunsInReverseOrderAndSkipsReleased )
{
    int32 order = 0;
    {
        const sw::ScopeExit first{ [&order]() { order = order * 10 + 1; } };
        sw::ScopeExit       released{ [&order]() { order = order * 10 + 9; } };
        const sw::ScopeExit second{ [&order]() { order = order * 10 + 2; } };
        released.release();
        SW_EXPECT_EQUAL( 0, order );
    }
    SW_EXPECT_EQUAL( 21, order );
}

SW_TEST_FILE_END()
