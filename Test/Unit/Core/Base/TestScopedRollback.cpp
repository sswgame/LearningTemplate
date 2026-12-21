/**
 * @file TestScopedRollback.cpp
 * @brief ScopedRollback — commit 없이 범위를 나가면(일찍 return 포함) 사본으로 되돌리고, commit 하면 지금 값을 남긴다.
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

SW_TEST_FILE_END()
