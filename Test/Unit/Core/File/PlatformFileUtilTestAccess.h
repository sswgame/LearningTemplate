/**
 * @file PlatformFileUtilTestAccess.h
 * @brief 테스트가 `PlatformFileUtil` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/thread.h"
#include "Core/Delegate/Subscription.h"
#include "Core/File/PlatformFileUtil.h"

#if defined( SW_SHIPPING )
    #error "PlatformFileUtilTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct PlatformFileUtilTestAccess @brief `PlatformFileUtil` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PlatformFileUtilTestAccess
    {
        static PlatformFileUtil::ReadListenerSuspension  suspendReadListener() { return PlatformFileUtil::suspendReadListener(); }
        static PlatformFileUtil::WriteListenerSuspension suspendWriteListener() { return PlatformFileUtil::suspendWriteListener(); }
    };
} // namespace sw

namespace sw::test
{
    /**
     * @class ScopedFileOpenCounter
     * @brief 만든 스레드가 이 범위 동안 읽으려고 연 파일 수를 셉니다. 호스트의 읽기 관찰자는 이 범위 동안 떼어 둔다.
     * @details 다른 스레드의 열기는 세지 않는다 — 엔진 워커가 함께 읽어도 답이 흔들리지 않는다.
     */
    class ScopedFileOpenCounter final
    {
    public:
        ScopedFileOpenCounter()
            : _hostSuspension{ PlatformFileUtilTestAccess::suspendReadListener() }
            , _ownerThread{ ThreadUtil::getCurrentThreadNumber() }
            , _openCount{ 0 }
            , _listener{ this, &ScopedFileOpenCounter::ignoreDeviceRead, &ScopedFileOpenCounter::countFileOpened }
            , _subscription{ PlatformFileUtil::registerReadListener( &_listener ) }
        {
        }
        ScopedFileOpenCounter( const ScopedFileOpenCounter& )            = delete;
        ScopedFileOpenCounter& operator=( const ScopedFileOpenCounter& ) = delete;

        uint32 getOpenCount() const { return _openCount.load( std::memory_order_relaxed ); }

    private:
        static void ignoreDeviceRead( void* /*pUser*/, size_t /*byteCount*/ ) {}
        static void countFileOpened( void* pUser, const DiskPath& /*filePath*/, size_t /*byteCount*/ )
        {
            ScopedFileOpenCounter& self = *static_cast<ScopedFileOpenCounter*>( pUser );
            if ( ThreadUtil::getCurrentThreadNumber() == self._ownerThread )
                self._openCount.fetch_add( 1, std::memory_order_relaxed );
        }

    private:
        PlatformFileUtil::ReadListenerSuspension _hostSuspension; ///< 맨 앞 — 우리 구독이 풀린 뒤 호스트의 것을 되돌린다
        const uint64                             _ownerThread;
        atomic<uint32>                           _openCount;
        const FileReadListener                   _listener;
        Subscription                             _subscription;
    };
} // namespace sw::test
