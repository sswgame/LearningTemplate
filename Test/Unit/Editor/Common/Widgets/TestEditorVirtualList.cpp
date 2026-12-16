// EditorVirtualListTest — 키로 고른 줄을 따라가는 스크롤은 고른 줄이 바뀐 프레임에만 돈다(ImGui 없음).
#include "pch.h"

#include "Editor/Common/Widgets/EditorVirtualList.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorVirtualList )

using namespace sw;
using namespace sw::editor;

/**
 * @brief [EditorVirtualListTest] 같은 줄을 고른 채인 프레임은 스크롤하지 않고, 고른 줄이 바뀌거나 목록을 다시 열면 한 번 스크롤한다
 * @details 고른 줄에서 프레임마다 스크롤하면 휠로 옮긴 Quick Open 결과 목록이 다음 프레임에 고른 줄로 되돌아갔다.
 */
SW_TEST_CASE( EditorVirtualListTest, ScrollFollowsOnlyAChangedSelection )
{
    EditorListScrollFollow follow{};
    SW_EXPECT_TRUE( follow.takeScrollTo( 0 ) );  // 연 첫 프레임은 고른 줄을 보인다
    SW_EXPECT_FALSE( follow.takeScrollTo( 0 ) ); // 그 뒤 프레임은 사용자가 옮긴 스크롤을 둔다
    SW_EXPECT_FALSE( follow.takeScrollTo( 0 ) );
    SW_EXPECT_TRUE( follow.takeScrollTo( 3 ) ); // 아래 화살표로 옮겼다
    SW_EXPECT_FALSE( follow.takeScrollTo( 3 ) );
    follow.reset();
    SW_EXPECT_TRUE( follow.takeScrollTo( 3 ) );
}

SW_TEST_FILE_END()
