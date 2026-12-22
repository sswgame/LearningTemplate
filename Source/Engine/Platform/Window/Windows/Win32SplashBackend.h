/**
 * @file Win32SplashBackend.h
 * @brief Windows 전용(Win32 GDI 기반) 스플래시 창 백엔드입니다(`ISplashBackend`).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/string.h"
#include "Core/Memory/Memory.h"

#include "Engine/Platform/Window/SplashWindow.h"

namespace sw
{
    /**
     * @class Win32SplashBackend
     * @brief Win32 API 기반의 가벼운 스플래시 창입니다. 창과 메시지 루프는 전용 스레드가 가진다.
     * @details 예전에는 기동 스레드가 창을 갖고 `updateStatus` 안에서만 메시지를 처리했다 — 단계 하나(RHI 장치 생성 · 셰이더 컴파일)가 5 초를 넘으면
     *          Windows 가 창을 "응답 없음" 으로 덮었다(감사 P-13). 언리얼 `FWindowsSplash` 처럼 스플래시 스레드가 `GetMessageW` 로 늘 답하고,
     *          기동 스레드는 상태만 적고 상태 띠를 무효로 한다(다른 스레드의 창에도 `InvalidateRect` 는 된다 — 그리기는 창 스레드의 `WM_PAINT`).
     *          스플래시 스레드가 만지는 것(창 · 그리기 캐시 · 상태 글 · 이미지 사본)은 공유 상태(`State`) 하나에 두고 스레드가 그 몫을 함께 든다.
     *          준비 시한을 넘기면 스레드를 떼어 놓는다(창 시스템 호출에서 멎은 스레드에 합류하면 기동이 그만큼 멎는다). 백엔드 · 스플래시가 먼저 사라져도
     *          스레드는 살아 있는 상태만 읽고, 돌아오면 버려진 것을 보고 창을 부수고 끝난다(리눅스 `LinuxSplashThread` 와 같은 꼴).
     */
    class Win32SplashBackend final : public ISplashBackend
    {
    public:
        /** @brief 스플래시 스레드와 기동 스레드가 함께 드는 상태입니다(정의는 .cpp — 창 프로시저가 창 사용자 칸으로 찾는다). */
        struct State;

        Win32SplashBackend();
        ~Win32SplashBackend() override;

        Win32SplashBackend( const Win32SplashBackend& )            = delete;
        Win32SplashBackend& operator=( const Win32SplashBackend& ) = delete;

        [[nodiscard]] bool open( const SplashWindow& splash, const utf8* pTitle ) override;
        void               redraw( const SplashWindow& splash ) override;
        void               close() override;

    private:
        /** @brief 스플래시 스레드 본문입니다 — 창을 만들고 준비를 알린 뒤 `WM_QUIT` 까지 메시지를 처리한다. 상태는 값으로 받아 스레드가 끝날 때까지 든다. */
        static void runMessageLoop( shared_ptr<State> pState, wstring title );

    private:
        shared_ptr<State>       _pState;              ///< `open` 이 만든 공유 상태. 닫으면 놓는다(떼어 놓은 스레드는 제 몫을 든다)
        [[maybe_unused]] uint64 _gdiplusToken;        ///< GDI+ 시작 토큰
        uint8                   _bThreadDetached : 1; ///< 준비 시한을 넘겨 스레드를 떼어 놓았다 — 스레드가 아직 GDI+ 로 그릴 수 있어 종료를 부르지 않는다
        thread                  _thread;              ///< 창과 메시지 루프의 스레드. 마지막에 둔다 — 다른 칸이 다 선 뒤에 시작하고, 먼저 합류한다
    };
} // namespace sw
