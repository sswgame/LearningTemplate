// PagedArray — 청크는 처음 닿을 때 생기고, 범위 밖 거절, 청크를 더 붙여도 주소 유지, 만든 청크만 돌기, 놓을 때 원소 소멸. 끝에 붙이는 줄(`PagedArraySequence`)도 주소를 지킨다.
#include "pch.h"

#include "Core/Container/PagedArray.h"
#include "Core/Container/vector.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestPagedArray )

using namespace sw;

namespace
{
    /** @brief 만든 · 부순 횟수를 세는 원소입니다. */
    struct PagedArrayCountedElement
    {
        static inline int32 s_constructCount = 0;
        static inline int32 s_destructCount  = 0;

        uint64 _value{ 0 };

        PagedArrayCountedElement() { ++s_constructCount; }
        ~PagedArrayCountedElement() { ++s_destructCount; }
    };

    /** @brief 옮길 수도 기본 생성할 수도 없는 원소입니다(잠금을 품은 엔드포인트 자리). */
    struct PagedArrayPinnedElement
    {
        int32 _value;

        explicit PagedArrayPinnedElement( int32 value )
            : _value{ value }
        {
        }
        PagedArrayPinnedElement( const PagedArrayPinnedElement& )            = delete;
        PagedArrayPinnedElement& operator=( const PagedArrayPinnedElement& ) = delete;
    };
} // namespace

/**
 * @brief [PagedArrayTest] 청크는 처음 닿을 때 생기고, 그 전에는 `find` 가 nullptr 을 돌려줍니다.
 */
SW_TEST_CASE( PagedArrayTest, FindIsNullUntilEnsured )
{
    PagedArray<uint64, PagedArrayIndexed<16, 4>> pages;
    SW_EXPECT_EQUAL( 64ull, ( PagedArray<uint64, PagedArrayIndexed<16, 4>>::kCapacity ) );
    SW_EXPECT_TRUE( pages.find( 0 ) == nullptr );
    SW_EXPECT_TRUE( pages.find( 63 ) == nullptr );

    uint64* pValue = pages.getOrCreate( 20 );
    SW_REQUIRE_TRUE( pValue != nullptr );
    SW_EXPECT_EQUAL( 0ull, *pValue ); // 새 청크는 값 초기화된다
    *pValue = 7;

    // 같은 청크(16..31)의 다른 칸은 이제 보이고, 다른 청크는 여전히 없다.
    SW_EXPECT_TRUE( pages.find( 16 ) != nullptr );
    SW_EXPECT_TRUE( pages.find( 31 ) != nullptr );
    SW_EXPECT_TRUE( pages.find( 15 ) == nullptr );
    SW_EXPECT_TRUE( pages.find( 32 ) == nullptr );
    SW_EXPECT_EQUAL( 7ull, *pages.find( 20 ) );
}

/**
 * @brief [PagedArrayTest] 범위 밖 인덱스는 `find` · `getOrCreate` 모두 nullptr 입니다.
 */
SW_TEST_CASE( PagedArrayTest, OutOfRangeIsRejected )
{
    using SmallPages = PagedArray<uint32, PagedArrayIndexed<8, 2>>;
    SmallPages pages;
    SW_EXPECT_TRUE( SmallPages::isInRange( 15 ) );
    SW_EXPECT_FALSE( SmallPages::isInRange( 16 ) );
    SW_EXPECT_TRUE( pages.getOrCreate( 16 ) == nullptr );
    SW_EXPECT_TRUE( pages.find( 16 ) == nullptr );
    SW_EXPECT_TRUE( pages.getOrCreate( 15 ) != nullptr );
}

/**
 * @brief [PagedArrayTest] 청크를 더 붙여도 이미 돌려준 원소의 주소는 그대로입니다(이 컨테이너가 있는 이유).
 */
SW_TEST_CASE( PagedArrayTest, AddressesSurviveGrowth )
{
    PagedArray<uint32, PagedArrayIndexed<4, 64>> pages;
    vector<uint32*>                              listAddress;
    for ( uint32 index = 0; index < 256; ++index )
    {
        uint32* pValue = pages.getOrCreate( index );
        SW_REQUIRE_TRUE( pValue != nullptr );
        *pValue = index * 3;
        listAddress.push_back( pValue );
    }
    for ( uint32 index = 0; index < 256; ++index )
    {
        SW_EXPECT_TRUE( pages.find( index ) == listAddress[index] );
        SW_EXPECT_EQUAL( index * 3, *listAddress[index] );
    }
}

/**
 * @brief [PagedArrayTest] `forEachElement` 는 만들어진 청크만 돌고, `releaseChunks` 뒤에는 아무것도 없습니다.
 */
SW_TEST_CASE( PagedArrayTest, ForEachVisitsAllocatedChunksOnly )
{
    PagedArray<uint32, PagedArrayIndexed<8, 8>> pages;
    *pages.getOrCreate( 3 )  = 1;
    *pages.getOrCreate( 42 ) = 1;

    uint32 visitCount = 0;
    uint32 sum        = 0;
    pages.forEachElement( [&visitCount, &sum]( uint32& value )
    {
        ++visitCount;
        sum += value;
    } );
    SW_EXPECT_EQUAL( 16u, visitCount ); // 청크 둘(0..7, 40..47) × 8 칸
    SW_EXPECT_EQUAL( 2u, sum );

    pages.releaseChunks();
    SW_EXPECT_TRUE( pages.find( 3 ) == nullptr );
    SW_EXPECT_TRUE( pages.find( 42 ) == nullptr );
    visitCount = 0;
    pages.forEachElement( [&visitCount]( uint32& )
    { ++visitCount; } );
    SW_EXPECT_EQUAL( 0u, visitCount );
}

/**
 * @brief [PagedArrayTest] 청크의 원소는 만들 때 하나씩 생성되고 `releaseChunks` 에서 하나씩 소멸합니다.
 */
SW_TEST_CASE( PagedArrayTest, ReleaseDestroysEveryElementOfEveryChunk )
{
    PagedArrayCountedElement::s_constructCount = 0;
    PagedArrayCountedElement::s_destructCount  = 0;
    {
        PagedArray<PagedArrayCountedElement, PagedArrayIndexed<8, 4>> pages;
        SW_REQUIRE_TRUE( pages.getOrCreate( 3 ) != nullptr );
        SW_REQUIRE_TRUE( pages.getOrCreate( 17 ) != nullptr );
        SW_EXPECT_EQUAL( 16, PagedArrayCountedElement::s_constructCount );
        SW_EXPECT_EQUAL( 0, PagedArrayCountedElement::s_destructCount );
        pages.releaseChunks();
        SW_EXPECT_EQUAL( 16, PagedArrayCountedElement::s_destructCount );
        SW_EXPECT_TRUE( pages.find( 3 ) == nullptr );
    }
    SW_EXPECT_EQUAL( 16, PagedArrayCountedElement::s_destructCount );
}

/**
 * @brief [PagedArrayTest] 끝에 붙이는 줄은 청크를 여럿 넘겨 붙여도, 줄을 옮겨도 원소 주소가 그대로고, 옮길 수 없는 원소를 제자리 생성한다.
 * @details 변이: `emplace_back` 이 원소를 연속 버퍼로 옮기면(vector 처럼) 주소 단언이, 이동 생성이 청크를 넘기지 않고 원소를 옮기면 옮긴 뒤 주소 단언이 진다.
 */
SW_TEST_CASE( PagedArrayTest, SequenceKeepsAddressesAcrossGrowthAndMove )
{
    using PinnedList                       = PagedArray<PagedArrayPinnedElement, PagedArraySequence>;
    const int32                      count = static_cast<int32>( PinnedList::kElementPerChunk * 3 + 1 );
    PinnedList                       listPinned;
    vector<PagedArrayPinnedElement*> listAddress;
    for ( int32 index = 0; index < count; ++index )
    {
        listAddress.push_back( &listPinned.emplace_back( index ) );
    }
    SW_EXPECT_EQUAL( static_cast<size_t>( count ), listPinned.size() );

    PinnedList listMoved( std::move( listPinned ) );
    SW_EXPECT_TRUE( listPinned.empty() );
    int32 visited = 0;
    for ( PagedArrayPinnedElement& element : listMoved )
    {
        SW_EXPECT_TRUE( &element == listAddress[static_cast<size_t>( visited )] );
        SW_EXPECT_EQUAL( visited, element._value );
        ++visited;
    }
    SW_EXPECT_EQUAL( count, visited );

    listMoved.pop_back();
    SW_EXPECT_EQUAL( count - 2, listMoved.back()._value );
    listMoved.clear();
    SW_EXPECT_TRUE( listMoved.empty() );
    SW_EXPECT_EQUAL( 5, listMoved.emplace_back( 5 )._value );
}

SW_TEST_FILE_END()
