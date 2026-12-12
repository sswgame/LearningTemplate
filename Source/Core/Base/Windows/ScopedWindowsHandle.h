/**
 * @file ScopedWindowsHandle.h
 * @brief `CloseHandle` 로 닫는 Windows 커널 객체 핸들 하나를 소유하는 형식입니다(Windows 전용).
 */
#pragma once
#include "Core/Base/PlatformOSHeaders.h"

#include <utility>

namespace sw
{
    /**
     * @class ScopedWindowsHandle
     * @brief 이벤트 · 스레드 · 프로세스 · 파일 · 완료 포트처럼 `CloseHandle` 로 닫는 핸들 하나를 들고, 소멸자가 닫습니다. 옮길 수 있고 복사는 없다.
     *        스레드별 핸들은 `thread_local` 로 들면 스레드가 끝날 때 닫힌다.
     * @details 빈 값은 nullptr 하나다. Win32 는 실패를 두 값으로 알린다. `CreateFileW` 는 `INVALID_HANDLE_VALUE`, `CreateEventW` · `CreateIoCompletionPort` ·
     *          `OpenProcess` · `OpenThread` · `CreateThread` · `CreateJobObjectW` · `CreateWaitableTimerExW` 는 NULL 이다(learn.microsoft.com 각 함수 문서의 Return value).
     *          받는 자리(생성자 · `reset`)가 `INVALID_HANDLE_VALUE` 를 빈 값으로 바꾸므로 쓰는 쪽은 어느 API 든 `isValid()` 하나로 묻는다.
     *          `FindFirstFileW`(`FindClose`) · 소켓(`closesocket`)처럼 닫는 함수가 다른 핸들은 담지 않는다.
     */
    class ScopedWindowsHandle
    {
    public:
        ScopedWindowsHandle() noexcept = default;
        explicit ScopedWindowsHandle( HANDLE hHandle ) noexcept
            : _hHandle{ toOwned( hHandle ) }
        {
        }
        ~ScopedWindowsHandle() { reset(); }

        ScopedWindowsHandle( const ScopedWindowsHandle& )            = delete;
        ScopedWindowsHandle& operator=( const ScopedWindowsHandle& ) = delete;

        ScopedWindowsHandle( ScopedWindowsHandle&& other ) noexcept
            : _hHandle{ other.release() }
        {
        }
        /** @brief 들던 핸들을 닫고 @p other 의 것을 받습니다. 자기 대입이면 `release` 가 먼저 비워서 닫지 않고 그대로 든다. */
        ScopedWindowsHandle& operator=( ScopedWindowsHandle&& other ) noexcept
        {
            reset( other.release() );
            return *this;
        }

        /**
         * @brief 이 형식을 멤버로 들 수 없는 칸(@p inoutHandle)의 핸들을 닫고 칸을 nullptr 로 비웁니다. 빈 칸이면 아무 일도 없다.
         * @details 쓰는 자리는 둘이다. 크로스 플랫폼 헤더의 `void*` 칸(`Process`, POSIX 구현이 같은 칸에 pid · 서술자를 담는다)과
         *          소멸자가 돌면 안 되는 프로세스 수명 정적 칸(크래시 보고 스레드의 핸들, 프로세스가 끝나는 중에도 보고 스레드가 기다린다)이다.
         */
        static void closeAndClear( HANDLE& inoutHandle ) noexcept { ScopedWindowsHandle{ std::exchange( inoutHandle, nullptr ) }; }

        [[nodiscard]] bool   isValid() const noexcept { return _hHandle != nullptr; }
        [[nodiscard]] HANDLE get() const noexcept { return _hHandle; }
        /** @brief 닫지 않고 핸들을 내놓습니다(이 객체는 빈다). 소유가 다른 주인이나 API 로 넘어가는 자리에서만 쓴다. */
        [[nodiscard]] HANDLE release() noexcept { return std::exchange( _hHandle, nullptr ); }
        /** @brief 들던 핸들을 닫고 @p hHandle 을 듭니다(인자가 없으면 비운다). */
        void reset( HANDLE hHandle = nullptr ) noexcept
        {
            if ( _hHandle != nullptr )
                CloseHandle( _hHandle );
            _hHandle = toOwned( hHandle );
        }

    private:
        static HANDLE toOwned( HANDLE hHandle ) noexcept { return hHandle == INVALID_HANDLE_VALUE ? nullptr : hHandle; }

    private:
        HANDLE _hHandle{ nullptr };
    };
} // namespace sw
