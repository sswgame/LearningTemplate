#include "pch.h"

#include "Dev/Tools/Diagnostics/CrashInjector.h"

#include "Core/Base/Constants.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/thread.h"
#include "Core/Log/Logger.h"
#include "Core/Process/Process.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/DevToolsThreadAccess.h"

#include <cstdio>
#include <cstdlib>
#include <thread>

namespace sw
{

    namespace
    {
        struct CrashInjectorInternal
        {
            /** @brief 생성자에서 순수 가상 함수를 (한 단계 건너) 부르는 기반 클래스입니다(`CrashInjectionType::PureVirtualCall`). */
            struct PureVirtualCallerBase
            {
                PureVirtualCallerBase() { callThrough(); }
                virtual ~PureVirtualCallerBase() = default;
                /** @brief 생성자에서 바로 부르면 컴파일러가 막는다. 한 단계 건너 부른다. */
                // NOLINTNEXTLINE(clang-analyzer-cplusplus.PureVirtualCall): 크래시 보고 경로를 테스트하려고 일부러 순수 가상 함수를 부른다
                void         callThrough() { onCalled(); }
                virtual void onCalled() = 0;
            };

            struct PureVirtualCaller final : PureVirtualCallerBase
            {
                void onCalled() override {}
            };

            /** @brief stderr 를 쥐고 @p pHeld 를 올린 뒤 영원히 잡니다. @p pHeld 는 부른 쪽의 지역 값이다 — 그 쪽은 올라온 것을 본 뒤 죽는다(이 스레드보다 먼저 사라지지 않는다). */
            [[noreturn]] static void holdStderrForever( atomic<bool>* pHeld )
            {
#if defined( SW_PLATFORM_WINDOWS )
                _lock_file( stderr );
#elif defined( SW_PLATFORM_POSIX )
                flockfile( stderr );
#else
    #error "Unsupported platform"
#endif
                pHeld->store( true );
                while ( true )
                {
                    MonotonicClock::sleep( Duration::fromSeconds( constant::time::kSecondsPerHour ) );
                }
            }

            /** @brief @p bStop 은 재귀를 멈추는 척하는 값이다(부른 쪽의 지역 volatile) — 컴파일러가 끝없는 재귀를 없애거나 경고로 막지 못하게 한다. */
            static uint32 overflowStack( uint32 depth, const volatile bool& bStop )
            {
                volatile uint8 arrPad[constant::buffer::kMax4096];
                arrPad[depth % constant::buffer::kMax4096] = static_cast<uint8>( depth );
                if ( bStop )
                    return 0;
                // 재귀 뒤에 값을 더해 꼬리 호출로 바뀌지 않게 한다(꼬리 호출이면 스택이 자라지 않는다).
                return overflowStack( depth + 1, bStop ) + arrPad[depth % constant::buffer::kMax4096]; // 위에서 쓴 칸만 읽는다(다른 칸은 값이 없다)
            }

            /** @brief 널 포인터에 씁니다(접근 위반). `volatile` 이라 컴파일러가 쓰기를 없애지 않는다. */
            static void writeThroughNullPointer()
            {
                volatile int32* pNull = nullptr;
                // NOLINTNEXTLINE(clang-analyzer-core.NullDereference): 크래시 보고 경로를 테스트하려고 일부러 접근 위반을 낸다
                *pNull = 1;
            }

            static void overflowStackOnWorker()
            {
                volatile bool bStop = false;
                overflowStack( 0, bStop );
            }
        };
    } // namespace

    void CrashInjector::crash( CrashInjectionType type )
    {
        switch ( type )
        {
            case CrashInjectionType::AccessViolation:
            {
                SW_LOG_ERROR_ID( "CrashInjection.WritingThroughNullPointer", "[CrashTest] writing through a null pointer" );
                CrashInjectorInternal::writeThroughNullPointer();
                break;
            }
            case CrashInjectionType::StackOverflow:
            {
                SW_LOG_ERROR_ID( "CrashInjection.OverflowingStackThread", "[CrashTest] overflowing the stack of this thread" );
                volatile bool bStop = false;
                CrashInjectorInternal::overflowStack( 0, bStop );
                break;
            }
            case CrashInjectionType::WorkerStackOverflow:
            {
                SW_LOG_ERROR_ID( "CrashInjection.OverflowingStackNewThread", "[CrashTest] overflowing the stack of a new thread" );
                // `sw::thread` 진입점이 크래시 스택을 까는지 본다. 스레드 함수는 따로 깔지 않는다.
                sw::thread worker( DevToolsThreadAccess::getKey(), "CrashInjectorWorker", &CrashInjectorInternal::overflowStackOnWorker );
                worker.join();
                break;
            }
            case CrashInjectionType::Abort:
            {
                SW_LOG_ERROR_ID( "CrashInjection.CallingStdAbort", "[CrashTest] calling std::abort()" );
                std::abort();
            }
            case CrashInjectionType::PureVirtualCall:
            {
                SW_LOG_ERROR_ID( "CrashInjection.CallingPureVirtualFunction", "[CrashTest] calling a pure virtual function during construction" );
                CrashInjectorInternal::PureVirtualCaller caller;
                break;
            }
            case CrashInjectionType::AssertFailure:
            {
                SW_LOG_ERROR_ID( "CrashInjection.FailingSWASSERT", "[CrashTest] failing SW_ASSERT" );
                [[maybe_unused]] volatile bool bProbeHolds = false; // volatile 이라 컴파일러가 단언을 상수로 접지 못한다(단언이 빠지는 구성은 읽지 않는다)
                SW_ASSERT( bProbeHolds );
                break;
            }
            case CrashInjectionType::StderrHeld:
            {
                SW_LOG_ERROR_ID( "CrashInjection.WritingThroughNullPointer2", "[CrashTest] writing through a null pointer while another thread holds stderr" );
                atomic<bool> bStderrHeld{ false };
                std::thread  holder( &CrashInjectorInternal::holdStderrForever, &bStderrHeld );
                holder.detach();
                while ( bStderrHeld.load() == false )
                {
                    ThreadUtil::yield();
                }
                CrashInjectorInternal::writeThroughNullPointer();
                break;
            }
            case CrashInjectionType::None:
            case CrashInjectionType::Count:
            {
                break;
            }
        }
    }
} // namespace sw
