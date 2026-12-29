// EditorStatusViewModelTest — 하는 일이 없으면 상태줄 항목은 값을 채우지 않고 false 이고, 취소는 할 일이 없다. 알림 글은 글자 경계에서 자른다(nogpu).
#include "pch.h"

#include "Editor/Shell/GUI/Status/Model/EditorStatusViewModel.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEditorStatusViewModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorStatusViewModelTestAccess @brief `EditorStatusViewModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorStatusViewModelTestAccess
    {
        static constexpr const utf8* kClipToastError = "clipToastError";

        static string_view clipToastError( string_view errorMessage ) { return test::ReflectedMethod<string_view( string_view )>::callStatic<EditorStatusViewModel>( kClipToastError, errorMessage ); }
    };
} // namespace

/** @brief [EditorStatusViewModelTest] 굽기가 돌지 않으면 진행 값은 부른 쪽의 것 그대로다 */
SW_TEST_CASE( EditorStatusViewModelTest, IdleBakesReportNothing )
{
    EditorStatusViewModel::ProbeBakeStatus status;
    status._done  = 3;
    status._total = 7;
    SW_EXPECT_FALSE( EditorStatusViewModel::gatherProbeBake( EditorProbeBakeType::Light, status ) );
    SW_EXPECT_FALSE( EditorStatusViewModel::gatherProbeBake( EditorProbeBakeType::Reflection, status ) );
    SW_EXPECT_EQUAL( 3u, status._done );
    SW_EXPECT_EQUAL( 7u, status._total );
    EditorStatusViewModel::cancelProbeBake( EditorProbeBakeType::Light ); // 돌고 있지 않으면 아무것도 하지 않는다
    EditorStatusViewModel::cancelProbeBake( EditorProbeBakeType::Reflection );
    SW_EXPECT_FALSE( EditorStatusViewModel::gatherProbeBake( EditorProbeBakeType::Light, status ) );
}

/**
 * @brief [EditorStatusViewModelTest] 긴 컴파일러 글은 상한 안의 글자 경계에서 잘린다 — 바이트에서 바로 자르면 한글 마지막 글자가 깨진 바이트로 남았다
 */
SW_TEST_CASE( EditorStatusViewModelTest, ToastErrorIsClippedOnACharacterBoundary )
{
    string message = "a"; // 한 바이트로 밀어 3 바이트 글자가 상한에 걸치게 한다
    while ( message.size() <= EditorStatusViewModel::kMaxToastErrorBytes )
    {
        message += "\xEA\xB0\x80"; // U+AC00 '가'
    }
    const string_view clipped = EditorStatusViewModelTestAccess::clipToastError( message );
    SW_EXPECT_TRUE( clipped.size() <= EditorStatusViewModel::kMaxToastErrorBytes );
    SW_EXPECT_TRUE( clipped.size() + 3 > EditorStatusViewModel::kMaxToastErrorBytes ); // 한 글자보다 더 버리지 않는다
    SW_EXPECT_EQUAL( size_t{ 1 }, clipped.size() % 3 ); // 'a' 뒤로 온전한 3 바이트 글자만 남는다

    const string_view shortMessage = "error X3000";
    SW_EXPECT_TRUE( EditorStatusViewModelTestAccess::clipToastError( shortMessage ) == shortMessage );
}

SW_TEST_FILE_END()
