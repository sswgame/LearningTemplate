/**
 * @file SortedContainerBase.h
 * @brief 키 순서로 도는 컨테이너(`map` · `set`)의 자체 구현 몸통입니다(기본 구성, 정렬 벡터 `internal::SortedStorage`) — 공개 API · 레이스 검사 · 이터레이터 세대 검사.
 * @details std 구성(`SW_ENABLE_STL_CONTAINER`)에서는 `sw::map` · `sw::set` 이 std::map · std::set 의 별칭이라 이 헤더를 읽지 않는다(map.h).
 *
 *          두 구성의 공통 계약은 약한 쪽이다: 원소 주소 · 이터레이터는 삽입 · 삭제 · 비우기 · 대입 뒤 무효이고, 삽입 · 삭제는 O(n) 으로 본다(조회는 O(log n)).
 *          이터레이터는 양방향이다(정렬 벡터의 임의 접근 · 포인터 산술을 쓰면 std 구성에서 컴파일되지 않으므로 아예 주지 않는다).
 *          무효화는 검사 구성에서 세대로 잡는다(`DenseHashTable` 과 같은 장치): 변경마다 세대를 올리고 이터레이터는 만들 때의 세대와 다르면 역참조 · 전진 · 비교에서 단언한다.
 *          배포 구성은 칸도 검사도 없어 저장의 반복자 그대로다.
 */
#pragma once
#include "Core/Concurrency/RaceDetectContext.h"
#include "Core/Container/BitwiseRelocatable.h"
#include "Core/Container/pair.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/StdHeaders.h"

#if defined( SW_ENABLE_STL_CONTAINER )
    #error "SortedContainerBase is the native sorted container: include Core/Container/map.h or set.h (std aliases under SW_ENABLE_STL_CONTAINER)"
#endif
/*
 * `map` 과 `set` 은 원소에서 키를 읽는 법만 다르다(쌍의 `first` / 원소 자신). 그 차이를 비교자 `ValueLess` 하나로 받고 나머지를 여기 한 벌로 둔다
 * (boost `flat_tree` · MSVC `_Tree` 가 map · set 을 한 몸통 위에 두는 것과 같다).
 *
 * 범위 삽입의 임시 버퍼는 컨테이너 자신의 할당자로 잡는다 — `std::stable_sort` · `std::inplace_merge` 는 `operator new` 로 버퍼를 잡아
 * sw 할당자와 할당 추적을 비켜 간다. 할당은 버퍼 하나(원소 수만큼)뿐이고, 병합 결과가 그 버퍼째 저장소가 된다(언리얼 `TArray::StableSort` 도 자기 할당자로 버퍼를 잡는다).
 */
namespace sw::internal
{
    /**
     * @brief 쌍의 키(`first`)만 견주는 비교자입니다(`map` 의 `ValueLess`). 원소끼리, 원소와 이종 키를 양쪽 순서로 받습니다.
     * @details 이종 키 쪽에서는 `.first` 를 읽지 않습니다(`upper_bound` 는 키를 왼쪽에 넘긴다).
     */
    template <typename Value, typename Compare>
    struct PairKeyLess
    {
        Compare _comp;

        bool operator()( const Value& left, const Value& right ) const { return _comp( left.first, right.first ); }
        template <typename K>
        bool operator()( const Value& left, const K& right ) const { return _comp( left.first, right ); }
        template <typename K>
        bool operator()( const K& left, const Value& right ) const { return _comp( left, right.first ); }
    };
} // namespace sw::internal

namespace sw::internal
{
    /** @brief 키가 겹치지 않는 정렬 벡터입니다. @p T 가 void 면 원소 자신이 키(집합)이고, 아니면 원소가 키 · 값 쌍입니다. */
    template <typename Key, typename T, typename Compare, typename Allocator>
    class SortedStorage
    {
        static constexpr bool kIsSet = std::is_void_v<T>;

    public:
        using value_type     = typename std::conditional_t<kIsSet, std::enable_if<true, Key>, std::enable_if<true, pair<Key, T>>>::type;
        using insert_type    = value_type; ///< 넣을 때 받는 형식
        using Container      = vector<value_type, Allocator>;
        using iterator       = typename Container::iterator;
        using const_iterator = typename Container::const_iterator;

        static constexpr bool kBitwiseRelocatable = is_bitwise_relocatable_v<Container> && std::is_empty_v<Compare>;

        SortedStorage( const Compare& comp, const Allocator& alloc )
            : _data( alloc )
            , _less( makeLess( comp ) )
        {
        }

        Allocator get_allocator() const noexcept { return _data.get_allocator(); }

        iterator       begin() noexcept { return _data.begin(); }
        const_iterator begin() const noexcept { return _data.begin(); }
        iterator       end() noexcept { return _data.end(); }
        const_iterator end() const noexcept { return _data.end(); }
        size_t         size() const noexcept { return _data.size(); }
        size_t         max_size() const noexcept { return _data.max_size(); }
        size_t         capacity() const noexcept { return _data.capacity(); }
        void           reserve( size_t count ) { _data.reserve( count ); }
        void           clear() noexcept { _data.clear(); }

        template <typename K>
        iterator lower_bound( const K& key )
        {
            return std::lower_bound( _data.begin(), _data.end(), key, _less );
        }
        template <typename K>
        const_iterator lower_bound( const K& key ) const
        {
            return std::lower_bound( _data.begin(), _data.end(), key, _less );
        }
        template <typename K>
        iterator upper_bound( const K& key )
        {
            return std::upper_bound( _data.begin(), _data.end(), key, _less );
        }
        template <typename K>
        const_iterator upper_bound( const K& key ) const
        {
            return std::upper_bound( _data.begin(), _data.end(), key, _less );
        }
        template <typename K>
        iterator find( const K& key )
        {
            const iterator it = lower_bound( key );
            return it != _data.end() && _less( key, *it ) == false ? it : _data.end();
        }
        template <typename K>
        const_iterator find( const K& key ) const
        {
            const const_iterator it = lower_bound( key );
            return it != _data.end() && _less( key, *it ) == false ? it : _data.end();
        }

        template <typename V>
        pair<iterator, bool> insert( V&& value )
        {
            const iterator it = std::lower_bound( _data.begin(), _data.end(), value, _less );
            if ( it != _data.end() && _less( value, *it ) == false )
                return { it, false };
            return { _data.insert( it, std::forward<V>( value ) ), true };
        }

        template <typename K, class... Args>
        pair<iterator, bool> tryEmplace( K&& key, Args&&... args )
        {
            const iterator it = lower_bound( key );
            if ( it != _data.end() && _less( key, *it ) == false )
                return { it, false };
            return { _data.emplace( it, std::piecewise_construct, std::forward_as_tuple( std::forward<K>( key ) ), std::forward_as_tuple( std::forward<Args>( args )... ) ), true };
        }

        /**
         * @brief [first, last) 를 넣습니다. 키가 이미 있거나 범위 안에서 겹치면 먼저 온 것(있던 원소, 그다음 입력 순서) 하나만 남습니다.
         * @details 꼬리에 붙여 안정 정렬하고 겹친 키를 걸러 한 번 병합한다(`mergeAppendedRange`) — O(n log n)(감사 C-9: 원소마다 정렬 위치에 끼우면 O(n²)였다.
         *          std::map 범위 구축 · 언리얼 `TSortedMap` 과 같은 결과).
         */
        template <class InputIt>
        void insertRange( InputIt first, InputIt last )
        {
            const size_t oldSize = _data.size();
            for ( ; first != last; ++first )
            {
                _data.emplace_back( *first );
            }

            mergeAppendedRange( _data, oldSize, _less );
        }

        iterator erase( const_iterator position )
        {
            SW_CHECK_INDEX( position - _data.cbegin(), _data.size() );
            return _data.erase( position );
        }
        iterator erase( const_iterator first, const_iterator last )
        {
            SW_CHECK_INDEX_OR_END( last - _data.cbegin(), _data.size() );
            SW_CHECK_INDEX_OR_END( first - _data.cbegin(), last - _data.cbegin() );
            return _data.erase( first, last );
        }

        void swap( SortedStorage& other ) noexcept
        {
            _data.swap( other._data );
            std::swap( _less, other._less );
        }

    private:
        struct SetLess
        {
            Compare _comp;
            template <typename L, typename R>
            bool operator()( const L& left, const R& right ) const
            {
                return _comp( left, right );
            }
        };
        using ValueLess = std::conditional_t<kIsSet, SetLess, PairKeyLess<value_type, Compare>>;

        static ValueLess makeLess( const Compare& comp ) { return ValueLess{ comp }; }

        /**
         * @brief data[oldSize, end) 에 붙인 원소를 [0, oldSize) 의 정렬 순서에 합칩니다. 같은 키는 먼저 온 것(있던 원소, 그다음 붙인 순서)만 남습니다.
         * @param data   [0, oldSize) 는 정렬되어 있고 키가 겹치지 않는다.
         * @param less   원소 둘을 받는 엄격 약순서 비교자.
         */
        static void mergeAppendedRange( Container& data, const size_t oldSize, const ValueLess& less )
        {
            using container_difference_type = typename Container::difference_type;
            const size_t tailCount          = data.size() - oldSize;
            if ( tailCount == 0 )
                return;

            const auto middle = data.begin() + static_cast<container_difference_type>( oldSize );

            // 1) 꼬리 안정 정렬 — 짧은 구간은 삽입 정렬(제자리), 그 위는 아래에서 위로 병합 정렬(버퍼는 컨테이너 할당자).
            static constexpr size_t kRunLength = 16;
            for ( size_t runStart = 0; runStart < tailCount; runStart += kRunLength )
            {
                const auto runFirst = middle + static_cast<container_difference_type>( runStart );
                const auto runLast  = middle + static_cast<container_difference_type>( std::min( runStart + kRunLength, tailCount ) );
                for ( auto it = runFirst; it != runLast; ++it )
                {
                    std::rotate( std::upper_bound( runFirst, it, *it, less ), it, it + 1 ); // upper_bound — 같은 키 뒤에 둬 안정
                }
            }

            Container buffer( data.get_allocator() ); // 필요할 때만 잡는다 — 짧은 꼬리를 정렬된 채 붙이면 할당이 없다
            for ( size_t width = kRunLength; width < tailCount; width *= 2 )
            {
                buffer.clear();
                buffer.reserve( data.size() ); // 병합 결과(3)까지 담을 크기 — 두 번째부터는 아무것도 하지 않는다
                for ( size_t leftStart = 0; leftStart < tailCount; leftStart += width * 2 )
                {
                    const auto leftFirst  = middle + static_cast<container_difference_type>( leftStart );
                    const auto rightFirst = middle + static_cast<container_difference_type>( std::min( leftStart + width, tailCount ) );
                    const auto rightLast  = middle + static_cast<container_difference_type>( std::min( leftStart + width * 2, tailCount ) );
                    std::merge( std::make_move_iterator( leftFirst ), std::make_move_iterator( rightFirst ), std::make_move_iterator( rightFirst ),
                                std::make_move_iterator( rightLast ), std::back_inserter( buffer ), less ); // 같으면 왼쪽 먼저 — 안정
                }
                std::move( buffer.begin(), buffer.end(), middle );
            }

            // 2) 정렬된 꼬리에서 같은 키의 첫 원소만 남기고, 앞쪽(있던 원소)에 있는 키를 뺀다.
            auto tailEnd = std::unique( middle, data.end(), [&less]( const value_type& kept, const value_type& next )
            { return less( kept, next ) == false; } );
            tailEnd      = std::remove_if( middle, tailEnd, [&]( const value_type& value )
                 { return std::binary_search( data.begin(), middle, value, less ); } );
            data.erase( tailEnd, data.end() );

            // 3) 앞쪽과 꼬리를 버퍼로 한 번 병합하고 버퍼를 저장소로 삼는다. 꼬리가 모두 앞쪽 뒤면(정렬된 입력 붙이기) 병합하지 않는다.
            const auto merged = data.begin() + static_cast<container_difference_type>( oldSize );
            if ( oldSize == 0 || merged == data.end() || less( *( merged - 1 ), *merged ) )
                return;
            buffer.clear();
            buffer.reserve( data.size() );
            std::merge( std::make_move_iterator( data.begin() ), std::make_move_iterator( merged ), std::make_move_iterator( merged ), std::make_move_iterator( data.end() ),
                        std::back_inserter( buffer ), less );
            data.swap( buffer );
        }

    private:
        Container _data;
        ValueLess _less;
    };
} // namespace sw::internal

namespace sw::internal
{
    /**
     * @brief 키가 겹치지 않는 정렬 컨테이너입니다.
     * @tparam T       값 형식. void 면 키만 든 집합입니다(원소를 바꿀 수 없다).
     * @tparam Compare 키끼리 견주는 엄격 약순서.
     */
    template <typename Key, typename T, typename Compare, typename Allocator>
    class SortedContainerBase
    {
    protected:
        using Storage = SortedStorage<Key, T, Compare, Allocator>;

    public:
        /** @brief 키 순서로 도는 양방향 이터레이터입니다. */
        template <bool kConst>
        class Iterator
        {
            using StorageIterator = std::conditional_t<kConst, typename Storage::const_iterator, typename Storage::iterator>;

        public:
            using iterator_category = std::bidirectional_iterator_tag;
            using value_type        = typename Storage::value_type;
            using difference_type   = std::ptrdiff_t;
            using reference         = std::conditional_t<kConst || std::is_void_v<T>, const value_type&, value_type&>;
            using pointer           = std::remove_reference_t<reference>*;

            Iterator() = default;
            /** @brief iterator → const_iterator 변환입니다. */
            template <bool kOtherConst, typename = std::enable_if_t<kConst && kOtherConst == false>>
            Iterator( const Iterator<kOtherConst>& other )
                : _it{ other._it }
#if defined( SW_DO_CHECKS )
                , _pOwner{ other._pOwner }
                , _generation{ other._generation }
#endif
            {
            }

            reference operator*() const
            {
                assertGeneration();
                return *_it;
            }
            pointer operator->() const
            {
                assertGeneration();
                return std::addressof( *_it );
            }
            Iterator& operator++()
            {
                assertGeneration();
                ++_it;
                return *this;
            }
            Iterator operator++( int )
            {
                Iterator previous = *this;
                ++*this;
                return previous;
            }
            Iterator& operator--()
            {
                assertGeneration();
                --_it;
                return *this;
            }
            Iterator operator--( int )
            {
                Iterator previous = *this;
                --*this;
                return previous;
            }

            template <bool kOtherConst>
            bool operator==( const Iterator<kOtherConst>& other ) const
            {
                assertGeneration(); // 낡은 `end()` 와 견주면 정렬 벡터에서는 놓아 준 버퍼의 주소를 견준다
                other.assertGeneration();
                return _it == other._it;
            }
            template <bool kOtherConst>
            bool operator!=( const Iterator<kOtherConst>& other ) const
            {
                return ( *this == other ) == false;
            }

        private:
            Iterator( [[maybe_unused]] const SortedContainerBase* pOwner, StorageIterator it )
                : _it{ it }
#if defined( SW_DO_CHECKS )
                , _pOwner{ pOwner }
                , _generation{ pOwner->_iteratorGeneration }
#endif
            {
            }

            void assertGeneration() const noexcept
            {
#if defined( SW_DO_CHECKS )
                SW_LOW_LEVEL_ASSERT( _pOwner == nullptr || _pOwner->_iteratorGeneration == _generation,
                                     "sorted container iterator used after insert/erase/clear/assign moved elements - take the iterator again (erase(it) returns the next one)" );
#endif
            }

        private:
            template <bool>
            friend class Iterator;
            friend class SortedContainerBase;

            StorageIterator _it{};
#if defined( SW_DO_CHECKS )
            const SortedContainerBase* _pOwner     = nullptr;
            uint32                     _generation = 0; ///< 만들 때의 컨테이너 세대
#endif
        };

        using value_type             = typename Storage::value_type;
        using insert_type            = typename Storage::insert_type; ///< 넣을 때 받는 형식(std 저장의 원소는 키가 const 인 std::pair 다)
        using size_type              = size_t;
        using difference_type        = std::ptrdiff_t;
        using key_compare            = Compare;
        using allocator_type         = Allocator;
        using reference              = value_type&;
        using const_reference        = const value_type&;
        using pointer                = value_type*;
        using const_pointer          = const value_type*;
        using iterator               = Iterator<false>;
        using const_iterator         = Iterator<true>;
        using reverse_iterator       = std::reverse_iterator<iterator>;
        using const_reverse_iterator = std::reverse_iterator<const_iterator>;

    public:
        // ------------------------------------------------------------------------------
        // 1) 생성 · 대입 — 레이스 컨텍스트 · 세대는 공유하지 않는다
        // ------------------------------------------------------------------------------
        /** @brief 빈 컨테이너로 둡니다. */
        SortedContainerBase()
            : _storage( Compare(), Allocator() ) {}

        /** @brief 비교자와 할당자를 지정합니다. */
        explicit SortedContainerBase( const Compare& comp, const Allocator& alloc = Allocator() )
            : _storage( comp, alloc ) {}

        /** @brief 지정한 할당자로 빈 컨테이너를 만듭니다. */
        explicit SortedContainerBase( const Allocator& alloc )
            : _storage( Compare(), alloc ) {}

        /** @brief [first, last) 를 넣고 정렬합니다. */
        template <class InputIt, typename = std::enable_if_t<kIsInputIterator<InputIt>>>
        SortedContainerBase( InputIt first, InputIt last, const Compare& comp = Compare(), const Allocator& alloc = Allocator() )
            : _storage( comp, alloc ) { _storage.insertRange( first, last ); }

        /** @brief 초기화 리스트를 넣고 정렬합니다. 맵에서 같은 키가 두 줄이면 단언합니다(`assertUniqueInitKeys`). */
        SortedContainerBase( std::initializer_list<insert_type> init, const Compare& comp = Compare(), const Allocator& alloc = Allocator() )
            : _storage( comp, alloc )
        {
            _storage.insertRange( init.begin(), init.end() );
            assertUniqueInitKeys( init.size() );
        }

        /** @brief 복사 생성합니다. */
        SortedContainerBase( const SortedContainerBase& other )
            : _storage( other._storage ) {}

        /** @brief 이동 생성합니다. */
        SortedContainerBase( SortedContainerBase&& other ) noexcept
            : _storage( std::move( other._storage ) )
        {
            other.bumpIteratorGeneration();
        }

        SortedContainerBase& operator=( const SortedContainerBase& other )
        {
            if ( this != &other )
            {
                SW_SCOPED_RACE_WRITE();
                SW_SCOPED_RACE_READ_OTHER( other );
                bumpIteratorGeneration();
                _storage = other._storage;
            }
            return *this;
        }

        SortedContainerBase& operator=( SortedContainerBase&& other ) noexcept
        {
            if ( this != &other )
            {
                SW_SCOPED_RACE_WRITE();
                SW_SCOPED_RACE_WRITE_OTHER( other );
                bumpIteratorGeneration();
                other.bumpIteratorGeneration();
                _storage = std::move( other._storage );
            }
            return *this;
        }

        // ------------------------------------------------------------------------------
        // 2) 조회 — O(log n) 검색 · 이터레이터 · 크기
        // ------------------------------------------------------------------------------
        allocator_type get_allocator() const noexcept
        {
            SW_SCOPED_RACE_READ();
            return _storage.get_allocator();
        }

        iterator begin() noexcept
        {
            SW_SCOPED_RACE_READ();
            return iterator( this, _storage.begin() );
        }

        const_iterator begin() const noexcept
        {
            SW_SCOPED_RACE_READ();
            return const_iterator( this, _storage.begin() );
        }

        const_iterator cbegin() const noexcept { return begin(); }

        iterator end() noexcept
        {
            SW_SCOPED_RACE_READ();
            return iterator( this, _storage.end() );
        }

        const_iterator end() const noexcept
        {
            SW_SCOPED_RACE_READ();
            return const_iterator( this, _storage.end() );
        }

        const_iterator         cend() const noexcept { return end(); }
        reverse_iterator       rbegin() noexcept { return reverse_iterator( end() ); }
        const_reverse_iterator rbegin() const noexcept { return const_reverse_iterator( end() ); }
        const_reverse_iterator crbegin() const noexcept { return rbegin(); }
        reverse_iterator       rend() noexcept { return reverse_iterator( begin() ); }
        const_reverse_iterator rend() const noexcept { return const_reverse_iterator( begin() ); }
        const_reverse_iterator crend() const noexcept { return rend(); }

        bool empty() const noexcept { return size() == 0; }

        size_type size() const noexcept
        {
            SW_SCOPED_RACE_READ();
            return _storage.size();
        }

        size_type max_size() const noexcept
        {
            SW_SCOPED_RACE_READ();
            return _storage.max_size();
        }

        /** @brief 정렬 벡터의 용량을 미리 잡습니다. std::map · std::set 에 없는 멤버라 std 구성에서는 컴파일되지 않는다(자체 구현의 테스트만 쓴다). */
        void reserve( size_type count )
        {
            SW_SCOPED_RACE_WRITE();
            bumpIteratorGeneration();
            _storage.reserve( count );
        }

        size_type capacity() const noexcept
        {
            SW_SCOPED_RACE_READ();
            return _storage.capacity();
        }

        /** @brief 키와 같은 원소의 개수(0 또는 1)를 반환합니다. */
        template <typename K>
        size_type count( const K& key ) const
        {
            SW_SCOPED_RACE_READ();
            return _storage.find( key ) != _storage.end() ? 1 : 0;
        }

        template <typename K>
        iterator find( const K& key )
        {
            SW_SCOPED_RACE_READ();
            return iterator( this, _storage.find( key ) );
        }

        template <typename K>
        const_iterator find( const K& key ) const
        {
            SW_SCOPED_RACE_READ();
            return const_iterator( this, _storage.find( key ) );
        }

        /** @brief 키와 같은 원소의 범위를 반환합니다(equal_range). */
        template <typename K>
        pair<iterator, iterator> equal_range( const K& key )
        {
            SW_SCOPED_RACE_READ();
            return { iterator( this, _storage.lower_bound( key ) ), iterator( this, _storage.upper_bound( key ) ) };
        }

        /** @brief 키와 같은 원소의 범위를 반환합니다(equal_range). */
        template <typename K>
        pair<const_iterator, const_iterator> equal_range( const K& key ) const
        {
            SW_SCOPED_RACE_READ();
            return { const_iterator( this, _storage.lower_bound( key ) ), const_iterator( this, _storage.upper_bound( key ) ) };
        }

        /** @brief 키보다 작지 않은 첫 원소를 가리키는 이터레이터를 반환합니다(lower_bound). */
        template <typename K>
        iterator lower_bound( const K& key )
        {
            SW_SCOPED_RACE_READ();
            return iterator( this, _storage.lower_bound( key ) );
        }

        /** @brief 키보다 작지 않은 첫 원소를 가리키는 이터레이터를 반환합니다(lower_bound). */
        template <typename K>
        const_iterator lower_bound( const K& key ) const
        {
            SW_SCOPED_RACE_READ();
            return const_iterator( this, _storage.lower_bound( key ) );
        }

        /** @brief 키보다 큰 첫 원소를 가리키는 이터레이터를 반환합니다(upper_bound). */
        template <typename K>
        iterator upper_bound( const K& key )
        {
            SW_SCOPED_RACE_READ();
            return iterator( this, _storage.upper_bound( key ) );
        }

        /** @brief 키보다 큰 첫 원소를 가리키는 이터레이터를 반환합니다(upper_bound). */
        template <typename K>
        const_iterator upper_bound( const K& key ) const
        {
            SW_SCOPED_RACE_READ();
            return const_iterator( this, _storage.upper_bound( key ) );
        }

        // ------------------------------------------------------------------------------
        // 3) 변경 — 정렬을 유지하며 insert/erase. 뒤에는 이터레이터 · 원소 주소가 무효다
        // ------------------------------------------------------------------------------
        void clear() noexcept
        {
            SW_SCOPED_RACE_WRITE();
            bumpIteratorGeneration();
            _storage.clear();
        }

        pair<iterator, bool> insert( const insert_type& value )
        {
            SW_SCOPED_RACE_WRITE();
            return wrapInserted( _storage.insert( value ) );
        }

        pair<iterator, bool> insert( insert_type&& value )
        {
            SW_SCOPED_RACE_WRITE();
            return wrapInserted( _storage.insert( std::move( value ) ) );
        }

        iterator insert( [[maybe_unused]] const_iterator hint, const insert_type& value ) { return insert( value ).first; }

        iterator insert( [[maybe_unused]] const_iterator hint, insert_type&& value ) { return insert( std::move( value ) ).first; }

        /** @brief [first, last) 를 넣습니다. 키가 이미 있거나 범위 안에서 겹치면 먼저 온 것(있던 원소, 그다음 입력 순서) 하나만 남습니다. */
        template <class InputIt, typename = std::enable_if_t<kIsInputIterator<InputIt>>>
        void insert( InputIt first, InputIt last )
        {
            SW_SCOPED_RACE_WRITE();
            bumpIteratorGeneration();
            _storage.insertRange( first, last );
        }

        void insert( std::initializer_list<insert_type> ilist ) { insert( ilist.begin(), ilist.end() ); }

        template <class... Args>
        pair<iterator, bool> emplace( Args&&... args )
        {
            insert_type value( std::forward<Args>( args )... );
            return insert( std::move( value ) );
        }

        /** @brief 원소를 만들어 삽입합니다. 힌트는 쓰지 않습니다. */
        template <class... Args>
        iterator emplace_hint( [[maybe_unused]] const_iterator hint, Args&&... args ) { return emplace( std::forward<Args>( args )... ).first; }

        iterator erase( iterator position ) { return erase( const_iterator( position ) ); }

        iterator erase( const_iterator position )
        {
            SW_SCOPED_RACE_WRITE();
            position.assertGeneration();
            bumpIteratorGeneration();
            return iterator( this, _storage.erase( position._it ) );
        }

        iterator erase( const_iterator first, const_iterator last )
        {
            SW_SCOPED_RACE_WRITE();
            first.assertGeneration();
            last.assertGeneration();
            bumpIteratorGeneration();
            return iterator( this, _storage.erase( first._it, last._it ) );
        }

        /** @brief 키와 같은 원소를 제거하고, 제거한 개수(0 또는 1)를 반환합니다. */
        template <typename K, typename = std::enable_if_t<std::is_convertible_v<const K&, const_iterator> == false>>
        size_type erase( const K& key )
        {
            SW_SCOPED_RACE_WRITE();
            const typename Storage::iterator it = _storage.find( key );
            if ( it == _storage.end() )
                return 0;
            bumpIteratorGeneration();
            _storage.erase( it );
            return 1;
        }

        void swap( SortedContainerBase& other ) noexcept
        {
            SW_SCOPED_RACE_WRITE();
            SW_SCOPED_RACE_WRITE_OTHER( other );
            bumpIteratorGeneration();
            other.bumpIteratorGeneration();
            _storage.swap( other._storage );
        }

    protected:
        /** @brief 내용을 @p ilist 로 바꿉니다 — 파생 형식의 `operator=( initializer_list )` 가 자기 형식을 돌려주며 부릅니다. */
        void assign( std::initializer_list<insert_type> ilist )
        {
            SW_SCOPED_RACE_WRITE();
            clear();
            insert( ilist.begin(), ilist.end() );
            assertUniqueInitKeys( ilist.size() );
        }

        /**
         * @brief 맵의 초기화 리스트가 키를 겹치지 않았는지 봅니다(넣은 뒤 크기가 줄 수와 같아야 한다). 겹친 뒷줄은 조용히 버려지므로 고정 표의 오타를 여기서 잡는다.
         * @details 집합은 보지 않는다(같은 값을 하나로 모으는 쓰임이 있다). std 구성(`SW_ENABLE_STL_CONTAINER`)은 std::map 그대로 둔다(사용자 결정 2026-11-28).
         */
        void assertUniqueInitKeys( [[maybe_unused]] size_t rowCount ) const noexcept
        {
#if !defined( SW_ENABLE_STL_CONTAINER )
            if constexpr ( std::is_void_v<T> == false )
                SW_LOW_LEVEL_ASSERT( _storage.size() == rowCount, "map initializer list repeats a key - %zu rows became %zu entries", rowCount, _storage.size() );
#endif
        }

        /** @brief 저장의 삽입 결과를 이터레이터로 감쌉니다. 새로 넣었으면 세대를 올립니다. */
        pair<iterator, bool> wrapInserted( const pair<typename Storage::iterator, bool>& inserted )
        {
            if ( inserted.second )
                bumpIteratorGeneration();
            return { iterator( this, inserted.first ), inserted.second };
        }

#if defined( SW_DO_CHECKS )
        void bumpIteratorGeneration() noexcept { ++_iteratorGeneration; }
#else
        static void bumpIteratorGeneration() noexcept {}
#endif

    protected:
        Storage _storage;
#if defined( SW_DO_CHECKS )
        uint32 _iteratorGeneration{ 0 }; ///< 원소 자리를 옮기는 변경마다 오르는 세대(검사 구성만 — 배포 sizeof 는 그대로)
#endif
        SW_RACE_CTX_MEMBER
    };
} // namespace sw::internal
