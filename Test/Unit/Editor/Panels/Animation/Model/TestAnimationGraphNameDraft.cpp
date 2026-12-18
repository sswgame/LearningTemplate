#include "pch.h"

#include "Editor/Panels/Animation/Model/AnimationGraphNameDraft.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestAnimationGraphNameDraft )

using namespace sw;
using namespace sw::editor;

/**
 * @brief [AnimationGraphNameDraftTest] 위 칸 B 의 활성이 앞 칸 A 의 비활성보다 먼저 와도 A 의 비활성이 A 에 친 글을 받고, 그 뒤 B 는 제 초안을 계속 친다
 * @details 결함: 초안이 칸 하나만 들어 B 가 A 의 초안을 덮었고, A 의 비활성이 B 의 칸까지 비워 두 칸의 글이 모두 사라졌다.
 */
SW_TEST_CASE( AnimationGraphNameDraftTest, LeavingFieldKeepsItsText )
{
    constexpr uint32        kUpper = 11;
    constexpr uint32        kLower = 22;
    AnimationGraphNameDraft draft;

    string& lowerText = draft.prepare( kLower, "Idle" );
    draft.onActivated( kLower, lowerText );
    draft.prepare( kLower, "Idle" ) = "Run";

    // 같은 프레임: 위 칸이 먼저 그려져 활성이 되고, 아래 칸이 뒤에 그려져 비활성을 받는다.
    string& upperText = draft.prepare( kUpper, "Walk" );
    SW_EXPECT_EQUAL( upperText, string( "Walk" ) );
    draft.onActivated( kUpper, upperText );
    SW_EXPECT_EQUAL( draft.prepare( kLower, "Idle" ), string( "Run" ) );
    draft.onDeactivated( kLower );

    draft.prepare( kUpper, "Walk" ) = "Sprint";
    SW_EXPECT_EQUAL( draft.prepare( kUpper, "Walk" ), string( "Sprint" ) );
    SW_EXPECT_EQUAL( draft.prepare( kLower, "Run" ), string( "Run" ) ); // 떠난 칸은 다시 값을 본다
    draft.onDeactivated( kUpper );
    SW_EXPECT_EQUAL( draft.prepare( kUpper, "Sprint" ), string( "Sprint" ) );
}

SW_TEST_FILE_END()
