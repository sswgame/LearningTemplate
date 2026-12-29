#include "pch.h"

#include "Core/Container/KeyedRingBuffer.h"

#include "Foundation/Network/NetProtocol.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSequenceRing )

// 감기는 키 정책(NetSequence)의 KeyedRingBuffer — 칸을 다시 쓰는 방법은 원소가 `kSlotReset` 으로 밝힌다. 이름으로 찾아 고르지 않으므로
// `resetForReuse` 이름을 틀리거나 `kSlotReset` 을 빠뜨린 원소는 컴파일 오류로 멈춘다(아래 static_assert 가 그 판정이다).

using namespace sw;

namespace
{
    struct AssignEntry
    {
        static constexpr RingSlotReset kSlotReset = RingSlotReset::Assign;

        int32 _value{ 0 };
    };

    struct ReuseEntry
    {
        static constexpr RingSlotReset kSlotReset = RingSlotReset::ReuseBuffer;

        vector<uint8> _buffer{};
        int32         _value{ 0 };

        void resetForReuse()
        {
            vector<uint8> keptBuffer = std::move( _buffer );
            keptBuffer.clear();
            *this   = ReuseEntry{};
            _buffer = std::move( keptBuffer );
        }
    };

    /** @brief `ReuseBuffer` 를 밝혔으나 함수 이름을 틀렸다. 이름 감지 방식이면 조용히 `T{}` 대입으로 돌아간다. */
    struct MisnamedReuseEntry
    {
        static constexpr RingSlotReset kSlotReset = RingSlotReset::ReuseBuffer;

        [[maybe_unused]] void resetForReused(); // 정의하지 않는다(감지 decltype 만 본다)
    };

    /** @brief 방법을 밝히지 않았다. */
    struct UndeclaredEntry
    {
        [[maybe_unused]] void resetForReuse(); // 정의하지 않는다(감지 decltype 만 본다)
    };

    /** @brief 방법을 다른 형식으로 밝혔다. */
    struct WrongTypeEntry
    {
        static constexpr bool kSlotReset = true;
    };

    template <typename T, uint32 TCapacity>
    using SequenceRing = KeyedRingBuffer<T, NetSequence, TCapacity>;
} // namespace

static_assert( SequenceRing<int32, 16>::kIsRingElement, "a scalar can only be assigned" );
static_assert( SequenceRing<AssignEntry, 16>::kIsRingElement );
static_assert( SequenceRing<ReuseEntry, 16>::kIsRingElement );
static_assert( SequenceRing<MisnamedReuseEntry, 16>::kIsRingElement == false, "misnamed resetForReuse must stop the build" );
static_assert( SequenceRing<UndeclaredEntry, 16>::kIsRingElement == false, "an element without kSlotReset must stop the build" );
static_assert( SequenceRing<WrongTypeEntry, 16>::kIsRingElement == false, "kSlotReset must be a RingSlotReset" );

/**
 * @brief [SequenceRingTest] 감겨서 앞서면 사이 칸을 비우고, 너무 낡은 번호는 거절하며, 크기가 65536 의 약수라 감김 앞뒤가 다른 칸에 남는다
 */
SW_TEST_CASE( SequenceRingTest, SequencesWrapAndStaleEntriesAreForgotten )
{
    SequenceRing<int32, 8> buffer;
    *buffer.insert( 65534 ) = 1;
    *buffer.insert( 3 )     = 2; // 감겨서 앞섰다. 사이(65535 · 0 · 1 · 2)는 비운다
    SW_EXPECT_TRUE( buffer.find( 65534 ) != nullptr && *buffer.find( 65534 ) == 1 );
    SW_EXPECT_TRUE( buffer.contains( 0 ) == false );
    SW_EXPECT_EQUAL( 2, buffer.getCount() );
    SW_EXPECT_EQUAL( 3, static_cast<int32>( buffer.getNewest() ) );
    SW_EXPECT_NULL( buffer.insert( 65000 ) ); // 너무 낡았다
    *buffer.insert( 20 ) = 3;
    SW_EXPECT_FALSE( buffer.contains( 65534 ) ); // 크기만큼 지나 덮였다
    SW_EXPECT_EQUAL( 1, buffer.getCount() );

    SequenceRing<int32, 8> wrapping;
    for ( uint32 step = 0; step < 8; ++step )
    {
        *wrapping.insert( static_cast<uint16>( 65532 + step ) ) = static_cast<int32>( step );
    }
    for ( uint32 step = 0; step < 8; ++step )
    {
        const int32* pValue = wrapping.find( static_cast<uint16>( 65532 + step ) );
        SW_REQUIRE_TRUE( pValue != nullptr );
        SW_EXPECT_EQUAL( static_cast<int32>( step ), *pValue );
    }
    SW_EXPECT_EQUAL( 8, wrapping.getCapacity() );
}

SW_TEST_CASE( SequenceRingTest, ReuseBufferKeepsCapacityAndClearsProperties )
{
    SequenceRing<ReuseEntry, 4> buffer;
    ReuseEntry*                 pFirst = buffer.insert( 0 );
    SW_REQUIRE_TRUE( pFirst != nullptr );
    pFirst->_buffer.assign( 64, 7 );
    pFirst->_value        = 5;
    const size_t capacity = pFirst->_buffer.capacity();

    // 크기 4 의 고리라 시퀀스 4 는 0 과 같은 칸을 다시 쓴다.
    ReuseEntry* pReused = buffer.insert( 4 );
    SW_REQUIRE_TRUE( pReused == pFirst );
    SW_EXPECT_TRUE( pReused->_buffer.empty() );
    SW_EXPECT_EQUAL( capacity, pReused->_buffer.capacity() );
    SW_EXPECT_EQUAL( 0, pReused->_value );
}

SW_TEST_CASE( SequenceRingTest, AssignResetsEntry )
{
    SequenceRing<AssignEntry, 4> buffer;
    buffer.insert( 1 )->_value = 9;
    SW_EXPECT_EQUAL( 0, buffer.insert( 5 )->_value );
    SW_EXPECT_FALSE( buffer.contains( 1 ) );
}

/**
 * @brief [SequenceRingTest] 창은 (가장 새 것 - 크기, 가장 새 것] 이다. 딱 크기만큼 뒤인 번호는 가장 새 것과 같은 칸이라 거절하고, 번호가 감겨도 같다
 */
SW_TEST_CASE( SequenceRingTest, SequenceExactlyOneWindowBehindIsStale )
{
    SequenceRing<AssignEntry, 4> buffer;
    buffer.insert( 8 )->_value = 9;
    SW_EXPECT_TRUE( buffer.isStale( 4 ) );
    SW_EXPECT_TRUE( buffer.insert( 4 ) == nullptr );
    SW_REQUIRE_TRUE( buffer.find( 8 ) != nullptr );
    SW_EXPECT_EQUAL( 9, buffer.find( 8 )->_value ); // 가장 새 칸이 덮이지 않았다
    SW_EXPECT_FALSE( buffer.isStale( 5 ) );
    SW_EXPECT_TRUE( buffer.insert( 5 ) != nullptr );

    SequenceRing<AssignEntry, 4> wrapped;
    wrapped.insert( 2 )->_value = 7;
    SW_EXPECT_TRUE( wrapped.isStale( 65534 ) ); // 2 - 4 = 65534(감김)
    SW_EXPECT_FALSE( wrapped.isStale( 65535 ) );
    SW_EXPECT_EQUAL( 7, wrapped.find( 2 )->_value );
}

SW_TEST_FILE_END()
