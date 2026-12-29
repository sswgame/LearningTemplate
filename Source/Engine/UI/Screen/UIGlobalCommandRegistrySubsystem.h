/**
 * @file UIGlobalCommandRegistrySubsystem.h
 * @brief 화면이 처리하지 않은 UI 명령(`_command`)을 받는 전역 명령 표입니다. 게임 흐름의 일(타이틀로 가기, 끝내기)을 엔진 화면이 모른 채 이어 줍니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/UI/Screen/UIScreenDef.h"

namespace sw
{
    class Subscription;
    class Widget;
    class WidgetTree;

    /**
     * @class UIGlobalCommandRegistrySubsystem
     * @brief 이름 → 처리 함수 표입니다(엔진 범위 서브시스템 `UIGlobalCommands`). 화면이 `onCommand` 로 처리하지 않은 명령이 마지막으로 여기에 닿습니다.
     * @details 언리얼 CommonUI 의 입력 액션 바인딩이 위젯 밖의 핸들러를 부르는 것, 유니티 UI Toolkit 의 명령 이벤트가 패널 밖으로 올라가는 것에 해당한다.
     *          엔진 일시정지 메뉴(`PauseMenuScreen`)의 `OpenGameRules` · `LeaveMinigame` · `ReturnToTitle` · `QuitGame` 버튼은 이 표에 그 이름이 등록됐을 때만 보인다 —
     *          게임 흐름(`GameInstance`)이나 호스트(`Engine`)가 자기 처리 함수를 등록한다. 등록은 구독이라 등록한 쪽이 사라질 때 풀린다.
     *          게임 스레드에서만 쓴다.
     */
    class SW_API UIGlobalCommandRegistrySubsystem final : public Subsystem
    {
    public:
        static constexpr utf8 kReturnToTitle[] = "ReturnToTitle"; ///< 일시정지 메뉴의 "타이틀로" 명령입니다.
        static constexpr utf8 kLeaveMinigame[] = "LeaveMinigame"; ///< 일시정지 메뉴의 "미니게임 나가기" 명령입니다(미니게임이 켜진 동안만 걸린다).
        static constexpr utf8 kQuitGame[]      = "QuitGame";      ///< 일시정지 메뉴 · 메인 메뉴의 "끝내기" 명령입니다.
        static constexpr utf8 kStartGame[]     = "StartGame";     ///< 메인 메뉴의 "시작" 명령입니다(타이틀 다음 씬을 연다 — `GameSceneSubsystem::requestEntranceScene`).
        static constexpr utf8 kOpenGameRules[] = "OpenGameRules"; ///< 일시정지 메뉴의 "게임 규칙" 명령입니다(월드가 규칙 화면을 가진 동안만 걸린다).

        UIGlobalCommandRegistrySubsystem();

        // Subsystem — 엔진 범위의 서브시스템이다(`engine::EngineScopeUtil::getSubsystem<UIGlobalCommandRegistrySubsystem>()`, 게임은 `GameInstanceSubsystem::getSubsystem<UIGlobalCommandRegistrySubsystem>()`).
        /** @brief 서브시스템 이름입니다. */
        SW_SUBSYSTEM_NAME( "UIGlobalCommands", MemoryTag::UI );

        /**
         * @brief 명령 @p command 의 처리 함수를 등록하고 그 구독을 돌려줍니다. 같은 이름이 있으면 교체합니다. 구독이 사라지면 거둡니다.
         * @details 교체된 옛 등록은 그림자로 남아 옛 구독이 놓으면 버려지고, 새 구독이 먼저 풀리면 옛 것이 돌아온다(`RegistrationList::addOverride`) —
         *          핫 리로드는 새 게임 인스턴스를 먼저 세우고 옛 인스턴스를 내린다.
         */
        [[nodiscard]] Subscription registerCommand( const hashed_string& command, const UICommandDelegate& handler );
        /** @brief 그 이름의 처리 함수가 있으면 true 입니다(일시정지 메뉴가 버튼을 보일지 정할 때 묻습니다). */
        bool hasCommand( const hashed_string& command ) const;
        /** @brief @p tree 에서 이름이 @p command 인 단추(단추 이름 = 명령 이름)를 처리 함수가 있으면 보이고 없으면 접습니다. 단추가 없으면 아무것도 하지 않습니다. */
        void updateCommandButtonVisibility( WidgetTree& tree, const hashed_string& command ) const;
        /** @brief 처리 함수가 있으면 @p source 를 넘겨 부르고 true 입니다. 없으면 false 입니다. */
        [[nodiscard]] bool tryExecute( const hashed_string& command, Widget& source ) const;
        /** @brief 명령 표 @p registry 에서 찾아 부르는 규칙입니다. 전역 표와 화면 표(`UIScreen::onCommand`)가 같이 씁니다. */
        [[nodiscard]] static bool tryExecuteFrom( const RegistrationList<UICommandDelegate>& registry, const hashed_string& command, Widget& source );

    private:
        RegistrationList<UICommandDelegate> _registry; ///< 등록은 구독 있는 값(`addOverride`) — 구독이 풀리면 거두거나 덮었던 값으로 돌아간다

        SW_SUBSYSTEM_SLOT( UIGlobalCommandRegistrySubsystem, Required, GameVisible );
    };
} // namespace sw
