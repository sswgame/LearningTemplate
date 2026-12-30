#include "pch.h"

#include "Engine/UI/Menu/MainMenuScreen.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Menu/OptionsMenuScreen.h"
#include "Engine/UI/Screen/UIGlobalCommandRegistrySubsystem.h"
#include "Engine/UI/Screen/UIScreenStack.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

namespace sw
{
    MainMenuScreen::MainMenuScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : UIScreen{ desc, std::move( root ) }
    {
    }

    MainMenuScreen::~MainMenuScreen() = default;

    void MainMenuScreen::openOptions()
    {
        UISubsystem* const pUI = getUISubsystem();
        if ( pUI == nullptr )
        {
            refuseCommand(); // 화면 스택 밖의 화면(미리보기)이다 — 화면 디스패치가 알린다
            return;
        }
        (void)OptionsMenuScreen::open( *pUI ); // 핸들은 쓰지 않는다. 열지 못하면 open 이 오류를 남긴다
    }

    void MainMenuScreen::quitGame()
    {
        UISubsystem* const pUI = getUISubsystem();
        if ( pUI == nullptr )
        {
            refuseCommand(); // 화면 스택 밖의 화면(미리보기)은 끝낼 게임이 없다
            return;
        }
        ConfirmDialogDesc desc{};
        // 키를 넘긴다 — 바인딩이 지금 문화권으로 푼다(원문은 engine.strings.xml).
        desc._title      = SW_LOCKEYREF( "UIMenu", "QuitTitle" );
        desc._message    = SW_LOCKEYREF( "UIMenu", "QuitMessage" );
        desc._acceptText = SW_LOCKEYREF( "UIMenu", "QuitAccept" );
        desc._cancelText = SW_LOCKEYREF( "UIMenu", "Cancel" );
        // 메뉴 포인터 대신 핸들을 쥔다 — 답을 받기 전에 씬이 바뀌어 메뉴가 닫혔으면 아무것도 하지 않는다.
        const UIScreenHandle menu = getHandle();
        (void)ConfirmDialogScreen::open( *pUI, desc, SW_DELEGATE_LAMBDA( ConfirmDialogScreen::ResultDelegate, [pUI, menu]( ConfirmDialogResult result )
        { onQuitConfirmed( *pUI, menu, result ); } ) );
    }

    void MainMenuScreen::onTick( float32 deltaSeconds )
    {
        UIScreen::onTick( deltaSeconds );
        if ( getUISubsystem() == nullptr )
            return;
        static const hashed_string s_quitName( UIGlobalCommandRegistrySubsystem::kQuitGame );
        engine::EngineScopeUtil::getSubsystem<UIGlobalCommandRegistrySubsystem>().updateCommandButtonVisibility( getTree(), s_quitName );
    }

    void MainMenuScreen::onQuitConfirmed( UISubsystem& ui, UIScreenHandle menu, ConfirmDialogResult result )
    {
        UIScreen* const pMenu = ui.getScreenStack().findOpenScreen( menu );
        if ( result != ConfirmDialogResult::Accepted || pMenu == nullptr )
            return;
        static const hashed_string s_quitName( UIGlobalCommandRegistrySubsystem::kQuitGame );
        Widget*                    pButton = pMenu->getTree().findWidgetByName( s_quitName );
        if ( pButton != nullptr )
            (void)engine::EngineScopeUtil::getSubsystem<UIGlobalCommandRegistrySubsystem>().tryExecute( s_quitName, *pButton ); // 표에 없으면 단추가 접혀 여기 오지 않는다
    }
} // namespace sw
