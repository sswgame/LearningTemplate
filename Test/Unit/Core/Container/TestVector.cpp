// vector · small_vector — 인라인 ↔ 힙 전환, 원소 수명, 바이트 복사 빠른 경로, 끼워 넣기(개수 · 자기 원소 · 이동), 빈 pop_back, 뒤집힌 범위 · 거대한 개수, 인라인 이동, 복사 대입 재사용, removeAtSwap, 자기 원소 resize, 빈 shrink_to_fit, 소멸 · 값 초기화.
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/PagedArray.h"
#include "Core/Container/deque.h"
#include "Core/Container/pair.h"
#include "Core/Container/set.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/LinearAllocator.h"

#include "Framework/ScopedAllocationCount.h"
#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"

#include <iterator>
#include <sstream>

namespace sw
{
    /**
     * @brief 이동 생성 횟수를 세는 원소입니다. @p kRelocatable 이 참인 쪽만 바이트로 옮겨도 된다고 올린다(아래 특수화) — 두 쪽은 그 표시만 다르다.
     * @details 특수화는 `::sw` 에 있어야 해서 파일 이름공간 밖에 둔다.
     */
    template <bool kRelocatable>
    struct VectorTestMoveItem
    {
        static int32 s_moveCount;

        int32 _value{ 0 };

        explicit VectorTestMoveItem( int32 value )
            : _value{ value }
        {
        }

        VectorTestMoveItem( VectorTestMoveItem&& other ) noexcept
            : _value{ other._value }
        {
            ++s_moveCount;
        }

        VectorTestMoveItem& operator=( VectorTestMoveItem&& other ) noexcept
        {
            _value = other._value;
            return *this;
        }

        ~VectorTestMoveItem() {} // 사용자 소멸자 — 기본 판정(복사 · 소멸에 사용자 코드 없음)에서는 바이트로 옮기지 않는다
    };

    template <bool kRelocatable>
    int32 VectorTestMoveItem<kRelocatable>::s_moveCount{ 0 };

    template <>
    struct is_bitwise_relocatable<VectorTestMoveItem<true>> : std::true_type
    {
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestVector )

using namespace sw;

namespace
{
    struct TrackedValue
    {
        static int32 s_liveCount;

        int32 _value;

        TrackedValue( int32 value = 0 )
            : _value{ value }
        {
            ++s_liveCount;
        }

        TrackedValue( const TrackedValue& other )
            : _value{ other._value }
        {
            ++s_liveCount;
        }

        TrackedValue( TrackedValue&& other ) noexcept
            : _value{ other._value }
        {
            ++s_liveCount;
        }

        ~TrackedValue()
        {
            --s_liveCount;
        }

        TrackedValue& operator=( const TrackedValue& other )
        {
            _value = other._value;
            return *this;
        }

        TrackedValue& operator=( TrackedValue&& other ) noexcept
        {
            _value = other._value;
            return *this;
        }
    };

    int32 TrackedValue::s_liveCount{ 0 };

    /** @brief 패딩이 끼는 POD — 바이트 복사 빠른 경로가 값을 그대로 옮기는지 보기 위한 것. */
    struct PaddedPod
    {
        uint8  _tag;
        uint64 _wide;
        uint8  _tail;

        bool operator==( const PaddedPod& other ) const
        {
            return _tag == other._tag && _wide == other._wide && _tail == other._tail;
        }
    };

    /** @brief 이동 · 복사 대입 · 생성 수를 셉니다(범위 삽입이 꼬리를 한 번만 미는지 본다). */
    struct MoveCountedValue
    {
        static int32 s_moveCount;

        int32 _value = 0;

        MoveCountedValue( int32 value = 0 )
            : _value{ value }
        {
        }
        MoveCountedValue( const MoveCountedValue& other ) = default;
        MoveCountedValue( MoveCountedValue&& other ) noexcept
            : _value{ other._value }
        {
            ++s_moveCount;
        }
        MoveCountedValue& operator=( const MoveCountedValue& other ) = default;
        MoveCountedValue& operator=( MoveCountedValue&& other ) noexcept
        {
            _value = other._value;
            ++s_moveCount;
            return *this;
        }
    };

    int32 MoveCountedValue::s_moveCount = 0;

    /** @brief 한 번만 읽을 수 있는 입력 반복자입니다(개수를 미리 알 수 없는 범위). */
    struct SingleReadIterator
    {
        using iterator_category = std::input_iterator_tag;
        using value_type        = int32;
        using difference_type   = std::ptrdiff_t;
        using pointer           = const int32*;
        using reference         = const int32&;

        const int32* _pCurrent = nullptr;

        reference           operator*() const { return *_pCurrent; }
        SingleReadIterator& operator++()
        {
            ++_pCurrent;
            return *this;
        }
        bool operator==( const SingleReadIterator& other ) const { return _pCurrent == other._pCurrent; }
        bool operator!=( const SingleReadIterator& other ) const { return _pCurrent != other._pCurrent; }
    };
} // namespace
/**
 * @brief [VectorTest] small_vector가 인라인 저장소와 힙 저장소 사이를 안전하게 이동한다.
 */
SW_TEST_CASE( VectorTest, SmallVectorStorageTransition )
{
    if constexpr ( sw::kUsesStdContainers )
        return; // std 구성의 small_vector 는 인라인 버퍼 없는 std::vector 다
    sw::small_vector<int32, 2> listValue{};
    const int32* const         pInlineData = listValue.data();

    listValue.push_back( 10 );
    listValue.push_back( 20 );
    SW_EXPECT_TRUE( listValue.data() == pInlineData );

    listValue.push_back( 30 );
    SW_EXPECT_TRUE( listValue.data() != pInlineData );
    SW_EXPECT_EQUAL( 3u, listValue.size() );
    SW_EXPECT_EQUAL( 10, listValue[0] );
    SW_EXPECT_EQUAL( 30, listValue[2] );

    listValue.pop_back();
    listValue.shrink_to_fit();
    SW_EXPECT_TRUE( listValue.data() == pInlineData );
    SW_EXPECT_EQUAL( 2u, listValue.size() );
}

/**
 * @brief [VectorTest] 복사·이동·삽입·삭제가 비트리비얼 타입의 수명을 보존한다.
 */
SW_TEST_CASE( VectorTest, ValueLifetimeAndMutation )
{
    const int32 liveCountBefore = TrackedValue::s_liveCount; // 정적 칸 — 앞 케이스가 남긴 값에 기대지 않고 이 케이스의 몫만 본다
    {
        sw::vector<TrackedValue> listValue{};
        listValue.emplace_back( 10 );
        listValue.emplace_back( 30 );
        listValue.insert( listValue.begin() + 1, TrackedValue{ 20 } );
        listValue.erase( listValue.begin() );

        sw::vector<TrackedValue> listCopiedValue{ listValue };
        sw::vector<TrackedValue> listMovedValue{ std::move( listCopiedValue ) };
        SW_EXPECT_EQUAL( 2u, listMovedValue.size() );
        SW_EXPECT_EQUAL( 20, listMovedValue[0]._value );
        SW_EXPECT_EQUAL( 30, listMovedValue[1]._value );
    }

    SW_EXPECT_EQUAL( liveCountBefore, TrackedValue::s_liveCount );
}

/**
 * @brief [VectorTest] small_vector 인라인 용량 내 기본 조작 검증
 */
SW_TEST_CASE( VectorTest, SmallVectorOperations )
{
    sw::small_vector<int32, 4> listSmall;
    SW_EXPECT_TRUE( listSmall.empty() );
    SW_EXPECT_EQUAL( 0u, listSmall.size() );
    if constexpr ( sw::kUsesStdContainers == false )
        SW_EXPECT_EQUAL( 4u, listSmall.capacity() );

    listSmall.push_back( 10 );
    listSmall.push_back( 20 );
    listSmall.push_back( 30 );
    listSmall.push_back( 40 );

    SW_EXPECT_EQUAL( 4u, listSmall.size() );
    SW_EXPECT_EQUAL( 10, listSmall.front() );
    SW_EXPECT_EQUAL( 40, listSmall.back() );
    SW_EXPECT_EQUAL( 20, listSmall[1] );
    SW_EXPECT_EQUAL( 30, listSmall.at( 2 ) );

    listSmall.pop_back();
    SW_EXPECT_EQUAL( 3u, listSmall.size() );
    SW_EXPECT_EQUAL( 30, listSmall.back() );

    listSmall.clear();
    SW_EXPECT_TRUE( listSmall.empty() );
    SW_EXPECT_EQUAL( 0u, listSmall.size() );
}

/**
 * @brief [VectorTest] vector 초기화 리스트, fill 생성자, reserve, 범위 조작 검증
 */
SW_TEST_CASE( VectorTest, VectorConstructorsAndRangeOperations )
{
    // 1) 초기화 리스트 생성자
    sw::vector<int32> listInit{ 1, 2, 3, 4, 5 };
    SW_EXPECT_EQUAL( 5u, listInit.size() );
    SW_EXPECT_EQUAL( 1, listInit[0] );
    SW_EXPECT_EQUAL( 5, listInit[4] );

    // 2) 채우기(fill) 생성자
    sw::vector<int32> listFill( 4, 100 );
    SW_EXPECT_EQUAL( 4u, listFill.size() );
    for ( const int32 filled : listFill )
    {
        SW_EXPECT_EQUAL( 100, filled );
    }

    // 3) reserve 및 capacity
    listInit.reserve( 32 );
    SW_EXPECT_TRUE( listInit.capacity() >= 32u );
    SW_EXPECT_EQUAL( 5u, listInit.size() );

    // 4) erase 및 insert
    listInit.erase( listInit.begin() + 2 ); // 3 제거 -> { 1, 2, 4, 5 }
    SW_EXPECT_EQUAL( 4u, listInit.size() );
    SW_EXPECT_EQUAL( 4, listInit[2] );

    listInit.insert( listInit.begin() + 2, 99 ); // { 1, 2, 99, 4, 5 }
    SW_EXPECT_EQUAL( 5u, listInit.size() );
    SW_EXPECT_EQUAL( 99, listInit[2] );
}
/**
 * @brief [VectorTest] 바이트 복사 빠른 경로가 값을 그대로 옮긴다.
 * @details `vector` 는 복사에도 소멸에도 사용자 코드가 없는 타입이면 원소 루프 대신 `Memory::copy`
 *          한 번으로 옮긴다. 그 경로가 크기·용량·값을 바꾸지 않는지 고정한다 — 빈 대상과
 *          이미 원소가 든 대상(clear 뒤 재사용) 양쪽을 본다. 후자가 매 프레임 렌더 패킷이 타는 길이다.
 */
SW_TEST_CASE( VectorTest, BitwiseCopyKeepsValues )
{
    static_assert( sw::is_bitwise_copyable_v<PaddedPod>, "PaddedPod 는 바이트 복사 대상이어야 한다" );
    static_assert( sw::is_bitwise_copyable_v<TrackedValue> == false, "TrackedValue 는 루프 경로여야 한다" );

    sw::vector<PaddedPod> listSource{};
    for ( uint32 index = 0; index < 64; ++index )
    {
        listSource.push_back( PaddedPod{ static_cast<uint8>( index ), index * 1000003ull, static_cast<uint8>( 255 - index ) } );
    }

    // 1) 복사 생성
    sw::vector<PaddedPod> listCopy{ listSource };
    SW_REQUIRE_EQUAL( listSource.size(), listCopy.size() );
    for ( size_t index = 0; index < listSource.size(); ++index )
    {
        SW_EXPECT_TRUE( listSource[index] == listCopy[index] );
    }

    // 2) 이미 내용이 있는 대상에 복사 대입 — 길이가 줄어드는 쪽도 본다.
    sw::vector<PaddedPod> listTarget{};
    for ( uint32 index = 0; index < 200; ++index )
    {
        listTarget.push_back( PaddedPod{ 7, 7, 7 } );
    }
    listTarget = listSource;
    SW_REQUIRE_EQUAL( listSource.size(), listTarget.size() );
    for ( size_t index = 0; index < listSource.size(); ++index )
    {
        SW_EXPECT_TRUE( listSource[index] == listTarget[index] );
    }

    // 3) 빈 원본을 대입하면 비어야 한다.
    const sw::vector<PaddedPod> listEmpty{};
    listTarget = listEmpty;
    SW_EXPECT_TRUE( listTarget.empty() );
}

/**
 * @brief [VectorTest] 루프 경로는 생성자·소멸자 짝을 그대로 지킨다.
 * @details 빠른 경로를 넣으면서 분기를 잘못 태우면 여기서 살아 있는 개수가 어긋난다.
 *          성장(재할당)과 복사 대입 둘 다 통과시킨다.
 */
SW_TEST_CASE( VectorTest, NonTrivialCopyKeepsLifetimeBalance )
{
    TrackedValue::s_liveCount = 0;
    {
        sw::vector<TrackedValue> listSource{};
        for ( int32 index = 0; index < 100; ++index ) // 여러 번 재할당된다
        {
            listSource.push_back( TrackedValue{ index } );
        }
        SW_EXPECT_EQUAL( 100, TrackedValue::s_liveCount );

        sw::vector<TrackedValue> listTarget{};
        listTarget.push_back( TrackedValue{ -1 } );
        listTarget = listSource;
        SW_REQUIRE_EQUAL( size_t( 100 ), listTarget.size() );
        SW_EXPECT_EQUAL( 200, TrackedValue::s_liveCount );
        for ( int32 index = 0; index < 100; ++index )
        {
            SW_EXPECT_EQUAL( index, listTarget[static_cast<size_t>( index )]._value );
        }
    }
    SW_EXPECT_EQUAL( 0, TrackedValue::s_liveCount );
}

/**
 * @brief [VectorTest] 가진 것보다 많이 끼워 넣어도 범위 밖을 읽지 않는다
 * @details `insert( pos, count, value )` 의 첫 루프가 `itemIndex - count >= offset` 으로 "옮길
 *          원소인가" 를 갈랐다. `count > _size` 면 그 뺄셈이 size_t 로 뒤집혀 조건이 언제나
 *          참이 되고, 존재하지도 않는 `_pData[2^64-k]` 에서 move 해 온다. 앞쪽에 두 개만 끼워
 *          넣어도(`{1} 에 insert(begin, 2, ...)`) 바로 걸린다.
 */
SW_TEST_CASE( VectorTest, InsertMoreThanSizeDoesNotReadOutOfBounds )
{
    {
        sw::vector<int32> list{ 10 };
        list.insert( list.begin(), 2, 7 );
        SW_EXPECT_EQUAL( size_t( 3 ), list.size() );
        SW_EXPECT_EQUAL( 7, list[0] );
        SW_EXPECT_EQUAL( 7, list[1] );
        SW_EXPECT_EQUAL( 10, list[2] );
    }

    {
        sw::vector<int32> list{ 1, 2 };
        list.insert( list.begin() + 1, 5, 9 );
        SW_EXPECT_EQUAL( size_t( 7 ), list.size() );
        SW_EXPECT_EQUAL( 1, list[0] );
        for ( size_t index = 1; index <= 5; ++index )
        {
            SW_EXPECT_EQUAL( 9, list[index] );
        }
        SW_EXPECT_EQUAL( 2, list[6] );
    }

    // 정상 경우(count <= size)도 그대로여야 한다.
    {
        sw::vector<int32> list{ 1, 2, 3, 4, 5 };
        list.insert( list.begin() + 1, 2, 0 );
        const int32 arrExpected[] = { 1, 0, 0, 2, 3, 4, 5 };
        SW_REQUIRE_EQUAL( size_t( 7 ), list.size() );
        for ( size_t index = 0; index < list.size(); ++index )
        {
            SW_EXPECT_EQUAL( arrExpected[index], list[index] );
        }
    }
}

/**
 * @brief [VectorTest] 0개를 끼워 넣는 것은 아무 일도 하지 않는다
 * @details count 가 0 이면 두 번째 루프의 종료 조건이 `itemIndex >= offset + 0` 이 된다. offset 이 0
 *          이면 언제나 참이라 `itemIndex` 가 0 에서 한 번 더 줄어 size_t 로 뒤집히고, 범위 밖에
 *          계속 쓰면서 끝나지 않는다. 그 전에 `_pData[i] = move(_pData[i])` 라는 자기 자신으로의
 *          이동 대입도 돈다.
 */
SW_TEST_CASE( VectorTest, InsertZeroCountIsANoOp )
{
    sw::vector<int32> list{ 1, 2, 3 };
    const auto        iter = list.insert( list.begin(), 0, 99 );

    SW_EXPECT_EQUAL( size_t( 3 ), list.size() );
    SW_EXPECT_EQUAL( 1, list[0] );
    SW_EXPECT_EQUAL( 2, list[1] );
    SW_EXPECT_EQUAL( 3, list[2] );
    SW_EXPECT_TRUE( iter == list.begin() );

    // 가운데·끝에서도 마찬가지다.
    list.insert( list.begin() + 1, 0, 99 );
    list.insert( list.end(), 0, 99 );
    SW_EXPECT_EQUAL( size_t( 3 ), list.size() );
    SW_EXPECT_EQUAL( 2, list[1] );
}

/**
 * @brief [VectorTest] 자기 안의 원소를 끼워 넣어도 된다
 * @details `v.insert( v.begin(), 3, v[0] )` 는 적법한 호출이다. 그런데 그 자리를 덮어쓰기도 하고,
 *          그 전에 재할당이 버퍼를 통째로 옮기기도 한다 — 참조로 들고 있으면 둘 중 하나에서
 *          이미 사라진 값을 복사하게 된다. 손대기 전에 값으로 떠 둔다.
 */
SW_TEST_CASE( VectorTest, InsertAcceptsAnElementOfItself )
{
    // 재할당이 반드시 일어나도록 용량을 딱 맞춰 둔다.
    sw::vector<sw::string> list;
    list.reserve( 2 );
    list.push_back( sw::string( "alpha" ) );
    list.push_back( sw::string( "beta" ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), list.capacity() );

    list.insert( list.begin(), 3, list[0] );

    SW_REQUIRE_EQUAL( size_t( 5 ), list.size() );
    SW_EXPECT_EQUAL( sw::string( "alpha" ), list[0] );
    SW_EXPECT_EQUAL( sw::string( "alpha" ), list[1] );
    SW_EXPECT_EQUAL( sw::string( "alpha" ), list[2] );
    SW_EXPECT_EQUAL( sw::string( "alpha" ), list[3] );
    SW_EXPECT_EQUAL( sw::string( "beta" ), list[4] );
}

/**
 * @brief [VectorTest] 이동 삽입의 원본이 이 벡터 안의 원소여도 올바른 값이 들어가는지 검증
 * @details `insert( pos, count, value )` 는 값을 먼저 떠 두는데(그 주석에 `v.insert( v.begin(),
 *          3, v[0] )` 이 적법하다고 적혀 있다) 이동 오버로드도 그래야 한다.
 *          `push_back` 둘과 `emplace_back` 도 전부 떠 둔다.
 *
 *          재할당이 없어도 틀린다 — 밀기 루프가 `value` 가 가리키는 칸을 먼저 덮기 때문이다.
 *          재할당까지 겹치면 옛 버퍼가 해제된 뒤라 죽은 자리를 읽는다(ASAN).
 */
SW_TEST_CASE( VectorTest, InsertMoveAcceptsAnElementOfItself )
{
    // 재할당 없이 — 밀기 루프가 원본 칸을 덮는다
    {
        sw::vector<sw::string> list;
        list.reserve( 8 );
        list.push_back( sw::string( "alpha" ) );
        list.push_back( sw::string( "bravo" ) );
        list.push_back( sw::string( "charlie" ) );
        list.push_back( sw::string( "delta" ) );
        SW_REQUIRE_TRUE( list.capacity() >= 5 );

        list.insert( list.begin(), std::move( list[2] ) );

        SW_REQUIRE_EQUAL( size_t( 5 ), list.size() );
        // 값을 떠 두지 않으면 여기가 "bravo" 다 — 밀기 루프가 index 2 를 이미 덮은 뒤다.
        SW_EXPECT_EQUAL( sw::string( "charlie" ), list[0] );
        SW_EXPECT_EQUAL( sw::string( "alpha" ), list[1] );
        SW_EXPECT_EQUAL( sw::string( "bravo" ), list[2] );
        SW_EXPECT_EQUAL( sw::string( "delta" ), list[4] );
    }

    // 재할당과 함께 — 옛 버퍼가 해제된 뒤 읽는다
    {
        sw::vector<sw::string> list;
        list.reserve( 4 );
        list.push_back( sw::string( 64, 'a' ) );
        list.push_back( sw::string( 64, 'b' ) );
        list.push_back( sw::string( 64, 'c' ) );
        list.push_back( sw::string( 64, 'd' ) );
        SW_REQUIRE_EQUAL( size_t( 4 ), list.capacity() );

        list.insert( list.begin(), std::move( list[3] ) );

        SW_REQUIRE_EQUAL( size_t( 5 ), list.size() );
        SW_EXPECT_EQUAL( sw::string( 64, 'd' ), list[0] );
        SW_EXPECT_EQUAL( sw::string( 64, 'a' ), list[1] );
    }
}

/**
 * @brief [VectorTest] 빈 벡터에서 `pop_back` 이 범위 밖을 건드리지 않는지 검증
 * @details `SW_ASSERT( _size > 0 )` 는 Release 에서는 통째로 사라진다. 진짜 가드가 없으면
 *          `_pData[_size - 1].~T()` 의 첨자가 뒤집혀 `_pData[SIZE_MAX]` 의 소멸자를 부른다.
 */
SW_TEST_CASE( VectorTest, PopBackOnAnEmptyVectorIsSafe )
{
    if constexpr ( sw::kUsesStdContainers )
        SW_TEST_SKIP( "자체 구현만의 계약이다(std::vector 에서는 미정의 동작)" );
    // Debug 에서는 `SW_ASSERT( _size > 0 )` 가 먼저 울린다 — 단언 가로채기 안에서 불러 그 뒤의 가드까지 지나가게 한다.
    test::ScopedAssertCapture assertCapture;
    sw::vector<sw::string>    list;
    list.pop_back();
    SW_EXPECT_EQUAL( size_t( 0 ), list.size() );

    list.push_back( sw::string( "only" ) );
    list.pop_back();
    list.pop_back();
    SW_EXPECT_EQUAL( size_t( 0 ), list.size() );
    if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 2u, assertCapture.getCount() );
}

/**
 * @brief [VectorTest] 뒤집힌 이터레이터 쌍과 거대한 개수가 첨자를 접지 않는지 검증
 * @details 가드를 덧셈 형태로 쓰면 — `erase` 는 `offset + count > _size`, `insert` 는
 *          `_size + count > _capacity` — `size_t` 안에서 그 합이 넘칠 때 작은 수로 접혀
 *          가드를 그냥 지나간다. `last < first` 인 이터레이터 쌍이면 `last - first` 가 음수라
 *          `count` 가 거대해지고(뒤집힌 뺄셈으로 만든 개수도 같다), 그 뒤 `_size - count` 와
 *          `fromIndex + count` 가 전부 범위 밖을 가리킨다(`fixed_string::erase` 도 같은 모양을 지킨다).
 */
SW_TEST_CASE( VectorTest, ReversedRangeAndHugeCountDoNotWrap )
{
    if constexpr ( sw::kUsesStdContainers )
        SW_TEST_SKIP( "자체 구현만의 계약이다(std::vector 에서는 미정의 동작)" );
    // erase — last 가 first 보다 앞이면 아무것도 하지 않는다
    {
        sw::vector<sw::string> list;
        for ( int32 index = 0; index < 5; ++index )
        {
            list.push_back( sw::string( 1, static_cast<utf8>( 'a' + index ) ) );
        }

        {
            // 뒤집힌 쌍은 범위 검사(`SW_CHECK_INDEX_OR_END`)가 알린다 — 가로채기 안에서 그 뒤의 가드까지 지나가게 한다
            test::ScopedAssertCapture assertCapture;
            list.erase( list.begin() + 3, list.begin() + 1 );
            if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
                SW_EXPECT_EQUAL( 1u, assertCapture.getCount() );
        }

        SW_EXPECT_EQUAL( size_t( 5 ), list.size() );
        SW_EXPECT_EQUAL( sw::string( "a" ), list[0] );
        SW_EXPECT_EQUAL( sw::string( "e" ), list[4] );
    }

    // erase — 정상 범위는 그대로 동작한다
    {
        sw::vector<sw::string> list;
        for ( int32 index = 0; index < 5; ++index )
        {
            list.push_back( sw::string( 1, static_cast<utf8>( 'a' + index ) ) );
        }

        list.erase( list.begin() + 1, list.begin() + 3 );

        SW_EXPECT_EQUAL( size_t( 3 ), list.size() );
        SW_EXPECT_EQUAL( sw::string( "a" ), list[0] );
        SW_EXPECT_EQUAL( sw::string( "d" ), list[1] );
        SW_EXPECT_EQUAL( sw::string( "e" ), list[2] );
    }

    // insert — 담을 수 없는 개수는 아무것도 하지 않는다
    {
        sw::vector<int32> list;
        list.push_back( 1 );
        list.push_back( 2 );

        list.insert( list.begin(), ~size_t{ 0 }, 7 );

        SW_EXPECT_EQUAL( size_t( 2 ), list.size() );
        SW_EXPECT_EQUAL( 1, list[0] );
        SW_EXPECT_EQUAL( 2, list[1] );
    }
}

/**
 * @brief [VectorTest] 인라인 저장소의 벡터를 옮겨도 원소가 그대로다
 * @details `InlineAllocator` 벡터는 포인터를 훔칠 수 없어 원소를 하나씩 옮긴다 — 그 경로가 개수·값을 지켜야 한다.
 *          TaskArgs 가 이 경로로 노드에 실린다.
 */
SW_TEST_CASE( VectorTest, InlineStorageMoveKeepsElements )
{
    using InlineVector = sw::small_vector<sw::string, 4>;
    InlineVector source;
    source.emplace_back( "alpha-long-enough-to-leave-sso-behind" );
    source.emplace_back( "beta" );
    source.emplace_back( "gamma-long-enough-to-leave-sso-behind" );
    source.emplace_back( "delta" );
    SW_REQUIRE_EQUAL( size_t( 4 ), source.size() );

    InlineVector moved = std::move( source );
    SW_EXPECT_EQUAL( size_t( 4 ), moved.size() );
    SW_EXPECT_EQUAL( size_t( 0 ), source.size() );
    SW_EXPECT_TRUE( moved[0] == "alpha-long-enough-to-leave-sso-behind" );
    SW_EXPECT_TRUE( moved[1] == "beta" );
    SW_EXPECT_TRUE( moved[2] == "gamma-long-enough-to-leave-sso-behind" );
    SW_EXPECT_TRUE( moved[3] == "delta" );

    // 다시 채워도 된다 — 옮겨진 쪽은 빈 인라인 벡터다.
    source.emplace_back( "again" );
    SW_EXPECT_EQUAL( size_t( 1 ), source.size() );
}

/**
 * @brief [VectorTest] 복사 대입은 용량이 넉넉하면 원소를 대입한다 — 원소 안의 힙이 제 용량을 남긴다
 * @details 부수고 다시 만들면 겉 벡터의 용량은 남아도 안의 문자열은 매번 새 힙이다(스냅샷의 그룹 목록이 그랬다).
 *          std::vector 와 같은 규칙: 겹치는 앞부분 대입, 남는 뒤는 새로 만들거나 부순다.
 */
SW_TEST_CASE( VectorTest, CopyAssignReusesElementStorage )
{
    sw::vector<sw::string> listSource;
    listSource.emplace_back( "first-value-long-enough-to-leave-sso-behind" );
    listSource.emplace_back( "second-value-long-enough-to-leave-sso-behind" );

    sw::vector<sw::string> listTarget;
    listTarget.emplace_back( "0123456789012345678901234567890123456789-old" ); // 소스보다 긴 버퍼
    listTarget.emplace_back( "0123456789012345678901234567890123456789-old" );
    listTarget.emplace_back( "third-that-goes-away" );
    const utf8* pFirstBufferBefore = listTarget[0].data();

    listTarget = listSource;
    SW_EXPECT_EQUAL( size_t( 2 ), listTarget.size() );
    SW_EXPECT_TRUE( listTarget[0] == listSource[0] );
    SW_EXPECT_TRUE( listTarget[1] == listSource[1] );
    // 대입이면 첫 원소의 버퍼가 그대로다 — 새로 만들었다면 주소가 바뀐다.
    SW_EXPECT_TRUE_MSG( listTarget[0].data() == pFirstBufferBefore, "복사 대입이 원소를 새로 만들었다 — 안의 힙 용량이 버려진다" );

    // 용량이 모자라면 늘린다.
    sw::vector<sw::string> listBigger;
    for ( uint32 index = 0; index < 8; ++index )
    {
        listBigger.emplace_back( "value-long-enough-to-leave-sso-behind" );
    }
    listTarget = listBigger;
    SW_EXPECT_EQUAL( size_t( 8 ), listTarget.size() );
    SW_EXPECT_TRUE( listTarget[7] == listBigger[7] );
}

/**
 * @brief [VectorTest] VectorUtil::removeAtSwap 은 마지막 원소를 빈자리로 옮기고, removeSingleSwap 은 같은 첫 원소만 그렇게 지운다
 * @details 순서를 지키지 않는 O(1) 삭제다(언리얼 `RemoveAtSwap` · `RemoveSingleSwap`). 마지막 원소를 지울 때는 옮기지 않고,
 *          옮기기는 이동이라 이동만 되는 원소(unique_ptr)도 된다.
 */
SW_TEST_CASE( VectorTest, RemoveSwapMovesTheLastElementIntoTheGap )
{
    sw::vector<int32> list{ 10, 20, 30, 40 };
    sw::VectorUtil::removeAtSwap( list, 1 );
    SW_REQUIRE_EQUAL( size_t( 3 ), list.size() );
    SW_EXPECT_EQUAL( 10, list[0] );
    SW_EXPECT_EQUAL( 40, list[1] );
    SW_EXPECT_EQUAL( 30, list[2] );

    sw::VectorUtil::removeAtSwap( list, 2 ); // 마지막 — 옮기지 않는다
    SW_REQUIRE_EQUAL( size_t( 2 ), list.size() );
    SW_EXPECT_EQUAL( 40, list[1] );

    SW_EXPECT_TRUE( sw::VectorUtil::removeSingleSwap( list, 10 ) );
    SW_EXPECT_FALSE( sw::VectorUtil::removeSingleSwap( list, 99 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), list.size() );
    SW_EXPECT_EQUAL( 40, list[0] );

    sw::vector<sw::unique_ptr<int32>> listOwned;
    listOwned.push_back( sw::make_unique<int32>( 1 ) );
    listOwned.push_back( sw::make_unique<int32>( 2 ) );
    sw::VectorUtil::removeAtSwap( listOwned, 0 );
    SW_REQUIRE_EQUAL( size_t( 1 ), listOwned.size() );
    SW_EXPECT_EQUAL( 2, *listOwned[0] );
}

/**
 * @brief [VectorTest] `resize( n, v[0] )` 처럼 자기 원소로 늘려도 값이 맞다. 범위 `insert` 는 넣은 첫 원소를 돌려준다.
 * @details `resize` 가 버퍼를 늘려 옛 버퍼를 해제한 뒤 `value`(옛 버퍼의 원소)를 복사하면 해제된 메모리를 읽는다. 범위 `insert` 가 늘어난 뒤
 *          옛 `pos` 에서 새 버퍼 주소를 빼면 엉뚱한 반복자를 돌려준다.
 */
SW_TEST_CASE( VectorTest, ResizeFromOwnElementAndRangeInsertIterator )
{
    sw::vector<sw::string> listText;
    listText.push_back( "first-element-long-enough-to-live-on-the-heap" );
    listText.shrink_to_fit();
    listText.resize( 64, listText[0] );
    SW_REQUIRE_EQUAL( 64u, static_cast<uint32>( listText.size() ) );
    for ( const sw::string& text : listText )
    {
        SW_EXPECT_TRUE( text == "first-element-long-enough-to-live-on-the-heap" );
    }

    sw::vector<int32> listNumber{ 1, 2, 3 };
    listNumber.shrink_to_fit();
    const int32 arrExtra[] = { 7, 8, 9, 10, 11, 12, 13, 14 };
    const auto  it         = listNumber.insert( listNumber.begin() + 1, std::begin( arrExtra ), std::end( arrExtra ) );
    SW_REQUIRE_TRUE( listNumber.begin() <= it && it < listNumber.end() );
    SW_EXPECT_EQUAL( 1, static_cast<int32>( it - listNumber.begin() ) );
    SW_EXPECT_EQUAL( 7, *it );
    SW_EXPECT_EQUAL( 11u, static_cast<uint32>( listNumber.size() ) );

    // `assign( n, v[0] )` 는 원소를 소멸시키고 버퍼를 늘리기 전에 값을 떠야 한다(용량 안 · 넘침 둘 다).
    if constexpr ( sw::kUsesStdContainers )
        return; // std::vector 에서는 자기 원소로 assign 하는 것이 선행 조건 위반이다
    sw::vector<sw::string> listAssign;
    listAssign.push_back( "assigned-element-long-enough-to-live-on-the-heap" );
    listAssign.push_back( "second" );
    listAssign.assign( 2, listAssign[0] );
    SW_REQUIRE_EQUAL( 2u, static_cast<uint32>( listAssign.size() ) );
    SW_EXPECT_TRUE( listAssign[1] == "assigned-element-long-enough-to-live-on-the-heap" );
    listAssign.shrink_to_fit();
    listAssign.assign( 64, listAssign[1] );
    SW_REQUIRE_EQUAL( 64u, static_cast<uint32>( listAssign.size() ) );
    for ( const sw::string& text : listAssign )
    {
        SW_EXPECT_TRUE( text == "assigned-element-long-enough-to-live-on-the-heap" );
    }
}

/**
 * @brief [VectorTest] 빈 벡터의 `shrink_to_fit` 은 힙 버퍼를 놓는다(std::vector 와 같다). `clear()` 만으로는 용량이 남는다.
 * @details 종료 때 저장소를 놓는 정식 경로는 `clear()` + `shrink_to_fit()` 이다. 빈 벡터에서 그냥 돌아가면 그 경로가 아무것도 놓지 않는다.
 */
SW_TEST_CASE( VectorTest, ShrinkToFitReleasesBufferWhenEmpty )
{
    sw::vector<sw::vector<int32>> listNested;
    listNested.resize( 8 );
    listNested[3].push_back( 7 );
    listNested.clear();
    SW_EXPECT_TRUE( listNested.capacity() >= 8u );

    listNested.shrink_to_fit();
    SW_EXPECT_EQUAL( size_t( 0 ), listNested.capacity() );
    SW_EXPECT_TRUE( listNested.empty() );

    // 놓은 뒤에도 다시 자란다.
    listNested.emplace_back().push_back( 11 );
    SW_REQUIRE_EQUAL( size_t( 1 ), listNested.size() );
    SW_EXPECT_EQUAL( 11, listNested[0][0] );
}

/**
 * @brief [VectorTest] `FrameAllocator` 를 받은 `vector` 는 아레나에서 자라고 원소 소멸자는 돌며, 아레나 reset 뒤 같은 메모리를 다시 쓴다(프레임 지역 목록의 힙 할당 0).
 */
SW_TEST_CASE( VectorTest, FrameVectorGrowsInArenaAndReusesAfterReset )
{
    LinearAllocator arena{ 4096 };
    TrackedValue::s_liveCount = 0;
    const TrackedValue* pFirstBuffer{ nullptr };
    {
        vector<TrackedValue, FrameAllocator<TrackedValue>> listValue{ FrameAllocator<TrackedValue>{ arena } };
        listValue.emplace_back( 0 );
        pFirstBuffer = listValue.data();
        for ( int32 index = 1; index < 100; ++index )
        {
            listValue.emplace_back( index );
        }
        SW_REQUIRE_EQUAL( size_t( 100 ), listValue.size() );
        SW_EXPECT_EQUAL( 99, listValue.back()._value );
        const vector<TrackedValue, FrameAllocator<TrackedValue>> listCopy{ listValue };
        SW_EXPECT_TRUE( listCopy.get_allocator() == listValue.get_allocator() );
        SW_EXPECT_EQUAL( 99, listCopy.back()._value );
    }
    SW_EXPECT_EQUAL( 0, TrackedValue::s_liveCount );

    // reset 은 오프셋만 되돌린다 — 다음 프레임의 첫 목록이 앞 프레임의 첫 버퍼 자리를 받는다.
    arena.reset();
    vector<TrackedValue, FrameAllocator<TrackedValue>> listNext{ FrameAllocator<TrackedValue>{ arena } };
    listNext.emplace_back( 7 );
    SW_EXPECT_TRUE( listNext.data() == pFirstBuffer );
    listNext.clear();

    vector<int32, FrameAllocator<int32>> listEmpty{ FrameAllocator<int32>{ arena } };
    listEmpty.reserve( 0 );
    SW_EXPECT_TRUE( listEmpty.empty() );

    // 검사 구성의 반복자 세대도 힙을 쓰지 않는다. 자라기 · 이동 · swap 모두 그렇다.
    const test::ScopedAllocationCount    counter;
    vector<int32, FrameAllocator<int32>> listGrown{ FrameAllocator<int32>{ arena } };
    for ( int32 index = 0; index < 100; ++index )
    {
        listGrown.push_back( index );
    }
    vector<int32, FrameAllocator<int32>> listMoved{ std::move( listGrown ) };
    listMoved.swap( listEmpty );
    const uint64 allocationCount = counter.getCount();
    int32        sum             = 0;
    for ( const int32 value : listEmpty )
    {
        sum += value;
    }
    SW_EXPECT_EQUAL( 4950, sum );
    if constexpr ( test::ScopedAllocationCount::kCountsAreActive && kUsesStdContainers == false )
        SW_EXPECT_EQUAL( uint64{ 0 }, allocationCount );
}

/**
 * @brief [VectorTest] 소멸 · 값 초기화를 형식에 따라 건너뛰거나 한 번에 해도 결과는 원소 루프와 같다
 * @details 소멸 루프는 `destroyRangeInternal` 하나로 모였고, 소멸자가 할 일이 없는 타입이면 루프가 없다(Debug · 계측 빌드에서
 *          620 MB `vector<uint8>` 의 clear 가 원소마다 돌았다). 소멸자가 있는 타입은 clear · 줄이는 resize · 범위 erase · 줄이는 대입
 *          모두에서 정확히 그만큼 소멸해야 하고, `uint8` 의 늘리는 resize 는 예전 값이 남은 자리도 0 으로 채워야 한다(`Memory::set` 경로).
 */
SW_TEST_CASE( VectorTest, DestroyAndValueInitializeMatchPerElementLoop )
{
    TrackedValue::s_liveCount = 0;
    {
        sw::vector<TrackedValue> listValue;
        listValue.resize( 10 );
        SW_EXPECT_EQUAL( 10, TrackedValue::s_liveCount );
        listValue.resize( 6 );
        SW_EXPECT_EQUAL( 6, TrackedValue::s_liveCount );
        listValue.erase( listValue.begin() + 1, listValue.begin() + 3 );
        SW_EXPECT_EQUAL( 4, TrackedValue::s_liveCount );
        const sw::vector<TrackedValue> listSmaller( 1 );
        listValue = listSmaller;
        SW_EXPECT_EQUAL( 2, TrackedValue::s_liveCount );
        listValue.clear();
        SW_EXPECT_EQUAL( 1, TrackedValue::s_liveCount );
    }
    SW_EXPECT_EQUAL( 0, TrackedValue::s_liveCount );

    // 짧은 구간(원소 루프)과 64 칸 이상 구간(memset) 둘 다 지난다.
    sw::vector<uint8> bytes( 256, 0xAB );
    bytes.resize( 8 );
    bytes.resize( 16 );
    bytes.resize( 256 );
    for ( size_t index = 8; index < bytes.size(); ++index )
    {
        SW_EXPECT_EQUAL( uint8{ 0 }, bytes[index] );
    }
    SW_EXPECT_EQUAL( uint8{ 0xAB }, bytes[7] );

    sw::vector<int32*> listPointer;
    listPointer.resize( 5 );
    for ( int32* const pValue : listPointer )
    {
        SW_EXPECT_TRUE( pValue == nullptr );
    }
}

/**
 * @brief [VectorTest] resizeForOverwrite 는 크기만 바꾸고 이미 든 값은 그대로 둔다.
 * @details 늘어난 구간의 값은 정하지 않는다(읽지 않는다). 앞 원소가 재할당을 지나도 남는지, 줄이기 · 같은 크기도 본다.
 */
SW_TEST_CASE( VectorTest, ResizeForOverwriteKeepsExistingValues )
{
    sw::vector<uint8> bytes{};
    VectorUtil::resizeForOverwrite( bytes, 4 );
    SW_REQUIRE_EQUAL( bytes.size(), size_t{ 4 } );
    for ( uint8 index = 0; index < 4; ++index )
    {
        bytes[index] = static_cast<uint8>( index + 10 );
    }

    VectorUtil::resizeForOverwrite( bytes, 4096 ); // 재할당을 지난다
    SW_REQUIRE_EQUAL( bytes.size(), size_t{ 4096 } );
    SW_EXPECT_TRUE( bytes.capacity() >= size_t{ 4096 } );
    for ( uint8 index = 0; index < 4; ++index )
    {
        SW_EXPECT_EQUAL( bytes[index], static_cast<uint8>( index + 10 ) );
    }

    const size_t capacity = bytes.capacity();
    VectorUtil::resizeForOverwrite( bytes, 2 );
    SW_EXPECT_EQUAL( bytes.size(), size_t{ 2 } );
    SW_EXPECT_EQUAL( bytes.capacity(), capacity );
    SW_EXPECT_EQUAL( bytes[1], uint8{ 11 } );
}

/**
 * @brief [VectorTest] 범위 삽입은 꼬리를 한 번만 민다(감사 C-9)
 * @details 원소마다 한 칸 삽입하면 꼬리 원소가 넣는 개수만큼 옮겨진다(O(개수 × 꼬리)). 한 번 키우고 한 번 밀면 꼬리 원소마다 한 번이다.
 */
SW_TEST_CASE( VectorTest, RangeInsertMovesTheTailOnce )
{
    static constexpr int32       kTail   = 8;
    static constexpr int32       kInsert = 100;
    sw::vector<MoveCountedValue> list;
    list.reserve( kTail + kInsert );
    for ( int32 index = 0; index < kTail; ++index )
    {
        list.emplace_back( 1000 + index );
    }
    sw::vector<MoveCountedValue> listSource;
    for ( int32 index = 0; index < kInsert; ++index )
    {
        listSource.emplace_back( index );
    }

    MoveCountedValue::s_moveCount = 0;
    const auto iter               = list.insert( list.begin() + 2, listSource.begin(), listSource.end() );
    SW_EXPECT_EQUAL( kTail - 2, MoveCountedValue::s_moveCount );
    SW_EXPECT_TRUE( iter == list.begin() + 2 );
    SW_REQUIRE_EQUAL( static_cast<size_t>( kTail + kInsert ), list.size() );
    SW_EXPECT_EQUAL( 1000, list[0]._value );
    SW_EXPECT_EQUAL( 1001, list[1]._value );
    for ( int32 index = 0; index < kInsert; ++index )
    {
        SW_EXPECT_EQUAL( index, list[2 + index]._value );
    }
    for ( int32 index = 2; index < kTail; ++index )
    {
        SW_EXPECT_EQUAL( 1000 + index, list[kInsert + index]._value );
    }
}

/**
 * @brief [VectorTest] 한 번만 읽을 수 있는 입력 반복자로 만들고 · 대입하고 · 끼워도 원소를 잃지 않는다 — vector · deque · PagedArraySequence · set 모두
 * @details 예전 `vector::assign( first, last )`(생성자가 부른다)는 `std::distance` 로 먼저 세어 스트림을 다 읽어 버렸다.
 */
SW_TEST_CASE( VectorTest, InputIteratorRangesKeepEveryElement )
{
    const auto makeFirst = []( std::istringstream& stream )
    { return std::istream_iterator<int32>( stream ); };
    const std::istream_iterator<int32> last{};
    const vector<int32>                listExpected{ 3, 1, 2 };

    std::istringstream  constructStream( "3 1 2" );
    const vector<int32> listConstructed( makeFirst( constructStream ), last );
    SW_EXPECT_TRUE( std::equal( listConstructed.begin(), listConstructed.end(), listExpected.begin(), listExpected.end() ) );

    std::istringstream assignStream( "3 1 2" );
    vector<int32>      listAssigned( 20, 7 ); // 남은 원소가 없어야 한다
    listAssigned.assign( makeFirst( assignStream ), last );
    SW_EXPECT_TRUE( std::equal( listAssigned.begin(), listAssigned.end(), listExpected.begin(), listExpected.end() ) );

    std::istringstream insertStream( "3 1 2" );
    vector<int32>      listInserted{ 9, 9 };
    listInserted.insert( listInserted.begin() + 1, makeFirst( insertStream ), last );
    SW_EXPECT_TRUE( listInserted.size() == 5 && listInserted[1] == 3 && listInserted[2] == 1 && listInserted[3] == 2 && listInserted[4] == 9 );

    std::istringstream dequeStream( "3 1 2" );
    deque<int32>       listQueue{ 5 };
    listQueue.assign( makeFirst( dequeStream ), last );
    SW_EXPECT_TRUE( listQueue.size() == 3 && listQueue[0] == 3 && listQueue[2] == 2 );

    std::istringstream                    chunkedStream( "3 1 2" );
    PagedArray<int32, PagedArraySequence> listChunked( makeFirst( chunkedStream ), last );
    SW_EXPECT_TRUE( listChunked.size() == 3 && listChunked[0] == 3 && listChunked[2] == 2 );

    std::istringstream setStream( "3 1 2 1" );
    set<int32>         uniqueValue;
    uniqueValue.insert( makeFirst( setStream ), last );
    SW_EXPECT_TRUE( uniqueValue.size() == 3 && *uniqueValue.begin() == 1 );
}

/**
 * @brief [VectorTest] 범위 삽입은 자기 범위 · 입력 반복자 · 바이트 복사 원소에서 같은 결과를 낸다
 * @details 자기 범위는 키우기가 원본을 옮기므로 먼저 떠야 하고, 입력 반복자는 개수를 몰라 임시로 모은다.
 */
SW_TEST_CASE( VectorTest, RangeInsertHandlesSelfRangeAndInputIterators )
{
    {
        sw::vector<int32> list{ 1, 2, 3 };
        list.insert( list.begin() + 1, list.begin(), list.end() ); // 용량 3 → 재할당이 겹친다
        const int32 arrExpected[] = { 1, 1, 2, 3, 2, 3 };
        SW_REQUIRE_EQUAL( size_t( 6 ), list.size() );
        for ( size_t index = 0; index < list.size(); ++index )
        {
            SW_EXPECT_EQUAL( arrExpected[index], list[index] );
        }
    }
    {
        const int32       arrSource[] = { 7, 8, 9 };
        sw::vector<int32> list{ 1, 2 };
        list.insert( list.end() - 1, SingleReadIterator{ arrSource }, SingleReadIterator{ arrSource + 3 } );
        const int32 arrExpected[] = { 1, 7, 8, 9, 2 };
        SW_REQUIRE_EQUAL( size_t( 5 ), list.size() );
        for ( size_t index = 0; index < list.size(); ++index )
        {
            SW_EXPECT_EQUAL( arrExpected[index], list[index] );
        }
    }
    {
        sw::vector<string> list{ "a", "d" };
        const string       arrSource[] = { "b", "c" };
        list.insert( list.begin() + 1, std::begin( arrSource ), std::end( arrSource ) );
        SW_REQUIRE_EQUAL( size_t( 4 ), list.size() );
        SW_EXPECT_TRUE( list[0] == "a" && list[1] == "b" && list[2] == "c" && list[3] == "d" );
    }
}

/**
 * @brief [VectorTest] 바이트로 옮겨도 되는 형식 판정 — 소유 포인터 · 컨테이너는 참, 자기 안을 가리키는 것(인라인 버퍼)은 거짓, 묶음은 칸을 따른다
 */
SW_TEST_CASE( VectorTest, BitwiseRelocatableTraitFollowsTheMembers )
{
    static_assert( sw::is_bitwise_relocatable_v<PaddedPod>, "바이트 복사 형식" );
    static_assert( sw::is_bitwise_relocatable_v<sw::unique_ptr<int32>>, "포인터 한 칸" );
    static_assert( sw::is_bitwise_relocatable_v<sw::shared_ptr<int32>>, "포인터 두 칸" );
    static_assert( sw::is_bitwise_relocatable_v<sw::vector<TrackedValue>> || sw::kUsesStdContainers, "버퍼 포인터와 두 수" );
    static_assert( sw::is_bitwise_relocatable_v<sw::small_vector<int32, 4>> == false, "인라인 버퍼를 가리킨다" );
    static_assert( sw::is_bitwise_relocatable_v<TrackedValue> == false, "올리지 않은 사용자 형식은 이동 생성 · 소멸" );
    static_assert( sw::is_bitwise_relocatable_v<sw::pair<uint32, sw::unique_ptr<int32>>>, "쌍은 두 칸을 따른다" );
    static_assert( sw::is_bitwise_relocatable_v<sw::pair<uint32, TrackedValue>> == false, "쌍은 두 칸을 따른다" );
    static_assert( sw::is_bitwise_relocatable_v<sw::unordered_map<uint32, sw::unique_ptr<int32>>> || sw::kUsesStdContainers, "맵 자신은 버퍼 둘" );
    SW_EXPECT_TRUE( sw::is_bitwise_relocatable_v<sw::string> || sw::kUsesStdContainers ); // std 저장의 배치는 표준 라이브러리마다 다르다
}

/**
 * @brief [VectorTest] 소유 포인터 벡터는 키우기 · 가운데 넣기 · 빼기에서 값과 수명이 그대로다(바이트로 옮긴 원본은 소멸시키지 않는다)
 */
SW_TEST_CASE( VectorTest, RelocatedOwnersKeepValuesAndLifetime )
{
    TrackedValue::s_liveCount = 0;
    {
        sw::vector<sw::unique_ptr<TrackedValue>> listOwner;
        for ( int32 index = 0; index < 40; ++index )
        {
            listOwner.push_back( sw::make_unique<TrackedValue>( index ) );
        }
        SW_EXPECT_EQUAL( 40, TrackedValue::s_liveCount );
        listOwner.insert( listOwner.begin(), sw::make_unique<TrackedValue>( 100 ) );
        listOwner.insert( listOwner.begin() + 10, sw::make_unique<TrackedValue>( 200 ) );
        SW_EXPECT_EQUAL( 42, TrackedValue::s_liveCount );
        SW_EXPECT_EQUAL( 100, listOwner[0]->_value );
        SW_EXPECT_EQUAL( 0, listOwner[1]->_value );
        SW_EXPECT_EQUAL( 200, listOwner[10]->_value );
        SW_EXPECT_EQUAL( 39, listOwner.back()->_value );

        listOwner.erase( listOwner.begin() + 10 );
        listOwner.erase( listOwner.begin(), listOwner.begin() + 11 ); // 100, 0 .. 9
        SW_EXPECT_EQUAL( 30, TrackedValue::s_liveCount );
        SW_EXPECT_EQUAL( 10, listOwner.front()->_value );
        listOwner.erase( listOwner.end() - 1 );
        SW_EXPECT_EQUAL( 38, listOwner.back()->_value );
        listOwner.shrink_to_fit();
        SW_EXPECT_EQUAL( 10, listOwner.front()->_value );
        SW_EXPECT_EQUAL( 29, TrackedValue::s_liveCount );
    }
    SW_EXPECT_EQUAL( 0, TrackedValue::s_liveCount );
}

/**
 * @brief [VectorTest] 바이트로 옮겨도 된다고 올린 형식은 벡터가 키울 때 이동 생성자를 부르지 않고(바이트 복사 한 번), 올리지 않은 형식은 원소마다 부른다
 * @details 올린 형식의 이동 생성자가 불리면 판정이 키우기 길에 닿지 않는 것이고, 올리지 않은 형식이 불리지 않으면 자기 주소를 든 형식도 바이트로 옮겨진다.
 */
SW_TEST_CASE( VectorTest, GrowthCallsTheMoveConstructorOnlyForUnmarkedTypes )
{
    using Relocatable = sw::VectorTestMoveItem<true>;
    using Moved       = sw::VectorTestMoveItem<false>;
    static_assert( sw::is_bitwise_relocatable_v<Relocatable>, "특수화로 올린 형식" );
    static_assert( sw::is_bitwise_relocatable_v<Moved> == false, "사용자 소멸자가 있어 기본 판정은 거짓" );
    constexpr int32 kElementCount = 40;

    // 채운 뒤 `reserve` 로만 키워 센다. 꽉 찬 `emplace_back` 은 새 원소를 임시로 만들어 옮기므로(인자가 자기 원소일 수 있다) 그 이동이 섞인다.
    sw::vector<Moved> listMoved;
    for ( int32 index = 0; index < kElementCount; ++index )
    {
        listMoved.emplace_back( index );
    }
    Moved::s_moveCount = 0;
    listMoved.reserve( listMoved.capacity() * 2 );
    SW_EXPECT_EQUAL( kElementCount, Moved::s_moveCount ); // 원소마다 이동 생성 한 번
    SW_EXPECT_EQUAL( kElementCount - 1, listMoved.back()._value );

    sw::vector<Relocatable> listRelocatable;
    for ( int32 index = 0; index < kElementCount; ++index )
    {
        listRelocatable.emplace_back( index );
    }
    Relocatable::s_moveCount = 0;
    listRelocatable.reserve( listRelocatable.capacity() * 2 );
    SW_EXPECT_TRUE( Relocatable::s_moveCount == 0 || sw::kUsesStdContainers ); // std 저장은 이 판정을 모른다
    SW_REQUIRE_EQUAL( static_cast<size_t>( kElementCount ), listRelocatable.size() );
    SW_EXPECT_EQUAL( 0, listRelocatable.front()._value );
    SW_EXPECT_EQUAL( kElementCount - 1, listRelocatable.back()._value ); // 바이트로 옮긴 값이 그대로다
}

/**
 * @brief [VectorTest] 짧은 글(자기 버퍼)과 긴 글(힙)이 섞인 문자열 벡터 · 문자열 키 맵이 키우기 · 밀기에서 내용을 지킨다
 */
SW_TEST_CASE( VectorTest, StringsSurviveGrowthAndShifts )
{
    const sw::string                          longText( "engine/textures/a_name_long_enough_to_leave_the_inline_buffer.texture" );
    sw::vector<sw::string>                    listText;
    sw::unordered_map<sw::string, sw::string> mapText;
    for ( int32 index = 0; index < 50; ++index )
    {
        sw::string text( 1, static_cast<utf8>( 'a' + index % 26 ) );
        if ( index % 2 == 0 )
            text += longText;
        listText.push_back( text );
        sw::string key( text );
        key += static_cast<utf8>( '0' + index / 26 );
        mapText[key] = text;
    }
    listText.insert( listText.begin() + 3, 2, sw::string( "x" ) );
    listText.insert( listText.begin(), listText.begin() + 5, listText.begin() + 7 ); // 자기 범위
    SW_EXPECT_EQUAL( size_t( 54 ), listText.size() );
    SW_EXPECT_TRUE( listText[5] == "x" );
    SW_EXPECT_TRUE( listText[2].size() == 1 + longText.size() );
    listText.erase( listText.begin(), listText.begin() + 7 );
    SW_EXPECT_TRUE( listText[0] == "d" );
    SW_EXPECT_EQUAL( size_t( 50 ), mapText.size() );
    for ( const auto& keyValue : mapText )
    {
        SW_EXPECT_TRUE( keyValue.first.compare( 0, keyValue.second.size(), keyValue.second ) == 0 );
    }
}

SW_TEST_FILE_END()
