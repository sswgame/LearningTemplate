#include "pch.h"

#include "Core/Concurrency/Queue/SharedVectorPool.h"

#include "Framework/TestCaseRegistration.h"

namespace sw
{
    /** @struct SharedVectorPoolTestAccess @brief 풀이 만든 칸 수를 테스트에 엽니다. */
    struct SharedVectorPoolTestAccess
    {
        template <typename T>
        static uint32 getSlotCount( const SharedVectorPool<T>& pool )
        {
            return static_cast<uint32>( pool._listSlot.size() );
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestSharedVectorPool )

using namespace sw;

/**
 * @brief [SharedVectorPoolTest] 누가 쥔 배열은 다시 주지 않고, 모두 놓은 배열은 비워서 다시 준다
 */
SW_TEST_CASE( SharedVectorPoolTest, ReusesOnlyReleasedVectors )
{
    SharedVectorPool<uint32> pool;

    shared_ptr<vector<uint32>> first = pool.allocate();
    first->push_back( 7u );
    const vector<uint32>* const pFirst = first.get();

    shared_ptr<const vector<uint32>> published = first; // 패킷이 쥔 사본
    first.reset();
    shared_ptr<vector<uint32>> second = pool.allocate();
    SW_EXPECT_TRUE( second.get() != pFirst );
    SW_EXPECT_EQUAL( 2u, SharedVectorPoolTestAccess::getSlotCount( pool ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, published->size() ); // 쥔 쪽의 값은 그대로다

    published.reset();
    shared_ptr<vector<uint32>> third = pool.allocate();
    SW_EXPECT_TRUE( third.get() == pFirst );
    SW_EXPECT_TRUE( third->empty() );
    SW_EXPECT_EQUAL( 2u, SharedVectorPoolTestAccess::getSlotCount( pool ) );
}

SW_TEST_FILE_END()
