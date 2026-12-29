/**
 * @file TestListSelection.cpp
 * @brief 목록 번호 선택(`ListSelection`)의 선택 모드 · 목록이 줄 때 번호 맞추기를 봅니다.
 */
#include "pch.h"

#include "Editor/Base/Workspace/Selection/ListSelection.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestListSelection )
using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct ListSelectionTestAccess @brief `ListSelection` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ListSelectionTestAccess
    {
        static constexpr const utf8* kAnchorField = "_anchor";

        static int32 getAnchor( const ListSelection& self ) { return test::ReflectedFieldRead::read<int32>( self, kAnchorField ); }
    };
} // namespace

/**
 * @brief [ListSelectionTest] Shift 는 기준부터 구간, Ctrl 은 낱개 넣고 빼기, Ctrl+Shift 는 구간을 더한다(윈도 탐색기 · 언리얼 목록과 같다)
 */
SW_TEST_CASE( ListSelectionTest, ModesCombineRangeAndSingles )
{
    using sw::SelectionMode;
    sw::editor::ListSelection selection;
    SW_EXPECT_FALSE( selection.isSet() );
    SW_EXPECT_EQUAL( -1, selection.get() );

    selection.select( 2 );
    selection.select( 5, SelectionMode::Extend );
    SW_EXPECT_EQUAL( 4u, selection.getCount() );
    SW_EXPECT_EQUAL( 2, ListSelectionTestAccess::getAnchor( selection ) );
    SW_EXPECT_EQUAL( 5, selection.get() );

    selection.select( 3, SelectionMode::Toggle );
    SW_EXPECT_FALSE( selection.isSelected( 3 ) );
    SW_EXPECT_EQUAL( 3u, selection.getCount() );

    selection.select( 8, SelectionMode::Add );
    selection.select( 10, SelectionMode::ExtendAdd );
    SW_EXPECT_TRUE( selection.isSelected( 2 ) );
    SW_EXPECT_TRUE( selection.isSelected( 9 ) );
    SW_EXPECT_FALSE( selection.isSelected( 7 ) );
    SW_EXPECT_EQUAL( 6u, selection.getCount() ); // 2 4 5 8 9 10
    SW_EXPECT_EQUAL( 2, selection.getFirst() );
    SW_EXPECT_EQUAL( 10, selection.getLast() );

    selection.select( 6 ); // Replace 는 하나만 남긴다
    SW_EXPECT_EQUAL( 1u, selection.getCount() );
    selection.extendTo( 4 ); // 끌기
    SW_EXPECT_EQUAL( 3u, selection.getCount() );
    selection.select( -1 );
    SW_EXPECT_FALSE( selection.isSet() );
}

/**
 * @brief [ListSelectionTest] 목록이 줄면 번호를 맞춘다 — 지운 항목은 빠지고 뒤 번호는 당겨지며, 지우기 버튼은 같은 자리(끝이면 하나 앞)를 고른다
 */
SW_TEST_CASE( ListSelectionTest, FollowsListChanges )
{
    using sw::SelectionMode;
    sw::editor::ListSelection selection;
    selection.select( 3 );
    selection.onItemRemoved( 1 );
    SW_EXPECT_EQUAL( 2, selection.get() );
    selection.onItemRemoved( 2 );
    SW_EXPECT_FALSE( selection.isSet() );

    selection.select( 1 );
    selection.select( 4, SelectionMode::Add );
    selection.onItemRemoved( 4 );
    SW_EXPECT_EQUAL( 1, selection.get() );
    SW_EXPECT_EQUAL( 1u, selection.getCount() );

    selection.select( 7 );
    selection.clamp( 5 );
    SW_EXPECT_EQUAL( 4, selection.get() );
    selection.clamp( 0 );
    SW_EXPECT_FALSE( selection.isSet() );

    sw::vector<int> list{ 10, 20, 30 };
    selection.select( 2 );
    SW_EXPECT_TRUE( selection.removeActiveFrom( list ) );
    SW_EXPECT_EQUAL( size_t{ 2 }, list.size() );
    SW_EXPECT_EQUAL( 1, selection.get() );
    selection.select( 0 );
    SW_EXPECT_TRUE( selection.removeActiveFrom( list ) );
    SW_EXPECT_EQUAL( 20, list[0] );
    SW_EXPECT_EQUAL( 0, selection.get() );
    selection.select( 5 );
    SW_EXPECT_FALSE( selection.removeActiveFrom( list ) );
}

SW_TEST_FILE_END()
