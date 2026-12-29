/**
 * @file LinuxSplashThread.h
 * @brief 리눅스 스플래시(X11 · Wayland)가 창과 이벤트 루프를 맡기는 전용 스레드입니다. 기동 스레드는 상태만 적고 깨우며, 창 시스템 객체는 모두 이 스레드 안에서만 산다.
 * @details 기동 스레드는 단계 하나에 오래 머물 수 있다. 연결을 그 스레드가 처리하면 Wayland 컴포지터의 핑(`xdg_wm_base.ping`)에 답하지 못해 창이 "응답 없음" 이 된다.
 *          언리얼 `FLinuxSplash` 도 스플래시를 자기 스레드에서 돌린다.
 *          깨우기는 `eventfd` 하나다. 스레드는 창 시스템 연결의 fd 와 이것을 함께 `poll` 하고, 기동 스레드는 그리기 · 끝내기 요청을 적은 뒤 eventfd 에 쓴다.
 *          창 시스템 객체를 스레드 사이에 나누지 않으므로(연결을 스레드 안에서 열고 닫는다) Xlib · libwayland 의 스레드 규칙은 "연결 하나를 한 스레드가 쓴다" 하나로 지켜진다.
 *          두 스레드가 나누는 상태는 `LinuxSplashChannel` 하나이고 공유 소유다. 준비 시한을 넘긴 본문은 `XOpenDisplay` · `wl_display_connect` 안에서 멎었을 수 있어
 *          합류하지 않고 떼어 놓는다. 그래서 본문은 채널과 자기가 가진 값(`LinuxSplashFrame`)만 쓰고 창 객체(`this`)를 잡지 않는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"

#include "Engine/Platform/Window/SplashStartupHandshake.h"
#include "Engine/Platform/Window/SplashWindow.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief `LinuxSplashChannel::waitForEvents` 가 깬 까닭(비트)입니다. */
    ENUM( Flags )
    enum class LinuxSplashWakeReason : uint8
    {
        None               = 0,
        ConnectionReadable = 1u << 0, ///< 창 시스템 연결에 읽을 것이 있다
        ConnectionLost     = 1u << 1, ///< 연결이 끊겼다(POLLHUP · POLLERR). 스레드는 끝낸다
        Redraw             = 1u << 2, ///< 기동 스레드가 새 상태를 적었다(`PaintState`)
        Quit               = 1u << 3, ///< 기동 스레드가 끝내라고 했거나 준비 시한이 지났다
    };

    /** @brief 스플래시 스레드 본문이 창을 만들고 그리는 데 쓰는 값의 사본입니다. 본문이 창 객체보다 오래 살 수 있어 값으로 넘긴다. */
    struct LinuxSplashFrame
    {
        string        _title;
        vector<uint8> _listScaledPixel; ///< 창 크기로 줄인 BGRA 픽셀(`SplashWindow::createScaledImage`). 비면 그리지 않는다
        uint32        _width{ 0 };
        uint32        _height{ 0 };

        // 상태 글 · 진행 막대의 자리(창 가장자리에서 픽셀). X11 · Wayland 가 같은 배치로 그린다.
        static constexpr int32 kMargin         = 32;
        static constexpr int32 kTextBaselineUp = 50; ///< 창 아래에서 상태 글 기준선까지
        static constexpr int32 kBarBottomUp    = 30; ///< 창 아래에서 막대 위쪽까지
        static constexpr int32 kBarHeight      = 4;

        /** @brief @p splash 의 크기 · 줄인 이미지와 제목(비면 "SW Engine")을 담습니다. X11 · Wayland 의 `open` 이 같이 쓴다. */
        [[nodiscard]] static LinuxSplashFrame capture( const SplashWindow& splash, const utf8* pTitle );
    };

    /**
     * @class LinuxSplashChannel
     * @brief 기동 스레드와 스플래시 스레드가 나누는 상태(요청 · 그릴 상태 · 준비 알림 · eventfd)입니다. 두 스레드가 `shared_ptr` 로 함께 가진다.
     * @details 마지막 소유자가 놓을 때 eventfd 를 닫는다. 떼어 놓은 스레드가 뒤늦게 돌아와도 닫힌 fd 나 부서진 창을 만지지 않는다.
     */
    class LinuxSplashChannel
    {
    public:
        /** @brief 스레드가 그릴 상태입니다(기동 스레드가 적은 마지막 값의 사본). */
        struct PaintState
        {
            string  _status;
            float32 _progress{ 0.0f };

            /** @brief @p splash 의 지금 상태 글과 진행률입니다. X11 · Wayland 의 `open` · `redraw` 가 같이 쓴다. */
            [[nodiscard]] static PaintState capture( const SplashWindow& splash );
        };

        /** @brief eventfd 를 만듭니다. 못 만들면 `isValid` 가 false 다. */
        LinuxSplashChannel();
        ~LinuxSplashChannel();
        LinuxSplashChannel( const LinuxSplashChannel& )            = delete;
        LinuxSplashChannel& operator=( const LinuxSplashChannel& ) = delete;

        /** @brief eventfd 가 있으면 true 입니다. */
        bool isValid() const;

        // ---- 스플래시 스레드 ----
        /** @brief 창을 만들었다. `LinuxSplashThread::start` 가 true 로 돌아온다(시한을 넘긴 뒤면 결과를 바꾸지 않는다). */
        void markReady();
        /** @brief 창을 만들지 못했다. `start` 가 false 로 돌아온다. 본문은 곧 돌아와야 한다. */
        void markFailed();
        /**
         * @brief @p connectionFD 가 읽을 것이 생기거나 기동 스레드가 깨울 때까지 기다립니다. 깨운 까닭(`LinuxSplashWakeReason` 비트)을 돌려준다.
         * @param outState `Redraw` 비트면 그릴 상태의 사본입니다.
         */
        [[nodiscard]] uint8 waitForEvents( int32 connectionFD, PaintState& outState );

    private:
        friend class LinuxSplashThread;

        /** @brief 요청 비트(`Redraw` · `Quit`)를 더하고 스레드를 깨웁니다. @p pState 가 있으면 그릴 상태로 적는다. */
        void request( LinuxSplashWakeReason reason, const PaintState* pState );
        /**
         * @brief 창이 섰는지 · 못 섰는지 최대 @p timeout 동안 기다립니다. 알림이 왔으면 true 이고 @p outbReady 가 창이 섰는지다.
         *        시한을 넘기면 실패로 적고(뒤늦은 `markReady` 는 바꾸지 않는다) `Quit` 을 청한 뒤 false 다.
         */
        [[nodiscard]] bool waitUntilReported( Duration timeout, bool& outbReady );

    private:
        mutex                  _mutex;
        PaintState _paintState SW_GUARDED_BY( _mutex );
        uint8 _requestMask     SW_GUARDED_BY( _mutex ){ 0 }; ///< 기동 스레드가 청한 것(`LinuxSplashWakeReason::Redraw` · `Quit`)
        SplashStartupHandshake _startup;                     ///< 창이 섰는지 · 못 섰는지(Win32 스플래시와 같은 합의)
        int32                  _wakeFD;                      ///< eventfd(기동 스레드가 쓰고 스플래시 스레드가 읽는다). 없으면 -1
    };

    /** @class LinuxSplashThread @brief 파일 머리말 참고. 기동 스레드 쪽 손잡이다. */
    class LinuxSplashThread
    {
    public:
        using PaintState = LinuxSplashChannel::PaintState;
        /** @brief 스레드 본문입니다. 창을 만들고 `markReady` · `markFailed` 중 하나를 부른 뒤 `waitForEvents` 로 돈다. 돌아오기 전에 창 시스템 객체를 모두 놓는다. 창 객체를 잡지 않는다. */
        using RunFunction = Delegate<void( LinuxSplashChannel& )>;

        LinuxSplashThread() = default;
        /** @brief 아직 돌면 `stop` 합니다. */
        ~LinuxSplashThread();
        LinuxSplashThread( const LinuxSplashThread& )            = delete;
        LinuxSplashThread& operator=( const LinuxSplashThread& ) = delete;

        /**
         * @brief @p initialState 로 스레드를 띄우고 창이 섰는지(`markReady`) · 못 섰는지(`markFailed`) 최대 @p readyTimeout 동안 기다립니다.
         * @return 창이 섰으면 true 입니다. eventfd 를 만들지 못하거나(스레드를 띄우지 않는다) 시한 안에 알림이 없으면 오류를 남기고 false 입니다.
         *         시한을 넘긴 본문은 `Quit` 을 받은 채 떼어 놓는다. 창 시스템 호출에서 돌아오면 곧 끝난다.
         */
        [[nodiscard]] bool start( RunFunction body, const PaintState& initialState, Duration readyTimeout );
        /** @brief 새 상태를 적고 스레드를 깨웁니다. 스레드가 없으면 아무것도 하지 않는다. */
        void requestRedraw( const PaintState& state );
        /** @brief 끝내라고 하고 깨운 뒤 합류합니다. 떼어 놓은 스레드는 기다리지 않는다. 두 번 불러도 된다. */
        void stop();

    private:
        static void run( shared_ptr<LinuxSplashChannel> pChannel, RunFunction function );

    private:
        shared_ptr<LinuxSplashChannel> _pChannel; ///< 합류할 스레드가 있을 때만 있다
        thread                         _thread;   ///< 마지막에 둔다. 다른 칸이 다 선 뒤에 시작하고 먼저 합류한다
    };

    /**
     * @class LinuxSplashBackend
     * @brief X11 · Wayland 스플래시 백엔드가 같이 쓰는 몸통입니다. 스레드 · 프레임 캡처 · 다시 그리기 · 닫기를 한 번 적고, 파생은 창 시스템별 스레드 본문 하나만 낸다.
     * @details 닫기는 `LinuxSplashThread` 의 소멸자가 한다(스레드가 창 시스템 객체를 모두 놓고 끝난다).
     */
    class LinuxSplashBackend : public ISplashBackend
    {
    public:
        /** @brief 스플래시 스레드 본문입니다. @p frame 은 본문이 끝날 때까지 산다. 창 객체를 잡지 않는다(`LinuxSplashThread` 머리말). */
        using BodyFunction = void ( * )( LinuxSplashChannel& channel, const LinuxSplashFrame& frame );

        [[nodiscard]] bool open( const SplashWindow& splash, const utf8* pTitle ) override;
        void               redraw( const SplashWindow& splash ) override;
        void               close() override;

    protected:
        explicit LinuxSplashBackend( BodyFunction pfnBody );

    private:
        BodyFunction      _pfnBody;
        LinuxSplashThread _splashThread;
    };
} // namespace sw
