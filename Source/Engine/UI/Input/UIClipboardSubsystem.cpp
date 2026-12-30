#include "pch.h"

#include "Engine/UI/Input/UIClipboardSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Platform/Window/PlatformClipboard.h"

namespace sw
{
    UIClipboardSubsystem::UIClipboardSubsystem()
        : _text{}
        , _bUsesSystemClipboard{ SW_FALSE }
    {
    }

    void UIClipboardSubsystem::setSystemClipboardEnabled( bool bEnabled )
    {
        _bUsesSystemClipboard = bEnabled && PlatformClipboard::isAvailable() ? SW_TRUE : SW_FALSE;
    }

    bool UIClipboardSubsystem::setText( string_view text )
    {
        if ( _bUsesSystemClipboard == SW_TRUE )
            return PlatformClipboard::writeText( text );
        _text = string{ text };
        return true;
    }

    bool UIClipboardSubsystem::tryGetText( string& outText ) const
    {
        // 운영체제 클립보드를 쓰면 그쪽이 기준이다 — 비었으면(다른 프로그램이 비웠다) 엔진 안의 옛 글을 대신 내지 않는다.
        if ( _bUsesSystemClipboard == SW_TRUE )
        {
            string fromSystem{};
            if ( PlatformClipboard::readText( fromSystem ) == false || fromSystem.empty() )
                return false;
            outText = std::move( fromSystem );
            return true;
        }
        if ( _text.empty() )
            return false;
        outText = _text;
        return true;
    }

    // 화면 스택에 매이지 않는 UI 서비스는 따로 선 서브시스템이다 — UI 를 위한 범위를 따로 두지 않는다(언리얼 UEngineSubsystem · Godot DisplayServer 의 클립보드).
    SW_ENGINE_SUBSYSTEM( UIClipboardSubsystem, Startup, engine::kDefaultSubsystemFactory );
} // namespace sw
