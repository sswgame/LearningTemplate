#include "pch.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Platform/Window/MainWindowSubsystem.h"
#include "Engine/Platform/Window/PlatformClipboard.h"

#if defined( SW_PLATFORM_LINUX )
    #include "Engine/Platform/Window/GenericWindow.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 클립보드를 잇는 활성 창입니다. 창 종류를 가르지 않고 창의 능력 질의(`GenericWindow::supportsClipboard`)로만 고른다. 창이 없거나 잇지 못하면 nullptr 입니다.
         */
        GenericWindow* findClipboardWindow()
        {
            const MainWindowSubsystem* const pWindowHost = engine::findSubsystem<MainWindowSubsystem>();
            GenericWindow* const             pWindow     = pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr;
            return pWindow != nullptr && pWindow->supportsClipboard() ? pWindow : nullptr;
        }
    } // namespace

    // X11: 선택 소유와 `SelectionRequest` 응답은 창이 한다(`X11Window::writeClipboardText` · `processMessages`). 주인인 동안의 글도 창이 든다.
    // Wayland: `wl_data_device` 선택을 창이 든다(`WaylandWindow::writeClipboardText` · `readClipboardText`). 호스트는 창을 만든 뒤에 부른다.
    bool PlatformClipboard::isAvailable()
    {
        return findClipboardWindow() != nullptr;
    }

    bool PlatformClipboard::readText( string& outText )
    {
        GenericWindow* const pWindow = findClipboardWindow();
        return pWindow != nullptr && pWindow->readClipboardText( outText );
    }

    bool PlatformClipboard::writeText( string_view text )
    {
        GenericWindow* const pWindow = findClipboardWindow();
        if ( pWindow == nullptr )
        {
            SW_LOG_WARNING_ID( "PlatformClipboard.ClipboardWriteNeedsActive", "Clipboard write needs an active window that supports the clipboard (X11, or Wayland with a data device) to own the selection (none) - not written" );
            return false;
        }
        const bool bWritten = pWindow->writeClipboardText( text );
        if ( bWritten == false )
            SW_LOG_WARNING_ID( "PlatformClipboard.ClipboardSelectionCouldNot", "Clipboard selection could not be set (X11: the server refused ownership; Wayland: no key/button input yet to take a serial from) - not written" );
        return bWritten;
    }
} // namespace sw
#endif
