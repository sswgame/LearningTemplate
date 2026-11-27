/**
 * @file thread.h
 * @brief 합류(join) 대기를 잠금 관찰자(교착 검출기)에 알리는 std::thread 래퍼입니다.
 * @details `sw::mutex` 가 잠금 대기를 알리듯, 이 래퍼는 "스레드가 끝나기를 기다림" 을 같은 관찰자(`ILockObserver`)에 알린다.
 *          스레드는 시작할 때 자기 합류 키를 잡고 끝날 때 놓으며, `join` 은 그 키를 기다리는 잠금 시도로 보인다. 그래서
 *          "A 가 잠금 M 을 쥔 채 B 를 join, B 는 M 을 기다림" 같은 순환이 `sw::mutex` 끼리의 순환과 같은 대기 그래프에 잡힌다.
 *          합류 키는 스레드 식별자로 만든 홀수 값이라 정렬된 `mutex` 주소와 겹치지 않고 할당도 없다.
 *          언리얼 `FRunnableThread` 처럼 스레드를 엔진 타입으로 감싸 진단을 붙이는 자리다.
 *          C++20 `std::jthread` 처럼 정지 요청 칸과 소멸자 합류를 가진다(C++17 이라 자체 구현). 그래서 소유자가 `join` 을 빠뜨려도
 *          `std::terminate` 로 끝나지 않고, 스레드 함수가 첫 인자로 `StopToken` 을 받으면 소멸이 정지를 요청한 뒤 합류한다.
 * @note 주의: 로더 락을 쥔 스레드(Windows `DllMain`, DLL 을 내릴 때 도는 모듈 안 정적 소멸자)에서 `join` 하면 영원히 멈춘다 — 끝나는 스레드도
 *       `DLL_THREAD_DETACH` 를 돌리려고 로더 락을 기다린다. `join` 은 이 경우 단언하고 스레드를 떼어(detach) 프로세스가 멈추지 않게 한다.
 *       소멸자 합류도 같은 `join` 을 지난다. 스레드를 가진 객체는 수명이 명시적인 소유자(`initialize` · `shutdown`)에 둔다. 리눅스(`dlclose` 안의 소멸자)는 검사하지 않는다.
 */
#pragma once
#include "Core/Concurrency/StopToken.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/Foundation/TypeAliases.h"

#include <functional>
#include <thread>

namespace sw
{
    // 스레드를 만들 수 있는 주인들 — `ThreadCreationKey` 의 친구다(OS 를 막고 기다려야 하는 곳만. 계산 · 짧은 IO 는 `engine::runParallelByCost` · 태스크 · 스테이지).
    class TaskSubsystem;                // 작업 풀의 워커 — 엔진의 나머지 병렬 일은 모두 여기로 간다
    class AsyncLogBackend;              // 로그 쓰기 — 작업 풀이 막히거나 멈춘 때(교착 · 크래시 직전)에도 나가야 한다
    class StandardInputReader;          // 표준 입력의 막히는 읽기
    class ScopedProgressReport;         // 느린 길(셰이더 컴파일 · 링크)을 막고 기다리는 동안 간격마다 한 줄 — 기다리는 쪽이 워커일 수 있다
    class ThreadPoolAsyncFileIOBackend; // 위치 지정 읽기가 OS 에서 막힌다(io_uring 없는 리눅스 · 기타). 수는 동시 요청 수다
    class IocpAsyncFileIOBackend;       // IOCP 완료 대기
    class IOUringAsyncFileIOBackend;    // io_uring 완료 대기
    class IocpStreamTransport;          // 소켓 IOCP 완료 대기
    class EpollStreamTransport;         // 소켓 epoll 대기
    class DelayedStreamTransport;       // 측정용 지연 흉내의 타이머(안쪽 전송이 IO 스레드를 가질 때만)
    class NetEndpointThread;            // 연결 하나의 소켓 대기 루프
    class WindowsFileWatcher;           // ReadDirectoryChangesW 대기
    class LinuxFileWatcher;             // inotify 읽기 대기
    class ModuleCompiler;               // 빌드 프로세스가 끝나기를 분 단위로 기다린다
    class AutomationHangWatchdog;       // 멈춘 시나리오 감시 — 게임 스레드 · 작업 풀이 멈춘 때 깨어 있어야 한다
    class AutomationPerBackend;         // 자식 프로세스 출력 파이프의 막히는 읽기
    class SavedCleanupSubsystem;        // 오래된 저장 파일 지우기 — 디스크 훑기가 기동을 막지 않게, 멈춤 요청을 받는다
    class FileDialog;                   // OS 파일 대화 상자가 닫힐 때까지 막는다
    class Win32SplashWindow;            // 스플래시 창의 메시지 루프(GetMessageW 가 막는다) — 기동 스레드가 몇 초씩 막혀도 창이 답한다(언리얼 FWindowsSplash)
    class LinuxSplashThread;            // X11 · Wayland 스플래시의 이벤트 루프(poll 이 막는다) — 컴포지터 핑에 늘 답한다(언리얼 FLinuxSplash)
    class AlsaAudioBackend;             // ALSA 쓰기가 장치 버퍼가 빌 때까지 막는다
    class AudioRenderThread;            // 오디오 믹스 — 장치 콜백(XAudio2 · AAudio)이 링에서 꺼내기만 하게 앞서 렌더하고, 링이 찰 때까지 막는다
    class WebAudioBackend;              // 믹서 스레드(웹 오디오 워클릿에 고정 간격으로 넣는다)
    struct PhysicsBackend;              // 물리 백엔드가 씬마다 띄우는 솔버 워커 — 2D 솔버가 공유 풀에서 교착한다. 씬 · 워커에 열쇠를 넘긴다
    class RenderThread;                 // 렌더 스레드 — 게임 스레드와 한 프레임 겹쳐 도는 고정 스레드(언리얼 RenderThread)
    class SQLConnectionPool;            // DB 드라이버 호출이 망을 막고 기다린다 — 연결 하나가 스레드 하나
    class MaterialPSOBuilder;           // PSO 생성 — 드라이버가 직렬이라 하나가 워커를 수 ms 막는다(DedicatedWorker)
    class ShaderCacheSubsystem;         // 디스크를 읽지 않는 스레드(렌더 스레드)가 기다리는 셰이더 로드 · 컴파일(DedicatedWorker)
    class TelemetrySubsystem;           // 텔레메트리 스풀 쓰기 · 올리기(DedicatedWorker)
    class TelemetryUploadSubsystem;     // 크래시 보고 올리기 — 막히는 HTTP(DedicatedWorker)
    class HTTPClient;                   // 이름 해석(getaddrinfo)(DedicatedWorker)
    class HTTP2Client;                  // 이름 해석(getaddrinfo)(DedicatedWorker)
    class ThreadedLocalStore;           // 순서 있는 디스크 쓰기 · fsync(DedicatedWorker)
    struct ThreadTestAccess;            // 테스트 · 테스트 실행기(`Core/TestFramework/ThreadTestAccess.h`) — 경합을 일부러 만든다
    namespace editor
    {
        class EditorExternalToolJob;         // 외부 도구 프로세스가 끝나기를 기다린다
        class EditorNetPlaySessionSubsystem; // 자식 프로세스 출력 파이프의 막히는 읽기 — 프로세스마다 하나
    } // namespace editor

    /**
     * @class ThreadCreationKey
     * @brief 스레드(`sw::thread` · `DedicatedWorker::start`)를 만드는 열쇠입니다. 위 주인만 만든다 — 목록 밖에서 스레드를 띄우는 코드는 컴파일되지 않는다.
     * @details 자체 스레드는 워커 수가 `TaskSubsystem` 와 따로 놀아 코어를 과포화하고 잠들며 묻는 폴링을 부른다. 그래서 스레드는 OS 를 막고 기다려야 하는
     *          주인만 만들고, 주인은 열쇠를 자기 안쪽 형식(.cpp 의 내부 상태 · `DedicatedWorker`)에 넘길 수 있다(열쇠는 복사된다).
     *          언리얼 `FRunnableThread::Create` 는 아무나 부르지만, 우리는 주인 목록을 형식으로 둔다(예전의 린트 표 `ThreadOwners.json` 자리).
     */
    class ThreadCreationKey
    {
        friend class TaskSubsystem;
        friend class AsyncLogBackend;
        friend class StandardInputReader;
        friend class ScopedProgressReport;
        friend class ThreadPoolAsyncFileIOBackend;
        friend class IocpAsyncFileIOBackend;
        friend class IOUringAsyncFileIOBackend;
        friend class IocpStreamTransport;
        friend class EpollStreamTransport;
        friend class DelayedStreamTransport;
        friend class NetEndpointThread;
        friend class WindowsFileWatcher;
        friend class LinuxFileWatcher;
        friend class ModuleCompiler;
        friend class AutomationHangWatchdog;
        friend class AutomationPerBackend;
        friend class SavedCleanupSubsystem;
        friend class FileDialog;
        friend class Win32SplashWindow;
        friend class LinuxSplashThread;
        friend class AlsaAudioBackend;
        friend class AudioRenderThread;
        friend class WebAudioBackend;
        friend struct PhysicsBackend;
        friend class RenderThread;
        friend class SQLConnectionPool;
        friend class MaterialPSOBuilder;
        friend class ShaderCacheSubsystem;
        friend class TelemetrySubsystem;
        friend class TelemetryUploadSubsystem;
        friend class HTTPClient;
        friend class HTTP2Client;
        friend class ThreadedLocalStore;
        friend struct ThreadTestAccess;
        friend class editor::EditorExternalToolJob;
        friend class editor::EditorNetPlaySessionSubsystem;
        ThreadCreationKey() {} // NOLINT(modernize-use-equals-default) — `= default` 면 C++17 집합체라 `{}` 가 private 를 비켜 간다
    };

    /**
     * @class thread
     * @brief std::thread 와 같은 모양(생성 · `join` · `detach` · `joinable` · `get_id`)이고, 시작 · 끝 · 합류 대기를 잠금 관찰자에 알립니다.
     * @details `std::jthread` 처럼 소멸 · 이동 대입이 정지를 요청하고 합류합니다. 스레드 함수가 첫 인자로 `StopToken` 을 받을 수 있으면 토큰을 넘깁니다.
     */
    class SW_API thread
    {
    public:
        using id = std::thread::id;

        /** @brief 스레드 없는 빈 객체입니다. */
        thread() noexcept = default;
        /**
         * @brief @p function 을 @p args 로 부르는 스레드를 시작합니다(std::thread 와 같이 인자를 복사해 넘긴다). 열쇠(`ThreadCreationKey`)는 허용 주인만 만든다.
         * @details @p function 이 `( StopToken, args... )` 로 불릴 수 있으면 첫 인자로 이 스레드의 정지 토큰을 넘긴다(`std::jthread` 와 같은 규칙).
         *          그렇지 않고 `( args..., StopToken )` 로 불릴 수 있으면 마지막에 넘긴다 — 멤버 함수(`sw::thread( key, &X::run, this )`, `run( StopToken )`)가 람다 없이 받는다.
         */
        template <typename TFunction, typename... TArgs>
        explicit thread( ThreadCreationKey, TFunction&& function, TArgs&&... args )
            : _stopSource{}
            , _thread{ startThread( _stopSource.getToken(), std::forward<TFunction>( function ), std::forward<TArgs>( args )... ) }
        {
        }
        /** @brief 합류할 스레드가 있으면 정지를 요청하고 합류합니다(`std::jthread` 와 같이). */
        ~thread() { stopAndJoin(); }

        thread( const thread& )            = delete;
        thread& operator=( const thread& ) = delete;
        thread( thread&& other ) noexcept  = default;
        /** @brief 지금 스레드에 정지를 요청하고 합류한 뒤 @p other 의 스레드를 넘겨받습니다. */
        thread& operator=( thread&& other ) noexcept
        {
            if ( this != &other )
            {
                stopAndJoin();
                _stopSource = std::move( other._stopSource );
                _thread     = std::move( other._thread );
            }
            return *this;
        }

        /**
         * @brief 스레드가 끝나기를 기다립니다. 기다리는 동안은 잠금 관찰자에 그 스레드의 합류 키를 기다리는 잠금 시도로 보입니다.
         * @details 로더 락을 쥔 채 부르면(Windows `DllMain` · 모듈 정적 소멸자) 단언하고 스레드를 뗀다 — 기다리면 영원히 멈춘다.
         */
        void join();
        /** @brief 스레드를 뗍니다. 정지 토큰은 계속 유효합니다(칸을 스레드도 가진다). */
        void detach() { _thread.detach(); }
        /** @brief 합류할 스레드가 있으면 true 입니다. */
        bool joinable() const noexcept { return _thread.joinable(); }
        /** @brief 스레드 식별자입니다. 없으면 기본값입니다. */
        id get_id() const noexcept { return _thread.get_id(); }

        /** @brief 스레드에 정지를 요청합니다. 스레드가 없으면 아무것도 하지 않습니다. 스레드 함수는 토큰(`isStopRequested`)으로 읽습니다. */
        void request_stop() noexcept { _stopSource.requestStop(); }
        /** @brief 이 스레드의 정지 토큰입니다. 스레드가 없으면 묶이지 않은 토큰입니다. */
        StopToken get_stop_token() const noexcept { return _stopSource.getToken(); }

        /**
         * @brief 이 프로세스가 쓸 수 있는 논리 프로세서 수입니다(최소 1). 워커 풀 크기와 사양 조사는 이 값을 씁니다.
         * @details `std::thread::hardware_concurrency` 는 기계 전체를 세어 친화도 · Job Object(부하 검증의 하드웨어 흉내 `py -3 -m Scripts load`) ·
         *          컨테이너 CPU 제한을 보지 못한다. Windows 는 프로세스 친화도 마스크, 리눅스는 `sched_getaffinity` 의 비트 수이고, 못 읽으면 기계 전체 값이다.
         */
        static uint32 getUsableProcessorCount();

    private:
        /** @brief 스레드를 띄웁니다. 함수가 정지 토큰을 첫 인자로(아니면 마지막 인자로) 받을 수 있으면 그 자리에 토큰을 넣습니다. */
        template <typename TFunction, typename... TArgs>
        static std::thread startThread( const StopToken& stopToken, TFunction&& function, TArgs&&... args )
        {
            if constexpr ( std::is_invocable_v<std::decay_t<TFunction>, StopToken, std::decay_t<TArgs>...> )
            {
                return std::thread{ &thread::runThread<std::decay_t<TFunction>, StopToken, std::decay_t<TArgs>...>, std::forward<TFunction>( function ),
                                    stopToken, std::forward<TArgs>( args )... };
            }
            else if constexpr ( std::is_invocable_v<std::decay_t<TFunction>, std::decay_t<TArgs>..., StopToken> )
            {
                return std::thread{ &thread::runThread<std::decay_t<TFunction>, std::decay_t<TArgs>..., StopToken>, std::forward<TFunction>( function ),
                                    std::forward<TArgs>( args )..., stopToken };
            }
            else
            {
                return std::thread{ &thread::runThread<std::decay_t<TFunction>, std::decay_t<TArgs>...>, std::forward<TFunction>( function ), std::forward<TArgs>( args )... };
            }
        }

        template <typename TFunction, typename... TArgs>
        static void runThread( TFunction function, TArgs... args )
        {
            notifyStarted();
            std::invoke( std::move( function ), std::move( args )... );
            notifyExiting();
        }

        /** @brief 합류할 스레드가 있으면 정지를 요청하고 합류합니다. 소멸자와 이동 대입이 부릅니다. */
        void stopAndJoin() noexcept
        {
            if ( _thread.joinable() == false )
                return;
            request_stop();
            join();
        }

        /** @brief 새 스레드에서 부릅니다 — 관찰자에 자기 합류 키를 잡았다고 알립니다. */
        static void notifyStarted();
        /** @brief 끝나는 스레드에서 부릅니다 — 자기 합류 키를 놓았다고 알립니다. */
        static void notifyExiting();

    private:
        StopSource  _stopSource{}; ///< 정지 요청 원천. 스레드의 토큰이 이 칸을 읽는다. `_thread` 보다 먼저 선언한다 — 생성자가 이 원천으로 토큰을 만든다
        std::thread _thread;
    };

    /**
     * @struct ThreadUtil
     * @brief 지금 스레드를 재우거나 양보합니다(전부 static). `std::this_thread` 를 부르는 쪽마다 `std::chrono` 단위를 고르지 않게 단위를 이름에 둔다(언리얼 `FPlatformProcess::Sleep`).
     * @details 기다림은 되도록 이벤트(퓨텍스 · 조건 변수 · 태스크 스테이지)로 한다 — 이것은 폴링이 맞는 자리(장치 · 소켓 대기, 회선 흉내 지연, 스핀 뒤 물러나기)만 쓴다.
     */
    struct ThreadUtil
    {
        /** @brief @p milliseconds 만큼 재웁니다. */
        static void sleepForMilliseconds( int64 milliseconds ) { std::this_thread::sleep_for( std::chrono::milliseconds( milliseconds ) ); }
        /** @brief @p microseconds 만큼 재웁니다. */
        static void sleepForMicroseconds( int64 microseconds ) { std::this_thread::sleep_for( std::chrono::microseconds( microseconds ) ); }
        /** @brief @p seconds(소수)만큼 재웁니다. */
        static void sleepForSeconds( float64 seconds ) { std::this_thread::sleep_for( std::chrono::duration<float64>( seconds ) ); }
        /** @brief 남은 시간 조각을 다른 스레드에 넘깁니다. */
        static void yield() { std::this_thread::yield(); }
        /**
         * @brief 지금 스레드를 가장 높은 우선순위로 올립니다(언리얼 `TPri_TimeCritical`). 기한이 있는 짧은 일(오디오 렌더)만 씁니다.
         * @details 권한이 없는 환경(리눅스 일반 사용자) · 우선순위가 없는 웹에서는 그대로 둔다 — 우선순위는 힌트이고 올리지 못해도 동작은 같다.
         */
        static SW_API void setCurrentThreadTimeCritical();
    };
} // namespace sw
