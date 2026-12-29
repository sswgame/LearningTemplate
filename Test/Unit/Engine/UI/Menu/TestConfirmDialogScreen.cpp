// ConfirmDialogTest — 공통 확인 대화 상자의 답 규칙: 단추 · 뒤로 가기의 답, 답은 한 번뿐(중복 누름), 화면 스택 밖에서도 닫기 표시(nogpu).
#include "pch.h"

#include "Engine/UI/Layout/CanvasPanel.h"
#include "Engine/UI/Menu/ConfirmDialogScreen.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/UI/Screen/UIScreenTestAccess.h"
#include "Unit/Engine/UI/WidgetTree/UITestLeaf.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestConfirmDialogScreen )

using namespace sw;

namespace
{
    /** @struct ConfirmDialogScreenTestAccess @brief `ConfirmDialogScreen` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ConfirmDialogScreenTestAccess
    {
        static constexpr const utf8* kPresent = "present";

        static void present( ConfirmDialogScreen& self, const ConfirmDialogDesc& desc, const ConfirmDialogScreen::ResultDelegate& onResult ) { test::ReflectedMethod<void( const ConfirmDialogDesc&, const ConfirmDialogScreen::ResultDelegate& )>::call( self, kPresent, desc, onResult ); }
    };

    /** @struct ModalDialogScreenTestAccess @brief `ModalDialogScreen` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ModalDialogScreenTestAccess
    {
        static constexpr const utf8* kHasFinished = "hasFinished";

        static bool hasFinished( const ModalDialogScreen& self ) { return test::ReflectedMethod<bool()>::call( self, kHasFinished ); }
    };

    /** @brief 받은 답을 셉니다. */
    struct ConfirmDialogTestState
    {
        int32               _count{ 0 };
        ConfirmDialogResult _last{ ConfirmDialogResult::Cancelled };
        const Widget*       _pSource{ nullptr }; ///< 답을 받는 동안의 `UIScreen::getCommandSource`
    };

    /** @brief 시스템에 붙이지 않은 대화 상자 하나와 단추 자리 잎 하나입니다. */
    struct ConfirmDialogFixture
    {
        ConfirmDialogTestState  _testState;
        ConfirmDialogScreen _screen;
        Widget*             _pButton;

        ConfirmDialogFixture()
            : _testState{}
            , _screen{ UIScreenDef{}, make_unique<CanvasPanel>() }
            , _pButton{ nullptr }
        {
            _pButton                   = &UITestUtil::addLeaf( *TypeCastUtil::castTo<PanelWidget>( _screen.getTree().getRoot() ), float2{ 10.0f, 10.0f } );
            ConfirmDialogTestState*  pTestState  = &_testState;
            ConfirmDialogScreen* pScreen = &_screen;
            ConfirmDialogDesc    desc{};
            desc._title      = "Title";
            desc._message    = "Message";
            desc._acceptText = "Yes";
            desc._cancelText = "No";
            ConfirmDialogScreenTestAccess::present( _screen, desc, SW_DELEGATE_LAMBDA( ConfirmDialogScreen::ResultDelegate, [pTestState, pScreen]( ConfirmDialogResult result )
            {
                ++pTestState->_count;
                pTestState->_last    = result;
                pTestState->_pSource = UIScreenTestAccess::getCommandSource( *pScreen );
            } ) );
        }
    };
} // namespace

/** @brief [ConfirmDialogTest] Accept 는 확인, Cancel 은 취소로 답하고 창을 닫는다 */
SW_TEST_CASE( ConfirmDialogTest, ButtonsAnswerAndClose )
{
    ConfirmDialogFixture accept;
    SW_EXPECT_TRUE( accept._screen.onCommand( hashed_string( ConfirmDialogScreen::kAcceptCommand ), *accept._pButton ) );
    SW_EXPECT_EQUAL( 1, accept._testState._count );
    SW_EXPECT_TRUE( accept._testState._last == ConfirmDialogResult::Accepted );
    SW_EXPECT_TRUE( accept._screen.isClosing() );
    SW_EXPECT_TRUE( ModalDialogScreenTestAccess::hasFinished( accept._screen ) );
    // 명령 함수(`accept`)가 도는 동안만 누른 단추가 보인다.
    SW_EXPECT_TRUE( accept._testState._pSource == accept._pButton );
    SW_EXPECT_NULL( UIScreenTestAccess::getCommandSource( accept._screen ) );
    SW_EXPECT_FALSE( accept._screen.onCommand( hashed_string( "NoSuchCommand" ), *accept._pButton ) );

    ConfirmDialogFixture cancel;
    SW_EXPECT_TRUE( cancel._screen.onCommand( hashed_string( ConfirmDialogScreen::kCancelCommand ), *cancel._pButton ) );
    SW_EXPECT_EQUAL( 1, cancel._testState._count );
    SW_EXPECT_TRUE( cancel._testState._last == ConfirmDialogResult::Cancelled );
}

/** @brief [ConfirmDialogTest] 뒤로 가기는 취소다 */
SW_TEST_CASE( ConfirmDialogTest, BackCancels )
{
    ConfirmDialogFixture fixture;
    SW_EXPECT_TRUE( fixture._screen.onBack() );
    SW_EXPECT_EQUAL( 1, fixture._testState._count );
    SW_EXPECT_TRUE( fixture._testState._last == ConfirmDialogResult::Cancelled );
    SW_EXPECT_NULL( fixture._testState._pSource ); // 뒤로 가기는 명령이 아니라 낸 위젯이 없다
}

/** @brief [ConfirmDialogTest] 답은 한 번뿐이다 — 닫기 애니메이션 중 다시 누른 확인 · 뒤로 가기는 버린다(구매 확인의 중복 누름) */
SW_TEST_CASE( ConfirmDialogTest, AnswersOnlyOnce )
{
    ConfirmDialogFixture fixture;
    SW_EXPECT_TRUE( fixture._screen.onCommand( hashed_string( ConfirmDialogScreen::kAcceptCommand ), *fixture._pButton ) );
    SW_EXPECT_TRUE( fixture._screen.onCommand( hashed_string( ConfirmDialogScreen::kAcceptCommand ), *fixture._pButton ) );
    SW_EXPECT_TRUE( fixture._screen.onCommand( hashed_string( ConfirmDialogScreen::kCancelCommand ), *fixture._pButton ) );
    SW_EXPECT_TRUE( fixture._screen.onBack() );
    SW_EXPECT_EQUAL( 1, fixture._testState._count );
    SW_EXPECT_TRUE( fixture._testState._last == ConfirmDialogResult::Accepted );
}

SW_TEST_FILE_END()
