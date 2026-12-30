// ComboBoxWidgetTest — 콤보 상자의 팝업 화면 핸들이 화면 스택과 맞는지 본다. 창 없는 입력 관리자 위의 UI 시스템이다(nogpu).
#include "pch.h"

#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/UI/Layout/CanvasPanel.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/UIReply.h"
#include "Engine/UI/Widget/ComboBoxWidget.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/UI/Screen/UIScreenStack.h"
#include "Unit/Engine/UI/UISubsystemTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"


SW_TEST_FILE_BEGIN( TestComboBoxWidget )

using namespace sw;

namespace
{
    /** @struct ComboBoxWidgetTestAccess @brief `ComboBoxWidget` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ComboBoxWidgetTestAccess
    {
        static constexpr const utf8* kGetPopupScreen = "getPopupScreen";

        static UIScreenHandle getPopupScreen( const ComboBoxWidget& self ) { return test::ReflectedMethod<UIScreenHandle()>::call( self, kGetPopupScreen ); }
    };
} // namespace

/** @brief [ComboBoxWidgetTest] 팝업을 항목 고르기 없이 닫으면(`UI.Back` · 밖 클릭) 핸들이 무효가 되고, 다시 누르면 새 팝업이 열린다 */
SW_TEST_CASE( ComboBoxWidgetTest, PopupClosedWithoutChoiceDropsHandle )
{
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    {
        UISubsystem uiSystem;
        SW_REQUIRE_TRUE( UISubsystemTestAccess::initialize( uiSystem, input, nullptr, AssetID{} ) );

        unique_ptr<CanvasPanel>    root   = make_unique<CanvasPanel>();
        ComboBoxWidget* const      pCombo = static_cast<ComboBoxWidget*>( root->addChild( make_unique<ComboBoxWidget>() ) );
        vector<string>             listChoice;
        listChoice.push_back( "Low" );
        listChoice.push_back( "High" );
        pCombo->setChoices( listChoice );
        SW_REQUIRE_TRUE( uiSystem.pushScreen( make_unique<UIScreen>( UIScreenDef{}, std::move( root ) ) ) != kInvalidUIScreenHandle );

        UIActionEvent accept{};
        accept._action = hashed_string( UIActionName::kAccept );
        (void)pCombo->onActionEvent( accept, UIRoutePhase::Bubble );
        const UIScreenHandle firstPopup = ComboBoxWidgetTestAccess::getPopupScreen( *pCombo );
        SW_REQUIRE_TRUE( firstPopup != kInvalidUIScreenHandle );

        UIScreen* const pPopup = uiSystem.getScreenStack().findScreen( firstPopup );
        SW_REQUIRE_NOT_NULL( pPopup );
        SW_EXPECT_TRUE( pPopup->onBack() );
        SW_EXPECT_TRUE( ComboBoxWidgetTestAccess::getPopupScreen( *pCombo ) == kInvalidUIScreenHandle );

        (void)pCombo->onActionEvent( accept, UIRoutePhase::Bubble );
        const UIScreenHandle secondPopup = ComboBoxWidgetTestAccess::getPopupScreen( *pCombo );
        SW_EXPECT_TRUE( secondPopup != kInvalidUIScreenHandle );
        SW_EXPECT_TRUE( secondPopup != firstPopup );
        UISubsystemTestAccess::shutdown( uiSystem );
    }
    InputSubsystemTestAccess::shutdown( input );
}

SW_TEST_FILE_END()
