/**
 * @file UIClipboardSubsystem.h
 * @brief 글 입력 위젯의 복사 · 잘라내기 · 붙여넣기가 쓰는 글 클립보드 창구입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

namespace sw
{
    /**
     * @class UIClipboardSubsystem
     * @brief UI 가 쓰는 글 클립보드입니다(엔진 범위 서브시스템 `UIClipboard`). 언리얼의 `FPlatformApplicationMisc::ClipboardCopy/Paste`, 유니티의 `GUIUtility.systemCopyBuffer`,
     *        Godot 의 `DisplayServer.clipboard_get/set` 에 해당합니다.
     * @details 운영체제 클립보드(`PlatformClipboard`)를 켜기 전(`setSystemClipboardEnabled`)에는 쓴 글을 그대로 보관했다가 돌려줍니다. 그래서 테스트 · 무인 실행 · 전용 서버에서도 복사 붙여넣기가 한 바퀴 돕니다.
     *          켜면 읽기와 쓰기 모두 운영체제 쪽만 본다(다른 프로그램에서 복사한 글이 오고, 그쪽이 비었으면 비었다). 사람이 쓰는 창의 호스트(`App`)가 켠다.
     */
    class SW_API UIClipboardSubsystem final : public Subsystem
    {
    public:
        UIClipboardSubsystem();

        // Subsystem — 엔진 범위의 서브시스템이다(`engine::EngineScopeUtil::getSubsystem<UIClipboardSubsystem>()`, 게임은 `GameInstanceSubsystem::getSubsystem<UIClipboardSubsystem>()`).
        /** @brief 서브시스템 이름입니다. */
        SW_SUBSYSTEM_NAME( "UIClipboard", MemoryTag::UI );
        void shutdownSubsystem() override { _text.clear(); }

        /** @brief 운영체제 클립보드를 쓸지 정합니다(기본은 끔). 창을 만든 뒤에 켜고 창이 내려가기 전에 끕니다. 이 플랫폼의 창이 클립보드를 잇지 않으면(`PlatformClipboard::isAvailable`) 켜도 엔진 안 클립보드입니다. */
        void setSystemClipboardEnabled( bool bEnabled );
        /** @brief 글을 씁니다. 운영체제 클립보드에 쓰지 못하면 false 이며(엔진 안 클립보드는 항상 true) 호출 쪽이 사용자에게 알린다. */
        [[nodiscard]] bool setText( string_view text );
        /** @brief 글이 있으면 @p outText 에 담고 true 입니다. 비어 있으면 false 입니다. */
        [[nodiscard]] bool tryGetText( string& outText ) const;

    private:
        string _text;                 ///< 엔진 안 클립보드입니다(운영체제 클립보드를 쓰지 않을 때만 씁니다).
        uint8  _bUsesSystemClipboard; ///< 운영체제 클립보드를 쓰는지 나타냅니다(`setSystemClipboardEnabled`).

        SW_SUBSYSTEM_SLOT( UIClipboardSubsystem, Required, GameVisible );
    };
} // namespace sw
