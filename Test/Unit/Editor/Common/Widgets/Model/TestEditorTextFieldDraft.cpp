#include "pch.h"

#include "Editor/Common/Widgets/Model/EditorTextFieldDraft.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorTextFieldDraft )

using namespace sw;
using namespace sw::editor;

/**
 * @brief [EditorTextFieldDraftTest] 위 칸 B 의 활성이 앞 칸 A 의 비활성보다 먼저 와도 A 의 비활성이 A 에 친 글을 받고, 그 뒤 B 는 제 초안을 계속 친다
 * @details 결함: 초안이 칸 하나만 들어 B 가 A 의 초안을 덮었고, A 의 비활성이 B 의 칸까지 비워 두 칸의 글이 모두 사라졌다(애니메이션 그래프 이름 칸 · 프로젝트 설정 수 칸).
 */
SW_TEST_CASE( EditorTextFieldDraftTest, LeavingFieldKeepsItsText )
{
    constexpr uint32     kUpper = 11;
    constexpr uint32     kLower = 22;
    EditorTextFieldDraft draft;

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

/** @brief [EditorTextFieldDraftTest] 버린 초안은 다음 그리기에 값을 보인다 — 페이지를 바꾸거나 칸을 뺀 뒤 앞 글이 다른 칸에 남지 않는다 */
SW_TEST_CASE( EditorTextFieldDraftTest, ResetShowsTheValue )
{
    EditorTextFieldDraft draft;
    string&              text = draft.prepare( 5, "1" );
    draft.onActivated( 5, text );
    draft.prepare( 5, "1" ) = "9";
    draft.reset();
    SW_EXPECT_EQUAL( draft.prepare( 5, "1" ), string( "1" ) );
}

/**
 * @brief [EditorTextFieldDraftTest] 값이 없는 "새 키" 칸은 Enter 없이 칸을 떠나도(비활성 프레임) 친 글을 읽을 수 있고, 비활성 뒤에는 빈 글을 보인다
 * @details 결함: 새 키 칸이 Enter 만 확정으로 봐 포커스를 잃으면 친 글이 버려졌다(`EditorWidgets::drawCommittedHintText` 가 비활성 프레임에 읽는다).
 */
SW_TEST_CASE( EditorTextFieldDraftTest, NewKeyFieldReadableOnDeactivation )
{
    EditorTextFieldDraft draft;
    string&              text = draft.prepare( 7, {} );
    draft.onActivated( 7, text );
    draft.prepare( 7, {} ) = "NewKey";

    SW_EXPECT_EQUAL( draft.prepare( 7, {} ), string( "NewKey" ) ); // 비활성 프레임: 위젯이 읽는 글
    draft.onDeactivated( 7 );
    SW_EXPECT_EQUAL( draft.prepare( 7, {} ), string() );
}

SW_TEST_FILE_END()
