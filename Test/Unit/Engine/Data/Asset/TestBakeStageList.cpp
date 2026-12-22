// BakeStageListTest — 굽기 단계 목록이 단계를 부를 키와 판 섞기를 함께 맡는지(키는 목록 밖에서 만들 수 없고, 판을 올리면 그 단계를 쓰는 원본의 해시만 바뀐다).
#include "pch.h"

#include "Engine/Data/Asset/BakeStageList.h"

#include "Framework/TestCaseRegistration.h"

#include <type_traits>

SW_TEST_FILE_BEGIN( TestBakeStageList )

using namespace sw;

namespace
{
    /** @brief 판만 다른 가짜 굽기 단계 둘과 다른 단계 하나입니다(지역 클래스는 정적 멤버를 둘 수 없어 여기 둔다). */
    struct FakeStageA
    {
        static constexpr uint32 kBakeVersion = 1;
    };
    struct FakeStageANext
    {
        static constexpr uint32 kBakeVersion = 2;
    };
    struct FakeStageB
    {
        static constexpr uint32 kBakeVersion = 1;
    };

    // 키는 판 섞기 결과에서만 나온다. 음성 대조(컴파일되지 않는 꼴):
    //  - `BakeStageKey<FakeStageA> key;` · `BakeStageKey<FakeStageA>{}`: 생성자가 private 이다.
    //  - `BakeStageList<FakeStageA>{}` · `BakeStageList<FakeStageA>::makeKey<FakeStageA>()`: 목록 값은 `mixVersions` 만 만들고 `makeKey` 는 그 값의 멤버다.
    //  - `BakeStageList<FakeStageA>::mixVersions( 0, "a" ).makeKey<FakeStageB>()`: 목록에 없는 단계다(static_assert).
    //  - `BakeStageList<FakeStageA>::mixVersions( 0, "a", "b" )`: 규칙 글 수가 단계 수와 다르다(static_assert).
    //  - kBakeVersion 이 없거나 uint32 가 아닌 단계로 만든 목록(static_assert).
    static_assert( std::is_default_constructible<BakeStageKey<FakeStageA>>::value == false, "a bake stage key is made only by its BakeStageList" );
    static_assert( std::is_default_constructible<BakeStageList<FakeStageA>>::value == false, "a bake stage list value is made only by mixVersions" );
    static_assert( std::is_constructible<BakeStageList<FakeStageA>, uint64>::value == false, "a bake stage list value is made only by mixVersions" );
    static_assert( std::is_copy_constructible<BakeStageKey<FakeStageA>>::value == false, "a stage function takes its key by const reference and cannot keep it" );

    /** @brief 단계 A(판은 @p TStageA) · B 를 차례로 섞은 원본 해시입니다. 빈 규칙 글은 그 단계를 쓰지 않는 원본입니다. */
    template <typename TStageA>
    uint64 mixFakeStages( string_view ruleTextA, string_view ruleTextB )
    {
        return BakeStageList<TStageA, FakeStageB>::mixVersions( 42, ruleTextA, ruleTextB ).getHash();
    }
} // namespace

/**
 * @brief [BakeStageListTest] 굽기 단계의 판을 올리면 그 단계를 쓰는 원본의 해시만 바뀐다. 그 단계를 쓰지 않는 원본(다른 굽기만 쓰는 원본)의 해시는 그대로다
 */
SW_TEST_CASE( BakeStageListTest, VersionChangesOnlyItsStage )
{
    SW_EXPECT_NOT_EQUAL( mixFakeStages<FakeStageA>( "a", "b" ), mixFakeStages<FakeStageANext>( "a", "b" ) );
    SW_EXPECT_EQUAL( mixFakeStages<FakeStageA>( "", "b" ), mixFakeStages<FakeStageANext>( "", "b" ) );
    SW_EXPECT_EQUAL( uint64( 42 ), mixFakeStages<FakeStageA>( "", "" ) );
    // 규칙 글도 섞는다. 같은 판이라도 규칙이 바뀌면 다시 굽는다.
    SW_EXPECT_NOT_EQUAL( mixFakeStages<FakeStageA>( "a", "b" ), mixFakeStages<FakeStageA>( "a2", "b" ) );
}

/**
 * @brief [BakeStageListTest] 판이 같은 두 단계(A · B 모두 1)에서 같은 규칙 글이 어느 단계의 것인지가 해시를 가른다. 단계 번호를 섞지 않으면 둘이 같은 값이 된다
 */
SW_TEST_CASE( BakeStageListTest, SameVersionStagesKeepTheirSlot )
{
    SW_EXPECT_NOT_EQUAL( mixFakeStages<FakeStageA>( "x", "" ), mixFakeStages<FakeStageA>( "", "x" ) );
    SW_EXPECT_NOT_EQUAL( mixFakeStages<FakeStageA>( "ab", "c" ), mixFakeStages<FakeStageA>( "a", "bc" ) );
}

SW_TEST_FILE_END()
