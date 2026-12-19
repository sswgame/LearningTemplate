#include "pch.h"

#include "Core/Concurrency/thread.h"

#include "Core/Concurrency/mutex.h"

#include <cfenv>
#if defined( SW_X64 )
    #include <xmmintrin.h>
#elif defined( SW_ARM64 ) && defined( _MSC_VER )
    #include <float.h>
#endif

#if defined( SW_PLATFORM_WINDOWS )
    #include "Core/Base/PlatformOSHeaders.h"
#elif defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID ) || defined( SW_PLATFORM_WEB )
    #include <sched.h>
    #include <signal.h>
    #include <sys/mman.h>
    #include <sys/resource.h>
#else
    #error "Unsupported platform"
#endif

namespace sw
{
    namespace
    {
        struct ThreadInternal
        {
#if defined( SW_PLATFORM_WINDOWS )
            /** @brief PEB 안 `LoaderLock`(RTL_CRITICAL_SECTION*)의 위치입니다. 64비트 PEB 의 배치(x64 · ARM64 같음)이며 공개 헤더에는 이름이 없다. */
            static constexpr size_t kPebLoaderLockOffset = 0x110;
            /** @brief TEB 안 `ProcessEnvironmentBlock` 의 위치입니다(64비트). */
            static constexpr uint32 kTebProcessEnvironmentBlockOffset = 0x60;
            /**
             * @brief 넘친 뒤 핸들러가 쓸 스택 영역입니다(`SetThreadStackGuarantee`).
             * @details 미니덤프 · 심볼 변환 · 8 KB 문자열 버퍼가 차례로 들어가는 크기입니다. 실측으로 64 KB 에서 덤프가 온전합니다.
             */
            static constexpr ULONG kStackGuaranteeBytes = 64 * 1024;
#elif defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
            /**
             * @brief 대체 시그널 스택의 크기입니다.
             * @details 스택 오버플로로 생긴 SIGSEGV 는 바닥난 스택 위에서 핸들러를 돌릴 수 없어 SA_ONSTACK 으로 이 스택에서 돌린다. 최신 glibc 의
             *          SIGSTKSZ 는 sysconf() 를 불러 상수가 아니라 넉넉한 고정 크기를 쓴다. 리포트 경로가 스택에 올리는 것은 StringBuilder<8192> 와
             *          DeepCallStack(64 프레임) 정도이고 나머지는 힙이다.
             */
            static constexpr size_t kSignalStackSize = 128 * 1024;
            /** @brief 익명 `mmap` 이 받는 파일 기술자 자리입니다(파일 없음). */
            static constexpr int32 kAnonymousMappingFile = -1;

            /**
             * @brief 이 스레드의 대체 시그널 스택입니다. 스레드가 끝날 때 스택을 끄고 돌려준다.
             * @details Memory(층 2) 아래라 `MemoryBlock` 대신 `mmap` 으로 받는다.
             */
            struct SignalStackHolder
            {
                void* _pStack{ nullptr };

                ~SignalStackHolder() { release(); }

                void release()
                {
                    if ( _pStack == nullptr )
                        return;
                    stack_t disableStack{};
                    disableStack.ss_flags = SS_DISABLE;
                    sigaltstack( &disableStack, nullptr );
                    munmap( _pStack, kSignalStackSize );
                    _pStack = nullptr;
                }
            };
#elif defined( SW_PLATFORM_WEB )
            // 웹은 크래시 스택을 깔 것이 없다(`ThreadCrashStack::initializeCurrentThread`)
#else
    #error "Unsupported platform"
#endif

            /** @brief 이 스레드가 로더 락을 쥐고 있으면(DllMain · DLL 언로드 중의 정적 소멸자) true 입니다. 리눅스는 늘 false 입니다. */
            static bool isLoaderLockHeldByThisThread()
            {
#if defined( SW_PLATFORM_WINDOWS )
    #if defined( SW_X64 )
                const uint8* pPeb = reinterpret_cast<const uint8*>( __readgsqword( kTebProcessEnvironmentBlockOffset ) );
    #else
                const uint8* pPeb = reinterpret_cast<const uint8*>( __readx18qword( kTebProcessEnvironmentBlockOffset ) );
    #endif
                const RTL_CRITICAL_SECTION* pLoaderLock = *reinterpret_cast<RTL_CRITICAL_SECTION* const*>( pPeb + kPebLoaderLockOffset );
                return pLoaderLock != nullptr && reinterpret_cast<uintptr_t>( pLoaderLock->OwningThread ) == static_cast<uintptr_t>( GetCurrentThreadId() );
#elif defined( SW_PLATFORM_POSIX )
                return false;
#else
    #error "Unsupported platform"
#endif
            }

            /** @brief 스레드 @p threadID 의 합류 키입니다. 홀수라 정렬된 `mutex` 주소와 겹치지 않는다. */
            static void* getJoinKey( std::thread::id threadID )
            {
                return reinterpret_cast<void*>( ( std::hash<std::thread::id>{}( threadID ) << 1 ) | 1 );
            }

            // 합류 사건 셋을 잠금 관찰자에 알린다. 배포에는 관찰자가 없어 빈 함수다.
#if defined( SW_DO_CHECKS )
            static void notifyAttempt( void* pKey ) { mutex::notifyLockObserver( &LockObserver::_pRecordAttempt, pKey, LockAccess::Exclusive ); }
            static void notifyAcquired( void* pKey ) { mutex::notifyLockObserver( &LockObserver::_pRecordAcquired, pKey, LockAccess::Exclusive ); }
            static void notifyReleased( void* pKey ) { mutex::notifyLockObserver( &LockObserver::_pRecordReleased, pKey, LockAccess::Exclusive ); }
#else
            static void notifyAttempt( void* /*pKey*/ ) {}
            static void notifyAcquired( void* /*pKey*/ ) {}
            static void notifyReleased( void* /*pKey*/ ) {}
#endif
        };

#if defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
        thread_local ThreadInternal::SignalStackHolder t_signalStack{}; // `sigaltstack` 은 스레드마다다
#endif
    } // namespace
} // namespace sw

namespace sw
{
    void thread::join()
    {
        if ( ThreadInternal::isLoaderLockHeldByThisThread() )
        {
            // 로더 락 안의 join 은 끝나는 스레드가 같은 락을 기다려 영원히 멈춘다 — 단언하고 떼어 프로세스를 살린다.
            SW_ASSERT( false && "thread::join under the loader lock (DllMain or a module static destructor) - join from an owner with explicit lifetime" );
            _thread.detach();
            return;
        }
        void* const pKey = ThreadInternal::getJoinKey( _thread.get_id() );
        ThreadInternal::notifyAttempt( pKey );
        _thread.join();
        ThreadInternal::notifyAcquired( pKey );
        ThreadInternal::notifyReleased( pKey );
    }

    void ThreadUtil::setCurrentThreadTimeCritical()
    {
#if defined( SW_PLATFORM_WINDOWS )
        (void)SetThreadPriority( GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL ); // 힌트다(선언 설명)
#elif defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
        constexpr int32 kAudioPriority = -16;                 // Android `THREAD_PRIORITY_AUDIO`. 0 번(자기)의 nice 는 리눅스에서 스레드마다다
        (void)setpriority( PRIO_PROCESS, 0, kAudioPriority ); // 힌트다(선언 설명)
#elif defined( SW_PLATFORM_WEB )
        // 브라우저 워커에는 우선순위가 없다
#else
    #error "Unsupported platform"
#endif
    }

    void ThreadUtil::setSimulationFloatingPointMode()
    {
        (void)std::fesetround( FE_TONEAREST );
#if defined( SW_X64 )
        constexpr uint32 kFlushToZero      = 0x8000; // MXCSR FTZ
        constexpr uint32 kFlushInputToZero = 0x0040; // MXCSR DAZ
        _mm_setcsr( _mm_getcsr() & ~( kFlushToZero | kFlushInputToZero ) );
#elif defined( SW_ARM64 ) && defined( _MSC_VER )
        unsigned int control = 0;
        (void)_controlfp_s( &control, _DN_SAVE, _MCW_DN );
#elif defined( SW_ARM64 )
        constexpr uint64 kFlushToZero = uint64{ 1 } << 24; // FPCR FZ
        uint64           control      = 0;
        __asm__( "mrs %0, fpcr" : "=r"( control ) );
        control &= ~kFlushToZero;
        __asm__( "msr fpcr, %0" : : "r"( control ) ); // 출력 없는 asm 은 GCC · Clang 이 지우지 않는다(암묵 volatile)
#endif
        // 웹(wasm)은 비정규 수 모드가 IEEE 그대로로 고정이다.
    }

    void ThreadCrashStack::initializeCurrentThread()
    {
#if defined( SW_PLATFORM_WINDOWS )
        ULONG guaranteeBytes = ThreadInternal::kStackGuaranteeBytes;
        SetThreadStackGuarantee( &guaranteeBytes );
#elif defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
        if ( t_signalStack._pStack != nullptr )
            return;
        void* const pStack = mmap( nullptr, ThreadInternal::kSignalStackSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, ThreadInternal::kAnonymousMappingFile, 0 );
        if ( pStack == MAP_FAILED )
        {
            SW_LOW_LEVEL_WARNING_ID( "PosixCrashHandler.SigaltstackFailedStackOverflow", "mmap failed - a stack overflow on this thread will not be reported" );
            return;
        }
        stack_t signalStack{};
        signalStack.ss_sp    = pStack;
        signalStack.ss_size  = ThreadInternal::kSignalStackSize;
        signalStack.ss_flags = 0;
        if ( sigaltstack( &signalStack, nullptr ) != 0 )
        {
            munmap( pStack, ThreadInternal::kSignalStackSize );
            SW_LOW_LEVEL_WARNING_ID( "PosixCrashHandler.SigaltstackFailedStackOverflow", "sigaltstack failed - a stack overflow on this thread will not be reported" );
            return;
        }
        t_signalStack._pStack = pStack;
#elif defined( SW_PLATFORM_WEB )
        // 웹(wasm32)은 시그널이 없어 깔 것이 없다. 스택 오버플로는 wasm 트랩(JS 예외)이다.
#else
    #error "Unsupported platform"
#endif
    }

    void ThreadCrashStack::releaseCurrentThread()
    {
#if defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
        t_signalStack.release();
#elif defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_WEB )
        // Windows 의 보장 영역은 스레드와 함께 사라지고, 웹은 깐 것이 없다
#else
    #error "Unsupported platform"
#endif
    }

    thread::StartName thread::makeStartName( const utf8* pName )
    {
        if ( pName == nullptr || pName[0] == '\0' )
            SW_LOW_LEVEL_FATAL( "sw::thread 에 이름이 없다 - 디버거 · 프로파일러 · 크래시 보고가 같은 이름으로 보도록 생성자에 이름을 준다" );
        StartName name;
        ThreadName::copyTruncatedAtCharacter( pName, name._arrText, ThreadName::kMaxLength );
        return name;
    }

    void thread::notifyStarted( const utf8* pName )
    {
        ThreadName::setCurrentThreadName( pName );
        ThreadCrashStack::initializeCurrentThread();
        ThreadUtil::setSimulationFloatingPointMode();
        ThreadInternal::notifyAcquired( ThreadInternal::getJoinKey( std::this_thread::get_id() ) );
    }

    void thread::notifyExiting()
    {
        ThreadInternal::notifyReleased( ThreadInternal::getJoinKey( std::this_thread::get_id() ) );
    }
} // namespace sw
