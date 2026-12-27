#include "pch.h"

#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/IClock.h"

#include "Engine/Base/EnginePlatformHeaders.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Platform/Window/GenericWindow.h"
#include "Engine/Platform/Window/MainWindowSubsystem.h"
#include "Engine/Platform/Window/PlatformClipboard.h"

namespace sw
{
    namespace
    {
        struct Win32PlatformClipboardInternal
        {
            static constexpr int32    kOpenAttemptCount = 5;                               ///< 다른 프로세스가 클립보드를 쥔 동안 다시 여는 횟수
            static constexpr Duration kOpenRetryDelay   = Duration::fromMilliseconds( 2 ); ///< 다시 열기 사이의 기다림(최대 약 10 ms 로 주 스레드를 잡는다)

            /**
             * @brief 클립보드를 연 동안만 쥐는 범위입니다. 열지 못하면 `isOpen` 이 false 입니다.
             * @details 다른 창이 클립보드를 열어 둔 동안 `OpenClipboard` 는 실패한다(클립보드 관리자 · 원격 데스크톱이 잠깐씩 연다). 한 번에 포기하면 붙이기가 가끔 조용히 빈다 —
             *          Chromium `ScopedClipboard::Acquire` 처럼 짧게 몇 번 다시 연다.
             *          출처: https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-openclipboard ("OpenClipboard fails if another window has the clipboard open.")
             */
            class ScopedOpen
            {
            public:
                explicit ScopedOpen( HWND owner )
                    : _bOpen{ SW_FALSE }
                {
                    for ( int32 attempt = 0; attempt < kOpenAttemptCount && _bOpen == SW_FALSE; ++attempt )
                    {
                        if ( attempt > 0 )
                            SystemMonotonicClock::sleep( kOpenRetryDelay );
                        _bOpen = OpenClipboard( owner ) != FALSE ? SW_TRUE : SW_FALSE;
                    }
                }
                ~ScopedOpen()
                {
                    if ( _bOpen == SW_TRUE )
                        CloseClipboard();
                }
                ScopedOpen( const ScopedOpen& )            = delete;
                ScopedOpen& operator=( const ScopedOpen& ) = delete;

                bool isOpen() const { return _bOpen == SW_TRUE; }

            private:
                uint8 _bOpen;
            };

            /** @brief 클립보드 주인으로 둘 창입니다(활성 창). 없으면 nullptr 입니다. */
            static HWND findOwnerWindow()
            {
                const MainWindowSubsystem* const pWindowHost = engine::findSubsystem<MainWindowSubsystem>();
                const GenericWindow*             pWindow     = pWindowHost != nullptr ? pWindowHost->findWindow() : nullptr;
                return pWindow != nullptr ? static_cast<HWND>( pWindow->tryGetWin32Handle() ) : nullptr;
            }
        };
    } // namespace

    bool PlatformClipboard::isAvailable()
    {
        return true;
    }

    bool PlatformClipboard::readText( string& outText )
    {
        if ( IsClipboardFormatAvailable( CF_UNICODETEXT ) == FALSE )
            return false;
        const Win32PlatformClipboardInternal::ScopedOpen scope( Win32PlatformClipboardInternal::findOwnerWindow() );
        if ( scope.isOpen() == false )
            return false;
        HANDLE hData = GetClipboardData( CF_UNICODETEXT );
        if ( hData == nullptr )
            return false;
        const utf16* pText = static_cast<const utf16*>( GlobalLock( hData ) );
        if ( pText == nullptr )
            return false;
        // 클립보드 글은 다른 프로세스가 쓴 바깥 입력이다. 끝 NUL 을 블록 크기 안에서만 찾고, 받기 한도(X11 · Wayland 와 같은 `kClipboardMaxBytes`)를 넘으면 받지 않는다.
        const size_t unitCapacity = GlobalSize( hData ) / sizeof( utf16 );
        size_t       unitCount    = 0;
        while ( unitCount < unitCapacity && pText[unitCount] != 0 )
        {
            ++unitCount;
        }
        const bool bTerminated = unitCount < unitCapacity;
        const bool bWithinMax  = unitCount <= GenericWindow::kClipboardMaxBytes; // UTF-8 은 단위마다 1 바이트 이상이라 이보다 길면 한도를 넘는다
        string     text;
        if ( bTerminated && bWithinMax )
            text = StringUtil::utf16ToUTF8( pText );
        GlobalUnlock( hData );
        const bool bAccepted = bTerminated && bWithinMax && text.size() <= GenericWindow::kClipboardMaxBytes;
        if ( bAccepted == false )
        {
            SW_LOG_WARNING_ID( "PlatformClipboard.ClipboardTextRejected", "클립보드 글이 NUL 로 끝나지 않거나 %# 바이트를 넘어 붙이지 않는다", static_cast<uint64>( GenericWindow::kClipboardMaxBytes ) );
            return false;
        }
        outText = std::move( text );
        return true;
    }

    bool PlatformClipboard::writeText( string_view text )
    {
        const HWND owner = Win32PlatformClipboardInternal::findOwnerWindow();
        if ( owner == nullptr )
        {
            SW_LOG_WARNING_ID( "PlatformClipboard.ClipboardWriteNeedsActive2", "Clipboard write needs an active window to own the clipboard - not written" );
            return false;
        }
        const wstring                                    wide = StringUtil::utf8ToUTF16( string( text ).c_str() );
        const Win32PlatformClipboardInternal::ScopedOpen scope( owner );
        if ( scope.isOpen() == false || EmptyClipboard() == FALSE )
        {
            SW_LOG_WARNING_ID( "PlatformClipboard.ClipboardCouldNotOpened", "Clipboard could not be opened - not written" );
            return false;
        }
        const size_t byteSize = ( wide.size() + 1 ) * sizeof( utf16 );
        HGLOBAL      hMemory  = GlobalAlloc( GMEM_MOVEABLE, byteSize );
        if ( hMemory == nullptr )
        {
            SW_LOG_WARNING_ID( "PlatformClipboard.ClipboardMemoryBytesCould", "Clipboard memory (%# bytes) could not be allocated - not written", static_cast<uint64>( byteSize ) );
            return false;
        }
        void* pDestination = GlobalLock( hMemory );
        if ( pDestination == nullptr )
        {
            GlobalFree( hMemory );
            SW_LOG_WARNING_ID( "PlatformClipboard.ClipboardMemoryCouldNot", "Clipboard memory could not be locked - not written" );
            return false;
        }
        Memory::copy( pDestination, wide.c_str(), byteSize );
        GlobalUnlock( hMemory );
        // 성공하면 메모리는 시스템 것이다. 실패했을 때만 직접 놓는다.
        if ( SetClipboardData( CF_UNICODETEXT, hMemory ) == nullptr )
        {
            GlobalFree( hMemory );
            SW_LOG_WARNING_ID( "PlatformClipboard.ClipboardDataCouldNot", "Clipboard data could not be set - not written" );
            return false;
        }
        return true;
    }
} // namespace sw
