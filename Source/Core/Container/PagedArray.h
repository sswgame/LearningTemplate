/**
 * @file PagedArray.h
 * @brief 원소 주소가 옮겨지지 않는 청크(페이지) 배열입니다. 배치 정책이 둘입니다: 번호로 바로 쓰는 고정 표(`PagedArrayIndexed`)와 끝에 붙이는 줄(`PagedArraySequence`).
 * @details 두 정책의 공통 계약은 "청크를 더 붙여도 이미 있는 원소의 주소가 바뀌지 않는다" 하나다. 언리얼은 같은 자리를 `FChunkedFixedUObjectArray`(고정 청크 표 · 락 없는 읽기)와
 *          `TChunkedArray`(끝에 붙이는 줄) 두 형식으로 두고, 여기서는 청크 배치를 정책 인자로 받아 한 이름으로 둔다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/RaceDetectContext.h"
#include "Core/Container/IndexIterator.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    inline constexpr uint32 kPagedArrayDefaultElementPerChunk = 256;
    inline constexpr uint32 kPagedArrayDefaultMaxChunk        = 4096;
    /**
     * @brief 고정 크기 청크 표 정책입니다. 원소는 번호로 바로 쓰고(`getOrCreate`), 읽기는 락이 없습니다.
     * @tparam kElementPerChunkValue 청크 하나의 원소 수. 2의 거듭제곱이면 번호 계산이 시프트와 마스크가 됩니다.
     * @tparam kMaxChunkValue        청크 표의 칸 수. 둘을 곱한 값이 다룰 수 있는 번호 범위입니다.
     */
    template <uint32 kElementPerChunkValue = kPagedArrayDefaultElementPerChunk, uint32 kMaxChunkValue = kPagedArrayDefaultMaxChunk>
    struct PagedArrayIndexed
    {
        static constexpr uint32 kElementPerChunk = kElementPerChunkValue;
        static constexpr uint32 kMaxChunk        = kMaxChunkValue;
    };

    /** @brief 끝에 붙이는 줄 정책입니다. 청크는 원소를 붙일 때 늘고, 청크 크기는 원소 크기로 정합니다. */
    struct PagedArraySequence
    {
        /** @brief 청크 하나의 목표 바이트입니다(언리얼 `TChunkedArray` 의 TargetBytesPerChunk 와 같은 값). */
        static constexpr size_t kTargetBytesPerChunk = 16384;
    };

    template <typename T, typename TLayout = PagedArrayIndexed<>>
    class PagedArray;

    /**
     * @brief 고정 크기 청크에 원소를 담아, 청크를 더 붙여도 이미 있는 원소의 주소가 바뀌지 않는 배열입니다(`PagedArrayIndexed` 정책).
     * @details `vector` 는 커질 때 재할당하면서 이미 넘겨준 원소 주소를 전부 무효로 만듭니다. 인덱스로 찾아 주소를
     *          돌려주는 표가 그 위에 있으면, 한 스레드가 원소를 더하는 순간 다른 스레드가 들고 있던 주소가 해제된
     *          메모리를 가리킵니다. 이 배열은 청크를 따로 할당하고 청크 테이블 자체는 고정 크기라서 그런 무효화가 없습니다.
     *
     *          원소는 인덱스로 바로 씁니다(`getOrCreate`). 청크는 처음 닿을 때 sw 할당자로(`makeFixedCountArray`, 그때의 메모리 태그로 세입니다) 만들어지며, 모든 원소를 값 초기화한 뒤에
     *          청크 포인터를 release 로 발행합니다. 그래서 읽는 쪽(`find`)은 청크 포인터 하나만 acquire 로 읽으면 되고,
     *          아직 없는 청크면 nullptr 을 받습니다.
     *
     *          락 없이 읽는 청크 표는 모두 이 형식입니다. `SlotHandleTable` 은 슬롯을 여기에 두고 RHI 가 드로우마다 락 없이 찾고,
     *          `GameObjectManager` 는 objectID → GameObject* 테이블을 두고 핸들을 조회할 때마다 락 없이 읽습니다. `ComponentDataPool`(페이지 표),
     *          `FrameProfilerSubsystem`(구간 표), `ProfilerTimeline`(스레드 버퍼 표), `HashedStringPoolStorage`(이름 엔트리 표)도 같습니다.
     *          `LinearAllocator` 만 Memory 층(2)이 Container 층(3)보다 아래라 손으로 짠 블록 표를 둡니다.
     *
     *          동시성 계약
     *          - `find` 는 락이 없고, 쓰기와 동시에 불러도 안전합니다.
     *          - `getOrCreate` 는 여러 스레드가 함께 불러도 안전합니다(청크는 compare-exchange 로 하나만 선다).
     *            `forEachElement` · `releaseChunks` 는 `getOrCreate` 와 동시에 부르지 않습니다.
     *          - `releaseChunks` 는 청크를 해제하므로 읽는 스레드가 없을 때만 부릅니다.
     *          - 원소 내용을 읽는 것과 다른 스레드가 그 원소를 고치는 것 사이의 동기화는 이 배열이 맡지 않습니다.
     *            원소 안의 원자값(세대 · 포인터)이나 상위 계층이 맡습니다.
     *
     * @tparam T 원소 타입. 값 초기화할 수 있어야 합니다.
     */
    template <typename T, uint32 kElementPerChunk, uint32 kMaxChunk>
    class PagedArray<T, PagedArrayIndexed<kElementPerChunk, kMaxChunk>>
    {
    public:
        /** @brief 다룰 수 있는 인덱스 개수입니다. */
        static constexpr uint64 kCapacity = static_cast<uint64>( kElementPerChunk ) * kMaxChunk;

        /** @brief 청크 없이 시작합니다. */
        PagedArray()
            : _arrChunk{}
            , _arrOwner{}
        {
        }

        /** @brief 모든 청크를 해제합니다. */
        ~PagedArray() { releaseChunks(); }

        /** @brief 복사를 금지합니다. */
        PagedArray( const PagedArray& ) = delete;
        /** @brief 대입을 금지합니다. */
        PagedArray& operator=( const PagedArray& ) = delete;

        /** @brief @p index 가 이 배열이 다룰 수 있는 범위인지 반환합니다. */
        static constexpr bool isInRange( uint64 index ) { return index < kCapacity; }

        /** @brief 원소 주소를 반환합니다. 범위 밖이거나 청크가 아직 없으면 nullptr 입니다. 락을 잡지 않습니다. */
        SW_INLINE T* find( uint64 index ) { return const_cast<T*>( static_cast<const PagedArray*>( this )->find( index ) ); }

        /** @brief 원소 주소를 반환합니다. 범위 밖이거나 청크가 아직 없으면 nullptr 입니다. 락을 잡지 않습니다. */
        SW_INLINE const T* find( uint64 index ) const
        {
            if ( isInRange( index ) == false )
                return nullptr;
            const T* pChunk = _arrChunk[index / kElementPerChunk].load( std::memory_order_acquire );
            if ( pChunk == nullptr )
                return nullptr;
            return std::addressof( pChunk[index % kElementPerChunk] );
        }

        /** @brief 원소 주소를 반환하고, 청크가 없으면 만들어 발행합니다. 범위 밖이면 nullptr 입니다. */
        T* getOrCreate( uint64 index )
        {
            return getOrCreate( index, []( T& ) {} );
        }

        /**
         * @brief `getOrCreate( index )` 이고, 새 청크를 발행하기 전에 그 청크의 `index` 번 원소에 @p prepare( T& ) 를 부릅니다.
         * @details 새 청크는 원소를 전부 값 초기화한 뒤 @p prepare 를 거쳐 release 로 발행합니다. 그래서 `find` 로 청크를 본 스레드는 초기화가 끝난 원소만 봅니다.
         *          원소 하나가 청크 하나인 표(`PagedArrayIndexed<1, N>`)가 값 초기화로 모자란 칸(버퍼 · 이름 · 주인 스레드)을 발행 전에 채우는 자리다.
         *          같은 청크를 두 스레드가 함께 만들면 compare-exchange 로 하나만 서고, 진 쪽이 만든 청크는 @p prepare 가 불린 채 버려진다(잠금 없이 만든다).
         */
        template <typename TPrepare>
        T* getOrCreate( uint64 index, TPrepare&& prepare )
        {
            if ( isInRange( index ) == false )
                return nullptr;
            const uint64 chunkIndex = index / kElementPerChunk;
            atomic<T*>&  chunkSlot  = _arrChunk[chunkIndex];
            T*           pChunk     = chunkSlot.load( std::memory_order_acquire );
            if ( pChunk == nullptr )
            {
                ChunkOwner fresh = makeFixedCountArray<T, kElementPerChunk>();
                prepare( fresh.get()[index % kElementPerChunk] );
                T* pFresh = fresh.get();
                pChunk    = nullptr;
                if ( chunkSlot.compare_exchange_strong( pChunk, pFresh, std::memory_order_acq_rel, std::memory_order_acquire ) )
                {
                    _arrOwner[chunkIndex] = std::move( fresh ); // 이긴 스레드만 쓴다
                    pChunk                = pFresh;
                }
            }
            return std::addressof( pChunk[index % kElementPerChunk] );
        }

        /** @brief 만들어진 청크의 모든 원소에 @p fn(T&) 을 부릅니다. 청크는 해제하지 않습니다. */
        template <typename Fn>
        void forEachElement( Fn&& fn )
        {
            for ( atomic<T*>& chunkSlot : _arrChunk )
            {
                T* pChunk = chunkSlot.load( std::memory_order_relaxed );
                if ( pChunk == nullptr )
                    continue;
                for ( uint32 elementIndex = 0; elementIndex < kElementPerChunk; ++elementIndex )
                {
                    fn( pChunk[elementIndex] );
                }
            }
        }

        /** @brief 모든 청크를 해제하고 청크 테이블을 비웁니다. 읽는 스레드가 없을 때만 부릅니다. */
        void releaseChunks()
        {
            for ( uint32 chunkIndex = 0; chunkIndex < kMaxChunk; ++chunkIndex )
            {
                _arrChunk[chunkIndex].store( nullptr, std::memory_order_relaxed );
                _arrOwner[chunkIndex].reset();
            }
        }

    private:
        /** @brief 청크의 소유자입니다. 청크를 만들고 푸는 쪽(쓰는 스레드 하나)만 만지고, 읽는 쪽은 `_arrChunk` 만 봅니다. */
        using ChunkOwner = FixedCountArray<T, kElementPerChunk>;

        /** @brief 청크 포인터 테이블입니다. 한 번 발행한 청크는 `releaseChunks` 전까지 그 위치에 있습니다. */
        atomic<T*> _arrChunk[kMaxChunk];
        /** @brief `_arrChunk` 와 같은 자리의 청크 소유자입니다. 청크를 맨 포인터로 들지 않고 이 소유자가 풉니다. */
        ChunkOwner _arrOwner[kMaxChunk];
    };

    /**
     * @brief 끝에 붙여도(`emplace_back` · `push_back`) 이미 있는 원소의 주소가 그대로인 줄입니다(`PagedArraySequence` 정책, 언리얼 `TChunkedArray` 자리).
     * @details 옮길 수 없는 원소(잠금을 품은 엔드포인트)나 바깥이 주소를 들고 있는 원소에 씁니다. FIFO 줄은 `deque`(연속 링)를 씁니다.
     *          원소는 청크 안에 제자리 생성하므로 기본 생성 · 이동이 없어도 됩니다. 줄을 옮겨도(이동 생성 · 대입) 청크가 함께 넘어가 원소 주소는 그대로입니다.
     *          가운데 넣기 · 빼기는 두지 않는다(주소를 지킬 수 없다). `clear` 는 원소만 없애고 청크는 남겨 다시 채울 때 쓴다.
     *          스레드 계약은 `vector` 와 같습니다(개발 구성에서 RaceDetectContext 가 동시 쓰기를 잡는다).
     */
    template <typename T>
    class PagedArray<T, PagedArraySequence>
    {
        using Allocator   = ContainerAllocator<T>;
        using AllocTraits = std::allocator_traits<Allocator>;
        SW_RACE_CTX_MEMBER

        template <typename, typename>
        friend class internal::IndexIterator;

    public:
        /** @brief 청크 하나의 원소 수입니다. 목표 바이트(`PagedArraySequence::kTargetBytesPerChunk`)를 원소 크기로 나누고, 원소가 더 크면 하나입니다. */
        static constexpr size_t kElementPerChunk = sizeof( T ) >= PagedArraySequence::kTargetBytesPerChunk ? 1 : PagedArraySequence::kTargetBytesPerChunk / sizeof( T );

        using value_type      = T;
        using size_type       = size_t;
        using difference_type = std::ptrdiff_t;
        using reference       = T&;
        using const_reference = const T&;
        using iterator        = internal::IndexIterator<PagedArray, T>;
        using const_iterator  = internal::IndexIterator<const PagedArray, const T>;

        // ------------------------------------------------------------------------------
        // 1) 생성 · 대입
        // ------------------------------------------------------------------------------
        PagedArray() = default;

        /** @brief 값 초기화한 원소 @p count 개로 시작합니다. */
        explicit PagedArray( size_type count )
        {
            for ( size_type index = 0; index < count; ++index )
            {
                emplace_back();
            }
        }

        PagedArray( size_type count, const T& value )
        {
            for ( size_type index = 0; index < count; ++index )
            {
                emplace_back( value );
            }
        }

        template <class InputIt, typename = std::enable_if_t<kIsInputIterator<InputIt>>>
        PagedArray( InputIt first, InputIt last )
        {
            for ( ; first != last; ++first )
            {
                emplace_back( *first );
            }
        }

        PagedArray( std::initializer_list<T> init )
            : PagedArray( init.begin(), init.end() )
        {
        }

        PagedArray( const PagedArray& other )
            : PagedArray( other.begin(), other.end() )
        {
        }

        /** @brief 청크를 넘겨받습니다. @p other 의 원소 주소는 이 줄에서도 그대로입니다. */
        PagedArray( PagedArray&& other ) noexcept
            : _listChunk{ std::move( other._listChunk ) }
            , _size{ other._size }
            , _allocator{ other._allocator }
        {
            SW_SCOPED_RACE( Write, other );
            other._listChunk.clear();
            other._size = 0;
        }

        ~PagedArray()
        {
            clear();
            releaseChunks();
        }

        PagedArray& operator=( const PagedArray& other )
        {
            if ( this != &other )
            {
                PagedArray copied( other ); // 다 뜬 뒤에 맞바꾼다(@p other 가 이 줄의 원소를 들고 있어도 된다)
                swap( copied );
            }
            return *this;
        }

        PagedArray& operator=( PagedArray&& other ) noexcept
        {
            if ( this != &other )
            {
                clear();
                releaseChunks();
                SW_SCOPED_RACE( Write, *this );
                SW_SCOPED_RACE( Write, other );
                _listChunk = std::move( other._listChunk );
                _size      = other._size;
                _allocator = other._allocator;
                other._listChunk.clear();
                other._size = 0;
            }
            return *this;
        }

        // ------------------------------------------------------------------------------
        // 2) 조회 — const 가 아닌 원소 접근도 읽기 가드다(`vector::at` 의 주석과 같은 까닭: 가드는 반환과 함께 끝나 밖으로 나간
        //    참조를 덮지 못하고, 표준이 레이스 판정에서 const 로 보는 연산이다)
        // ------------------------------------------------------------------------------
        /** @brief position 위치의 원소를 반환합니다(범위는 개발 구성에서만 확인). */
        reference operator[]( size_type position )
        {
            SW_SCOPED_RACE( Read, *this );
            SW_CHECK_INDEX( position, _size );
            return *slotAt( position );
        }

        /** @brief position 위치의 원소를 반환합니다(범위는 개발 구성에서만 확인). */
        const_reference operator[]( size_type position ) const
        {
            SW_SCOPED_RACE( Read, *this );
            SW_CHECK_INDEX( position, _size );
            return *slotAt( position );
        }

        reference       front() { return ( *this )[0]; }
        const_reference front() const { return ( *this )[0]; }
        reference       back()
        {
            SW_CHECK_INDEX( 0, _size );
            return ( *this )[_size - 1];
        }
        const_reference back() const
        {
            SW_CHECK_INDEX( 0, _size );
            return ( *this )[_size - 1];
        }

        iterator       begin() noexcept { return iterator( this, 0 ); }
        const_iterator begin() const noexcept { return const_iterator( this, 0 ); }
        const_iterator cbegin() const noexcept { return begin(); }
        iterator       end() noexcept { return iterator( this, _size ); }
        const_iterator end() const noexcept { return const_iterator( this, _size ); }
        const_iterator cend() const noexcept { return end(); }

        bool empty() const noexcept
        {
            SW_SCOPED_RACE( Read, *this );
            return _size == 0;
        }

        size_type size() const noexcept
        {
            SW_SCOPED_RACE( Read, *this );
            return _size;
        }

        // ------------------------------------------------------------------------------
        // 3) 변경 — 끝에서만 넣고 뺀다
        // ------------------------------------------------------------------------------
        /** @brief 끝에 원소를 제자리 생성합니다. 이미 있는 원소의 주소는 그대로입니다. */
        template <class... Args>
        reference emplace_back( Args&&... args )
        {
            SW_SCOPED_RACE( Write, *this );
            if ( _size == _listChunk.size() * kElementPerChunk )
                _listChunk.push_back( AllocTraits::allocate( _allocator, kElementPerChunk ) );
            T* const pSlot = slotAt( _size );
            AllocTraits::construct( _allocator, pSlot, std::forward<Args>( args )... );
            ++_size;
            return *pSlot;
        }

        void push_back( const T& value ) { emplace_back( value ); }
        void push_back( T&& value ) { emplace_back( std::move( value ) ); }

        void pop_back()
        {
            SW_SCOPED_RACE( Write, *this );
            SW_CHECK_INDEX( 0, _size );
            if ( _size == 0 )
                return;
            --_size;
            AllocTraits::destroy( _allocator, slotAt( _size ) );
        }

        /** @brief 원소를 모두 뒤에서부터 없앱니다. 청크는 남겨 다시 채울 때 씁니다. */
        void clear() noexcept
        {
            SW_SCOPED_RACE( Write, *this );
            while ( _size > 0 )
            {
                --_size;
                AllocTraits::destroy( _allocator, slotAt( _size ) );
            }
        }

        void swap( PagedArray& other ) noexcept
        {
            SW_SCOPED_RACE( Write, *this );
            SW_SCOPED_RACE( Write, other );
            _listChunk.swap( other._listChunk );
            std::swap( _size, other._size );
            std::swap( _allocator, other._allocator );
        }

    private:
        /** @brief @p index 번 원소 칸의 주소입니다(생성 여부는 부르는 쪽이 안다). */
        T* slotAt( size_t index ) const { return _listChunk[index / kElementPerChunk] + index % kElementPerChunk; }

        /** @brief 반복자(`internal::IndexIterator`)가 역참조하는 칸입니다. 끝을 넘은 번호는 개발 구성에서 알린다. */
        T* getIteratorSlot( size_t index )
        {
            SW_CHECK_INDEX( index, _size );
            return slotAt( index );
        }
        const T* getIteratorSlot( size_t index ) const
        {
            SW_CHECK_INDEX( index, _size );
            return slotAt( index );
        }

        /** @brief 비운 줄의 청크를 모두 돌려줍니다. */
        void releaseChunks()
        {
            for ( T* pChunk : _listChunk )
            {
                AllocTraits::deallocate( _allocator, pChunk, kElementPerChunk );
            }
            _listChunk.clear();
        }

    private:
        vector<T*>                     _listChunk;   ///< 청크 주소(번호 순). 청크는 줄이 죽거나 넘겨질 때까지 움직이지 않는다
        size_t                         _size{ 0 };   ///< 생성된 원소 수
        SW_NO_UNIQUE_ADDRESS Allocator _allocator{}; ///< 청크 할당자
    };
} // namespace sw
