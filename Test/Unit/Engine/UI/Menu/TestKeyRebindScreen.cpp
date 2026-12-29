// KeyRebindScreenTest — 키 바인딩 창이 찾는 위젯이 문서에 빠지면 오류로 막는다(nogpu).
#include "pch.h"

#include "Engine/UI/Layout/CanvasPanel.h"
#include "Engine/UI/Menu/ConfirmDialogScreen.h"
#include "Engine/UI/Menu/KeyRebindScreen.h"
#include "Engine/UI/Widget/TextWidget.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestKeyRebindScreen )

using namespace sw;

namespace
{
    /** @struct KeyRebindScreenTestAccess @brief `KeyRebindScreen` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct KeyRebindScreenTestAccess
    {
        static constexpr const utf8* kValidateWidgets = "validateWidgets";

        static bool validateWidgets( const KeyRebindScreen& self ) { return test::ReflectedMethod<bool()>::call( self, kValidateWidgets ); }
    };

    struct KeyRebindScreenTestUtil
    {
        /** @brief 창이 찾는 위젯 가운데 @p skipped 만 뺀 문서를 만듭니다. */
        static unique_ptr<Widget> makeRoot( string_view skipped )
        {
            unique_ptr<CanvasPanel> root = make_unique<CanvasPanel>();
            for ( const string_view name : { string_view( KeyRebindScreen::kPromptName ), string_view( KeyRebindScreen::kConflictRowName ), string_view( KeyRebindScreen::kConflictTargetName ),
                                             string_view( KeyRebindScreen::kConflictButtonsName ), string_view( KeyRebindScreen::kSwapCommand ), string_view( ConfirmDialogScreen::kCancelCommand ) } )
            {
                if ( name == skipped )
                    continue;
                unique_ptr<TextWidget> widget = make_unique<TextWidget>();
                widget->setName( hashed_string( name ) );
                (void)root->addChild( std::move( widget ) );
            }
            return root;
        }
    };
} // namespace

/** @brief [KeyRebindScreenTest] 창이 찾는 위젯이 모두 있으면 받는다 */
SW_TEST_CASE( KeyRebindScreenTest, CompleteDocumentIsAccepted )
{
    const KeyRebindScreen screen{ UIScreenDef{}, KeyRebindScreenTestUtil::makeRoot( {} ) };
    SW_EXPECT_TRUE( KeyRebindScreenTestAccess::validateWidgets( screen ) );
}

/** @brief [KeyRebindScreenTest] 겹침 안내 줄이 없는 문서는 조용히 건너뛰지 않고 오류로 거절한다 */
SW_TEST_CASE( KeyRebindScreenTest, MissingConflictRowIsAnError )
{
    SW_EXPECT_LOG( "KeyRebindScreen.DocumentWidgetMissing" );
    const KeyRebindScreen screen{ UIScreenDef{}, KeyRebindScreenTestUtil::makeRoot( KeyRebindScreen::kConflictRowName ) };
    SW_EXPECT_FALSE( KeyRebindScreenTestAccess::validateWidgets( screen ) );
}

SW_TEST_FILE_END()
