#include "pch.h"

#include "Core/Memory/Memory.h"

#include "Core/Base/atomic.h"
#include "Core/Concurrency/ScopedRealtimeSection.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/MemoryBackend.h"

#if defined( SW_PLATFORM_WINDOWS )
    #include "Core/Base/PlatformOSHeaders.h" // SecureZeroMemory
#endif

#include <cstdio>
#include <cstring>

namespace sw
{
#if !defined( SW_SHIPPING )
    constexpr size_t kMemoryAllocHeaderAlignment = 16; ///< 기본 할당 정렬과 같다
    constexpr size_t kMemoryAllocHeaderBytes     = 48;
    /**
     * @struct AllocHeader
     * @brief 사용자 데이터 바로 앞에 놓이는 할당 메타데이터 헤더입니다.
     */
    struct alignas( kMemoryAllocHeaderAlignment ) AllocHeader
    {
        size_t    _size;        ///< 요청한 사용자 데이터 크기(바이트)
        MemoryTag _tag;         ///< 할당 시점 스레드의 용도 태그(`MemoryTag`). 해제는 이 값으로 뺀다
        uint8     _bObserved;   ///< 할당 관찰자(`registerAllocationListener`)에 알린 블록이면 SW_TRUE — 해제도 그때만 알린다
        uint8     _arrPad[2];   ///< 16바이트 경계 정렬용 패딩
        uint32    _windowRound; ///< 기록기가 붙인 스탬프(`AllocationRecord::_windowRound`). 할당기는 뜻을 모르고 해제 때 돌려준다
        uint64    _hash;        ///< 할당 시점 콜 스택의 해시
        uint64    _magic;       ///< 유효성 검증용 매직 넘버
        void*     _pRawPtr;     ///< OS 가 준 원래 할당 시작 주소(정렬 패딩 이전)
        uint64    _trackerID;   ///< 이 블록을 센 기록기의 번호(`AllocationTracker::getTrackerID`). 0 이면 아무도 세지 않았고 해제도 알리지 않는다
    };

    static_assert( sizeof( AllocHeader ) == kMemoryAllocHeaderBytes, "AllocHeader must stay 48 bytes (a multiple of 16)" );

    /** @brief 엔진이 할당한 블록인지 식별하는 64비트 매직 상수입니다. */
    static constexpr uint64 kAllocMagic = 0x5C09B10CDA7A0000;
#endif

    namespace
    {
        /** @brief 걸린 할당 기록기(`MemoryProfiler`)입니다. 할당마다 acquire 읽기 하나입니다. */
        Subscription::Target<AllocationTracker, Subscription::Capacity::Single> s_allocationTrackerTarget{};
        /**
         * @brief 마지막으로 나눠 준 기록기 번호입니다(`AllocationTracker` 생성자). 0 은 "세지 않음" 이라 1 부터 나눈다.
         * @details `IDAllocator<..., AtomicMonotonic>` 을 쓰지 않는다. 할당기는 Core 층 2 이고 IDAllocator.h 는 Identity 층 4 다. 그 헤더의 Reuse 판이
         *          빈 칸 목록을 vector 로 들고, vector 는 이 할당기 위에 선다. 단조 판만 층 2 로 떼면 2026-11-29 에 한 형식으로 합친 정책을 다시 가른다.
         *          쓰는 곳이 이 칸 하나라 가르지 않는다.
         */
        atomic<uint64> s_nextTrackerID{ 0 };
        /** @brief 이 스레드의 현재 할당 태그입니다(`Memory::setCurrentMemoryTag`). */
        thread_local MemoryTag t_currentMemoryTag{ MemoryTag::Unknown };
        /** @brief 지금 재는 구간(`ScopedAllocationMeter`)의 안쪽에서 이미 잰 바이트입니다(태그마다) — 바깥이 뺀다. */
        thread_local int64 t_arrNestedMeterBytes[kMemoryTagCount]{};

#if !defined( SW_SHIPPING )
        /** @brief 걸린 할당 관찰자입니다. 할당마다 acquire 읽기 하나입니다. */
        Subscription::Target<const Memory::AllocationListener, Subscription::Capacity::Single> s_allocationListenerTarget{};
        /** @brief 이 스레드의 sw 할당 횟수입니다(`Memory::getThreadAllocationCount`). 헤더를 쓰는 길에서 스레드 지역 증가 하나입니다. */
        thread_local uint64 t_allocationCount{ 0 };
        /** @brief 이 스레드가 태그마다 잡은 바이트 − 놓은 바이트입니다(`Memory::getThreadLiveBytes`). */
        thread_local int64 t_arrLiveBytes[kMemoryTagCount]{};

        struct MemoryInternal
        {
            /**
             * @brief 사용자 블록 앞의 헤더를 채우고 프로파일러에 할당을 알립니다. `allocate` · `allocateAligned` 가 함께 씁니다.
             * @return 사용자 블록 주소(`pUserPtr`) 그대로입니다.
             */
            static void* writeAllocationHeader( void* pUserPtr, void* pRawPtr, size_t size, MemoryTag tag )
            {
                AllocHeader* pHeader  = reinterpret_cast<AllocHeader*>( static_cast<utf8*>( pUserPtr ) - sizeof( AllocHeader ) );
                pHeader->_size        = size;
                pHeader->_tag         = tag;
                pHeader->_magic       = kAllocMagic;
                pHeader->_hash        = 0;
                pHeader->_windowRound = 0;
                pHeader->_pRawPtr     = pRawPtr;
                pHeader->_trackerID   = 0;
                pHeader->_bObserved   = SW_FALSE;
                ScopedRealtimeSection::recordAllocation(); // 실시간 구간(오디오 장치 콜백)의 할당을 센다 — 검사 구성의 할당은 모두 여기를 지난다
                ++t_allocationCount;
                t_arrLiveBytes[static_cast<size_t>( tag )] += static_cast<int64>( size );

                AllocationTracker* pTracker = s_allocationTrackerTarget.get();
                if ( pTracker != nullptr )
                {
                    const AllocationRecord record = pTracker->recordAllocation( pUserPtr, size, pHeader->_tag );
                    if ( record._bCounted )
                    {
                        pHeader->_hash        = record._callStackHash;
                        pHeader->_windowRound = record._windowRound;
                        pHeader->_trackerID   = pTracker->getTrackerID();
                    }
                }

                const Memory::AllocationListener* pListener = s_allocationListenerTarget.get();
                if ( pListener != nullptr )
                {
                    pHeader->_bObserved = SW_TRUE;
                    pListener->_pOnAllocate( pUserPtr, size, tag );
                }
                return pUserPtr;
            }

            /**
             * @brief 엔진이 할당하지 않은 블록(또는 이미 해제한 블록)을 풀려 했다고 알립니다. 해제는 하지 않습니다.
             * @details 말없이 건너뛰면 안 됩니다 — 배포본에는 헤더가 없어 같은 호출이 진짜 이중 해제 · 남의 힙 해제가 되므로,
             *          개발 빌드에서 조용한 버그가 배포본에서만 힙을 깹니다. 로그보다 아래 층이라 낮은 층 보고(Error 는 stderr 에 동기로 먼저)로 냅니다.
             */
            static void reportForeignFree( const void* pUserPtr )
            {
                SW_LOW_LEVEL_ERROR_ID( "Memory.ForeignFree", "[Memory] free of a block this allocator does not own (double free or foreign pointer): %p", pUserPtr );
            }

            /** @brief 사용자 블록 앞의 헤더입니다. 이 할당기의 블록이 아니면 알리고 nullptr 입니다. */
            static const AllocHeader* findAllocationHeader( const void* pUserPtr )
            {
                const AllocHeader* pHeader = reinterpret_cast<const AllocHeader*>( static_cast<const utf8*>( pUserPtr ) - sizeof( AllocHeader ) );
                if ( pHeader->_magic == kAllocMagic )
                    return pHeader;
                SW_LOW_LEVEL_ERROR_ID( "Memory.ForeignSizeQuery", "[Memory] 이 할당기의 블록이 아닌 포인터의 크기를 물었습니다(이미 풀었거나 남의 힙): %p", pUserPtr );
                return nullptr;
            }

            /**
             * @brief 헤더를 확인하고 프로파일러에 해제를 알린 뒤 매직을 지웁니다(이중 해제 방지). 보통 · 정렬 블록 모두 `free` 가 씁니다.
             * @return OS 에 돌려줄 원래 할당 주소입니다. 헤더가 손상됐거나 엔진이 할당한 블록이 아니면 nullptr 이고, 그때는 해제하지 않습니다.
             */
            static void* releaseAllocationHeader( void* pUserPtr )
            {
                AllocHeader* pHeader = reinterpret_cast<AllocHeader*>( static_cast<utf8*>( pUserPtr ) - sizeof( AllocHeader ) );
                if ( pHeader->_magic != kAllocMagic )
                    return nullptr;
                ScopedRealtimeSection::recordFree();
                t_arrLiveBytes[static_cast<size_t>( pHeader->_tag )] -= static_cast<int64>( pHeader->_size );

                // 센 블록을 센 기록기에만 알린다. 기록기가 떨어졌거나 다른 기록기로 바뀌었으면 알릴 곳이 없다.
                if ( pHeader->_trackerID != 0 )
                {
                    AllocationTracker* pTracker = s_allocationTrackerTarget.get();
                    if ( pTracker != nullptr && pTracker->getTrackerID() == pHeader->_trackerID )
                        pTracker->recordFree( pUserPtr, pHeader->_size, pHeader->_tag, AllocationRecord{ pHeader->_hash, true, pHeader->_windowRound } );
                }

                // 관찰 중에 할당된 블록만 알린다. 관찰자가 그 사이 떨어졌으면 알릴 곳이 없다.
                if ( pHeader->_bObserved == SW_TRUE )
                {
                    const Memory::AllocationListener* pListener = s_allocationListenerTarget.get();
                    if ( pListener != nullptr )
                        pListener->_pOnFree( pUserPtr, pHeader->_tag );
                }

                pHeader->_magic = 0;
                return pHeader->_pRawPtr;
            }
        };
#endif
    } // namespace

    /**
     * @brief 지정한 바이트 경계로 정렬된 메모리 블록을 할당합니다.
     */
    void* Memory::allocateAligned( size_t size, size_t alignment )
    {
#if defined( SW_SHIPPING )
        return allocateAligned( size, alignment, MemoryTag::Unknown );
#else
        return allocateAligned( size, alignment, getCurrentMemoryTag() );
#endif
    }

    void* Memory::allocateAligned( size_t size, size_t alignment, [[maybe_unused]] MemoryTag tag )
    {
        const size_t align = MathUtil::max( alignment, sizeof( void* ) );

#if defined( SW_SHIPPING )
        return MemoryBackend::allocateAligned( size, align );
#else  // SW_SHIPPING
       // 헤더는 사용자 블록 바로 앞이라 사용자 주소가 헤더의 정렬(16)도 지켜야 한다. 8 정렬 요청을 그대로 쓰면 `alignas( 16 )` 헤더가 8 mod 16 주소에 놓인다.
        const size_t blockAlign = MathUtil::max( align, alignof( AllocHeader ) );
        // 헤더와 정렬 여유를 더하다 오버플로하면 요청보다 작은 블록이 잡히고, 그 뒤의 헤더 쓰기가 곧바로 범위를 넘는다.
        // 오버플로할 크기는 어차피 할당될 수 없으므로 여기서 거절한다.
        if ( size > SIZE_MAX - sizeof( AllocHeader ) - blockAlign )
            return nullptr;

        size_t totalSize = size + sizeof( AllocHeader ) + blockAlign;
        void*  pRawPtr   = MemoryBackend::allocateAligned( totalSize, blockAlign );
        if ( pRawPtr == nullptr )
            return nullptr;

        const uintptr_t rawAddr  = reinterpret_cast<uintptr_t>( pRawPtr );
        const uintptr_t userAddr = MathUtil::align( rawAddr + sizeof( AllocHeader ), static_cast<uintptr_t>( blockAlign ) );
        return MemoryInternal::writeAllocationHeader( reinterpret_cast<void*>( userAddr ), pRawPtr, size, tag );
#endif // SW_SHIPPING
    }

    /**
     * @brief 일반 동적 메모리를 할당합니다.
     */
    void* Memory::allocate( size_t size )
    {
#if defined( SW_SHIPPING )
        return MemoryBackend::allocate( size );
#else
        return allocate( size, getCurrentMemoryTag() );
#endif
    }

    void* Memory::allocate( size_t size, [[maybe_unused]] MemoryTag tag )
    {
#if defined( SW_SHIPPING )
        return MemoryBackend::allocate( size );
#else  // SW_SHIPPING
       // allocateAligned 와 같은 이유로 오버플로할 크기를 먼저 거절한다.
        if ( size > SIZE_MAX - sizeof( AllocHeader ) )
            return nullptr;

        size_t totalSize = size + sizeof( AllocHeader );
        void*  pRawPtr   = MemoryBackend::allocate( totalSize );
        if ( pRawPtr == nullptr )
            return nullptr;

        return MemoryInternal::writeAllocationHeader( static_cast<utf8*>( pRawPtr ) + sizeof( AllocHeader ), pRawPtr, size, tag );
#endif // SW_SHIPPING
    }

    /**
     * @brief 동적 메모리를 해제합니다.
     */
    void Memory::free( void* pPointer )
    {
        if ( pPointer == nullptr )
            return;

#if defined( SW_SHIPPING )
        MemoryBackend::free( pPointer );
#else  // SW_SHIPPING
        void* pRawPtr = MemoryInternal::releaseAllocationHeader( pPointer );
        if ( pRawPtr != nullptr )
            MemoryBackend::free( pRawPtr );
        else
            MemoryInternal::reportForeignFree( pPointer );
#endif // SW_SHIPPING
    }

#if defined( SW_SHIPPING )
    void* Memory::reallocate( void* pBlock, size_t newSize )
    {
        return MemoryBackend::reallocate( pBlock, newSize );
    }

    size_t Memory::getAllocationSize( const void* pBlock )
    {
        return MemoryBackend::getUsableSize( pBlock ); // nullptr 은 0 이다
    }

    size_t Memory::getAllocationHeaderSize()
    {
        return 0;
    }
#else  // SW_SHIPPING
    void* Memory::reallocate( void* pBlock, size_t newSize )
    {
        if ( newSize == 0 )
        {
            free( pBlock );
            return nullptr;
        }
        if ( pBlock == nullptr )
            return allocate( newSize );
        const AllocHeader* pHeader = MemoryInternal::findAllocationHeader( pBlock );
        if ( pHeader == nullptr )
            return nullptr;
        // 헤더의 기록(콜 스택 · 스탬프)은 블록마다라 백엔드의 제자리 늘리기를 쓰지 않고 새 블록으로 옮긴다.
        void* pNewBlock = allocate( newSize, pHeader->_tag );
        if ( pNewBlock == nullptr )
            return nullptr;
        copy( pNewBlock, pBlock, MathUtil::min( pHeader->_size, newSize ) );
        free( pBlock );
        return pNewBlock;
    }

    size_t Memory::getAllocationSize( const void* pBlock )
    {
        const AllocHeader* pHeader = pBlock != nullptr ? MemoryInternal::findAllocationHeader( pBlock ) : nullptr;
        return pHeader != nullptr ? pHeader->_size : 0;
    }

    size_t Memory::getAllocationHeaderSize()
    {
        return sizeof( AllocHeader );
    }
#endif // SW_SHIPPING

    bool Memory::isInCRTHeap()
    {
        return MemoryBackend::isInCRTHeap();
    }

    Subscription Memory::registerAllocationListener( [[maybe_unused]] const AllocationListener* pListener )
    {
#if defined( SW_SHIPPING )
        return {}; // 배포본은 블록 헤더가 없어 알릴 길이 없다
#else
        return s_allocationListenerTarget.bind( pListener );
#endif
    }

    uint64 Memory::getThreadAllocationCount()
    {
#if defined( SW_SHIPPING )
        return 0;
#else
        return t_allocationCount;
#endif
    }

    int64 Memory::getThreadLiveBytes( [[maybe_unused]] MemoryTag tag )
    {
#if defined( SW_SHIPPING )
        return 0;
#else
        return t_arrLiveBytes[static_cast<size_t>( tag )];
#endif
    }

    void Memory::secureZero( void* pDestination, size_t size )
    {
        if ( pDestination == nullptr || size == 0 )
            return;
        // 바이트마다 volatile 로 쓰면 패킷마다 지우는 길에서 느려 플랫폼이 지우기를 보장하는 함수를 쓴다.
#if defined( SW_PLATFORM_WINDOWS )
        SecureZeroMemory( pDestination, size ); // RtlSecureZeroMemory 인라인. 문서: 컴파일러가 지우지 않는다
#elif defined( SW_PLATFORM_LINUX )
        explicit_bzero( pDestination, size ); // glibc 2.25+ <string.h>. 그보다 옛 glibc 는 여기서 컴파일 오류로 멈춘다
#elif defined( SW_PLATFORM_ANDROID ) || defined( SW_PLATFORM_WEB )
        // Android bionic 은 explicit_bzero 가 없고 memset_explicit 는 API 34 부터다(하한 29). 웹은 확인한 보장 함수가 없다.
        // volatile 함수 포인터는 컴파일러가 대상이 memset 인지 알 수 없어 호출을 지우지 못한다(OpenSSL OPENSSL_cleanse 와 같은 방법). 인라인 asm 을 쓰지 않아 wasm 에서도 빌드된다.
        static void* ( *const volatile s_pSetMemory )( void*, int, size_t ) = std::memset;
        s_pSetMemory( pDestination, 0, size );
#else
    #error "Memory::secureZero: 지우기를 보장하는 함수를 고르지 않은 플랫폼"
#endif
    }

    void* Memory::set( void* pDestination, uint8 value, size_t size )
    {
        if ( size == 0 )
            return pDestination;
        SW_ASSERT( pDestination != nullptr );
        return std::memset( pDestination, value, size );
    }

    int32 Memory::compare( const void* pLhs, const void* pRhs, size_t size )
    {
        if ( pLhs == pRhs || size == 0 )
            return 0;
        if ( pLhs == nullptr || pRhs == nullptr )
            return pLhs == nullptr ? -1 : 1; // 널이 앞선다
        return std::memcmp( pLhs, pRhs, size );
    }

    AllocationTracker::AllocationTracker()
        : _trackerID{ s_nextTrackerID.fetch_add( 1, std::memory_order_relaxed ) + 1 }
    {
    }

    Subscription Memory::registerAllocationTracker( AllocationTracker* pTracker )
    {
        return s_allocationTrackerTarget.tryBind( pTracker );
    }

    ScopedAllocationMeter::ScopedAllocationMeter()
        : _tag{ Memory::getCurrentMemoryTag() }
        , _startBytes{ Memory::getThreadLiveBytes( _tag ) }
        , _outerNestedBytes{ t_arrNestedMeterBytes[static_cast<size_t>( _tag )] }
    {
        t_arrNestedMeterBytes[static_cast<size_t>( _tag )] = 0;
    }

    ScopedAllocationMeter::~ScopedAllocationMeter()
    {
        t_arrNestedMeterBytes[static_cast<size_t>( _tag )] = _outerNestedBytes + ( Memory::getThreadLiveBytes( _tag ) - _startBytes );
    }

    uint64 ScopedAllocationMeter::getRetainedBytes() const
    {
        const int64 retained = Memory::getThreadLiveBytes( _tag ) - _startBytes - t_arrNestedMeterBytes[static_cast<size_t>( _tag )];
        return retained > 0 ? static_cast<uint64>( retained ) : 0u;
    }

    void Memory::setCurrentMemoryTag( MemoryTag tag )
    {
        t_currentMemoryTag = tag;
    }

    MemoryTag Memory::getCurrentMemoryTag()
    {
        return t_currentMemoryTag;
    }
} // namespace sw
