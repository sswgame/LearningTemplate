/**
 * @file PauseMenuScreen.h
 * @brief 일시정지 메뉴입니다. 팩 설정 `_uiPauseMenu` 의 문서(엔진 판 `engine/ui/screens/pause.ui.xml` — 계속, 옵션)를 쓰며, 화면이 없을 때 `UI.Pause`(Esc, 패드 Start)가 엽니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Memory/Memory.h"

#include "Engine/UI/Screen/UIScreen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class PauseMenuScreen
     * @brief 명령 `Resume`(닫기)과 `OpenOptions`(옵션 메뉴를 위에 연다)를 받는 일시정지 화면입니다(Lyra 의 Escape 메뉴에 해당).
     * @details 여는 경로는 `UISubsystem` 하나뿐이다. 팩 설정(`PackEngineSettings`)이 `_uiPauseMenu` 를 적으면 화면이 없을 때 UI 맵의 `UI.Pause` 가 연다(그 입력은 UI 가 소비하므로 게임이
     *          보지 못한다). 게임 정지는 문서의 `_bPausesGame` 으로 정한다.
     *          미니게임 나가기 · 타이틀로 · 끝내기. 게임 흐름의 일이라 이 화면은 처리하지 않고 전역 명령 표(`UIGlobalCommandRegistrySubsystem`)로 넘긴다. 문서의 `LeaveMinigame` · `ReturnToTitle` · `QuitGame` 버튼은
     *          기본이 접힘이고, 표에 같은 이름의 명령이 등록돼 있는 동안만 보인다(`onTick` 이 맞춘다). 에디터 안에서는 호스트가 `QuitGame` 을 등록하지 않아 끝내기가 없다.
     */
    REFLECT( Abstract )
    class SW_API PauseMenuScreen : public UIScreen
    {
    public:
        REFLECT_BODY( Override );

        PauseMenuScreen( const UIScreenDef& desc, unique_ptr<Widget> root );
        ~PauseMenuScreen() override;

        // 문서의 단추가 내는 화면 명령이다(`UIScreen::runCommand`) — 명령을 더하면 여기 함수 하나를 더한다.
        FUNCTION( Category = "Pause Menu Command", Tooltip = "Close the pause menu" )
        void resume();
        FUNCTION( Category = "Pause Menu Command", Tooltip = "Open the options menu on top" )
        void openOptions();
        /** @brief 세션을 떠나는 전역 명령(`PauseMenuScreenInternal::getSessionCommands` 한 목록)은 메뉴를 닫고 전역 명령 표에 넘깁니다. 그 밖은 기반(명령 함수)으로 넘깁니다. */
        bool onCommand( const hashed_string& command, Widget& source ) override;
        /** @brief 전역 명령 표에 등록된 명령에 맞춰 `LeaveMinigame` · `ReturnToTitle` · `QuitGame` 버튼을 보이거나 접습니다. */
        void onTick( float32 deltaSeconds ) override;
    };
} // namespace sw
