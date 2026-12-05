/**
 * @file ScopedWindowsHandle.h
 * @brief `CloseHandle` 로 닫는 Windows 커널 객체 핸들 하나를 소유하는 형식입니다(Windows 전용).
 */
#pragma once
#include "Core/Base/PlatformOSHeaders.h"

namespace sw
{
    /**
     * @class ScopedWindowsHandle
     * @brief 이벤트 · 대기 타이머처럼 `CloseHandle` 로 닫는 핸들 하나를 들고, 소멸자가 닫습니다. 스레드별 핸들은 `thread_local` 로 들면 스레드가 끝날 때 닫힌다.
     * @details 빈 값은 nullptr 이다. 실패를 `INVALID_HANDLE_VALUE` 로 알리는 API(`CreateFileW` 등)의 결과는 담지 않는다.
     */
    class ScopedWindowsHandle
    {
    public:
        ScopedWindowsHandle() noexcept = default;
        explicit ScopedWindowsHandle( HANDLE hHandle ) noexcept
            : _hHandle{ hHandle }
        {
        }
        ~ScopedWindowsHandle() { reset( nullptr ); }

        ScopedWindowsHandle( const ScopedWindowsHandle& )            = delete;
        ScopedWindowsHandle& operator=( const ScopedWindowsHandle& ) = delete;

        [[nodiscard]] HANDLE get() const noexcept { return _hHandle; }
        /** @brief 들던 핸들을 닫고 @p hHandle 을 듭니다. */
        void reset( HANDLE hHandle ) noexcept
        {
            if ( _hHandle != nullptr )
                CloseHandle( _hHandle );
            _hHandle = hHandle;
        }

    private:
        HANDLE _hHandle{ nullptr };
    };
} // namespace sw
