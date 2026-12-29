// LinuxSplashThreadTest — X11 · Wayland 스플래시의 전용 스레드(nogpu, Linux 클라이언트 빌드만). 창 시스템 대신 파이프를 연결 fd 로 써서 깨우기 · 그리기 요청 · 끝내기 · 준비 시한만 본다.
#include "pch.h"

#include "Core/Concurrency/scoped_lock.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Concurrency/condition_variable.h"

#include "Engine/Platform/Window/Linux/LinuxSplashThread.h"

#include "Framework/TestCaseRegistration.h"

#include <unistd.h>

SW_TEST_FILE_BEGIN( TestLinuxSplashThread )

using namespace sw;

namespace
{
    /** @brief 파이프 한 쌍입니다(읽는 쪽이 가짜 연결 fd). 케이스가 끝나면 닫는다. */
    class LinuxSplashThreadTestPipePair
    {
    public:
        LinuxSplashThreadTestPipePair() { _bOpened = ::pipe( _arrFD ) == 0; }
        ~LinuxSplashThreadTestPipePair()
        {
            if ( _bOpened == false )
                return;
            (void)::close( _arrFD[0] );
            (void)::close( _arrFD[1] );
        }
        LinuxSplashThreadTestPipePair( const LinuxSplashThreadTestPipePair& )            = delete;
        LinuxSplashThreadTestPipePair& operator=( const LinuxSplashThreadTestPipePair& ) = delete;

        bool  isOpened() const { return _bOpened; }
        int32 getReadFD() const { return _arrFD[0]; }

    private:
        int  _arrFD[2]{};
        bool _bOpened{ false }; ///< NOLINT(sw-bool-flag): 테스트 도우미의 칸 하나다
    };

    /** @brief 창이 곧 서는 본문에 주는 넉넉한 준비 시한입니다. */
    constexpr Duration kReadyTimeout = Duration::fromSeconds( 10 );
} // namespace

/**
 * @brief [LinuxSplashThreadTest] 스레드는 첫 그림 상태를 곧 받고, 기동 스레드가 적은 상태로 다시 그리며, `stop` 에 끝난다 — 기동 스레드는 연결을 만지지 않는다.
 */
SW_TEST_CASE( LinuxSplashThreadTest, ThreadDrawsRequestedStatesUntilStopped )
{
    LinuxSplashThreadTestPipePair connection;
    SW_REQUIRE_TRUE( connection.isOpened() );

    mutex                         drawnMutex;
    condition_variable   drawnCondition;
    vector<string>                listDrawn;
    LinuxSplashThread             splashThread;
    const int32                   connectionFD = connection.getReadFD();
    LinuxSplashThread::PaintState initialState;
    initialState._status = "first";
    SW_REQUIRE_TRUE( splashThread.start(
        [&]( LinuxSplashChannel& self )
    {
        self.markReady();
        for ( ;; )
        {
            LinuxSplashThread::PaintState state;
            const uint8                   wakeMask = self.waitForEvents( connectionFD, state );
            if ( ( wakeMask & static_cast<uint8>( LinuxSplashWakeReason::Quit ) ) != 0 )
                return;
            if ( ( wakeMask & static_cast<uint8>( LinuxSplashWakeReason::Redraw ) ) == 0 )
                continue;
            {
                const scoped_lock<mutex> lock{ drawnMutex };
                listDrawn.push_back( state._status );
            }
            drawnCondition.notify_all();
        }
    },
        initialState, kReadyTimeout ) );

    const auto waitForDrawCount = [&]( size_t count )
    {
        unique_lock<mutex> lock{ drawnMutex };
        drawnCondition.wait( lock, [&]()
        { return listDrawn.size() >= count; } );
    };
    waitForDrawCount( 1 ); // 첫 그림은 기동 스레드가 깨우지 않아도 온다
    LinuxSplashThread::PaintState next;
    next._status = "second";
    splashThread.requestRedraw( next );
    waitForDrawCount( 2 );
    splashThread.stop();

    SW_REQUIRE_EQUAL( size_t{ 2 }, listDrawn.size() );
    SW_EXPECT_TRUE( listDrawn[0] == "first" );
    SW_EXPECT_TRUE( listDrawn[1] == "second" );
}

/**
 * @brief [LinuxSplashThreadTest] 본문이 창을 만들지 못하면(`markFailed`, 또는 알리지 않고 돌아오면) `start` 가 false 로 돌아온다 — 기동이 영원히 기다리지 않는다.
 */
SW_TEST_CASE( LinuxSplashThreadTest, StartFailsWhenTheWindowCannotOpen )
{
    LinuxSplashThread splashThread;
    SW_EXPECT_FALSE( splashThread.start( []( LinuxSplashChannel& self )
    { self.markFailed(); }, LinuxSplashThread::PaintState{}, kReadyTimeout ) );
    splashThread.stop();

    LinuxSplashThread silentThread;
    SW_EXPECT_FALSE( silentThread.start( []( LinuxSplashChannel& /*self*/ ) {}, LinuxSplashThread::PaintState{}, kReadyTimeout ) );
    silentThread.stop();
}

/**
 * @brief [LinuxSplashThreadTest] 본문이 시한 안에 알리지 않으면(창 시스템 연결 안에서 멎었다) `start` 는 기다림을 끊고 false 다. `stop` 은 멎은 본문을 기다리지 않는다.
 *        본문이 뒤늦게 돌아오면 `markReady` 는 결과를 바꾸지 않고, 첫 `waitForEvents` 가 `Quit` 을 받아 혼자 끝난다.
 */
SW_TEST_CASE( LinuxSplashThreadTest, StartDetachesTheBodyWhenTheWindowStalls )
{
    // 본문은 떼어 놓여 케이스보다 오래 살 수 있다. 본문이 쓰는 것은 모두 공유 소유로 넘기고, 케이스는 본문이 끝났다는 알림을 받은 뒤 끝난다.
    struct StallState
    {
        LinuxSplashThreadTestPipePair connection;
        mutex                         stateMutex;
        condition_variable   stateCondition;
        bool                          bReleased{ false };  // NOLINT(sw-bool-flag): 테스트 지역 값이다
        bool                          bFinished{ false };  // NOLINT(sw-bool-flag): 테스트 지역 값이다
        bool                          bQuitSeen{ false };  // NOLINT(sw-bool-flag): 테스트 지역 값이다
    };
    const shared_ptr<StallState> pStall = make_shared<StallState>();
    SW_REQUIRE_TRUE( pStall->connection.isOpened() );

    SW_EXPECT_LOG( "LinuxSplash.StartupTimedOut" ); // 시한을 넘기는 것이 이 케이스의 조건이다
    LinuxSplashThread splashThread;
    SW_EXPECT_FALSE( splashThread.start(
        [pStall]( LinuxSplashChannel& self )
    {
        {
            unique_lock<mutex> lock{ pStall->stateMutex };
            pStall->stateCondition.wait( lock, [&]()
            { return pStall->bReleased; } );
        }
        self.markReady(); // 시한이 지난 뒤라 `start` 의 결과를 바꾸지 않는다
        LinuxSplashThread::PaintState state;
        const uint8                   wakeMask = self.waitForEvents( pStall->connection.getReadFD(), state );
        {
            const scoped_lock<mutex> lock{ pStall->stateMutex };
            pStall->bQuitSeen = ( wakeMask & static_cast<uint8>( LinuxSplashWakeReason::Quit ) ) != 0;
            pStall->bFinished = true;
        }
        pStall->stateCondition.notify_all();
    },
        LinuxSplashThread::PaintState{}, Duration::fromMilliseconds( 50 ) ) );

    splashThread.stop(); // 본문은 아직 멎어 있다. 합류하면 여기서 영원히 기다린다

    {
        const scoped_lock<mutex> lock{ pStall->stateMutex };
        pStall->bReleased = true;
    }
    pStall->stateCondition.notify_all();
    unique_lock<mutex> lock{ pStall->stateMutex };
    pStall->stateCondition.wait( lock, [&]()
    { return pStall->bFinished; } );
    SW_EXPECT_TRUE( pStall->bQuitSeen );
}

SW_TEST_FILE_END()
