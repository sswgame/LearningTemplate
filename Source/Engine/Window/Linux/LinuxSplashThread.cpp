#include "pch.h"

#include "Engine/Window/Linux/LinuxSplashThread.h"

#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Window/SplashWindow.h"

#if defined( SW_PLATFORM_LINUX )
    #include <cerrno>
    #include <cstring>
    #include <poll.h>
    #include <sys/eventfd.h>
    #include <unistd.h>

namespace sw
{
    namespace
    {
        struct LinuxSplashThreadInternal
        {
            static constexpr int32 kNoFileDescriptor = -1;
            static constexpr uint8 kStartReady       = 1u << 0;
            static constexpr uint8 kStartFailed      = 1u << 1;
            static constexpr int   kWaitForever      = -1; ///< poll 시간 제한 없음. 깨우기는 eventfd 가 한다

            static uint8 toBit( LinuxSplashWakeReason wake ) { return static_cast<uint8>( wake ); }

            /** @brief eventfd 에 1 을 더해 기다리는 쪽을 깨웁니다. */
            static void signal( int32 fd )
            {
                const uint64 one = 1;
                (void)::write( fd, &one, sizeof( one ) ); // 넘치면(2^64 - 1) 이미 깨울 일이 쌓여 있다
            }
        };
    } // namespace

    LinuxSplashChannel::LinuxSplashChannel()
        : _wakeFD{ ::eventfd( 0, EFD_CLOEXEC | EFD_NONBLOCK ) }
    {
    }

    LinuxSplashChannel::~LinuxSplashChannel()
    {
        if ( isValid() )
            (void)::close( _wakeFD );
    }

    bool LinuxSplashChannel::isValid() const
    {
        return _wakeFD != LinuxSplashThreadInternal::kNoFileDescriptor;
    }

    void LinuxSplashChannel::request( LinuxSplashWakeReason reason, const PaintState* pState )
    {
        {
            const ScopedLock<mutex> lock{ _mutex };
            if ( pState != nullptr )
                _paintState = *pState;
            _requestMask |= LinuxSplashThreadInternal::toBit( reason );
        }
        LinuxSplashThreadInternal::signal( _wakeFD );
    }

    bool LinuxSplashChannel::waitUntilReported( Duration timeout, bool& outReady )
    {
        using Internal = LinuxSplashThreadInternal;
        bool bReported = false;
        {
            UniqueLock<mutex> lock{ _mutex };
            bReported = _readyCondition.wait_for( lock, std::chrono::nanoseconds( timeout.toNanoseconds() ), [this]() SW_REQUIRES_LOCK( _mutex )
            { return _startMask != 0; } );
            if ( bReported == false )
            {
                _startMask = Internal::kStartFailed;                            // 본문이 뒤늦게 `markReady` 해도 바뀌지 않는다
                _requestMask |= Internal::toBit( LinuxSplashWakeReason::Quit ); // 창 시스템 호출에서 돌아온 본문이 첫 `waitForEvents` 에 끝난다
            }
            outReady = ( _startMask & Internal::kStartReady ) != 0;
        }
        if ( bReported == false )
            Internal::signal( _wakeFD );
        return bReported;
    }

    void LinuxSplashChannel::markReady()
    {
        {
            const ScopedLock<mutex> lock{ _mutex };
            if ( _startMask == 0 )
                _startMask = LinuxSplashThreadInternal::kStartReady;
        }
        _readyCondition.notify_all();
    }

    void LinuxSplashChannel::markFailed()
    {
        {
            const ScopedLock<mutex> lock{ _mutex };
            if ( _startMask == 0 )
                _startMask = LinuxSplashThreadInternal::kStartFailed;
        }
        _readyCondition.notify_all();
    }

    uint8 LinuxSplashChannel::waitForEvents( int32 connectionFD, PaintState& outState )
    {
        using Internal = LinuxSplashThreadInternal;
        pollfd arrEntry[2]{
            {connectionFD, POLLIN, 0},
            {     _wakeFD, POLLIN, 0},
        };
        uint8 wakeMask = 0;
        if ( ::poll( arrEntry, 2, Internal::kWaitForever ) < 0 )
            return errno == EINTR ? wakeMask : Internal::toBit( LinuxSplashWakeReason::ConnectionLost );
        if ( ( arrEntry[0].revents & POLLIN ) != 0 )
            wakeMask |= Internal::toBit( LinuxSplashWakeReason::ConnectionReadable );
        if ( ( arrEntry[0].revents & ( POLLHUP | POLLERR | POLLNVAL ) ) != 0 )
            wakeMask |= Internal::toBit( LinuxSplashWakeReason::ConnectionLost );
        if ( ( arrEntry[1].revents & POLLIN ) != 0 )
        {
            uint64 count = 0;
            (void)::read( _wakeFD, &count, sizeof( count ) ); // 쌓인 깨우기를 비운다. 요청은 아래 잠금 안의 표지가 말한다
            const ScopedLock<mutex> lock{ _mutex };
            wakeMask |= _requestMask;
            if ( ( _requestMask & Internal::toBit( LinuxSplashWakeReason::Redraw ) ) != 0 )
                outState = _paintState;
            _requestMask = 0;
        }
        return wakeMask;
    }

    LinuxSplashThread::~LinuxSplashThread()
    {
        stop();
    }

    bool LinuxSplashThread::start( RunFunction body, const PaintState& initialState, Duration readyTimeout )
    {
        const shared_ptr<LinuxSplashChannel> pChannel = make_shared<LinuxSplashChannel>();
        if ( pChannel->isValid() == false )
        {
            SW_LOG_ERROR_ID( "LinuxSplash.WakeEventFailed", "Splash: eventfd failed (%#) - no splash thread", std::strerror( errno ) );
            return false;
        }
        pChannel->request( LinuxSplashWakeReason::Redraw, &initialState ); // 첫 `waitForEvents` 가 곧 첫 그림을 받는다
        _pChannel = pChannel;
        _thread   = thread{ EngineThreadAccess::getKey(), &LinuxSplashThread::run, pChannel, std::move( body ) };

        bool bReady = false;
        if ( pChannel->waitUntilReported( readyTimeout, bReady ) == false )
        {
            // 본문은 창 시스템 연결(`XOpenDisplay` · `wl_display_connect`) 안에서 멎었을 수 있다. 합류하면 종료가 그만큼 멎으므로 떼어 놓는다.
            // 본문은 채널을 함께 가지고 창 객체를 잡지 않아, 돌아오면 `Quit` 을 읽고 혼자 끝난다.
            _thread.detach();
            _pChannel.reset();
            SW_LOG_ERROR_ID( "LinuxSplash.StartupTimedOut", "Splash: the window was not ready within %# ms - starting without a splash", readyTimeout.toMilliseconds() );
            return false;
        }
        return bReady;
    }

    void LinuxSplashThread::run( shared_ptr<LinuxSplashChannel> pChannel, RunFunction function )
    {
        function( *pChannel );
        pChannel->markFailed(); // 본문이 어느 쪽도 알리지 않고 돌아왔으면 `start` 가 시한까지 기다리지 않게 한다(이미 알렸으면 바꾸지 않는다)
    }

    bool LinuxSplashThread::startSplash( const SplashWindow& splash, const utf8* pTitle, FrameRunFunction pfnRun, Duration readyTimeout )
    {
        LinuxSplashFrame frame;
        frame._title           = StringUtil::isNullOrEmpty( pTitle ) ? string( "SW Engine" ) : string( pTitle );
        frame._listScaledPixel = splash.createScaledImage();
        frame._width           = splash.getWidth();
        frame._height          = splash.getHeight();
        PaintState initialState;
        initialState._status   = splash.getStatus();
        initialState._progress = splash.getProgress();
        return start( [pfnRun, frame]( LinuxSplashChannel& channel )
        { pfnRun( channel, frame ); }, initialState, readyTimeout );
    }

    void LinuxSplashThread::requestRedraw( const PaintState& state )
    {
        if ( _pChannel == nullptr )
            return;
        _pChannel->request( LinuxSplashWakeReason::Redraw, &state );
    }

    void LinuxSplashThread::requestRedraw( const SplashWindow& splash )
    {
        PaintState state;
        state._status   = splash.getStatus();
        state._progress = splash.getProgress();
        requestRedraw( state );
    }

    void LinuxSplashThread::stop()
    {
        if ( _thread.joinable() )
        {
            _pChannel->request( LinuxSplashWakeReason::Quit, nullptr );
            _thread.join();
        }
        _pChannel.reset();
    }
} // namespace sw
#endif
