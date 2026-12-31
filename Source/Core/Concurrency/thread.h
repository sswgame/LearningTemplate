/**
 * @file thread.h
 * @brief 합류(join) 대기를 잠금 관찰자(교착 검출기)에 알리는 std::thread 래퍼입니다.
 * @details `sw::mutex` 가 잠금 대기를 알리듯, 이 래퍼는 "스레드가 끝나기를 기다림" 을 같은 관찰자(`LockListener`)에 알린다.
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
#include "Core/Base/Macros.h"
#include "Core/Base/PassKey.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/StopToken.h"

#include <functional>
#include <thread>

#if defined( SW_X64 ) && defined( SW_PLATFORM_WINDOWS )
    #include <emmintrin.h> // `ThreadUtil::pauseCPU` 의 _mm_pause
#endif

namespace sw
{
    enum class MemoryTag : uint8; // 할당 태그(Core/Memory/MemoryTag.h) — 칸 하나라 앞 선언으로 된다. 읽고 거는 것은 thread.cpp 다

    // 스레드를 만들 수 있는 주인들 — `ThreadCreationKey` 의 친구다(OS 를 막고 기다려야 하는 곳만. 계산 · 짧은 IO 는 `EngineThreadAccess::parallelFor` · 태스크 · 태스크 그룹).
    class TaskSubsystem;        // 작업 풀의 워커 — 엔진의 나머지 병렬 일은 모두 여기로 간다
    class AsyncLogBackend;      // 로그 쓰기 — 작업 풀이 막히거나 멈춘 때(교착 · 크래시 직전)에도 나가야 한다
    class StandardInputReader;  // 표준 입력의 막히는 읽기
    class ScopedProgressReport; // 느린 길(셰이더 컴파일 · 링크)을 막고 기다리는 동안 간격마다 한 줄 — 기다리는 쪽이 워커일 수 있다
    // 위 층 주인과 테스트(`Framework/ThreadTestAccess.h`)는 층마다 `PassKeyAccess<ThreadCreationKey>` 를 물려받은 접근 형식이 친구 목록을 든다
    // (`Foundation/Base/FoundationThreadAccess.h` · `Engine/Base/EngineThreadAccess.h` 꼴). Core 는 위 층 형식 이름을 모른다.

    /**
     * @struct ThreadUtil
     * @brief 지금 스레드에 하는 일 모음입니다(전부 static): 양보 · 식별자 · OS 이름 · 우선순위 · 부동소수 모드 · 크래시 스택.
     * @details 재우기는 시계의 일이라 `MonotonicClock::sleep` · `sleepUntil` 이다.
     *          스레드 이름은 OS 하나에만 둔다: 디버거(Visual Studio · gdb)와 외부 프로파일러(Tracy 는 Windows 에서 `GetThreadDescription`, 리눅스에서
     *          `/proc/self/task/<tid>/comm` 을 읽는다)가 같은 이름을 보고, 프로파일러를 켜기 전에 만든 스레드도 이름이 붙어 있다.
     */
    struct ThreadUtil
    {
        /** @brief 남은 시간 조각을 다른 스레드에 넘깁니다. */
        static void yield() { std::this_thread::yield(); }
        /** @brief 지금 스레드의 식별자입니다(`thread::get_id` 와 견준다). 어느 스레드도 아닌 값은 `thread::id{}` 입니다(`thread::id` 는 `std::thread::id` 다). */
        static std::thread::id getCurrentThreadID() noexcept { return std::this_thread::get_id(); }
        /**
         * @brief 스핀 대기 중에 CPU 에 "기다리는 중" 이라고 알려 줍니다(Pause/Yield).
         * @details
         * - x64: `PAUSE`(`_mm_pause`). 스핀 루프가 파이프라인을 헛돌리는 것을 줄여 전력을 아끼고, 루프를 빠져나올 때
         *   생기는 메모리 순서 위반 페널티를 없앱니다. 같은 코어의 다른 하이퍼스레드에 자원을 양보하는 효과도 있습니다.
         * - arm64: `yield`. 같은 코어를 나눠 쓰는 다른 스레드에 양보하라는 힌트입니다.
         * - wasm: 스핀 힌트 명령이 없어 아무 일도 하지 않습니다(브라우저 메인 스레드는 스핀하지 않고, 워커 스핀은 짧다).
         */
        static SW_INLINE void pauseCPU() noexcept
        {
#if defined( SW_X64 )
    #if defined( SW_PLATFORM_WINDOWS )
            _mm_pause(); // MSVC intrinsic
    #elif defined( SW_PLATFORM_POSIX )
            __builtin_ia32_pause(); // Clang/GCC 내장 함수
    #else
        #error "Unsupported platform"
    #endif
#elif defined( SW_ARM64 )
    #if defined( SW_PLATFORM_WINDOWS )
            __yield(); // MSVC intrinsic
    #elif defined( SW_PLATFORM_POSIX )
            asm volatile( "yield" ::: "memory" );
    #else
        #error "Unsupported platform"
    #endif
#elif !defined( SW_WASM32 )
    #error "Unsupported architecture"
#endif
        }
        /**
         * @brief 스레드 @p threadID 를 로그 · 보고에 적는 수입니다(`std::hash<thread::id>`). 레이스 · 교착 보고와 GL 컨텍스트 로그가 같은 값을 써야 서로 맞춰 볼 수 있다.
         */
        static uint64 getThreadNumber( std::thread::id threadID ) { return static_cast<uint64>( std::hash<std::thread::id>{}( threadID ) ); }
        /** @brief 지금 스레드의 `getThreadNumber` 입니다. */
        static uint64 getCurrentThreadNumber() { return getThreadNumber( getCurrentThreadID() ); }
        /**
         * @brief 지금 스레드를 가장 높은 우선순위로 올립니다(언리얼 `TPri_TimeCritical`). 기한이 있는 짧은 일(오디오 렌더)만 씁니다.
         * @details 권한이 없는 환경(리눅스 일반 사용자) · 우선순위가 없는 웹에서는 그대로 둔다 — 우선순위는 힌트이고 올리지 못해도 동작은 같다.
         */
        static SW_API void setCurrentThreadTimeCritical();
        /**
         * @brief 지금 스레드의 부동소수 모드를 시뮬레이션 기준(가까운 값 반올림, 비정규 수 유지 — FTZ · DAZ 끔)으로 맞춥니다. 모든 `thread` 가 시작할 때, 메인 스레드는 작업 풀이 설 때 부릅니다.
         * @details 워커마다 모드가 다르면 같은 일을 어느 워커가 돌았는지에 따라 결과가 갈린다(Jolt Docs/Architecture.md "Deterministic Simulation"). 비정규 수를 유지하는 쪽인
         *          까닭은 웹(wasm)이 그 모드를 바꿀 수 없어 모든 플랫폼이 같은 값을 내는 쪽이 그것뿐이어서다. 드라이버 · 서드파티가 바꾼 스레드 모드도 되돌린다.
         */
        static SW_API void setSimulationFloatingPointMode();

        /** @brief 엔진이 드는 이름 길이 상한입니다(Windows 의 64 단위 칸에서 종료 문자를 뺀 바이트. 63 바이트 UTF-8 은 63 단위 UTF-16 안에 든다). OS 상한이 더 작으면 거기에 맞춰 자른다. */
        static constexpr uint32 kMaxNameLength = 63;
        /**
         * @brief 지금 스레드의 OS 이름을 @p pName 으로 둡니다. nullptr · 빈 문자열이면 아무것도 하지 않습니다.
         * @details 상한보다 길면 플랫폼마다 같은 규칙(UTF-8 글자 경계)으로 자른다. 다른 스레드의 이름은 바꾸지 않습니다(그 스레드가 스스로 붙입니다).
         *          `thread` 는 진입점에서 스스로 붙이므로 스레드 함수는 부르지 않는다.
         */
        static SW_API void setCurrentThreadName( const utf8* pName );
        /**
         * @brief 지금 스레드의 OS 이름을 @p pOutName(UTF-8, 종료 문자 포함 @p capacity 바이트)에 씁니다.
         * @return 이름이 붙어 있어 썼으면 true 입니다. 이름이 없거나 읽지 못하면 false 이고 @p pOutName 은 빈 문자열입니다.
         * @note 스레드마다 한 번 읽을 용도입니다(Windows 는 `GetThreadDescription` 이 힙에 문자열을 만든다). 프레임 경로에서 부르지 않습니다.
         */
        [[nodiscard]] static SW_API bool tryGetCurrentThreadName( utf8* pOutName, uint32 capacity );

        /**
         * @brief 지금 스레드에서 스택 오버플로가 나도 크래시 보고를 쓸 수 있게 준비합니다.
         * @details 스택 오버플로는 스택이 바닥난 채로 핸들러에 들어옵니다. 준비가 없으면 핸들러가 첫 호출에서 다시 넘쳐 **아무것도 남기지
         *          못합니다**(실측: 덤프 파일 0 바이트). Windows 는 `SetThreadStackGuarantee` 로 넘친 뒤에 쓸 영역을 남겨 두고, POSIX 는
         *          이 스레드 전용 대체 시그널 스택을 깝니다. `sigaltstack` 은 스레드마다라 `CrashHandler::install` 을 부른 스레드만으로는 덮이지 않습니다.
         *          핸들러 설치 전에 불러도 됩니다(로거 작업 스레드가 그렇다). 두 번 불러도 됩니다. 크래시 보고(Diagnostics)보다 아래 층이라 보고기를 몰라도 된다.
         *          `thread` 는 진입점에서 스스로 부르므로, 손으로 부르는 곳은 `thread` 밖의 스레드 곧 본 스레드(`CrashHandler::install`)뿐이다.
         */
        static SW_API void initializeCurrentThreadCrashStack();
        /**
         * @brief 지금 스레드의 크래시 스택 준비를 정리합니다(POSIX 는 대체 스택을 끄고 돌려줍니다, Windows 는 할 일이 없습니다).
         * @details `CrashHandler::uninstall`(마지막 처리기)이 부른 스레드의 것을 정리합니다. 다른 스레드의 것은 그 스레드가 끝날 때 돌려줍니다.
         */
        static SW_API void releaseCurrentThreadCrashStack();

        /**
         * @brief 다른 스레드가 이 스레드의 창에 보낸(`SendMessage`) 메시지만 처리합니다. 입력 · 타이머처럼 큐에 쌓인 메시지는 건드리지 않습니다. 창이 없는 플랫폼은 할 일이 없습니다.
         * @details 창을 가진 스레드가 렌더 스레드나 스왑체인을 짓는 스레드를 막고 기다리는 동안 부른다. DXGI · Vulkan 드라이버는 스왑체인을 만들거나 표시할 때 그 창에 메시지를 보낼 수 있고,
         *          창 스레드가 처리하지 않으면 둘이 서로를 기다린다. 창 처리기는 상태만 적으므로 기다리는 도중에 불려도 된다.
         *          출처: https://registry.khronos.org/vulkan/specs/latest/man/html/vkCreateWin32SurfaceKHR.html ("make sure their message pump is actively running. Failing to do so may result in deadlocks"),
         *          https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/d3d10-graphics-programming-guide-dxgi ("Multithread Considerations"),
         *          https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-peekmessagew (`PM_QS_SENDMESSAGE`)
         */
        static SW_API void dispatchSentWindowMessages();
    };

    /**
     * @class ThreadCreationKey
     * @brief 스레드(`sw::thread` · `DedicatedWorker::start`)를 만드는 열쇠입니다. 위 주인만 만든다 — 목록 밖에서 스레드를 띄우는 코드는 컴파일되지 않는다.
     * @details 자체 스레드는 워커 수가 `TaskSubsystem` 와 따로 놀아 코어를 과포화하고 잠들며 묻는 폴링을 부른다. 그래서 스레드는 OS 를 막고 기다려야 하는
     *          주인만 만들고, 주인은 열쇠를 자기 안쪽 형식(.cpp 의 내부 상태 · `DedicatedWorker`)에 `const ThreadCreationKey&` 로 넘길 수 있다.
     *          복사 · 이동 · 대입은 바탕(`PassKey`)이 막아 받은 쪽이 열쇠를 멤버에 두고 나중에 스레드를 띄울 수 없다(만드는 쪽은 임시로만 만든다).
     *          언리얼 `FRunnableThread::Create` 는 아무나 부르지만, 우리는 주인 목록을 형식으로 둔다(예전에는 린트 표가 들던 목록).
     */
    class ThreadCreationKey : public PassKey
    {
        friend class TaskSubsystem;
        friend class AsyncLogBackend;
        friend class StandardInputReader;
        friend class ScopedProgressReport;
        friend class PassKeyAccess<ThreadCreationKey>; // 위 층 · 테스트의 접근 형식
        explicit ThreadCreationKey() = default;
    };

    /**
     * @class thread
     * @brief std::thread 와 같은 모양(생성 · `join` · `detach` · `joinable` · `get_id`)이고, 시작 · 끝 · 합류 대기를 잠금 관찰자에 알립니다.
     * @details `std::jthread` 처럼 소멸 · 이동 대입이 정지를 요청하고 합류합니다. 스레드 함수가 첫 인자로 `StopToken` 을 받을 수 있으면 토큰을 넘깁니다.
     *          새 스레드는 만든 스레드의 할당 태그에서 시작한다. 스레드 함수마다 태그를 인자로 받아 걸던 때는 빠뜨린 스레드의 할당이 `Unknown` 으로 새었다.
     */
    class SW_API thread
    {
    public:
        /** @brief 스레드 식별자 형식입니다. 지금 스레드의 값은 `ThreadUtil::getCurrentThreadID` 가 준다. */
        using id = std::thread::id;

        /** @brief 스레드 없는 빈 객체입니다. */
        thread() noexcept = default;
        /**
         * @brief 이름이 @p pName 인 스레드를 시작해 @p function 을 @p args 로 부릅니다(std::thread 와 같이 인자를 복사해 넘긴다). 열쇠(`ThreadCreationKey`)는 허용 주인만 만든다.
         * @details 이름은 필수다. 진입점이 OS 이름(`ThreadUtil::setCurrentThreadName`)으로 붙여 디버거 · 프로파일러 · 크래시 보고가 같은 이름을 본다(언리얼 `FRunnableThread::Create` 의 ThreadName).
         *          글은 생성 때 복사하므로 부르는 쪽 버퍼(`Worker 3` 처럼 지은 이름)가 먼저 사라져도 된다. 비었거나 nullptr 이면 멈춘다.
         *          @p function 이 `( StopToken, args... )` 로 불릴 수 있으면 첫 인자로 이 스레드의 정지 토큰을 넘긴다(`std::jthread` 와 같은 규칙).
         *          그렇지 않고 `( args..., StopToken )` 로 불릴 수 있으면 마지막에 넘긴다 — 멤버 함수(`sw::thread( key, "Name", &X::run, this )`, `run( StopToken )`)가 람다 없이 받는다.
         */
        template <typename TFunction, typename... TArgs>
        explicit thread( const ThreadCreationKey&, const utf8* pName, TFunction&& function, TArgs&&... args )
            : _stopSource{}
            , _thread{ startThread( makeStartContext( pName ), _stopSource.getToken(), std::forward<TFunction>( function ), std::forward<TArgs>( args )... ) }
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
        // 쓸 수 있는 프로세서 수는 `Process::getUsableProcessorCount` 다(컨트롤 그룹 CPU 몫을 읽어 이 층 위에 있다).

    private:
        /** @brief 진입점에 값으로 넘기는 것 — 스레드 이름 사본(`ThreadUtil::kMaxNameLength` 바이트 + 종료 문자)과 만든 스레드의 할당 태그입니다. */
        struct StartContext
        {
            utf8      _arrName[ThreadUtil::kMaxNameLength + 1]{};
            MemoryTag _memoryTag{};
        };

        /** @brief @p pName 의 사본과 지금 스레드의 할당 태그를 담습니다. 이름이 비었거나 nullptr 이면 멈춥니다(이름 없는 스레드를 두지 않는다). */
        static StartContext makeStartContext( const utf8* pName );

        /** @brief 스레드를 띄웁니다. 함수가 정지 토큰을 첫 인자로(아니면 마지막 인자로) 받을 수 있으면 그 자리에 토큰을 넣습니다. */
        template <typename TFunction, typename... TArgs>
        static std::thread startThread( const StartContext& context, const StopToken& stopToken, TFunction&& function, TArgs&&... args )
        {
            if constexpr ( std::is_invocable_v<std::decay_t<TFunction>, StopToken, std::decay_t<TArgs>...> )
            {
                return std::thread{ &thread::runThread<std::decay_t<TFunction>, StopToken, std::decay_t<TArgs>...>, context, std::forward<TFunction>( function ),
                                    stopToken, std::forward<TArgs>( args )... };
            }
            else if constexpr ( std::is_invocable_v<std::decay_t<TFunction>, std::decay_t<TArgs>..., StopToken> )
            {
                return std::thread{ &thread::runThread<std::decay_t<TFunction>, std::decay_t<TArgs>..., StopToken>, context, std::forward<TFunction>( function ),
                                    std::forward<TArgs>( args )..., stopToken };
            }
            else
            {
                return std::thread{ &thread::runThread<std::decay_t<TFunction>, std::decay_t<TArgs>...>, context, std::forward<TFunction>( function ), std::forward<TArgs>( args )... };
            }
        }

        template <typename TFunction, typename... TArgs>
        static void runThread( StartContext context, TFunction function, TArgs... args )
        {
            notifyStarted( context );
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

        /** @brief 새 스레드에서 부릅니다. 만든 쪽의 할당 태그를 걸고, 이름을 OS 에 붙이고, 크래시 스택(`ThreadUtil::initializeCurrentThreadCrashStack`)을 깔고, 관찰자에 자기 합류 키를 잡았다고 알립니다. */
        static void notifyStarted( const StartContext& context );
        /** @brief 끝나는 스레드에서 부릅니다 — 자기 합류 키를 놓았다고 알립니다. */
        static void notifyExiting();

    private:
        StopSource  _stopSource{}; ///< 정지 요청 원천. 스레드의 토큰이 이 칸을 읽는다. `_thread` 보다 먼저 선언한다 — 생성자가 이 원천으로 토큰을 만든다
        std::thread _thread;
    };
} // namespace sw
