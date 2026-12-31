/**
 * @file vector.h
 * @brief 연속 배열 sw::vector 입니다(std::vector 와 인터페이스 호환). 검사 구성에서는 RaceDetectContext 로 동시 접근을 잡아내고, InlineAllocator 와 함께 쓰면 SBO 를 지원합니다.
 * @details 구현은 여기 한 자리에서 구성(`SW_ENABLE_STL_CONTAINER`)으로 고른다. 기본은 이 파일의 자체 구현이고, 켜면 `sw::vector` 가 std::vector 의 형식 별칭이라
 *          사용자 코드가 std 와 그대로 바꿔 끼워진다. 레이스 검사 · 범위 밖 단언 후 자르기 · 반복자 세대 검사(배포는 맨 포인터 반복자) · 옮긴 뒤 빈 목록은 자체 구현에만 있고, std 구성은 표준 계약을 따른다.
 *          두 구성에 남는 검사는 형식으로 거는 `VectorElementCheck`(`vector<bool>` 금지)다. std 에 없는 연산은 멤버로 두지 않고 `VectorUtil` 에 둔다(`resizeForOverwrite`).
 *          언리얼은 `TArray` 하나로 고정해 std 와 바꿀 수 없고, EASTL 은 같은 이름 · 같은 API 의 자체 구현이라 std 와 바꿔 끼울 수 있다. 우리는 EASTL 쪽이고, 바꿔 끼우면 이름째 std 형식이 된다.
 *          `small_vector`(인라인 할당자)는 std 짝이 없어 std 구성에서는 인라인 버퍼 없는 `vector<T>` 별칭이다.
 *          아레나 할당자(`FrameAllocator`, LinearAllocator.h)를 준 `vector<T, FrameAllocator<T>>` 는 std 구성에서 그대로 `std::vector<T, FrameAllocator<T>>` 다(std::vector 는 상태 있는 할당자를 받는다).
 */
#pragma once
#include "Core/Base/StdHeaders.h"
#include "Core/Concurrency/RaceDetectContext.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Memory/is_bitwise_relocatable.h"

namespace sw
{
    /**
     * @brief SBO(Small Buffer Optimization)용 인라인 버퍼를 가진 할당자입니다.
     * @details sw::vector 가 이 할당자를 알아보고 SBO 를 켭니다. 버퍼가 모자라면 컨테이너 기본 할당자(`ContainerAllocator`)로 힙에서 잡습니다.
     *          std 벡터는 이 할당자를 옮길 수 없어(버퍼가 할당자 안에 있다) `small_vector` 는 `SW_ENABLE_STL_CONTAINER` 구성에서 인라인 버퍼 없는 `vector<T>` 별칭입니다.
     */
    template <typename T, size_t N>
    struct InlineAllocator
    {
        using value_type = T;

        template <class U>
        struct rebind
        {
            using other = InlineAllocator<U, N>;
        };
        alignas( T ) uint8 _buffer[N * sizeof( T )];

        // 버퍼를 건드리지 않는다. 원소는 vector 가 원소 수만큼 옮긴다. `= default` 면 복사 · 이동마다 N 칸을 통째로 베끼고(`get_allocator()` 를 거쳐 두 번),
        // 값 초기화 `Allocator()`(vector 생성자)가 버퍼를 0 으로 채운다(StreamNetTransport 의 패킷 버퍼면 보낼 때마다 1.4 KB).
        // NOLINTNEXTLINE(modernize-use-equals-default, cppcoreguidelines-pro-type-member-init) — 위 이유로 버퍼를 비워 둔다
        InlineAllocator() noexcept {}
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init, bugprone-copy-constructor-init) — 새 버퍼는 비어 있다(원소는 vector 가 옮긴다)
        InlineAllocator( const InlineAllocator& ) noexcept {}
        // NOLINTNEXTLINE(bugprone-unhandled-self-assignment) — 버퍼를 건드리지 않아 자기 대입에도 할 일이 없다
        InlineAllocator& operator=( const InlineAllocator& ) noexcept { return *this; }

        // 인라인 버퍼는 vector 가 `get_inline_buffer` 로 직접 쓴다. 용량 N 으로 시작해 N 을 넘을 때만 allocate 를 부르고, 인라인 버퍼는
        // 풀지 않는다(`is_inline`). 그래서 여기서 버퍼를 쓰는지 따로 셀 일이 없다. 늘 힙이다.
        T*   allocate( size_t n ) { return ContainerAllocator<T>().allocate( n ); }
        void deallocate( T* p, size_t n ) noexcept { ContainerAllocator<T>().deallocate( p, n ); }

        // sw::vector 가 SBO 여부를 알아볼 수 있도록 버퍼 포인터를 내준다
        T*     get_inline_buffer() { return reinterpret_cast<T*>( _buffer ); }
        size_t get_inline_capacity() const { return N; }
    };

    template <typename Alloc, typename = void>
    struct has_inline_allocator : std::false_type
    {
    };
    template <typename Alloc>
    struct has_inline_allocator<Alloc, std::void_t<decltype( std::declval<Alloc&>().get_inline_buffer() )>> : std::true_type
    {
    };

    /**
     * @brief `vector` 의 원소 형식을 컴파일 시점에 거릅니다. `vector<bool>` 은 오류로 멈춥니다.
     * @details 불 목록은 한 가지 길로 모은다. 비트 목록은 `DynamicBitset`(리플렉션이 값 하나로 다룬다), 주소가 필요한 불 원소(리플렉션 컨테이너)는 `vector<uint8>` 이다.
     *          std 구성의 `vector<bool>` 은 비트로 묶는 프록시라 같은 이름이 구성마다 다른 뜻이 된다.
     */
    template <typename T>
    struct VectorElementCheck
    {
        static_assert( std::is_same_v<std::remove_cv_t<T>, bool> == false, "sw::vector<bool> is not allowed. Use DynamicBitset (bits) or vector<uint8> (addressable flags)." );
        using type = void;
    };

    /**
     * @brief @p T 가 입력 반복자(`std::iterator_traits<T>::iterator_category` 가 `std::input_iterator_tag` 로 바뀐다)면 참입니다 — 반복자 쌍을 받는 생성자 · `assign` · `insert` 의 제약.
     * @details `std::vector` 와 같은 조건이다(LegacyInputIterator). 예전 제약은 "정수가 아님" 하나라 같은 형식 둘의 중괄호 목록 `{ a, b }` 가 아무 `vector<U>` 로도
     *          (a, b) 반복자 쌍으로 바뀌어 `vector<A>` · `vector<B>` 오버로드 쌍이 모호했다(RenderGraph::addPass). C++17 의 `iterator_traits` 는 반복자가 아닌 형식에 비어 있다.
     */
    template <typename T, typename = void>
    struct IsInputIterator : std::false_type
    {
    };
    template <typename T>
    struct IsInputIterator<T, std::void_t<typename std::iterator_traits<T>::iterator_category>>
        : std::is_convertible<typename std::iterator_traits<T>::iterator_category, std::input_iterator_tag>
    {
    };
    template <typename T>
    inline constexpr bool kIsInputIterator = IsInputIterator<T>::value;

    /**
     * @brief 원소를 바이트 단위로 통째로 옮겨도 되는 타입인지 판정합니다.
     * @details 복사와 소멸 어느 쪽에도 사용자 코드가 없어야 합니다. 둘 다일 때만 "원소마다 placement new" 루프를 `memcpy`
     *          한 번으로 바꿀 수 있습니다. 하나라도 아니면 생성자나 소멸자가 돌아야 하므로 루프가 맞습니다.
     * @note 실측: `GPUInstance`(96바이트) 20,000개를 옮기는 데 원소 루프는 329us, 바이트 복사는 ~130us 입니다. 게임 스레드가
     *       매 프레임 렌더 패킷에 스냅샷을 싣는 곳이라 그 차이가 그대로 프레임 시간입니다.
     */
    template <typename T>
    inline constexpr bool is_bitwise_copyable_v = std::is_trivially_copyable_v<T> && std::is_trivially_destructible_v<T>;

    struct VectorUtil; // 자체 구현의 `resizeForOverwrite` 를 여는 곳(std 에 없는 연산은 멤버로 공개하지 않는다)

#if !defined( SW_ENABLE_STL_CONTAINER )
    #if defined( SW_DO_CHECKS )
    template <typename T, typename Allocator>
    class vector;

    namespace internal
    {
        /**
         * @brief 검사 구성의 `sw::vector` 반복자입니다. 원소 포인터와 함께 벡터의 세대 칸을 가리키고, 만들 때의 세대와 지금 세대가 다르면 역참조 · 이동에서 단언합니다.
         * @details 벡터는 크기나 버퍼를 바꾸는 연산마다 세대를 올린다. 순회 중 `push_back` 이 버퍼를 옮겨 `auto& x` 가 놓아 준 메모리를 가리키는 꼴을 다음 `++` 에서 잡는다
         *          (MSVC `_ITERATOR_DEBUG_LEVEL` · 언리얼 `TArray` 범위 for 의 크기 검사 자리). 용량이 남아 버퍼가 그대로여도 단언해, 결과가 용량에 따라 갈리지 않는다.
         *          배포 구성의 반복자는 `T*` 그대로다(크기 · 비용 0). std 구성은 std 반복자라 이 검사가 없다.
         *          세대 칸은 힙 버퍼와 함께 사는 작은 힙 블록이다(MSVC `_Container_proxy` 자리). 벡터 이동 · swap · 바깥 벡터 재할당 때 버퍼와 함께 옮겨 가
         *          std 처럼 반복자가 살아 있고, 벡터가 죽으면 놓아 죽은 벡터의 반복자 사용은 해제 뒤 사용으로 드러난다. 힙 버퍼가 없는 동안(빈 벡터 · 인라인 버퍼)은
         *          벡터 안의 칸을 쓴다. 그때의 원소는 벡터 객체와 함께 옮겨져 이동 뒤 반복자가 어차피 무효다.
         *          아레나 할당자(프레임 지역 목록)는 늘 벡터 안의 칸을 쓴다 — 힙을 쓰지 않으려고 고른 할당자다. 대신 이동 · swap 뒤 반복자를 무효로 본다.
         * @tparam T 원소 형식. const 가 붙으면 `const_iterator` 다.
         */
        template <typename T>
        class VectorIterator
        {
        public:
            using iterator_category = std::random_access_iterator_tag;
            using value_type        = std::remove_cv_t<T>;
            using difference_type   = ptrdiff_t;
            using pointer           = T*;
            using reference         = T&;

            VectorIterator() = default;
            /** @brief iterator → const_iterator 변환입니다. */
            template <typename U = T, typename = std::enable_if_t<std::is_const_v<U>>>
            VectorIterator( const VectorIterator<std::remove_const_t<U>>& other ) noexcept // NOLINT(misc-explicit-constructor): iterator → const_iterator 는 암시 변환이다(std 컨테이너 요구)
                : _pElement{ other._pElement }
                , _pGeneration{ other._pGeneration }
                , _generation{ other._generation }
            {
            }

            reference operator*() const
            {
                assertGeneration();
                return *_pElement;
            }
            pointer operator->() const
            {
                assertGeneration();
                return _pElement;
            }
            reference operator[]( difference_type offset ) const
            {
                assertGeneration();
                return _pElement[offset];
            }

            VectorIterator& operator++()
            {
                assertGeneration();
                ++_pElement;
                return *this;
            }
            VectorIterator operator++( int )
            {
                VectorIterator previous = *this;
                ++*this;
                return previous;
            }
            VectorIterator& operator--()
            {
                assertGeneration();
                --_pElement;
                return *this;
            }
            VectorIterator operator--( int )
            {
                VectorIterator previous = *this;
                --*this;
                return previous;
            }
            VectorIterator& operator+=( difference_type offset )
            {
                assertGeneration();
                _pElement += offset;
                return *this;
            }
            VectorIterator& operator-=( difference_type offset )
            {
                assertGeneration();
                _pElement -= offset;
                return *this;
            }

            // 숨은 friend 라 iterator 와 const_iterator 를 섞어 견주면 const_iterator 쪽 판이 암시 변환으로 받는다
            friend VectorIterator  operator+( VectorIterator it, difference_type offset ) { return it += offset; }
            friend VectorIterator  operator+( difference_type offset, VectorIterator it ) { return it += offset; }
            friend VectorIterator  operator-( VectorIterator it, difference_type offset ) { return it -= offset; }
            friend difference_type operator-( const VectorIterator& left, const VectorIterator& right ) noexcept { return left._pElement - right._pElement; }
            friend bool            operator==( const VectorIterator& left, const VectorIterator& right ) noexcept { return left._pElement == right._pElement; }
            friend bool            operator!=( const VectorIterator& left, const VectorIterator& right ) noexcept { return left._pElement != right._pElement; }
            friend bool            operator<( const VectorIterator& left, const VectorIterator& right ) noexcept { return left._pElement < right._pElement; }
            friend bool            operator>( const VectorIterator& left, const VectorIterator& right ) noexcept { return left._pElement > right._pElement; }
            friend bool            operator<=( const VectorIterator& left, const VectorIterator& right ) noexcept { return left._pElement <= right._pElement; }
            friend bool            operator>=( const VectorIterator& left, const VectorIterator& right ) noexcept { return left._pElement >= right._pElement; }

        private:
            template <typename>
            friend class VectorIterator;
            template <typename, typename>
            friend class ::sw::vector;

            VectorIterator( T* pElement, const uint32* pGeneration ) noexcept
                : _pElement{ pElement }
                , _pGeneration{ pGeneration }
                , _generation{ *pGeneration }
            {
            }

            void assertGeneration() const noexcept
            {
                SW_LOW_LEVEL_ASSERT( _pGeneration == nullptr || *_pGeneration == _generation,
                                     "vector iterator used after the vector changed size or buffer (push_back/insert/erase/resize/reserve/clear/assign/swap) - take the iterator again or loop by index" );
            }

        private:
            T*            _pElement    = nullptr;
            const uint32* _pGeneration = nullptr; ///< 만든 벡터의 세대 칸(기본 생성이면 없다)
            uint32        _generation  = 0;       ///< 만들 때의 세대
        };
    } // namespace internal
    #endif

    /** @brief 자체 구현 vector 입니다. API 는 STL 과 같고, SBO 와 레이스 탐지를 지원합니다. 검사 구성의 반복자는 세대를 듭니다(`internal::VectorIterator`). */
    template <typename T, typename Allocator = ContainerAllocator<T>>
    class vector : private Allocator
    {
        using ElementCheck = typename VectorElementCheck<T>::type;

    public:
        using value_type      = T;
        using allocator_type  = Allocator;
        using size_type       = size_t;
        using difference_type = ptrdiff_t;
        using reference       = T&;
        using const_reference = const T&;
        using pointer         = T*;
        using const_pointer   = const T*;
    #if defined( SW_DO_CHECKS )
        using iterator       = internal::VectorIterator<T>;
        using const_iterator = internal::VectorIterator<const T>;
    #else
        using iterator       = T*;
        using const_iterator = const T*;
    #endif
        using reverse_iterator       = std::reverse_iterator<iterator>;
        using const_reverse_iterator = std::reverse_iterator<const_iterator>;
        template <class InputIt, typename std::enable_if_t<kIsInputIterator<InputIt>, int32> = 0>
        vector( InputIt first, InputIt last, const Allocator& alloc = Allocator() );
        template <class InputIt, typename std::enable_if_t<kIsInputIterator<InputIt>, int32> = 0>
        void assign( InputIt first, InputIt last );
        template <class InputIt, typename std::enable_if_t<kIsInputIterator<InputIt>, int32> = 0>
        iterator insert( const_iterator position, InputIt first, InputIt last );

        // ------------------------------------------------------------------------------
        // 1) 생성 · 소멸
        // ------------------------------------------------------------------------------
        vector() noexcept( noexcept( Allocator() ) );
        explicit vector( const Allocator& alloc ) noexcept;
        vector( size_type count, const T& value, const Allocator& alloc = Allocator() );
        explicit vector( size_type count, const Allocator& alloc = Allocator() );
        vector( const vector& other );
        vector( vector&& other ) noexcept;
        vector( std::initializer_list<T> init, const Allocator& alloc = Allocator() );
        ~vector();

        vector& operator=( const vector& other );
        vector& operator=( vector&& other ) noexcept;
        vector& operator=( std::initializer_list<T> ilist ); ///< 주의: `x = {}` 도 이 대입이라 버퍼를 남긴다. 놓으려면 `clear()` + `shrink_to_fit()`.
        void    assign( size_type count, const T& value );
        void    assign( std::initializer_list<T> ilist );

        // ------------------------------------------------------------------------------
        // 2) 조회
        // ------------------------------------------------------------------------------
        allocator_type         get_allocator() const noexcept;
        reference              at( size_type position );
        const_reference        at( size_type position ) const;
        reference              operator[]( size_type position );
        const_reference        operator[]( size_type position ) const;
        reference              front();
        const_reference        front() const;
        reference              back();
        const_reference        back() const;
        T*                     data() noexcept;
        const T*               data() const noexcept;
        iterator               begin() noexcept;
        const_iterator         begin() const noexcept;
        const_iterator         cbegin() const noexcept;
        iterator               end() noexcept;
        const_iterator         end() const noexcept;
        const_iterator         cend() const noexcept;
        reverse_iterator       rbegin() noexcept;
        const_reverse_iterator rbegin() const noexcept;
        const_reverse_iterator crbegin() const noexcept;
        reverse_iterator       rend() noexcept;
        const_reverse_iterator rend() const noexcept;
        const_reverse_iterator crend() const noexcept;
        bool                   empty() const noexcept;
        size_type              size() const noexcept;
        size_type              capacity() const noexcept;
        size_type              max_size() const noexcept;
        void                   reserve( size_type new_cap );
        void                   shrink_to_fit();

        // ------------------------------------------------------------------------------
        // 3) 변경
        // ------------------------------------------------------------------------------
        void     clear() noexcept;
        iterator insert( const_iterator position, const T& value );
        iterator insert( const_iterator position, T&& value );
        iterator insert( const_iterator position, size_type count, const T& value );
        iterator insert( const_iterator position, std::initializer_list<T> ilist );
        template <class... Args>
        iterator emplace( const_iterator position, Args&&... args );
        iterator erase( const_iterator position );
        iterator erase( const_iterator first, const_iterator last );
        void     push_back( const T& value );
        void     push_back( T&& value );
        template <class... Args>
        reference emplace_back( Args&&... args );
        void      pop_back();
        void      resize( size_type count );
        void      resize( size_type count, const value_type& value );
        void      swap( vector& other ) noexcept;

        // ------------------------------------------------------------------------------
        // 4) 비교 연산자
        // ------------------------------------------------------------------------------
        bool operator==( const vector& other ) const;
        bool operator!=( const vector& other ) const;
        /** @brief 사전식 비교입니다(`std::vector` 와 같다 — 정렬 컨테이너의 키로 쓸 수 있게). 원소에 `operator<` 가 있어야 인스턴스화됩니다. */
        bool operator<( const vector& other ) const;

    private:
        friend struct ::sw::VectorUtil;
        /** @brief 크기를 @p count 로 바꾸되 늘어난 원소를 초기화하지 않습니다. std 에 없는 연산이라 `VectorUtil::resizeForOverwrite` 로만 부릅니다. */
        void resizeForOverwrite( size_type count );

        constexpr bool has_inline_buffer() const;
        T*             get_inline_pointer();
        const T*       get_inline_pointer() const;
        size_t         get_inline_cap() const;
        void           resetToInlineBuffer() noexcept;
        void           shiftTailInternal( size_t offset, size_t count );
        bool           is_inline( const T* p ) const;
        T*             do_allocate( size_t n );
        void           do_deallocate( T* p, size_t n );
        /**
         * @brief 용량을 @p new_cap 으로 늘립니다(원소 옮기기와 옛 버퍼 해제까지 합니다). 인라인하지 않습니다.
         * @details `push_back` · `emplace_back` 의 느린 경로는 이 함수 하나입니다. 이 본문(할당 · 원소 옮기기 루프)이 인라인되면
         *          `push_back` 이 커져서 호출하는 쪽에 인라인되지 않고, 빠른 경로(비교 · 저장 · 크기 증가)마저 함수 호출 한 번이
         *          됩니다(한 프레임에 수천 번 부르는 `PrimitiveRegistry::consumeDirty` · `SceneTransformHierarchy::queueWriteParallel` 같은 곳).
         */
        SW_NOINLINE void reserveInternal( size_t new_cap );
        /**
         * @brief @p pSource 의 원소 @p count 개를 겹치지 않는 생짜 버퍼 @p pTarget 으로 옮기고 원본을 소멸시킵니다(키우기 · 줄이기 · 인라인 버퍼 이동이 함께 씁니다).
         * @details 바이트로 옮겨도 되는 형식(`is_bitwise_relocatable_v`)은 복사 한 번이다(언리얼 `TArray` 의 `RelocateConstructItems`).
         */
        static void relocateRangeInternal( T* pTarget, T* pSource, size_t count );
        /** @brief [offset, _size) 를 @p count 칸 뒤로 밀어 [offset, offset + count) 를 생짜로 비웁니다. 용량은 확보해 둔 뒤 부르고 `_size` 는 부르는 쪽이 올립니다. 바이트로 옮겨도 되는 형식만. */
        void openGapInternal( size_t offset, size_t count );
        /** @brief 이미 소멸시킨 [offset, offset + count) 로 뒤쪽 원소를 당깁니다. `_size` 는 부르는 쪽이 내립니다. 바이트로 옮겨도 되는 형식만. */
        void closeGapInternal( size_t offset, size_t count );
        /** @brief 비어 있는 버퍼(size = 0, 용량은 확보됨)의 앞에서부터 count 개를 복사해 넣습니다. */
        void copyFromInternal( const T* pSource, size_t count );
        void clearInternal() noexcept;
        /**
         * @brief [first, last) 의 원소를 소멸시킵니다. 소멸자가 할 일이 없는 타입이면 루프 자체가 없습니다(컴파일 시간 분기).
         * @details 최적화된 빌드는 빈 소멸자 루프를 지우지만 Debug 와 퍼저(커버리지 계측) 빌드는 원소마다 돈다. 620 MB `vector<uint8>`
         *          하나를 비우는 데 퍼저의 10 초를 다 썼다(야간 퍼저 `Compression` 타임아웃). 소멸 루프는 모두 이 함수를 지난다.
         */
        void destroyRangeInternal( size_t first, size_t last ) noexcept;
        /**
         * @brief [first, last) 를 값 초기화(`T()`)로 만듭니다. 산술 · 열거 · 포인터 타입은 0 바이트와 같으므로 긴 구간은 `std::memset` 한 번입니다.
         * @details 멤버 포인터는 널이 0 바이트가 아닌 ABI 가 있어(Itanium 의 데이터 멤버 포인터 널은 -1) 넣지 않았고, 그래서 사용자
         *          구조체도 넣지 않았다(안에 멤버 포인터가 있는지 형식으로 알 수 없다).
         */
        void valueInitializeRangeInternal( size_t first, size_t last );
        /**
         * @brief [first, last) 를 @p value 의 복사로 만듭니다(`assign( count, value )` · `resize( count, value )` 가 함께 씁니다).
         * @details 버퍼 포인터를 지역으로 한 번 떠서 씁니다. `_pData[i]` 로 바로 쓰면 1 바이트 타입(`uint8` · `utf8`)의 저장이 멤버 `_pData` 와
         *          겹칠 수 있다고 보여(`char` 는 무엇과도 별칭) 컴파일러가 반복마다 `_pData` 를 다시 읽고 루프를 벡터화 · memset 으로 바꾸지 못한다.
         */
        void fillConstructRangeInternal( size_t first, size_t last, const T& value );

    #if defined( SW_DO_CHECKS )
        /**
         * @brief 세대 블록의 할당자입니다. 상태 없는 할당자면 원소와 같은 할당자라, 집계 밖에서 잡는 목록(`MemoryBackendAllocator`)은 검사 구성에서도 집계 밖이다.
         * @details 인라인 버퍼에서 힙으로 넘친 벡터는 기본 할당자다. 아레나 할당자는 세대 블록이 없다(`kUsesHeapGeneration`).
         */
        using GenerationAllocator = std::conditional_t<std::allocator_traits<Allocator>::is_always_equal::value, typename std::allocator_traits<Allocator>::template rebind_alloc<uint32>,
                                                       ContainerAllocator<uint32>>;

        /**
         * @brief 버퍼를 힙에 잡는 할당자(상태 없는 할당자 · 인라인 버퍼)만 세대 블록을 힙에 둡니다.
         * @details 아레나 할당자는 벡터 안의 칸만 쓴다. 블록을 힙에 잡으면 프레임 지역 목록이 저마다 4 바이트 할당을 하고(렌더 그래프 배리어만 프레임당 수십 번),
         *          아레나에 잡으면 벡터보다 먼저 되감긴 자리에 세대를 써서 남의 메모리를 덮는다.
         */
        static constexpr bool kUsesHeapGeneration = std::allocator_traits<Allocator>::is_always_equal::value || has_inline_allocator<Allocator>::value;

        /** @brief 반복자가 가리킬 세대 칸입니다. 힙 세대 블록이 있으면 그것, 없으면 벡터 안의 칸입니다. */
        uint32*         getIteratorGenerationSlot() const noexcept { return _pHeapGeneration != nullptr ? _pHeapGeneration : &_localGeneration; }
        iterator        makeIterator( T* pElement ) noexcept { return iterator( pElement, getIteratorGenerationSlot() ); }
        const_iterator  makeIterator( const T* pElement ) const noexcept { return const_iterator( pElement, getIteratorGenerationSlot() ); }
        static const T* toPointer( const_iterator it ) noexcept { return it._pElement; }
        /** @brief @p position 이 이 벡터의 지금 세대 반복자인지 단언하고 원소 번호를 돌려줍니다(insert · erase 의 입구). */
        size_t computeOffset( const_iterator position ) const noexcept
        {
            const uint32* pSlot = getIteratorGenerationSlot();
            SW_LOW_LEVEL_ASSERT( position._pGeneration == pSlot && position._generation == *pSlot,
                                 "vector insert/erase got an iterator from another vector or from before a size/buffer change" );
            return static_cast<size_t>( position._pElement - _pData );
        }
        void bumpIteratorGeneration() noexcept { ++*getIteratorGenerationSlot(); }
        /** @brief 힙 버퍼를 처음 잡을 때 세대 블록을 함께 잡습니다. 벡터가 죽을 때까지 두고, 이동 · swap 때 버퍼와 함께 넘긴다. */
        void allocateHeapGenerationInternal()
        {
            if constexpr ( kUsesHeapGeneration )
            {
                if ( _pHeapGeneration != nullptr )
                    return;
                _pHeapGeneration  = GenerationAllocator().allocate( 1 );
                *_pHeapGeneration = 0;
            }
        }
        void freeHeapGenerationInternal() noexcept { GenerationAllocator().deallocate( _pHeapGeneration, 1 ); }
        /** @brief 버퍼를 넘기거나 맞바꿀 때 세대 블록도 맞바꿉니다. 블록이 없는 아레나 벡터는 양쪽 반복자를 무효로 만듭니다. */
        void swapHeapGenerationInternal( vector& other ) noexcept
        {
            if constexpr ( kUsesHeapGeneration )
            {
                std::swap( _pHeapGeneration, other._pHeapGeneration );
            }
            else
            {
                bumpIteratorGeneration();
                other.bumpIteratorGeneration();
            }
        }
    #else
        static iterator       makeIterator( T* pElement ) noexcept { return pElement; }
        static const_iterator makeIterator( const T* pElement ) noexcept { return pElement; }
        size_t                computeOffset( const_iterator position ) const noexcept { return static_cast<size_t>( position - _pData ); }
        static void           bumpIteratorGeneration() noexcept {}
        static void           allocateHeapGenerationInternal() noexcept {}
        static void           freeHeapGenerationInternal() noexcept {}
        static void           swapHeapGenerationInternal( vector& ) noexcept {}
    #endif
        static const T* toPointer( const T* pElement ) noexcept { return pElement; }

    private:
        SW_RACE_CTX_MEMBER

        T*     _pData    = nullptr;
        size_t _size     = 0;
        size_t _capacity = 0;
    #if defined( SW_DO_CHECKS )
        uint32*        _pHeapGeneration = nullptr; ///< 힙 버퍼와 함께 옮겨 가는 세대 블록(검사 구성만, 배포 sizeof 는 그대로)
        mutable uint32 _localGeneration = 0;       ///< 힙 세대 블록이 없는 동안(빈 벡터 · 인라인 버퍼 · 아레나 벡터)의 세대 칸
    #endif
    };

    // ------------------------------------------------------------------------------
    // 구현
    // ------------------------------------------------------------------------------

    template <typename T, typename Allocator>
    constexpr bool vector<T, Allocator>::has_inline_buffer() const
    {
        return has_inline_allocator<Allocator>::value;
    }

    template <typename T, typename Allocator>
    inline T* vector<T, Allocator>::get_inline_pointer()
    {
        if constexpr ( has_inline_allocator<Allocator>::value )
            return this->Allocator::get_inline_buffer();
        return nullptr;
    }

    template <typename T, typename Allocator>
    inline const T* vector<T, Allocator>::get_inline_pointer() const
    {
        if constexpr ( has_inline_allocator<Allocator>::value )
            return const_cast<vector*>( this )->Allocator::get_inline_buffer();
        return nullptr;
    }

    template <typename T, typename Allocator>
    inline size_t vector<T, Allocator>::get_inline_cap() const
    {
        if constexpr ( has_inline_allocator<Allocator>::value )
            return const_cast<vector*>( this )->Allocator::get_inline_capacity();
        return 0;
    }

    /** @brief 버퍼를 빈 처음 상태로 둡니다. 인라인 버퍼가 있으면 그것, 없으면 nullptr · 0 이다(두 조회가 인라인 없는 할당자에서 nullptr · 0 을 돌려준다). 원소 · 옛 버퍼는 부르는 쪽이 정리했다. */
    template <typename T, typename Allocator>
    inline void vector<T, Allocator>::resetToInlineBuffer() noexcept
    {
        _pData    = get_inline_pointer();
        _capacity = get_inline_cap();
    }

    /**
     * @brief 비재배치 형식의 삽입에서 [@p offset, `_size`) 를 @p count 칸 뒤로 밉니다(용량은 부르는 쪽이 잡았다). 뒤에서부터 옮겨 아직 읽지 않은 원소를 덮지 않는다.
     * @details 목적지가 살아 있는 슬롯이면 이동 대입, 초기화되지 않은 슬롯이면 생성한다. `_size` 는 바꾸지 않는다.
     */
    template <typename T, typename Allocator>
    inline void vector<T, Allocator>::shiftTailInternal( const size_t offset, const size_t count )
    {
        const size_t tailCount = _size - offset;
        for ( size_t movedCount = 0; movedCount < tailCount; ++movedCount )
        {
            const size_t fromIndex = _size - 1 - movedCount;
            const size_t toIndex   = fromIndex + count;
            if ( toIndex >= _size )
                sw_placement_new( ( _pData + ( toIndex ) ) ) T( std::move( _pData[fromIndex] ) );
            else
                _pData[toIndex] = std::move( _pData[fromIndex] );
        }
    }

    template <typename T, typename Allocator>
    inline bool vector<T, Allocator>::is_inline( const T* p ) const
    {
        return has_inline_buffer() && p == get_inline_pointer();
    }

    template <typename T, typename Allocator>
    inline T* vector<T, Allocator>::do_allocate( size_t n )
    {
        return Allocator::allocate( n );
    }

    template <typename T, typename Allocator>
    inline void vector<T, Allocator>::do_deallocate( T* p, size_t n )
    {
        if ( p )
            Allocator::deallocate( p, n );
    }

    template <typename T, typename Allocator>
    SW_NOINLINE void vector<T, Allocator>::reserveInternal( size_t new_cap )
    {
        if ( new_cap <= _capacity )
            return;
        bumpIteratorGeneration(); // 벡터 안의 칸을 쓰던 반복자도 여기서 무효가 된다 — 그 뒤 힙 세대 블록으로 넘어간다
        allocateHeapGenerationInternal();
        T* pNewData = do_allocate( new_cap );
        relocateRangeInternal( pNewData, _pData, _size );
        if ( is_inline( _pData ) == false )
            do_deallocate( _pData, _capacity );
        _pData    = pNewData;
        _capacity = new_cap;
    }

    template <typename T, typename Allocator>
    inline void vector<T, Allocator>::relocateRangeInternal( T* pTarget, T* pSource, size_t count )
    {
        if constexpr ( is_bitwise_relocatable_v<T> )
        {
            // 옛 버퍼는 옮기고 나면 그냥 바이트다(소멸자를 부르지 않는다). 두 버퍼는 겹치지 않으므로 memcpy 로 충분하다.
            // 개수를 이미 봤으니 널 · 0 검사가 있는 `Memory::copy` 대신 memcpy 를 바로 부른다(작은 크기는 컴파일러가 펼친다).
            if ( count > 0 )
                std::memcpy( static_cast<void*>( pTarget ), static_cast<const void*>( pSource ), count * sizeof( T ) );
        }
        else
        {
            // 이동이 예외를 던질 수 있으면 복사를 먼저 고른다(복사는 실패해도 원본이 남아 있어 되돌릴 수 있다).
            // 복사조차 안 될 때만 예외를 던지는 이동을 쓴다.
            constexpr bool kMoves = std::is_nothrow_move_constructible_v<T> || ( std::is_copy_constructible_v<T> == false && std::is_move_constructible_v<T> );
            for ( size_t index = 0; index < count; ++index )
            {
                if constexpr ( kMoves )
                    sw_placement_new( ( pTarget + ( index ) ) ) T( std::move( pSource[index] ) );
                else if constexpr ( std::is_copy_constructible_v<T> )
                    sw_placement_new( ( pTarget + ( index ) ) ) T( pSource[index] );
                pSource[index].~T();
            }
        }
    }

    template <typename T, typename Allocator>
    inline void vector<T, Allocator>::openGapInternal( size_t offset, size_t count )
    {
        static_assert( is_bitwise_relocatable_v<T>, "openGapInternal moves raw bytes" );
        if ( offset < _size )
            std::memmove( static_cast<void*>( _pData + offset + count ), static_cast<const void*>( _pData + offset ), ( _size - offset ) * sizeof( T ) );
    }

    template <typename T, typename Allocator>
    inline void vector<T, Allocator>::closeGapInternal( size_t offset, size_t count )
    {
        static_assert( is_bitwise_relocatable_v<T>, "closeGapInternal moves raw bytes" );
        const size_t tailStart = offset + count;
        if ( tailStart < _size )
            std::memmove( static_cast<void*>( _pData + offset ), static_cast<const void*>( _pData + tailStart ), ( _size - tailStart ) * sizeof( T ) );
    }

    template <typename T, typename Allocator>
    inline void vector<T, Allocator>::copyFromInternal( const T* pSource, size_t count )
    {
        if ( count == 0 )
            return;
        if constexpr ( is_bitwise_copyable_v<T> )
        {
            std::memcpy( static_cast<void*>( _pData ), static_cast<const void*>( pSource ), count * sizeof( T ) ); // 개수 0 은 위에서 돌아갔다(`relocateRangeInternal` 의 까닭)
        }
        else
        {
            for ( size_t index = 0; index < count; ++index )
            {
                sw_placement_new( ( _pData + ( index ) ) ) T( pSource[index] );
            }
        }
    }

    template <typename T, typename Allocator>
    inline void vector<T, Allocator>::clearInternal() noexcept
    {
        destroyRangeInternal( 0, _size );
        _size = 0;
    }

    template <typename T, typename Allocator>
    inline void vector<T, Allocator>::destroyRangeInternal( [[maybe_unused]] size_t first, [[maybe_unused]] size_t last ) noexcept
    {
        if constexpr ( std::is_trivially_destructible_v<T> == false )
        {
            for ( size_t index = first; index < last; ++index )
            {
                _pData[index].~T();
            }
        }
    }

    template <typename T, typename Allocator>
    inline void vector<T, Allocator>::valueInitializeRangeInternal( size_t first, size_t last )
    {
        constexpr bool bZeroBytesIsValue = std::is_arithmetic_v<T> || std::is_enum_v<T> || std::is_pointer_v<T>;
        // 이보다 짧은 구간은 원소 루프로 둔다. 크기가 변수인 memset 은 함수 호출이라 한 개씩 늘리는 `resize( size() + 1 )` 이
        // 두 배 느려졌다(Release 1.3 → 2.5 ns/op). 최적화 빌드는 짧은 루프를 저장 몇 개로 펼친다.
        constexpr size_t kMinBulkInitializeCount = 64;
        if constexpr ( bZeroBytesIsValue )
        {
            if ( last - first >= kMinBulkInitializeCount )
            {
                std::memset( static_cast<void*>( _pData + first ), 0, ( last - first ) * sizeof( T ) );
                return;
            }
        }
        T* const pData = _pData;
        for ( size_t index = first; index < last; ++index )
        {
            sw_placement_new( ( pData + ( index ) ) ) T();
        }
    }

    template <typename T, typename Allocator>
    inline void vector<T, Allocator>::fillConstructRangeInternal( size_t first, size_t last, const T& value )
    {
        T* const pData = _pData;
        for ( size_t index = first; index < last; ++index )
        {
            sw_placement_new( ( pData + ( index ) ) ) T( value );
        }
    }

    template <typename T, typename Allocator>
    inline vector<T, Allocator>::vector() noexcept( noexcept( Allocator() ) )
        : Allocator()
    {
        resetToInlineBuffer();
    }

    template <typename T, typename Allocator>
    inline vector<T, Allocator>::vector( const Allocator& alloc ) noexcept
        : Allocator( alloc )
    {
        resetToInlineBuffer();
    }

    template <typename T, typename Allocator>
    inline vector<T, Allocator>::vector( size_type count, const T& value, const Allocator& alloc )
        : Allocator( alloc )
    {
        resetToInlineBuffer();
        assign( count, value );
    }

    template <typename T, typename Allocator>
    inline vector<T, Allocator>::vector( size_type count, const Allocator& alloc )
        : Allocator( alloc )
    {
        resetToInlineBuffer();
        resize( count );
    }

    template <typename T, typename Allocator>
    template <class InputIt, typename std::enable_if_t<kIsInputIterator<InputIt>, int32>>
    inline vector<T, Allocator>::vector( InputIt first, InputIt last, const Allocator& alloc )
        : Allocator( alloc )
    {
        resetToInlineBuffer();
        assign( first, last );
    }

    template <typename T, typename Allocator>
    inline vector<T, Allocator>::vector( const vector& other )
        : Allocator( std::allocator_traits<Allocator>::select_on_container_copy_construction( other.get_allocator() ) )
    {
        SW_SCOPED_RACE( Read, other );
        resetToInlineBuffer();
        reserveInternal( other._size );
        copyFromInternal( other._pData, other._size );
        // NOLINTNEXTLINE(cppcoreguidelines-prefer-member-initializer): `resetToInlineBuffer` 가 0 으로 둔 뒤, 원소를 다 복사한 다음에 올린다
        _size = other._size;
    }

    template <typename T, typename Allocator>
    inline vector<T, Allocator>::vector( vector&& other ) noexcept
        : Allocator( std::move( other.get_allocator() ) )
    {
        SW_SCOPED_RACE( Write, other );
        if ( other.is_inline( other._pData ) )
        {
            other.bumpIteratorGeneration(); // 인라인 원소는 옮겨져 저쪽 반복자가 무효다
            _pData    = get_inline_pointer();
            _capacity = get_inline_cap();
            relocateRangeInternal( _pData, other._pData, other._size );
            _size       = other._size;
            other._size = 0;
        }
        else
        {
            swapHeapGenerationInternal( other ); // 힙 버퍼와 함께 세대 블록이 넘어와 저쪽 반복자가 이쪽 원소를 그대로 가리킨다(std 와 같다)
            _pData    = other._pData;
            _size     = other._size;
            _capacity = other._capacity;
            other.resetToInlineBuffer();
            other._size = 0;
        }
    }

    template <typename T, typename Allocator>
    inline vector<T, Allocator>::vector( std::initializer_list<T> init, const Allocator& alloc )
        : Allocator( alloc )
    {
        resetToInlineBuffer();
        assign( init.begin(), init.end() );
    }

    template <typename T, typename Allocator>
    inline vector<T, Allocator>::~vector()
    {
        clearInternal();
        if ( is_inline( _pData ) == false )
            do_deallocate( _pData, _capacity );
        freeHeapGenerationInternal();
    }

    template <typename T, typename Allocator>
    inline vector<T, Allocator>& vector<T, Allocator>::operator=( const vector& other )
    {
        if ( this != &other )
        {
            SW_SCOPED_RACE( Write, *this );
            SW_SCOPED_RACE( Read, other );
            bumpIteratorGeneration();
            // 용량이 넉넉하면 겹치는 앞부분은 대입한다. 그래야 원소 안의 힙(문자열 · 벡터 · 맵)이 자기 용량을 유지한다.
            // 모두 부수고 새로 만들면 프레임마다 다시 채우는 스냅샷의 그룹 목록이, 바깥 벡터는 용량을 유지하면서도 안쪽
            // 문자열은 매번 새로 할당한다(std::vector 의 대입과 같은 규칙이다).
            if constexpr ( std::is_copy_assignable_v<T> && is_bitwise_copyable_v<T> == false )
            {
                if ( other._size <= _capacity )
                {
                    const size_t assignCount = ( _size < other._size ) ? _size : other._size;
                    for ( size_t index = 0; index < assignCount; ++index )
                    {
                        _pData[index] = other._pData[index];
                    }
                    for ( size_t index = assignCount; index < other._size; ++index )
                    {
                        sw_placement_new( ( _pData + ( index ) ) ) T( other._pData[index] );
                    }
                    destroyRangeInternal( other._size, _size );
                    _size = other._size;
                    return *this;
                }
            }
            clearInternal();
            reserveInternal( other._size );
            copyFromInternal( other._pData, other._size );
            _size = other._size;
        }
        return *this;
    }

    template <typename T, typename Allocator>
    inline vector<T, Allocator>& vector<T, Allocator>::operator=( vector&& other ) noexcept
    {
        if ( this != &other )
        {
            SW_SCOPED_RACE( Write, *this );
            SW_SCOPED_RACE( Write, other );
            bumpIteratorGeneration(); // 이쪽 옛 원소는 사라진다
            clearInternal();
            if ( is_inline( _pData ) == false )
            {
                do_deallocate( _pData, _capacity );
                resetToInlineBuffer();
            }

            if ( other.is_inline( other._pData ) )
            {
                other.bumpIteratorGeneration(); // 인라인 원소는 옮겨져 저쪽 반복자가 무효다
                relocateRangeInternal( _pData, other._pData, other._size );
            }
            else
            {
                swapHeapGenerationInternal( other ); // 이쪽 옛 블록(올린 세대)은 저쪽이 들고, 저쪽 블록은 버퍼와 함께 넘어와 저쪽 반복자가 이쪽 원소를 그대로 가리킨다
                _pData    = other._pData;
                _capacity = other._capacity;
                other.resetToInlineBuffer();
            }
            _size       = other._size;
            other._size = 0;
        }
        return *this;
    }

    template <typename T, typename Allocator>
    inline vector<T, Allocator>& vector<T, Allocator>::operator=( std::initializer_list<T> ilist )
    {
        assign( ilist.begin(), ilist.end() );
        return *this;
    }

    template <typename T, typename Allocator>
    inline void vector<T, Allocator>::assign( size_type count, const T& value )
    {
        SW_SCOPED_RACE( Write, *this );
        // NOLINTNEXTLINE(performance-unnecessary-copy-initialization): 아래 주석 — 자기 원소일 수 있어 참조로 쥘 수 없다
        const T valueCopy( value ); // 자기 원소일 수 있다 — 아래 clear 가 소멸시키고 reserve 가 해제하기 전에 뜬다(resize 와 같다)
        bumpIteratorGeneration();
        clearInternal();
        reserveInternal( count );
        fillConstructRangeInternal( 0, count, valueCopy );
        _size = count;
    }

    template <typename T, typename Allocator>
    template <class InputIt, typename std::enable_if_t<kIsInputIterator<InputIt>, int32>>
    inline void vector<T, Allocator>::assign( InputIt first, InputIt last )
    {
        // 입력 반복자는 한 번만 읽을 수 있어 개수를 미리 모른다 — 세면 원소를 잃는다. 임시 벡터로 모은 뒤 옮겨 넣는다(범위 `insert` 와 같다).
        using Category = typename std::iterator_traits<InputIt>::iterator_category;
        if constexpr ( std::is_base_of_v<std::forward_iterator_tag, Category> == false )
        {
            vector<T> listGathered;
            for ( ; first != last; ++first )
            {
                listGathered.emplace_back( *first );
            }
            assign( std::make_move_iterator( listGathered.begin() ), std::make_move_iterator( listGathered.end() ) );
        }
        else
        {
            SW_SCOPED_RACE( Write, *this );
            bumpIteratorGeneration();
            clearInternal();
            reserveInternal( static_cast<size_t>( std::distance( first, last ) ) );
            for ( ; first != last; ++first )
            {
                sw_placement_new( ( _pData + ( _size++ ) ) ) T( *first );
            }
        }
    }

    template <typename T, typename Allocator>
    inline void vector<T, Allocator>::assign( std::initializer_list<T> ilist )
    {
        assign( ilist.begin(), ilist.end() );
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::allocator_type vector<T, Allocator>::get_allocator() const noexcept
    {
        SW_SCOPED_RACE( Read, *this );
        return static_cast<const Allocator&>( *this ); // 할당자는 빈 기반이다 — 그 몫만 복사해 내준다
    }

    // 원소를 내주는 조회(at · operator[] · front · back · data)는 const 판이 아니어도 읽기 가드다. 표준이 레이스 판정에서 const 로
    // 보는 연산이고([container.requirements.dataraces]), 여러 스레드가 서로 다른 원소를 고치는 것은 레이스가 아니다(begin · end 와 같은 규칙).
    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::reference vector<T, Allocator>::at( size_type position )
    {
        SW_SCOPED_RACE( Read, *this );
        SW_CHECK_INDEX( position, _size );
        return _pData[position];
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::const_reference vector<T, Allocator>::at( size_type position ) const
    {
        SW_SCOPED_RACE( Read, *this );
        SW_CHECK_INDEX( position, _size );
        return _pData[position];
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::reference vector<T, Allocator>::operator[]( size_type position )
    {
        SW_SCOPED_RACE( Read, *this );
        SW_CHECK_INDEX( position, _size );
        return _pData[position];
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::const_reference vector<T, Allocator>::operator[]( size_type position ) const
    {
        SW_SCOPED_RACE( Read, *this );
        SW_CHECK_INDEX( position, _size );
        return _pData[position];
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::reference vector<T, Allocator>::front()
    {
        SW_SCOPED_RACE( Read, *this );
        SW_CHECK_INDEX( 0, _size );
        return _pData[0];
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::const_reference vector<T, Allocator>::front() const
    {
        SW_SCOPED_RACE( Read, *this );
        SW_CHECK_INDEX( 0, _size );
        return _pData[0];
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::reference vector<T, Allocator>::back()
    {
        SW_SCOPED_RACE( Read, *this );
        SW_CHECK_INDEX( 0, _size );
        return _pData[_size - 1];
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::const_reference vector<T, Allocator>::back() const
    {
        SW_SCOPED_RACE( Read, *this );
        SW_CHECK_INDEX( 0, _size );
        return _pData[_size - 1];
    }

    template <typename T, typename Allocator>
    inline T* vector<T, Allocator>::data() noexcept
    {
        SW_SCOPED_RACE( Read, *this );
        return _pData;
    }

    template <typename T, typename Allocator>
    inline const T* vector<T, Allocator>::data() const noexcept
    {
        SW_SCOPED_RACE( Read, *this );
        return _pData;
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::iterator vector<T, Allocator>::begin() noexcept
    {
        SW_SCOPED_RACE( Read, *this );
        return makeIterator( _pData );
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::const_iterator vector<T, Allocator>::begin() const noexcept
    {
        SW_SCOPED_RACE( Read, *this );
        return makeIterator( _pData );
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::const_iterator vector<T, Allocator>::cbegin() const noexcept
    {
        SW_SCOPED_RACE( Read, *this );
        return makeIterator( _pData );
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::iterator vector<T, Allocator>::end() noexcept
    {
        SW_SCOPED_RACE( Read, *this );
        return makeIterator( _pData + _size );
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::const_iterator vector<T, Allocator>::end() const noexcept
    {
        SW_SCOPED_RACE( Read, *this );
        return makeIterator( _pData + _size );
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::const_iterator vector<T, Allocator>::cend() const noexcept
    {
        SW_SCOPED_RACE( Read, *this );
        return makeIterator( _pData + _size );
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::reverse_iterator vector<T, Allocator>::rbegin() noexcept
    {
        SW_SCOPED_RACE( Read, *this );
        return reverse_iterator( end() );
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::const_reverse_iterator vector<T, Allocator>::rbegin() const noexcept
    {
        SW_SCOPED_RACE( Read, *this );
        return const_reverse_iterator( end() );
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::const_reverse_iterator vector<T, Allocator>::crbegin() const noexcept
    {
        SW_SCOPED_RACE( Read, *this );
        return const_reverse_iterator( cend() );
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::reverse_iterator vector<T, Allocator>::rend() noexcept
    {
        SW_SCOPED_RACE( Read, *this );
        return reverse_iterator( begin() );
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::const_reverse_iterator vector<T, Allocator>::rend() const noexcept
    {
        SW_SCOPED_RACE( Read, *this );
        return const_reverse_iterator( begin() );
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::const_reverse_iterator vector<T, Allocator>::crend() const noexcept
    {
        SW_SCOPED_RACE( Read, *this );
        return const_reverse_iterator( cbegin() );
    }

    template <typename T, typename Allocator>
    inline bool vector<T, Allocator>::empty() const noexcept
    {
        SW_SCOPED_RACE( Read, *this );
        return _size == 0;
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::size_type vector<T, Allocator>::size() const noexcept
    {
        SW_SCOPED_RACE( Read, *this );
        return _size;
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::size_type vector<T, Allocator>::capacity() const noexcept
    {
        SW_SCOPED_RACE( Read, *this );
        return _capacity;
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::size_type vector<T, Allocator>::max_size() const noexcept
    {
        return std::numeric_limits<size_type>::max() / sizeof( T );
    }

    template <typename T, typename Allocator>
    inline void vector<T, Allocator>::reserve( size_type new_cap )
    {
        SW_SCOPED_RACE( Write, *this );
        reserveInternal( new_cap );
    }

    template <typename T, typename Allocator>
    inline void vector<T, Allocator>::shrink_to_fit()
    {
        SW_SCOPED_RACE( Write, *this );
        if ( _capacity > _size && is_inline( _pData ) == false )
        {
            bumpIteratorGeneration();
            if ( has_inline_buffer() && _size <= get_inline_cap() )
            {
                T* pNewData = get_inline_pointer();
                relocateRangeInternal( pNewData, _pData, _size );
                do_deallocate( _pData, _capacity );
                _pData    = pNewData;
                _capacity = get_inline_cap();
            }
            else if ( _size == 0 )
            {
                // 빈 벡터는 힙 버퍼를 놓고 처음 상태로 돌아간다(std::vector 와 같다). 버퍼까지 놓는 비우기는 `clear()` + `shrink_to_fit()` 이다.
                do_deallocate( _pData, _capacity );
                _pData    = nullptr;
                _capacity = 0;
            }
            else
            {
                T* pNewData = do_allocate( _size );
                relocateRangeInternal( pNewData, _pData, _size );
                do_deallocate( _pData, _capacity );
                _pData    = pNewData;
                _capacity = _size;
            }
        }
    }

    template <typename T, typename Allocator>
    inline void vector<T, Allocator>::clear() noexcept
    {
        SW_SCOPED_RACE( Write, *this );
        bumpIteratorGeneration();
        clearInternal();
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::iterator vector<T, Allocator>::insert( const_iterator position, const T& value )
    {
        return insert( position, 1, value );
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::iterator vector<T, Allocator>::insert( const_iterator position, T&& value )
    {
        SW_SCOPED_RACE( Write, *this );
        const size_t offset = computeOffset( position );
        SW_CHECK_INDEX_OR_END( offset, _size );
        // `SW_CHECK_INDEX*` 는 배포(Shipping)에서 통째로 사라진다. `erase` 가 같은 이유로 실제 가드를 따로 두고 있다.
        if ( offset > _size )
            return makeIterator( _pData + _size );

        // `value` 가 이 벡터 안의 원소일 수 있다. 형제 함수들(`push_back` 두 개 · `emplace_back` · `insert( position, count, value )`)처럼
        // 손대기 전에 값을 떠 둔다. 여기서는 재할당이 없어도 위험하다. 아래 밀기 루프가
        // `value` 가 가리키는 슬롯을 먼저 덮어쓰므로(`v.insert( v.begin(), std::move( v[2] ) )`) 엉뚱한 값이 들어간다.
        // 재할당까지 겹치면 옛 버퍼가 해제된 뒤라 이미 해제된 메모리를 읽는다.
        T movedValue( std::move( value ) );
        bumpIteratorGeneration();

        if ( _size >= _capacity )
            reserveInternal( _capacity == 0 ? 4 : _capacity * 2 );

        if constexpr ( is_bitwise_relocatable_v<T> )
        {
            openGapInternal( offset, 1 );
            sw_placement_new( ( _pData + ( offset ) ) ) T( std::move( movedValue ) );
        }
        else
        {
            shiftTailInternal( offset, 1 ); // 끝 자리면 밀 것이 없다
            if ( offset < _size )
                _pData[offset] = std::move( movedValue );
            else
                sw_placement_new( ( _pData + ( offset ) ) ) T( std::move( movedValue ) );
        }
        ++_size;
        return makeIterator( _pData + offset );
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::iterator vector<T, Allocator>::insert( const_iterator position, size_type count, const T& value )
    {
        SW_SCOPED_RACE( Write, *this );
        const size_t offset = computeOffset( position );
        SW_CHECK_INDEX_OR_END( offset, _size );
        // `erase` 와 같은 이유다. 배포에서는 위 검사가 없으므로 아래 `_size - offset` 이 언더플로한다.
        if ( offset > _size )
            return makeIterator( _pData + _size );

        // 0개를 끼워 넣으면 아무 일도 하지 않는다. 여기서 빠져나가지 않으면 아래 "뒤로 밀기" 루프의 종료 조건이
        // `itemIndex >= offset + 0` 이 되고, offset 이 0 이면 그 조건이 언제나 참이라 인덱스가 0 에서 한 번 더 줄어 size_t
        // 언더플로가 난다(범위 밖에 계속 쓴다 — ASan: heap-buffer-overflow).
        if ( count == 0 )
            return makeIterator( _pData + offset );

        // `value` 가 이 벡터 안의 원소일 수 있다(`v.insert( v.begin(), 3, v[0] )` 는 적법하다). 아래에서 그 슬롯을 덮어쓰고,
        // 그 전에 reserveInternal 이 버퍼를 통째로 옮길 수도 있다. 그래서 손대기 전에 값으로 복사해 둔다.
        // NOLINTNEXTLINE(performance-unnecessary-copy-initialization): 위 주석 — 참조로 쥐면 덮어쓴 슬롯을 읽는다
        const T valueCopy = value;
        bumpIteratorGeneration();

        // `_size + count` 가 오버플로하면 더 작은 값이 되어 용량 확보를 건너뛰고, 아래 밀기 루프가 `fromIndex + count`
        // 라는 범위 밖 주소에 쓴다. 담을 수 없는 개수는 여기서 거른다.
        if ( count > ( ~size_t{ 0 } ) - _size )
            return makeIterator( _pData + offset );

        if ( _size + count > _capacity )
            reserveInternal( MathUtil::max( _capacity * 2, _size + count ) );

        if constexpr ( is_bitwise_relocatable_v<T> )
        {
            openGapInternal( offset, count );
            fillConstructRangeInternal( offset, offset + count, valueCopy );
            _size += count;
            return makeIterator( _pData + offset );
        }
        else
        {
            // 1) 뒤쪽 원소들을 count 개 뒤로 민다. 뒤에서부터 옮겨야 아직 읽지 않은 원소를 덮지 않는다.
            //    목적지가 이미 살아 있는 슬롯이면 이동 대입, 초기화되지 않은 슬롯이면 placement new 다.
            //    주의: 이 구분을 `itemIndex - count >= offset` 으로 하면 `count > _size` 일 때 그 뺄셈이 언더플로해 조건이
            //    언제나 참이 되고, 존재하지 않는 원소에서 이동해 온다(`{10}` 에 `insert( begin, 2, 7 )` 이면 바로 걸린다).
            shiftTailInternal( offset, count );

            // 2) 빈 슬롯 [offset, offset + count) 를 채운다. 원래 살아 있던 슬롯은 대입하고, 그 뒤 슬롯은 생성한다.
            for ( size_t index = 0; index < count; ++index )
            {
                const size_t targetIndex = offset + index;
                if ( targetIndex < _size )
                    _pData[targetIndex] = valueCopy;
                else
                    sw_placement_new( ( _pData + ( targetIndex ) ) ) T( valueCopy );
            }

            _size += count;
            return makeIterator( _pData + offset );
        }
    }

    template <typename T, typename Allocator>
    template <class InputIt, typename std::enable_if_t<kIsInputIterator<InputIt>, int32>>
    inline typename vector<T, Allocator>::iterator vector<T, Allocator>::insert( const_iterator position, InputIt first, InputIt last )
    {
        using Category      = typename std::iterator_traits<InputIt>::iterator_category;
        const size_t offset = computeOffset( position );
        SW_CHECK_INDEX_OR_END( offset, _size );
        if ( offset > _size )
            return makeIterator( _pData + _size );

        // 입력 반복자는 한 번만 읽을 수 있어 개수를 미리 모른다 — 임시 벡터로 모은 뒤 전방 반복자 길로 옮겨 넣는다.
        if constexpr ( std::is_base_of_v<std::forward_iterator_tag, Category> == false )
        {
            vector<T> listGathered;
            for ( ; first != last; ++first )
            {
                listGathered.emplace_back( *first );
            }
            return insert( position, std::make_move_iterator( listGathered.begin() ), std::make_move_iterator( listGathered.end() ) );
        }
        else
        {
            // 범위가 이 벡터 안이면(`v.insert( v.begin(), v.begin() + 1, v.end() )`) 키우기 · 밀기가 원본을 옮기거나 덮는다 — 먼저 복사본으로 뜬다.
            constexpr bool kIsElementPointer = std::is_pointer_v<InputIt> && std::is_same_v<std::remove_cv_t<std::remove_pointer_t<InputIt>>, T>;
            constexpr bool kIsOwnIterator    = std::is_same_v<InputIt, iterator> || std::is_same_v<InputIt, const_iterator>;
            if constexpr ( kIsElementPointer || kIsOwnIterator )
            {
                const T*   pFirst      = toPointer( first );
                const bool bInsideSelf = _pData <= pFirst && pFirst < _pData + _size;
                if ( _size > 0 && bInsideSelf )
                {
                    vector<T> listCopy( first, last );
                    return insert( makeIterator( _pData + offset ), std::make_move_iterator( listCopy.begin() ), std::make_move_iterator( listCopy.end() ) );
                }
            }

            const size_t count = static_cast<size_t>( std::distance( first, last ) );
            if ( count == 0 )
                return makeIterator( _pData + offset );
            if ( count > ( ~size_t{ 0 } ) - _size )
                return makeIterator( _pData + offset );

            SW_SCOPED_RACE( Write, *this );
            bumpIteratorGeneration();
            // 한 번 키우고 꼬리를 한 번 민다(감사 C-9 — 원소마다 한 칸 삽입은 O(개수 × 꼬리)에 재할당이 여러 번이었다. 언리얼 `TArray::Insert` 와 같은 모양).
            if ( _size + count > _capacity )
                reserveInternal( MathUtil::max( _capacity * 2, _size + count ) );

            if constexpr ( is_bitwise_relocatable_v<T> )
            {
                openGapInternal( offset, count );
                T* pTarget = _pData + offset;
                for ( ; first != last; ++first, ++pTarget )
                {
                    sw_placement_new( pTarget ) T( *first );
                }
            }
            else
            {
                shiftTailInternal( offset, count );
                for ( size_t targetIndex = offset; first != last; ++first, ++targetIndex )
                {
                    if ( targetIndex < _size )
                        _pData[targetIndex] = *first;
                    else
                        sw_placement_new( ( _pData + ( targetIndex ) ) ) T( *first );
                }
            }
            _size += count;
            return makeIterator( _pData + offset );
        }
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::iterator vector<T, Allocator>::insert( const_iterator position, std::initializer_list<T> ilist )
    {
        return insert( position, ilist.begin(), ilist.end() );
    }

    template <typename T, typename Allocator>
    template <class... Args>
    inline typename vector<T, Allocator>::iterator vector<T, Allocator>::emplace( const_iterator position, Args&&... args )
    {
        return insert( position, T( std::forward<Args>( args )... ) );
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::iterator vector<T, Allocator>::erase( const_iterator position )
    {
        SW_SCOPED_RACE( Write, *this );
        size_t offset = computeOffset( position );
        SW_CHECK_INDEX( offset, _size );
        // `SW_CHECK_INDEX*` 는 배포(Shipping)에서 통째로 사라진다. 그 뒤의 `_size - 1` 은 빈 벡터에서 언더플로하므로,
        // 배포본에서만 범위 밖을 훑게 된다.
        if ( offset >= _size )
            return makeIterator( _pData + _size );
        bumpIteratorGeneration();
        if constexpr ( is_bitwise_relocatable_v<T> )
        {
            destroyRangeInternal( offset, offset + 1 );
            closeGapInternal( offset, 1 );
        }
        else
        {
            for ( size_t itemIndex = offset; itemIndex < _size - 1; ++itemIndex )
            {
                _pData[itemIndex] = std::move( _pData[itemIndex + 1] );
            }
            _pData[_size - 1].~T();
        }
        --_size;
        return makeIterator( _pData + offset );
    }

    template <typename T, typename Allocator>
    inline typename vector<T, Allocator>::iterator vector<T, Allocator>::erase( const_iterator first, const_iterator last )
    {
        SW_SCOPED_RACE( Write, *this );
        size_t offset = computeOffset( first );
        size_t count  = static_cast<size_t>( last - first );
        SW_CHECK_INDEX_OR_END( offset, _size );
        if ( offset <= _size )
            SW_CHECK_INDEX_OR_END( count, _size - offset );
        // 뺄셈으로 비교한다. `offset + count` 는 `size_t` 범위에서 오버플로할 수 있다. `last < first` 인 반복자 쌍이면
        // `last - first` 가 음수라 `count` 가 거대한 값이 되고, 그 합이 작은 수로 돌아와 이 가드를 그냥 통과한다. 그러면
        // 아래 `_size - count` 도 언더플로해 루프가 범위 밖에 쓴다. `fixed_string::erase` 도 같은 가드를 둔다.
        if ( offset > _size || count > _size - offset )
            return makeIterator( _pData + _size );
        if ( count > 0 )
        {
            bumpIteratorGeneration();
            if constexpr ( is_bitwise_relocatable_v<T> )
            {
                destroyRangeInternal( offset, offset + count );
                closeGapInternal( offset, count );
            }
            else
            {
                for ( size_t itemIndex = offset; itemIndex < _size - count; ++itemIndex )
                {
                    _pData[itemIndex] = std::move( _pData[itemIndex + count] );
                }
                destroyRangeInternal( _size - count, _size );
            }
            _size -= count;
        }
        return makeIterator( _pData + offset );
    }

    template <typename T, typename Allocator>
    inline void vector<T, Allocator>::push_back( const T& value )
    {
        (void)emplace_back( value ); // 꽉 찼으면 키우기 전에 사본을 뜬다 — 자기 원소(`v.push_back( v[0] )`)도 안전하다
    }

    template <typename T, typename Allocator>
    inline void vector<T, Allocator>::push_back( T&& value )
    {
        (void)emplace_back( std::move( value ) );
    }

    template <typename T, typename Allocator>
    template <class... Args>
    inline typename vector<T, Allocator>::reference vector<T, Allocator>::emplace_back( Args&&... args )
    {
        SW_SCOPED_RACE( Write, *this );
        bumpIteratorGeneration();
        if ( _size >= _capacity )
        {
            T temp( std::forward<Args>( args )... );
            reserveInternal( _capacity == 0 ? 4 : _capacity * 2 );
            sw_placement_new( ( _pData + ( _size ) ) ) T( std::move( temp ) );
        }
        else
        {
            sw_placement_new( ( _pData + ( _size ) ) ) T( std::forward<Args>( args )... );
        }
        ++_size;
        return _pData[_size - 1];
    }

    template <typename T, typename Allocator>
    inline void vector<T, Allocator>::pop_back()
    {
        SW_SCOPED_RACE( Write, *this );
        SW_CHECK_INDEX( 0, _size );
        // 검사는 배포(Shipping)에서 사라진다. 그 뒤의 `_size - 1` 은 빈 벡터에서 언더플로해 `_pData[SIZE_MAX]` 의 소멸자를
        // 부른다. `erase` 가 막아 둔 것과 같은 문제다.
        if ( _size == 0 )
            return;
        bumpIteratorGeneration();
        _pData[_size - 1].~T();
        --_size;
    }

    template <typename T, typename Allocator>
    inline void vector<T, Allocator>::resize( size_type count )
    {
        SW_SCOPED_RACE( Write, *this );
        if ( count != _size )
            bumpIteratorGeneration();
        if ( count < _size )
        {
            destroyRangeInternal( count, _size );
        }
        else if ( count > _size )
        {
            // 용량을 넘으면 두 배 이상으로 늘린다. 그래야 `resize( size() + 1 )` 을 되풀이해도 재할당이 로그 횟수로 끝난다.
            // 딱 `count` 만큼만 잡으면 한 개 늘릴 때마다 통째로 옮겨서 N번에 O(N^2) 이 된다(std::vector 도 resize 에서 기하급수로 키운다).
            if ( count > _capacity )
                reserveInternal( MathUtil::max( count, _capacity * 2 ) );
            valueInitializeRangeInternal( _size, count );
        }
        _size = count;
    }

    template <typename T, typename Allocator>
    inline void vector<T, Allocator>::resizeForOverwrite( size_type count )
    {
        static_assert( std::is_trivially_default_constructible_v<T> && std::is_trivially_destructible_v<T>, "resizeForOverwrite: 초기화 · 소멸이 필요 없는 타입만 됩니다" );
        SW_SCOPED_RACE( Write, *this );
        if ( count != _size )
            bumpIteratorGeneration();
        // `resize` 와 같은 이유로 두 배 이상 늘린다. 줄일 때 소멸할 것도 없다.
        if ( count > _capacity )
            reserveInternal( MathUtil::max( count, _capacity * 2 ) );
        _size = count;
    }

    template <typename T, typename Allocator>
    inline void vector<T, Allocator>::resize( size_type count, const value_type& value )
    {
        SW_SCOPED_RACE( Write, *this );
        if ( count != _size )
            bumpIteratorGeneration();
        if ( count < _size )
        {
            destroyRangeInternal( count, _size );
        }
        else if ( count > _size )
        {
            // 위 오버로드와 같은 이유로 두 배 이상 늘린다.
            if ( count > _capacity )
            {
                // `value` 가 이 버퍼의 원소면(`v.resize( n, v[0] )`) 늘리는 순간 옛 버퍼와 함께 해제된다. 먼저 떠 둔다 — push_back ·
                // insert 도 지키는 규칙이고, std::vector 도 이 호출을 허용한다(떠 두지 않으면 해제된 메모리에서 복사한다).
                const T valueCopy( value );
                reserveInternal( MathUtil::max( count, _capacity * 2 ) );
                fillConstructRangeInternal( _size, count, valueCopy );
            }
            else
            {
                fillConstructRangeInternal( _size, count, value );
            }
        }
        _size = count;
    }

    template <typename T, typename Allocator>
    inline void vector<T, Allocator>::swap( vector& other ) noexcept
    {
        SW_SCOPED_RACE( Write, *this );
        SW_SCOPED_RACE( Write, other );

        if ( is_inline( _pData ) || other.is_inline( other._pData ) )
        {
            vector temp = std::move( *this );
            *this       = std::move( other );
            other       = std::move( temp );
        }
        else
        {
            swapHeapGenerationInternal( other ); // 세대 블록이 버퍼를 따라가 양쪽 반복자가 살아 있다(std 와 같다)
            std::swap( _pData, other._pData );
            std::swap( _size, other._size );
            std::swap( _capacity, other._capacity );
        }
    }

    template <typename T, typename Allocator>
    inline bool vector<T, Allocator>::operator==( const vector& other ) const
    {
        SW_SCOPED_RACE( Read, *this );
        SW_SCOPED_RACE( Read, other );
        if ( _size != other._size )
            return false;
        // 두 버퍼 포인터를 지역으로 뜬다 — 원소 비교가 부르는 코드가 멤버를 바꿀 수 있다고 보면 반복마다 다시 읽는다.
        const T* const pLeft  = _pData;
        const T* const pRight = other._pData;
        const size_t   count  = _size;
        for ( size_t index = 0; index < count; ++index )
        {
            if ( ( pLeft[index] == pRight[index] ) == false )
                return false;
        }
        return true;
    }

    template <typename T, typename Allocator>
    inline bool vector<T, Allocator>::operator!=( const vector& other ) const
    {
        return ( *this == other ) == false;
    }

    template <typename T, typename Allocator>
    inline bool vector<T, Allocator>::operator<( const vector& other ) const
    {
        SW_SCOPED_RACE( Read, *this );
        SW_SCOPED_RACE( Read, other );
        const size_t commonSize = _size < other._size ? _size : other._size;
        for ( size_t index = 0; index < commonSize; ++index )
        {
            if ( _pData[index] < other._pData[index] )
                return true;
            if ( other._pData[index] < _pData[index] )
                return false;
        }
        return _size < other._size;
    }
#endif

#if defined( SW_ENABLE_STL_CONTAINER )
    /** @brief std::vector 그 자체입니다. 셋째 인자는 형식 검사(`VectorElementCheck`)라 쓰는 쪽은 적지 않습니다. */
    template <typename T, typename Allocator = ContainerAllocator<T>, typename = typename VectorElementCheck<T>::type>
    using vector = std::vector<T, Allocator>;
#endif

    /**
     * @brief 인라인 버퍼를 둔 vector 입니다. std 구성은 std 그대로라 인라인 버퍼 없이 `vector<T>` 입니다(std::vector 는 할당자 안의 버퍼를 옮기지 못한다).
     * @details 칸 수 @p N 은 쓰는 쪽이 정한다(기본값이 없다). 버퍼가 객체 크기에 그대로 붙어 원소 크기 × N 이 스택 · 멤버 크기가 되기 때문이다(언리얼 `TInlineAllocator<N>` 도 N 을 받는다).
     */
    template <typename T, size_t N>
#if defined( SW_ENABLE_STL_CONTAINER )
    using small_vector = vector<T>;
#else
    using small_vector = vector<T, InlineAllocator<T, N>>;
#endif

#if !defined( SW_ENABLE_STL_CONTAINER )
    /** @brief 버퍼 포인터와 두 수뿐이다. 인라인 버퍼를 든 것(`small_vector`)은 자기 안을 가리켜 바이트로 옮길 수 없다. std 구성의 std::vector 는 기본 판정(거짓)이다. */
    template <typename T, typename Allocator>
    struct is_bitwise_relocatable<vector<T, Allocator>> : std::bool_constant<has_inline_allocator<Allocator>::value == false && std::is_empty_v<Allocator>>
    {
    };
#endif
} // namespace sw
