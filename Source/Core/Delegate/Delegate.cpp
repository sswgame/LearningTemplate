#include "pch.h"

#include "Core/Delegate/Delegate.h"

#include "Core/Concurrency/DevCounter.h"
#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/SpinLock.h"
#include "Core/Concurrency/atomic.h"

namespace sw
{
#if defined( SW_DO_CHECKS )
    namespace
    {
        /**
         * @struct DelegateHeapStatsInternal
         * @brief 호출처 표입니다. 모든 칸이 상수 초기화 · 자명한 소멸이라 정적 초기화 중이나 종료 뒤에 만든 델리게이트도 센다.
         * @details 프로세스에 하나다(`Memory` 의 할당 계수와 같은 자리). 모든 모듈의 델리게이트가 한 표에 모여야 하고, 서브시스템이 서기 전 정적 등록의 람다도 센다.
         */
        struct DelegateHeapStatsInternal
        {
            static constexpr uint32 kMaxSiteCount = 256; ///< 넘는 호출처는 마지막 칸에 모은다
            static constexpr size_t kNameCapacity = 192; ///< 시그니처의 끝(람다 형식이 든 쪽)을 이만큼 둔다

            struct Slot
            {
                utf8       _arrName[kNameCapacity]{};
                DevCounter _createCount;
                DevCounter _copyCount;
            };

            SpinLock       _lock;                     ///< 등록만 잡는 잎 잠금. 세기는 원자 더하기라 잡지 않는다
            atomic<uint32> _siteCount{ 0 };           ///< 등록한 칸 수(`_lock` 아래에서만 오른다)
            Slot           _arrSlot[kMaxSiteCount]{}; ///< 람다 자리 — 세기가 잠금 없이 칸을 읽으므로 칸은 옮기지 않는다
            DevCounter     _frameCount;               ///< `takeFrameCount` 가 비우는 프레임 합

            /** @brief @p pSignature 의 끝 `kNameCapacity - 1` 자를 @p outName 에 담습니다. 앞은 감싼 함수 이름이라 잘라도 람다 형식이 남는다. */
            static void copyTail( const utf8* pSignature, utf8 ( &outName )[kNameCapacity] )
            {
                const size_t length = std::strlen( pSignature );
                const size_t start  = length < kNameCapacity ? 0 : length - ( kNameCapacity - 1 );
                std::memcpy( outName, pSignature + start, length - start );
                outName[length - start] = '\0';
            }
        };

        DelegateHeapStatsInternal s_delegateHeapStats; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables) — 위 머리말: 모든 모듈이 한 표에 센다
    } // namespace

    uint32 DelegateHeapStats::registerSite( const utf8* pSignature )
    {
        using Internal = DelegateHeapStatsInternal;
        utf8 arrName[Internal::kNameCapacity];
        Internal::copyTail( pSignature, arrName );
        Internal&            stats = s_delegateHeapStats;
        ScopedLock<SpinLock> lock{ stats._lock };
        const uint32         siteCount = stats._siteCount.load( std::memory_order_relaxed );
        for ( uint32 site = 0; site < siteCount; ++site )
        {
            if ( std::strcmp( stats._arrSlot[site]._arrName, arrName ) == 0 )
                return site; // 모듈을 다시 읽은 같은 람다 · 다른 모듈의 같은 템플릿 사본
        }
        if ( siteCount == Internal::kMaxSiteCount )
            return Internal::kMaxSiteCount - 1;
        std::memcpy( stats._arrSlot[siteCount]._arrName, arrName, sizeof( arrName ) );
        stats._siteCount.store( siteCount + 1, std::memory_order_release );
        return siteCount;
    }

    void DelegateHeapStats::recordCreate( uint32 site )
    {
        s_delegateHeapStats._arrSlot[site]._createCount.add();
        s_delegateHeapStats._frameCount.add();
    }

    void DelegateHeapStats::recordCopy( uint32 site )
    {
        s_delegateHeapStats._arrSlot[site]._copyCount.add();
        s_delegateHeapStats._frameCount.add();
    }

    uint64 DelegateHeapStats::takeFrameCount()
    {
        return s_delegateHeapStats._frameCount.take();
    }

    void DelegateHeapStats::collectSites( vector<Site>& outListSite )
    {
        outListSite.clear();
        const uint32 siteCount = s_delegateHeapStats._siteCount.load( std::memory_order_acquire );
        outListSite.reserve( siteCount );
        for ( uint32 site = 0; site < siteCount; ++site )
        {
            const DelegateHeapStatsInternal::Slot& slot = s_delegateHeapStats._arrSlot[site];
            outListSite.push_back( Site{ slot._arrName, slot._createCount.get(), slot._copyCount.get() } );
        }
    }
#else
    // 검사를 끈 구성은 델리게이트가 부르지 않는다(`SW_DO_CHECKS` 갈래). 엔진 프레임 끝의 읽기만 0 을 받는다.
    uint32 DelegateHeapStats::registerSite( const utf8* )
    {
        return 0;
    }
    void DelegateHeapStats::recordCreate( uint32 )
    {
    }
    void DelegateHeapStats::recordCopy( uint32 )
    {
    }
    uint64 DelegateHeapStats::takeFrameCount()
    {
        return 0;
    }
    void DelegateHeapStats::collectSites( vector<Site>& outListSite )
    {
        outListSite.clear();
    }
#endif
} // namespace sw
