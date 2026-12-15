/**
 * @file Memory.h
 * @brief OS 수준 정렬 할당과 memcpy · memset · memcmp 래퍼입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/ObserverSlot.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Memory/MemoryTag.h"

namespace sw
{
    /**
     * @struct MemoryAllocationObserver
     * @brief 할당 · 해제 알림을 받는 함수 한 쌍입니다(`Memory::registerAllocationObserver`). 할당한 스레드에서 바로 불립니다.
     * @details 함수 포인터로 둡니다 — Core 는 받는 쪽(Engine 의 프로파일러 출력)을 모릅니다. 받는 쪽은 할당하지 않아야 합니다(되부름).
     */
    struct MemoryAllocationObserver
    {
        void ( *_pOnAllocate )( const void* pPointer, size_t size, MemoryTag tag ); ///< 사용자 블록 주소 · 요청 크기 · 용도 태그
        void ( *_pOnFree )( const void* pPointer, MemoryTag tag );                  ///< 관찰 중에 할당된 블록이 풀릴 때만
    };
} // namespace sw

namespace sw
{
    /**
     * @brief `AllocationTracker::recordAllocation` 의 결과입니다. 할당기는 이 값을 블록 헤더에 적고, 해제 때 세었던 블록만 기록기에 돌려줍니다.
     * @details 기록기는 추적을 끈 동안 · 자기 안에서 잡힌 블록을 세지 않습니다. "세었는가" 를 할당 때 정해 블록에 남겨야 해제가
     *          세지 않은 블록을 빼지 않습니다(추적을 켜기 전에 잡은 블록을 켠 뒤에 풀면 태그 바이트가 음수 쪽으로 어긋났다).
     */
    struct AllocationRecord
    {
        uint64 _callStackHash{ 0 }; ///< 해제 때 그대로 돌려받는 콜 스택 해시(세부 추적이 꺼져 있으면 0)
        bool   _bCounted{ false };  ///< 기록기가 이 블록을 세었으면 true. 그때만 해제를 기록기에 알린다
        /**
         * @brief 기록기가 이 블록에 붙인 스탬프입니다(0 이면 없음). 할당기는 뜻을 모르고 블록 헤더에 적어 두었다가 해제 때 그대로 돌려줍니다.
         * @details 기록기는 이것으로 "측정 창 안에서 태어난 블록인가" 를 가립니다(`MemoryLeakWindow::open`). 창 밖에서 태어난 오래된 블록의
         *          해제가 창 안의 증가를 상쇄하지 않게 하는 근거입니다.
         */
        uint32 _windowRound{ 0 };
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 할당마다 불리는 기록기입니다(`MemoryProfiler` 가 구현합니다). `Memory::registerAllocationTracker` 로 겁니다.
     * @details 프로파일러는 컨테이너 · 호출 스택을 쓰므로 위층(Diagnostics)에 있고, 할당기는 이 인터페이스만 압니다. 배포본에서는 불리지 않습니다(헤더가 없다).
     *          해제는 이 기록기가 세었다고 답한 블록만 받습니다(`AllocationRecord::_bCounted`). 블록 헤더에는 센 기록기의 번호(`getTrackerID`)가
     *          남으므로, 기록기를 교체해도 다른 기록기가 센 블록의 해제는 오지 않습니다.
     */
    class SW_API AllocationTracker
    {
    public:
        /** @brief 프로세스 안에서 겹치지 않는 기록기 번호(0 이 아님)를 받습니다. */
        AllocationTracker();
        /** @brief 가상 소멸자입니다. */
        virtual ~AllocationTracker() = default;

        /** @brief 복사를 금지합니다. */
        AllocationTracker( const AllocationTracker& ) = delete;
        /** @brief 복사 대입을 금지합니다. */
        AllocationTracker& operator=( const AllocationTracker& ) = delete;

        /**
         * @brief 할당 하나를 기록합니다. 할당한 스레드에서 바로 불립니다.
         * @return 센 여부와 할당 헤더에 적어 둘 콜 스택 해시(해제 때 그대로 돌려받는다)
         */
        [[nodiscard]] virtual AllocationRecord recordAllocation( void* pPointer, size_t size, MemoryTag tag ) = 0;
        /** @brief 해제 하나를 기록합니다. 이 기록기가 센(`_bCounted`) 블록만 옵니다. @p born 은 할당 때 돌려준 값 그대로입니다(콜 스택 해시 · 스탬프). */
        virtual void recordFree( void* pPointer, size_t size, MemoryTag tag, const AllocationRecord& born ) = 0;

        /** @brief 이 기록기의 번호입니다. 같은 주소에 새로 만든 기록기도 번호가 다릅니다. */
        uint64 getTrackerID() const { return _trackerID; }

    private:
        const uint64 _trackerID;
    };
} // namespace sw

namespace sw
{
    // ------------------------------------------------------------------------------
    // 1) Memory — 할당 · 정렬 할당 · 해제(해제 길은 하나)와 바이트 유틸리티(모두 static)
    // ------------------------------------------------------------------------------
    /** @brief 플랫폼 정렬 할당과 바이트 복사 · 채우기 · 비교입니다. */
    struct SW_API Memory
    {
        /**
         * @brief 정렬된 메모리 블록을 할당합니다.
         * @param size 할당할 바이트 수
         * @param alignment 정렬 기준(2의 거듭제곱)
         * @return 정렬된 메모리 포인터. 실패하면 nullptr
         */
        static void* allocateAligned( size_t size, size_t alignment );

        // copy · move 는 헤더 인라인이다. Engine 모듈 함수로 두면 인라인되지 않아, 몇 바이트를 옮기는 핫 패스(vector · fixed_string · formatInto)마다
        // 모듈 경계 호출이 되고 고정 길이 복사도 펼쳐지지 않는다.
        /**
         * @brief pSource 에서 pDestination 로 size 바이트를 복사합니다. size 가 0 이면 아무것도 하지 않습니다(빈 버퍼의 nullptr 도 받는다).
         * @details size 가 0 이 아닌데 포인터가 nullptr 이면 부른 쪽의 결함이다. 조용히 건너뛰면 복사했다고 믿은 값이 빈 채로 남아 다른 곳에서 터진다. 검사 구성에서 단언한다.
         */
        static void* copy( void* pDestination, const void* pSource, size_t size ) noexcept
        {
            if ( size == 0 )
                return pDestination;
            SW_ASSERT( pDestination != nullptr && pSource != nullptr );
            return std::memcpy( pDestination, pSource, size );
        }
        /** @brief 겹칠 수 있는 영역 pSource 에서 pDestination 로 size 바이트를 옮깁니다(memmove). size 0 · nullptr 규칙은 `copy` 와 같습니다. */
        static void* move( void* pDestination, const void* pSource, size_t size ) noexcept
        {
            if ( size == 0 )
                return pDestination;
            SW_ASSERT( pDestination != nullptr && pSource != nullptr );
            return std::memmove( pDestination, pSource, size );
        }
        /** @brief pDestination 의 size 바이트를 value 로 채웁니다. size 0 · nullptr 규칙은 `copy` 와 같습니다. */
        static void* set( void* pDestination, uint8 value, size_t size );
        /** @brief 비밀(키 · 비밀번호)을 0 으로 덮습니다. `set` 과 달리 곧 버릴 메모리여도 컴파일러가 이 쓰기를 지우지 못합니다. */
        static void secureZero( void* pDestination, size_t size );
        /** @brief 두 버퍼의 size 바이트를 비교합니다. 같으면 0 입니다. */
        static int32 compare( const void* pLhs, const void* pRhs, size_t size );

        /** @brief 기본 정렬(`__STDCPP_DEFAULT_NEW_ALIGNMENT__`) 블록을 잡습니다. 실패하면 nullptr 입니다. */
        static void* allocate( size_t size );
        /**
         * @brief `allocate` · `allocateAligned` 로 잡은 블록을 풉니다. nullptr 이면 아무것도 하지 않습니다.
         * @details 해제 길은 하나다. 정렬 블록을 따로 푸는 함수가 있으면 부르는 쪽이 짝을 골라야 하고, 틀리면 백엔드에 따라 힙이 깨졌다(CRT 의 Windows 정렬 블록) —
         *          그래서 CRT 백엔드는 Windows 에서 모든 블록을 정렬 힙(`_aligned_malloc`)에서 잡는다(언리얼 `FMalloc::Free` 도 하나다).
         */
        static void free( void* pPointer );

        /**
         * @brief 용도 태그를 그 자리에서 정해 할당합니다(스레드의 태그 스코프를 보지 않는다). 해제는 보통의 `free` 입니다.
         * @details 버퍼를 잡는 곳과 쓰는 하위 시스템이 다를 때 씁니다 — 예컨대 IO 스레드가 텍스처 로드를 위해 잡는 버퍼. 배포본에서는 태그를 버립니다.
         */
        static void* allocate( size_t size, MemoryTag tag );
        /** @brief `allocate( size, tag )` 의 정렬 판입니다. 해제는 보통의 `free` 입니다. */
        static void* allocateAligned( size_t size, size_t alignment, MemoryTag tag );

        /** @brief 할당 블록 하나가 사용자 크기 앞에 더 잡는 헤더 바이트입니다(크기 · 태그 · 콜스택 해시). 배포본은 헤더가 없어 0 입니다. */
        static size_t getAllocationHeaderSize();
        /** @brief 이 구성의 블록이 C 런타임 힙에서 오는지입니다(힙 백엔드가 crt). 거짓이면 CRT 의 집계 · 누수 검사에 이 블록이 들지 않습니다. */
        static bool isInCRTHeap();

        /** @brief 할당 관찰자 등록 토큰입니다. 토큰이 사라지면 관찰자를 뗍니다. */
        using AllocationObserverSubscription = ObserverSlot<const MemoryAllocationObserver>::Subscription;
        /** @brief 할당 기록기 등록 토큰입니다. 토큰이 사라지면 기록기를 뗍니다. */
        using AllocationTrackerSubscription = ObserverSlot<AllocationTracker>::Subscription;

        /**
         * @brief 할당 · 해제를 밖(외부 프로파일러)에 알리는 관찰자를 겁니다. 배포본은 블록 헤더가 없어 알리지 않습니다.
         * @details 관찰자가 걸린 동안 할당된 블록에만 표시를 남기고, 그 블록의 해제만 알립니다 — 관찰자를 걸기 전에 잡은 블록의 해제를
         *          알리면 받는 쪽(Tracy)은 짝 없는 해제로 기록을 멈춥니다. 관찰자는 하나이고 이미 걸려 있으면 이중 등록 단언입니다(덮어쓰지 않는다).
         *          @p pObserver 는 돌려준 토큰이 사라질 때까지 살아 있어야 합니다.
         */
        [[nodiscard]] static AllocationObserverSubscription registerAllocationObserver( const MemoryAllocationObserver* pObserver );

        /**
         * @brief 할당 기록기를 겁니다. 먼저 건 기록기가 주인이라 이미 걸려 있으면 빈 토큰입니다(`isActive()` 가 false — 엔진 기록기가 걸린 뒤 테스트의 지역 기록기).
         * @param pTracker 돌려준 토큰이 사라질 때까지 살아 있어야 합니다.
         */
        [[nodiscard]] static AllocationTrackerSubscription registerAllocationTracker( AllocationTracker* pTracker );

        /**
         * @brief 이 스레드가 지금까지 한 sw 할당 횟수입니다. 배포본은 블록 헤더 경로가 없어 늘 0 입니다.
         * @details 테스트 계수기(`test::ScopedAllocationCount`)가 앞뒤 차이로 센다 — 관찰자 칸을 빌리지 않으므로 프로파일러 관찰자와 부딪히지 않는다.
         */
        [[nodiscard]] static uint64 getThreadAllocationCount();
        /**
         * @brief 이 스레드가 태그 @p tag 로 잡은 바이트에서 그 태그의 블록을 놓은 바이트를 뺀 값입니다(다른 스레드가 잡은 블록을 놓으면 줄어 음수일 수 있다). 배포본은 블록 헤더가 없어 늘 0 입니다.
         * @details 앞뒤 차이가 그 사이에 남긴 바이트다 — `ScopedAllocationMeter` 가 읽는다.
         */
        [[nodiscard]] static int64 getThreadLiveBytes( MemoryTag tag );

        /** @brief 현재 스레드의 할당 태그를 설정합니다. 보통은 구조 자리(서브시스템 생성 · 초기화, 에셋 로더, 모듈 경계, 스레드 · 태스크 상속)가 `ScopedMemoryTag` 로 겁니다. */
        static void setCurrentMemoryTag( MemoryTag tag );
        /** @brief 현재 스레드의 할당 태그를 반환합니다. 태그를 주지 않은 할당이 이 태그로 분류됩니다. */
        static MemoryTag getCurrentMemoryTag();
    };
} // namespace sw

namespace sw
{
    /**
     * @brief `T` 를 담는 블록을 정렬 할당(`allocateAligned`)으로 잡아야 하는지입니다. 할당 쪽만 본다 — 해제는 `Memory::free` 하나다.
     * @details `make_unique` · `Allocator` · `sw_new_array_func` 가 이 한 기준을 씁니다. 기준은 컴파일러가 정렬 `operator new` 를
     *          고르는 경계(`__STDCPP_DEFAULT_NEW_ALIGNMENT__`, x64 에서 16)입니다. `Memory::allocate` 는 16 바이트 정렬을 보장합니다(헤더 48 바이트).
     *          64 바이트 정렬 타입(`ParallelGroup` 등)과 `vector` · `make_shared` 에 담긴 과정렬 타입도 이 기준으로 정렬 할당을 받습니다.
     */
    template <typename T>
    inline constexpr bool kUsesAlignedAllocation = alignof( T ) > __STDCPP_DEFAULT_NEW_ALIGNMENT__;

    template <typename T>
    struct Allocator
    {
        using value_type = T;

        Allocator() = default;

        template <typename U>
        constexpr Allocator( const Allocator<U>& ) noexcept {}

        /**
         * @brief 원소 `n` 개 분량의 메모리를 잡습니다.
         * @details `n * sizeof( T )` 가 오버플로하면 요청보다 훨씬 작은 블록이 잡히고, 호출하는 쪽은 원소 `n` 개를 쓸 수 있다고
         *          믿고 그 밖에 씁니다. 표준 할당자가 같은 상황에서 예외를 던지는 이유입니다(`vector::max_size()` 가 알려 주는 한계를 여기서 강제합니다).
         */
        [[nodiscard]] T* allocate( size_t n )
        {
            if ( n > ( ~size_t( 0 ) ) / sizeof( T ) )
                throw std::bad_alloc();

            T* p{ nullptr };
            if constexpr ( kUsesAlignedAllocation<T> )
                p = static_cast<T*>( Memory::allocateAligned( n * sizeof( T ), alignof( T ) ) );
            else
                p = static_cast<T*>( Memory::allocate( n * sizeof( T ) ) );
            if ( p != nullptr )
                return p;
            throw std::bad_alloc();
        }

        void deallocate( T* p, size_t ) noexcept { Memory::free( static_cast<void*>( p ) ); }
    };

    template <typename T, typename U>
    bool operator==( const Allocator<T>&, const Allocator<U>& )
    {
        return true;
    }

    template <typename T, typename U>
    bool operator!=( const Allocator<T>&, const Allocator<U>& )
    {
        return false;
    }

    /**
     * @brief 컨테이너의 기본 할당자와 구성입니다. `SW_ENABLE_STL_CONTAINER` 를 켜면 std 짝이 있는 컨테이너(`string` · `vector` · `deque` · `array` · 정렬 맵 · 집합 · 해시 맵 · 집합)가 std 형식의 별칭이 되고 할당자도 std 다.
     * @details 공개 이름이 std 형식 그 자체라 사용자 코드가 std 와 그대로 바꿔 끼워진다. 레이스 검사 · 범위 밖 계약은 자체 구현(컨테이너 헤더의 클래스)에만 있다.
     *          C++17 std 에 없는 연산은 멤버가 아니라 `VectorUtil` · `ContainerUtil` 에 둔다. 컨테이너 헤더의 기본 템플릿 인자는 `Allocator<T>` 가 아니라 이 별칭을 쓴다.
     */
#if defined( SW_ENABLE_STL_CONTAINER )
    template <typename T>
    using ContainerAllocator = std::allocator<T>;

    /** @brief 컨테이너 저장을 std 구현에 맡기는 구성이면 참입니다. 배치(짧은 글 길이 · 할당 수)를 재는 테스트만 이것으로 가른다 — 쓰는 쪽 코드는 구성을 보지 않는다. */
    inline constexpr bool kUsesStdContainers = true;
#else
    template <typename T>
    using ContainerAllocator = Allocator<T>;

    /** @brief 컨테이너 저장을 std 구현에 맡기는 구성이면 참입니다. 배치(짧은 글 길이 · 할당 수)를 재는 테스트만 이것으로 가른다 — 쓰는 쪽 코드는 구성을 보지 않는다. */
    inline constexpr bool kUsesStdContainers = false;
#endif
} // namespace sw

template <typename T>
void sw_delete( T* pPointer )
{
    if ( pPointer != nullptr )
    {
        pPointer->~T();
        sw::Memory::free( const_cast<void*>( static_cast<const void*>( pPointer ) ) );
    }
}

/**
 * @brief `make_unique<T[]>` 가 만든 배열을 해제합니다(`default_delete<T[]>` 만 부릅니다). 원소의 소멸자는 부르지 않습니다.
 * @warning 그래서 소멸자가 하는 일이 없는 타입(trivially destructible)에만 쓸 수 있습니다. 소멸이 필요한 배열은 `vector<T>` 를 쓰거나,
 *          개수를 컴파일 때 아는 청크는 `FixedCountArray<T, N>`(`makeFixedCountArray`)를 쓰십시오(`PagedArray` 가 후자입니다. 임의의 T 를 담기 때문입니다).
 */
template <typename T>
void sw_delete_array_func( T* pPointer )
{
    static_assert( std::is_trivially_destructible_v<T>,
                   "sw_delete_array_func 는 원소 소멸자를 부르지 않습니다. vector<T> 또는 FixedCountArray<T, N> 을 쓰세요." );
    if ( pPointer != nullptr )
        sw::Memory::free( const_cast<void*>( static_cast<const void*>( pPointer ) ) );
}

// `static_cast<void*>` 를 끼운다. T 가 포인터일 때(`vector<char*>` 등) `char**` → `void*` 가 암시적 다단 포인터
// 변환이 되어, 의도한 것인지 읽는 사람이 알 수 없기 때문이다.
#define sw_placement_new( pPointer ) new ( static_cast<void*>( pPointer ) )

/**
 * @brief 원소 @p count 개를 값 초기화(`T{}`)한 배열을 sw 할당자로 잡습니다. 맨 포인터를 돌려주므로 `make_unique<T[]>` · `makeFixedCountArray` 안에서만 부릅니다.
 * @details 배열 앞에 개수 쿠키를 두지 않으므로 소멸자가 있는 타입도 담을 수 있습니다. 대신 풀 때 같은 개수를 다시
 *          넘겨야 원소 소멸자가 불립니다(그 짝을 손으로 맞추지 않게 `FixedCountArray` 가 개수를 해제자 타입에 넣습니다). 원소 생성자는 예외를 던지지 않아야 합니다(던지면 이미 만든 원소와 블록이 샙니다).
 * @return 첫 원소 주소. 크기가 넘치거나 할당에 실패하면 `std::bad_alloc` 을 던집니다(`Allocator::allocate` 와 같습니다).
 */
template <typename T>
[[nodiscard]] T* sw_new_array_func( size_t count )
{
    if ( count > ( ~size_t( 0 ) ) / sizeof( T ) )
        throw std::bad_alloc();

    void* pMemory{ nullptr };
    if constexpr ( sw::kUsesAlignedAllocation<T> )
        pMemory = sw::Memory::allocateAligned( count * sizeof( T ), alignof( T ) );
    else
        pMemory = sw::Memory::allocate( count * sizeof( T ) );
    if ( pMemory == nullptr )
        throw std::bad_alloc();

    T* pArray = static_cast<T*>( pMemory );
    for ( size_t index = 0; index < count; ++index )
    {
        sw_placement_new( pArray + index ) T{};
    }
    return pArray;
}

/**
 * @brief `sw_new_array_func` 로 만든 배열의 원소 @p count 개를 소멸시키고 블록을 풉니다. @p count 는 만들 때 넘긴 값과 같아야 합니다(`FixedCountArray` 의 해제자만 부릅니다).
 */
template <typename T>
void sw_delete_array_func( T* pArray, size_t count )
{
    if ( pArray == nullptr )
        return;
    std::destroy_n( pArray, count );
    sw::Memory::free( const_cast<void*>( static_cast<const void*>( pArray ) ) );
}

namespace sw
{
    template <typename T>
    struct default_delete
    {
        constexpr default_delete() noexcept = default;

        /**
         * @brief 파생 타입의 해제자에서 기반 타입의 해제자로 바꿉니다(`unique_ptr<Derived>` → `unique_ptr<Base>`).
         * @details 해제 길이 하나라 과정렬 파생 타입도 기반 포인터로 지울 수 있다(예전에는 정렬 해제 짝이 달라 컴파일 오류로 막았다).
         */
        template <typename U, typename = std::enable_if_t<std::is_convertible_v<U*, T*>>>
        default_delete( const default_delete<U>& ) noexcept
        {
        }

        void operator()( T* pPointer ) const
        {
            // 불완전 타입의 삭제를 막는 표준 관용구다. sizeof 는 0 이 될 수 없으니 비교가 무의미해 보이지만, **T 가 불완전하면
            // sizeof 자체가 컴파일되지 않는다.** 그것이 목적이다.
            // NOLINTNEXTLINE(bugprone-sizeof-expression)
            static_assert( sizeof( T ) > 0, "can't delete an incomplete type" );
            sw_delete( pPointer );
        }
    };
} // namespace sw

namespace sw
{
    /**
     * @brief `unique_ptr<T[]>` 의 해제자입니다. 원소 소멸자를 부르지 않으므로(개수를 모른다) 소멸자가 하는 일이 없는 원소만 담습니다.
     * @details 소멸이 필요한 원소의 배열은 `vector<T>` 로 담습니다. 그런 `T` 로 이 해제자를 만들면 `sw_delete_array_func` 의 static_assert 가 막습니다.
     */
    template <typename T>
    struct default_delete<T[]>
    {
        constexpr default_delete() noexcept = default;

        void operator()( T* pArray ) const { sw_delete_array_func( pArray ); }
    };

    template <typename T, typename Deleter = default_delete<T>>
    using unique_ptr = std::unique_ptr<T, Deleter>;

    /**
     * @brief `make_unique<T>( 인자… )` 와 `make_unique<T[]>( 개수 )` 의 몸체입니다. 아래 변수 템플릿 `make_unique` 로만 부릅니다.
     * @details 함수가 아니라 함수 객체인 이유: 함수 템플릿이면 std 타입 인자(STL 컨테이너 구성의 `vector` 등)가 인자 의존 탐색(ADL)으로
     *          `std::make_unique` 를 끌어와 호출이 모호해진다(CI STL 빌드, `ServiceTTLMonitor.cpp`). 일반 탐색이 객체를 찾으면 ADL 이 일어나지 않는다
     *          (C++20 표준 라이브러리의 niebloid 와 같은 방식). 배열 형태는 `std::make_unique<T[]>` 처럼 원소를 값 초기화하고, 원소는 소멸자가 하는 일이 없는
     *          타입이어야 한다(`default_delete<T[]>`).
     */
    template <typename T>
    struct MakeUniqueFunction
    {
        template <typename... Args>
        unique_ptr<T> operator()( Args&&... args ) const
        {
            if constexpr ( std::is_array_v<T> )
            {
                static_assert( std::extent_v<T> == 0 && sizeof...( Args ) == 1, "make_unique<T[]> takes the element count only" );
                return unique_ptr<T>( sw_new_array_func<std::remove_extent_t<T>>( static_cast<size_t>( args )... ) );
            }
            else
            {
                return createWith( [&]( void* pMem )
                { return sw_placement_new( pMem ) T( std::forward<Args>( args )... ); } );
            }
        }

        /**
         * @brief 블록을 잡고 @p construct( 블록 ) 이 그 자리에 만든 값을 소유로 돌려줍니다. @p construct 는 `sw_placement_new( pMem ) T( … )` 를 돌려줍니다.
         * @details 생성자가 private 인 타입을 friend 문맥에서 만들 때 씁니다 — 람다 몸체의 접근 검사는 그 람다를 쓴 함수의 문맥이라
         *          `friend class Owner<T>` 같은 선언이 그대로 뜻을 가진다(`make_unique<T>()` 는 이 함수 객체 안에서 생성자를 불러 friend 가 닿지 않는다).
         */
        template <typename Construct>
        unique_ptr<T> createWith( Construct&& construct ) const
        {
            static_assert( std::is_array_v<T> == false, "createWith builds one object - use make_unique<T[]>( count ) for arrays" );
            void* pMem{ nullptr };
            if constexpr ( kUsesAlignedAllocation<T> )
                pMem = Memory::allocateAligned( sizeof( T ), alignof( T ) );
            else
                pMem = Memory::allocate( sizeof( T ) );
            if ( pMem == nullptr )
                throw std::bad_alloc();
            try
            {
                T* pValue = construct( pMem );
                return unique_ptr<T>( pValue );
            }
            catch ( ... )
            {
                // 생성자가 던지면 소유자가 아직 없다 — 블록을 여기서 풀고 다시 던진다(옛 `sw_new` 의 짝 operator delete 가 하던 일).
                Memory::free( pMem );
                throw;
            }
        }
    };
} // namespace sw

namespace sw
{
    template <typename T>
    inline constexpr MakeUniqueFunction<T> make_unique{};

    /**
     * @brief 해제자가 원소 개수 @p kCount 를 아는 소유 배열의 해제자입니다. 원소 소멸자를 부르고 블록을 풉니다.
     * @details 개수가 타입에 있으므로 만들 때와 풀 때 개수가 어긋날 수 없고, 해제자가 비어 있어 `unique_ptr` 가 포인터 하나 크기입니다.
     */
    template <typename T, size_t kCount>
    struct FixedCountArrayDeleter
    {
        void operator()( T* pArray ) const { sw_delete_array_func( pArray, kCount ); }
    };

    /** @brief 원소 @p kCount 개를 값 초기화해 담는 소유 배열입니다. 소멸자가 있는 원소도 담습니다(`make_unique<T[]>` 는 그것을 못 담습니다). */
    template <typename T, size_t kCount>
    using FixedCountArray = unique_ptr<T, FixedCountArrayDeleter<T, kCount>>;

    /** @brief 원소 @p kCount 개를 값 초기화한 `FixedCountArray` 를 만듭니다. 원소 생성자는 예외를 던지지 않아야 합니다. */
    template <typename T, size_t kCount>
    [[nodiscard]] FixedCountArray<T, kCount> makeFixedCountArray()
    {
        return FixedCountArray<T, kCount>( sw_new_array_func<T>( kCount ) );
    }

    template <typename T>
    using shared_ptr = std::shared_ptr<T>;

    template <typename T>
    using weak_ptr = std::weak_ptr<T>;

#if defined( SW_ENABLE_STL_CONTAINER )
    // 표준 할당자 구성이다. 표준 함수를 그대로 들여야 std 컨테이너 인자의 ADL 이 같은 함수를 찾는다(따로 정의하면 호출이 모호해진다).
    using std::make_shared;
#else
    template <typename T, typename... Args>
    shared_ptr<T> make_shared( Args&&... args )
    {
        return std::allocate_shared<T>( sw::Allocator<T>{}, std::forward<Args>( args )... );
    }
#endif
} // namespace sw

namespace sw
{
    /**
     * @brief 스코프 동안 현재 스레드의 할당 태그를 바꿨다가 되돌립니다.
     * @details `kMemoryTagScopesEnabled` 가 아니면 아무 일도 하지 않습니다(TLS 를 읽지도 쓰지도 않습니다).
     */
    struct SW_API ScopedMemoryTag
    {
        /** @brief 현재 태그를 저장하고 @p tag 로 바꿉니다. */
        explicit ScopedMemoryTag( MemoryTag tag )
            : _previousTag{ kMemoryTagScopesEnabled ? Memory::getCurrentMemoryTag() : MemoryTag::Unknown }
        {
            if constexpr ( kMemoryTagScopesEnabled )
                Memory::setCurrentMemoryTag( tag );
        }

        /** @brief 복사를 금지합니다. */
        ScopedMemoryTag( const ScopedMemoryTag& ) = delete;
        /** @brief 복사 대입을 금지합니다. */
        ScopedMemoryTag& operator=( const ScopedMemoryTag& ) = delete;

        /** @brief 들어오기 전의 태그로 되돌립니다. */
        ~ScopedMemoryTag()
        {
            if constexpr ( kMemoryTagScopesEnabled )
                Memory::setCurrentMemoryTag( _previousTag );
        }

    private:
        MemoryTag _previousTag;
    };

    /**
     * @brief 스코프 동안 이 스레드가 들어올 때의 태그로 잡아 남긴 바이트를 잽니다(잡았다 놓은 임시 버퍼는 빠진다). 같은 태그로 안쪽에 또 잰 것은 빼므로 겹쳐 세지 않습니다.
     * @details 태그가 다른 할당은 남의 것이다 — 머티리얼을 짓다 텍스처 캐시가 잡은 몫은 텍스처 태그라 섞이지 않는다(캐시 · 로더마다 제 태그를 건다).
     *          태그 표는 "무엇에 쓰나"(Animation · Game …)로 나눈 합이라 에셋 하나의 몫을 모른다. 읽는 동안 남긴 바이트를 에셋마다 적으면 종류마다 크기 함수를 적지 않아도 안쪽 컨테이너까지 정확하다
     *          (유니티 네이티브 메모리의 할당 주인 · 언리얼 LLM 의 에셋 태그와 같은 자리). 배포본은 늘 0 입니다(`kMemoryTagScopesEnabled`).
     */
    struct SW_API ScopedAllocationMeter
    {
        ScopedAllocationMeter();
        ScopedAllocationMeter( const ScopedAllocationMeter& )            = delete;
        ScopedAllocationMeter& operator=( const ScopedAllocationMeter& ) = delete;
        ~ScopedAllocationMeter();

        /** @brief 지금까지 남긴 바이트입니다(안쪽에서 잰 몫 제외). 놓은 것이 더 많으면 0 입니다. */
        [[nodiscard]] uint64 getRetainedBytes() const;

    private:
        MemoryTag _tag;
        int64     _startBytes;
        int64     _outerNestedBytes; ///< 들어오기 전까지 바깥이 뺄 몫
    };
} // namespace sw
