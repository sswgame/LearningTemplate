/**
 * @file MainMenuScreen.h
 * @brief 메인 메뉴입니다. 엔진 기본 문서 `engine/ui/screens/main_menu.ui.xml`(시작, 옵션, 끝내기)을 쓰며, 타이틀 씬에 둔 `TitleMenuComponent` 가 엽니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Memory/Memory.h"

#include "Engine/UI/Menu/ConfirmDialogScreen.h"
#include "Engine/UI/Screen/UIScreen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class MainMenuScreen
     * @brief 타이틀 화면의 첫 메뉴입니다(Lyra 의 Frontend 메인 메뉴, 언리얼 CommonUI 의 루트 활성화 위젯).
     * @details 게임 흐름의 일(시작 · 끝내기)은 이 화면이 하지 않고 전역 명령 표(`UIGlobalCommandRegistrySubsystem::kStartGame` · `kQuitGame`)로 넘긴다 — 게임 흐름(`GameSessionCommands`)과
     *          호스트(`UIPlatformBinding`)가 처리 함수를 건다. 끝내기는 되돌릴 수 없으므로 공통 확인 대화 상자(`ConfirmDialogScreen`)를 먼저 띄운다.
     *          `QuitGame` 단추는 표에 그 명령이 있을 때만 보인다(에디터 안에서는 없다 — 일시정지 메뉴와 같은 규칙). 뒤로 가기는 아무것도 하지 않는다(첫 화면이다).
     */
    REFLECT( Abstract )
    class SW_API MainMenuScreen : public UIScreen
    {
    public:
        REFLECT_BODY( Override );

        MainMenuScreen( const UIScreenDef& desc, unique_ptr<Widget> root );
        ~MainMenuScreen() override;

        // 문서의 단추가 내는 화면 명령이다(`UIScreen::runCommand`) — 명령을 더하면 여기 함수 하나를 더한다.
        // `StartGame` 처럼 여기 함수가 없는 명령은 화면 디스패치가 전역 명령 표에서 찾는다. 메뉴는 닫지 않는다: 새 씬이 서면 타이틀 씬의 컴포넌트가 닫는다.
        FUNCTION( Category = "Main Menu Command", Tooltip = "Open the options menu on top" )
        void openOptions();
        FUNCTION( Category = "Main Menu Command", Tooltip = "Ask for confirmation, then run the global QuitGame command" )
        void quitGame();
        /** @brief 첫 화면이라 닫지 않습니다(처리한 것으로 답한다). */
        bool onBack() override { return true; }
        /** @brief 전역 명령 표에 맞춰 `QuitGame` 단추를 보이거나 접습니다. */
        void onTick( float32 deltaSeconds ) override;

    private:
        /** @brief 끝내기 확인의 답입니다. 확인이고 메뉴 @p menu 가 아직 떠 있으면 전역 명령 `QuitGame` 을 부릅니다. */
        static void onQuitConfirmed( UISubsystem& ui, UIScreenHandle menu, ConfirmDialogResult result );
    };
} // namespace sw
