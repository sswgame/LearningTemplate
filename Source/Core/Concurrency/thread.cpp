#include "pch.h"

#include "Core/Concurrency/thread.h"

#include "Core/Base/CharUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Memory/Memory.h"

#include <cfenv>
#if defined( SW_X64 )
    #include <xmmintrin.h>
#elif defined( SW_ARM64 ) && defined( _MSC_VER )
    #include <float.h>
#endif

#if defined( SW_PLATFORM_WEB )
    #include <emscripten/threading.h>
#endif

#if defined( SW_PLATFORM_WINDOWS )
    #include "Core/Base/PlatformOSHeaders.h"
#elif defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID ) || defined( SW_PLATFORM_WEB )
    #include <pthread.h>
    #include <sched.h>
    #include <signal.h>
    #include <sys/mman.h>
    #include <sys/resource.h>
#else
    #error "Unsupported platform"
#endif

#if defined( SW_PLATFORM_WEB )
// 본문은 Core/Concurrency/Web/WebThreadPool.js(Emscripten JS 라이브러리)다.
extern "C"
{
    int  swWebThreadPoolHasIdleWorker();
    void swWebThreadPoolAddWorker();
}
#endif

namespace sw
{
    namespace
    {
        struct threadInternal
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
             *          CallStackCapture::DeepStack(64 프레임) 정도이고 나머지는 힙이다.
             */
            static constexpr size_t kSignalStackSize = 128 * 1024;
            /** @brief 익명 `mmap` 이 받는 파일 기술자 자리입니다(파일 없음). */
            static constexpr int32 kAnonymousMappingFile = -1;
            /** @brief OS 가 받는 스레드 이름 길이 상한입니다(리눅스 `comm` 은 종료 문자 포함 16 바이트). */
            static constexpr uint32 kMaxPosixNameLength = 15;

            /**
             * @brief 이 스레드의 대체 시그널 스택입니다. 스레드가 끝날 때 스택을 끄고 돌려준다.
             * @details 크래시 보고가 깨진 힙에 기대지 않게 할당기를 거치지 않고 `mmap` 으로 받는다.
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
            // 웹은 크래시 스택을 깔 것이 없다(`ThreadUtil::initializeCurrentThreadCrashStack`)

            /**
             * @brief 만들 스레드를 돌릴 브라우저 워커가 풀에 있게 합니다(까닭은 WebThreadPool.js). 다른 플랫폼처럼 만든 스레드가 메인의 대기와 상관없이 돈다.
             * @details 워커가 만드는 스레드는 메인이 대신 띄우므로 메인이 다음에 이벤트 루프로 돌아갈 때 돈다. 기다리는 동안 그 워커들이 풀을 먼저 쓸 수 있어 다시 묻는다.
             */
            static void prepareBrowserWorker()
            {
                if ( emscripten_is_main_browser_thread() == false )
                    return;
                while ( swWebThreadPoolHasIdleWorker() == 0 )
                {
                    swWebThreadPoolAddWorker();
                }
            }
#else
    #error "Unsupported platform"
#endif

            /** @brief @p pName 을 @p maxBytes 바이트 안에서 UTF-8 글자 경계로 잘라 @p pOutName(`maxBytes + 1` 칸)에 담습니다. 플랫폼마다 같은 규칙으로 자른다. */
            static void copyTruncatedAtCharacter( const utf8* pName, utf8* pOutName, uint32 maxBytes )
            {
                size_t length = 0;
                while ( length < maxBytes && pName[length] != '\0' )
                {
                    ++length;
                }
                // 잘렸으면 `pName[length]` 가 잘려 나가는 첫 바이트다.
                length = CharUtil::floorToUTF8Boundary( pName, length );
                Memory::copy( pOutName, pName, length );
                pOutName[length] = '\0';
            }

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
            static void* getJoinKey( thread::id threadID )
            {
                return reinterpret_cast<void*>( ( std::hash<thread::id>{}( threadID ) << 1 ) | 1 );
            }

            // 합류 사건 셋을 잠금 관찰자에 알린다. 배포에는 관찰자가 없어 빈 함수다.
#if defined( SW_DO_CHECKS )
            static void notifyAttempt( void* pKey ) { LockDiagnostics::notifyLockListener( &LockListener::_pRecordAttempt, pKey, LockMode::Exclusive ); }
            static void notifyAcquired( void* pKey ) { LockDiagnostics::notifyLockListener( &LockListener::_pRecordAcquired, pKey, LockMode::Exclusive ); }
            static void notifyReleased( void* pKey ) { LockDiagnostics::notifyLockListener( &LockListener::_pRecordReleased, pKey, LockMode::Exclusive ); }
#else
            static void notifyAttempt( void* /*pKey*/ ) {}
            static void notifyAcquired( void* /*pKey*/ ) {}
            static void notifyReleased( void* /*pKey*/ ) {}
#endif
        };

#if defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
        thread_local threadInternal::SignalStackHolder t_signalStack{}; // `sigaltstack` 은 스레드마다다
#endif
    } // namespace

    void thread::join()
    {
        if ( threadInternal::isLoaderLockHeldByThisThread() )
        {
            // 로더 락 안의 join 은 끝나는 스레드가 같은 락을 기다려 영원히 멈춘다 — 단언하고 떼어 프로세스를 살린다.
            SW_ASSERT( false && "thread::join under the loader lock (DllMain or a module static destructor) - join from an owner with explicit lifetime" );
            _thread.detach();
            return;
        }
        void* const pKey = threadInternal::getJoinKey( _thread.get_id() );
        threadInternal::notifyAttempt( pKey );
        _thread.join();
        threadInternal::notifyAcquired( pKey );
        threadInternal::notifyReleased( pKey );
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

    void ThreadUtil::setCurrentThreadName( const utf8* pName )
    {
        if ( pName == nullptr || pName[0] == '\0' )
            return;

#if defined( SW_PLATFORM_WINDOWS )
        // SetThreadDescription 은 UTF-16 을 받는다. 63 바이트 안의 UTF-8 은 63 단위 안의 UTF-16 이라 넘치지 않는다(넘치면 변환이 실패해 이름이 아예 붙지 않았다).
        utf8 arrShort[kMaxNameLength + 1]{};
        threadInternal::copyTruncatedAtCharacter( pName, arrShort, kMaxNameLength );
        utf16       arrWide[constant::buffer::kMax64]{};
        const int32 written = MultiByteToWideChar( CP_UTF8, 0, arrShort, -1, arrWide, static_cast<int32>( constant::buffer::kMax64 ) );
        if ( written <= 0 )
            return;
        SetThreadDescription( GetCurrentThread(), arrWide );
#elif defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
        // comm 은 15 바이트까지다. 넘기면 pthread_setname_np 가 ERANGE 로 아무것도 하지 않으므로 잘라서 넘긴다.
        utf8 arrShort[threadInternal::kMaxPosixNameLength + 1]{};
        threadInternal::copyTruncatedAtCharacter( pName, arrShort, threadInternal::kMaxPosixNameLength );
        pthread_setname_np( pthread_self(), arrShort );
#elif defined( SW_PLATFORM_WEB )
        // 브라우저 개발자 도구의 워커 이름(웹에는 커널 스레드 이름이 없다).
        emscripten_set_thread_name( pthread_self(), pName );
#else
    #error "Unsupported platform"
#endif
    }

    bool ThreadUtil::tryGetCurrentThreadName( utf8* pOutName, uint32 capacity )
    {
        if ( pOutName == nullptr || capacity == 0 )
            return false;
        pOutName[0] = '\0';

#if defined( SW_PLATFORM_WINDOWS )
        PWSTR pWide = nullptr;
        if ( FAILED( GetThreadDescription( GetCurrentThread(), &pWide ) ) || pWide == nullptr )
            return false;
        const int32 written = WideCharToMultiByte( CP_UTF8, 0, pWide, -1, pOutName, static_cast<int32>( capacity ), nullptr, nullptr );
        LocalFree( pWide );
        if ( written <= 0 )
        {
            pOutName[0] = '\0';
            return false;
        }
        pOutName[capacity - 1] = '\0';
        return pOutName[0] != '\0';
#elif defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
        utf8 arrShort[threadInternal::kMaxPosixNameLength + 1]{};
        if ( pthread_getname_np( pthread_self(), arrShort, sizeof( arrShort ) ) != 0 )
            return false;
        uint32 length = 0;
        while ( length + 1 < capacity && arrShort[length] != '\0' )
        {
            pOutName[length] = arrShort[length];
            ++length;
        }
        pOutName[length] = '\0';
        return length > 0;
#elif defined( SW_PLATFORM_POSIX )
        return false;
#else
    #error "Unsupported platform"
#endif
    }

    void ThreadUtil::initializeCurrentThreadCrashStack()
    {
#if defined( SW_PLATFORM_WINDOWS )
        ULONG guaranteeBytes = threadInternal::kStackGuaranteeBytes;
        SetThreadStackGuarantee( &guaranteeBytes );
#elif defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
        if ( t_signalStack._pStack != nullptr )
            return;
        void* const pStack = mmap( nullptr, threadInternal::kSignalStackSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, threadInternal::kAnonymousMappingFile, 0 );
        if ( pStack == MAP_FAILED )
        {
            SW_LOW_LEVEL_WARNING_ID( "PosixCrashHandler.SigaltstackFailedStackOverflow", "mmap failed - a stack overflow on this thread will not be reported" );
            return;
        }
        stack_t signalStack{};
        signalStack.ss_sp    = pStack;
        signalStack.ss_size  = threadInternal::kSignalStackSize;
        signalStack.ss_flags = 0;
        if ( sigaltstack( &signalStack, nullptr ) != 0 )
        {
            munmap( pStack, threadInternal::kSignalStackSize );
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

    void ThreadUtil::releaseCurrentThreadCrashStack()
    {
#if defined( SW_PLATFORM_LINUX ) || defined( SW_PLATFORM_ANDROID )
        t_signalStack.release();
#elif defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_WEB )
        // Windows 의 보장 영역은 스레드와 함께 사라지고, 웹은 깐 것이 없다
#else
    #error "Unsupported platform"
#endif
    }

    void ThreadUtil::dispatchSentWindowMessages()
    {
#if defined( SW_PLATFORM_WINDOWS )
        MSG message{};
        (void)PeekMessageW( &message, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE ); // 보낸 메시지는 이 호출 안에서 창 처리기로 간다. 돌려주는 것은 큐의 메시지라 쓰지 않는다
#elif defined( SW_PLATFORM_POSIX )
        // 창 시스템이 스레드의 응답을 기다리는 메시지를 보내지 않는다
#else
    #error "Unsupported platform"
#endif
    }

    thread::StartContext thread::makeStartContext( const utf8* pName )
    {
        if ( pName == nullptr || pName[0] == '\0' )
            SW_LOW_LEVEL_FATAL( "sw::thread 에 이름이 없다 - 디버거 · 프로파일러 · 크래시 보고가 같은 이름으로 보도록 생성자에 이름을 준다" );
        StartContext context;
        threadInternal::copyTruncatedAtCharacter( pName, context._arrName, ThreadUtil::kMaxNameLength );
        context._memoryTag = Memory::getCurrentMemoryTag();
#if defined( SW_PLATFORM_WEB )
        threadInternal::prepareBrowserWorker();
#endif
        return context;
    }

    void thread::notifyStarted( const StartContext& context )
    {
        Memory::setCurrentMemoryTag( context._memoryTag ); // 스레드가 끝날 때까지다 — 되돌릴 바깥 태그가 없다
        ThreadUtil::setCurrentThreadName( context._arrName );
        ThreadUtil::initializeCurrentThreadCrashStack();
        ThreadUtil::setSimulationFloatingPointMode();
        threadInternal::notifyAcquired( threadInternal::getJoinKey( ThreadUtil::getCurrentThreadID() ) );
    }

    void thread::notifyExiting()
    {
        threadInternal::notifyReleased( threadInternal::getJoinKey( ThreadUtil::getCurrentThreadID() ) );
    }
} // namespace sw
