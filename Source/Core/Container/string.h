/**
 * @file string.h
 * @brief 글자 수를 아는 널 종료 문자열 sw::basic_string 입니다(std::basic_string(C++17)과 인터페이스 호환). 검사 구성에서는 RaceDetectContext 로 동시 접근을 잡아냅니다.
 * @details 구현은 여기 한 자리에서 구성(`SW_ENABLE_STL_CONTAINER`)으로 고른다. 기본은 자체 구현(이 클래스 + 같은 파일의 `StringStorage` 세 칸 배치)이고, 켜면 `sw::basic_string` 이
 *          std::basic_string 의 형식 별칭이라 `sw::string` 이 곧 `std::string` 이다(vector.h 머리말과 같은 까닭). 레이스 검사 · 범위 밖 단언 후 자르기 · 맨 포인터 반복자 · 옮긴 뒤 빈 글은
 *          자체 구현에만 있다. 자체 구현은 std 를 상속하지 않는다. 다시 선언하지 않은 함수(`assign` · `resize` · `rfind` …)가 레이스 · 범위 검사 없이 기반 클래스로 새기 때문이다.
 *          변경은 모두 저장 형식의 `openGap` 한 길을 지난다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/RaceDetectContext.h"
#include "Core/Container/is_bitwise_relocatable.h"
#include "Core/Hash/Hash.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Memory/Memory.h"

namespace sw
{
#if defined( SW_ENABLE_STL_CONTAINER )
    /** @brief std::basic_string 그 자체입니다(파일 머리말). */
    template <typename CharT, typename Traits = std::char_traits<CharT>, typename Allocator = ContainerAllocator<CharT>>
    using basic_string = std::basic_string<CharT, Traits, Allocator>;
#else
    /*
     * 배치는 EASTL `basic_string` · folly `fbstring` 과 같은 세 칸(64 비트 24 바이트)이다: 긴 글은 { 포인터, 글자 수, 용량 | 힙 표식 }, 짧은 글(utf8 23 자)은 그 세 칸을 통째로
     * 글자로 쓰고 마지막 칸에 "남은 칸 수" 를 둔다 — 꽉 찬 짧은 글은 남은 칸 수 0 이 곧 널 문자다. 언리얼 `FString`(TArray) · Godot `String`(CowData)은 짧은 글 버퍼가 없어
     * 이름 하나도 할당한다. 표준 라이브러리의 짧은 글 길이(MSVC · libstdc++ 15 · libc++ 22)와 크기(32 · 32 · 24)는 저마다 갈려 같은 코드의 할당 수가 플랫폼마다 다르다.
     * 자기 주소를 담은 칸이 없다(포인터는 힙 버퍼만 가리킨다 — is_bitwise_relocatable.h).
     * [참고] 마지막 칸은 짧은 글의 남은 칸 수다 — `data()` 로 `[0, size()]` 밖(용량 안쪽)을 쓰지 않는다. 글자 수를 늘려 쓰려면 먼저 `resize` 한다(std 와 같은 계약).
     */
    namespace internal
    {
        /** @brief 글자와 글자 수를 담습니다. 널 문자를 늘 유지합니다. 레이스 · 범위 검사는 `basic_string` 이 합니다. */
        template <typename CharT, typename Traits, typename Allocator>
        class StringStorage
        {
            static_assert( std::is_empty_v<Allocator>, "sw::basic_string does not store its allocator - it must be stateless" );

        public:
            static constexpr bool kBitwiseRelocatable = true; ///< 포인터는 힙 버퍼만 가리킨다

            StringStorage() noexcept { setEmpty(); }
            StringStorage( const StringStorage& ) = delete; // 복사는 `basic_string` 이 `initialize` 로 한다
            StringStorage( StringStorage&& other ) noexcept { take( other ); }
            ~StringStorage() { release(); }
            StringStorage& operator=( const StringStorage& ) = delete;
            /** @brief @p other 의 글을 가져오고 @p other 를 빈 글로 둡니다. */
            StringStorage& operator=( StringStorage&& other ) noexcept
            {
                if ( this != &other )
                {
                    release();
                    take( other );
                }
                return *this;
            }

            CharT*       data() noexcept { return isHeap() ? _heap._pData : _arrSmall; }
            const CharT* data() const noexcept { return isHeap() ? _heap._pData : _arrSmall; }
            size_t       size() const noexcept { return isHeap() ? _heap._size : kSmallCapacity - static_cast<size_t>( _arrSmall[kSmallCapacity] ); }
            size_t       capacity() const noexcept { return isHeap() ? ( _heap._capacityAndFlag & ~kHeapFlag ) : kSmallCapacity; }
            /** @brief 널 문자 한 칸 · 힙 표식 한 비트를 뺀 가장 긴 글자 수입니다. */
            static constexpr size_t max_size() noexcept { return ( kHeapFlag - 1 ) / sizeof( CharT ) - 1; }

            /** @brief 글자 수가 0 이면 널 포인터를 넘겨도 되는 복사입니다(겹치지 않는 구간). `basic_string` 도 이것을 쓴다. */
            static void copyChars( CharT* pDestination, const CharT* pSource, size_t count )
            {
                if ( count > 0 )
                    Traits::copy( pDestination, pSource, count );
            }

            /** @brief @p required 글자를 담게 키울 때의 용량 — 지금의 1.5 배와 큰 쪽입니다(한 글자씩 붙여도 전체가 O(n)이다). 키우는 길은 모두 이것을 쓴다. */
            size_t computeGrowth( size_t required ) const
            {
                if ( required > max_size() )
                    throw std::bad_alloc();
                const size_t grown = capacity() + capacity() / 2;
                return roundCapacity( required > grown ? required : grown );
            }

            /** @brief 빈 글을 @p count 글자로 채웁니다(생성자가 쓴다). 꼭 맞는 용량만 잡는다. */
            void initialize( const CharT* pSource, size_t count )
            {
                if ( count > kSmallCapacity )
                {
                    if ( count > max_size() )
                        throw std::bad_alloc(); // 할당자와 같은 실패다
                    const size_t capacity = roundCapacity( count );
                    setHeap( allocate( capacity ), 0, capacity );
                }
                copyChars( data(), pSource, count );
                setSize( count );
            }

            /** @brief 용량을 @p newCapacity(지금 용량보다 크다) 이상의 힙 버퍼로 바꿉니다. */
            void reserve( size_t newCapacity )
            {
                if ( newCapacity > max_size() )
                    throw std::bad_alloc();
                reallocate( roundCapacity( newCapacity ) );
            }

            /** @brief 남는 용량을 놓습니다. 짧은 글 버퍼에 들면 힙 버퍼를 놓습니다. */
            void shrink_to_fit()
            {
                if ( isHeap() == false )
                    return;
                const size_t size = _heap._size;
                if ( size <= kSmallCapacity )
                {
                    CharT* const pOld        = _heap._pData;
                    const size_t oldCapacity = capacity();
                    setEmpty();
                    copyChars( _arrSmall, pOld, size );
                    setSize( size );
                    deallocate( pOld, oldCapacity );
                }
                else if ( roundCapacity( size ) < capacity() )
                {
                    reallocate( roundCapacity( size ) );
                }
            }

            /** @brief 글자 수를 @p count(지금 글자 수 이하)로 줄입니다. 용량은 남깁니다. */
            void truncate( size_t count ) noexcept { setSize( count ); }

            void push_back( CharT ch )
            {
                const size_t oldSize = size();
                if ( oldSize == capacity() )
                    reallocate( computeGrowth( oldSize + 1 ) );
                data()[oldSize] = ch;
                setSize( oldSize + 1 );
            }

            /**
             * @brief [position, position + removeCount) 를 @p insertCount 칸의 빈자리로 바꾸고 그 자리를 돌려줍니다 — 모든 변경이 지나는 한 길이다(뒤쪽은 많아야 한 번 옮긴다).
             * @details 자리의 글자는 정해지지 않았다(부르는 쪽이 채운다). 글자 수 · 널 문자는 맞춰 둔다.
             */
            CharT* openGap( size_t position, size_t removeCount, size_t insertCount )
            {
                const size_t oldSize   = size();
                const size_t kept      = oldSize - removeCount;
                const size_t tailCount = kept - position;
                if ( insertCount > max_size() - kept )
                    throw std::bad_alloc();
                const size_t newSize = kept + insertCount;
                if ( newSize > capacity() )
                {
                    const size_t newCapacity = computeGrowth( newSize );
                    CharT* const pNew        = allocate( newCapacity );
                    const CharT* pOld        = data();
                    copyChars( pNew, pOld, position );
                    copyChars( pNew + position + insertCount, pOld + position + removeCount, tailCount );
                    release();
                    setHeap( pNew, newSize, newCapacity );
                    return pNew + position;
                }
                CharT* const pGap = data() + position;
                if ( tailCount > 0 && removeCount != insertCount )
                    Traits::move( pGap + insertCount, pGap + removeCount, tailCount );
                setSize( newSize );
                return pGap;
            }

            void swap( StringStorage& other ) noexcept
            {
                CharT arrTemp[kSmallCount];
                Memory::copy( arrTemp, _arrSmall, sizeof( Heap ) );
                Memory::copy( _arrSmall, other._arrSmall, sizeof( Heap ) );
                Memory::copy( other._arrSmall, arrTemp, sizeof( Heap ) );
            }

        private:
            /** @brief 긴 글의 세 칸입니다. 짧은 글은 같은 자리를 글자로 쓴다. */
            struct Heap
            {
                CharT* _pData;
                size_t _size;
                size_t _capacityAndFlag; ///< 용량(널 문자 칸을 뺀 글자 수) | `kHeapFlag`
            };
            static_assert( sizeof( Heap ) % sizeof( CharT ) == 0, "the three heap words must hold whole characters" );

            static constexpr size_t kSmallCount    = sizeof( Heap ) / sizeof( CharT );
            static constexpr size_t kSmallCapacity = kSmallCount - 1;
            static constexpr size_t kHeapFlag      = static_cast<size_t>( 1 ) << ( sizeof( size_t ) * 8 - 1 ); ///< 리틀 엔디언이라 객체 마지막 바이트의 맨 위 비트다(지원 대상이 모두 리틀 엔디언이다)
            static constexpr size_t kRoundMask     = sizeof( CharT ) < 16 ? 16 / sizeof( CharT ) - 1 : 0;      ///< 널 문자까지 16 바이트 단위로 잡는다(할당자 최소 정렬)

            // 짧은 글이면 남은 칸 수가 마지막 글자 칸(최대 23)이라 맨 위 비트가 늘 0 이다. 객체의 바이트를 보는 것이라 어느 칸이 살아 있어도 된다.
            bool isHeap() const noexcept { return static_cast<int8>( reinterpret_cast<const uint8*>( &_arrSmall )[sizeof( Heap ) - 1] ) < 0; }

            /** @brief 빈 짧은 글로 둡니다(버퍼를 놓지 않는다). */
            void setEmpty() noexcept
            {
                _heap                     = Heap{ nullptr, 0, 0 }; // 칸을 통째로 옮기므로(take · swap) 안 쓰는 글자도 정해 둔다
                _arrSmall[0]              = CharT();
                _arrSmall[kSmallCapacity] = static_cast<CharT>( kSmallCapacity );
            }

            /** @brief 글자 수를 적고 널 문자를 둡니다. @p count 는 용량 이하다. */
            void setSize( size_t count ) noexcept
            {
                if ( isHeap() )
                {
                    _heap._size         = count;
                    _heap._pData[count] = CharT();
                    return;
                }
                _arrSmall[kSmallCapacity] = static_cast<CharT>( kSmallCapacity - count );
                _arrSmall[count]          = CharT(); // 꽉 찼으면 남은 칸 수(0)와 같은 칸이다
            }

            void setHeap( CharT* pData, size_t count, size_t capacity ) noexcept
            {
                _heap._pData           = pData;
                _heap._size            = count;
                _heap._capacityAndFlag = capacity | kHeapFlag;
                pData[count]           = CharT();
            }

            static CharT* allocate( size_t capacity )
            {
                Allocator alloc{};
                return std::allocator_traits<Allocator>::allocate( alloc, capacity + 1 );
            }

            static void deallocate( CharT* pData, size_t capacity ) noexcept
            {
                Allocator alloc{};
                std::allocator_traits<Allocator>::deallocate( alloc, pData, capacity + 1 );
            }

            static constexpr size_t roundCapacity( size_t capacity ) noexcept { return capacity | kRoundMask; }

            void release() noexcept
            {
                if ( isHeap() )
                    deallocate( _heap._pData, capacity() );
            }

            /** @brief @p other 의 칸을 통째로 가져오고 빈 글로 둡니다. 이 객체의 버퍼는 미리 놓았거나 없다. */
            void take( StringStorage& other ) noexcept
            {
                Memory::copy( _arrSmall, other._arrSmall, sizeof( Heap ) );
                other.setEmpty();
            }

            void reallocate( size_t newCapacity )
            {
                CharT* const pNew    = allocate( newCapacity );
                const size_t oldSize = size();
                copyChars( pNew, data(), oldSize );
                release();
                setHeap( pNew, oldSize, newCapacity );
            }

        private:
            union
            {
                Heap  _heap;
                CharT _arrSmall[kSmallCount]; ///< 마지막 칸은 남은 칸 수(꽉 차면 널 문자)
            };
        };
    } // namespace internal

    /** @brief 글자 수를 아는 널 종료 문자열입니다. API 는 STL(C++17)과 같고, 위치가 범위를 넘으면 예외 대신 개발 구성에서 단언하고 배포에서는 끝으로 자릅니다. 파일 머리말 참고. */
    template <typename CharT, typename Traits = std::char_traits<CharT>, typename Allocator = ContainerAllocator<CharT>>
    class basic_string
    {
        static_assert( std::is_trivially_copyable_v<CharT> && std::is_trivially_destructible_v<CharT>, "sw::basic_string needs a plain character type" );
        static_assert( std::is_empty_v<Allocator>, "sw::basic_string does not store its allocator - it must be stateless" );

        using View    = std::basic_string_view<CharT, Traits>;
        using Storage = internal::StringStorage<CharT, Traits, Allocator>;

        /** @brief @p It 가 글자를 내는 입력 반복자면 선언을 켭니다(정수 둘 `string( 5, 'c' )` 이 반복자 쌍으로 잡히지 않게). */
        template <typename It>
        using EnableIfIterator = std::enable_if_t<std::is_convertible_v<typename std::iterator_traits<It>::iterator_category, std::input_iterator_tag>, int32>;
        /** @brief @p T 가 뷰로 바뀌고 C 문자열로는 바뀌지 않는 형식(뷰 · 고정 문자열 …)이면 선언을 켭니다(std 의 string_view 오버로드와 같은 조건). */
        template <typename T>
        using EnableIfViewLike = std::enable_if_t<std::is_same_v<T, basic_string> == false && std::is_convertible_v<const T&, View> && std::is_convertible_v<const T&, const CharT*> == false, int32>;
        /** @brief @p It 가 이 문자열의 반복자면 선언을 켭니다 — 반복자가 맨 포인터라 리터럴 0(널 포인터 상수)이 위치 · 반복자 두 오버로드 사이에서 비기지 않게. */
        template <typename It>
        using EnableIfOwnIterator = std::enable_if_t<std::is_same_v<It, CharT*> || std::is_same_v<It, const CharT*>, int32>;

    public:
        using traits_type            = Traits;
        using value_type             = CharT;
        using allocator_type         = Allocator;
        using size_type              = size_t;
        using difference_type        = ptrdiff_t;
        using reference              = CharT&;
        using const_reference        = const CharT&;
        using pointer                = CharT*;
        using const_pointer          = const CharT*;
        using iterator               = CharT*;
        using const_iterator         = const CharT*;
        using reverse_iterator       = std::reverse_iterator<iterator>;
        using const_reverse_iterator = std::reverse_iterator<const_iterator>;

        static constexpr size_type npos = std::numeric_limits<size_type>::max();

        // ------------------------------------------------------------------------------
        // 1) 생성 · 소멸 · 대입 — 레이스 컨텍스트는 인스턴스마다 따로 둔다
        // ------------------------------------------------------------------------------
        basic_string() noexcept = default;
        explicit basic_string( [[maybe_unused]] const Allocator& alloc ) noexcept {}

        basic_string( size_type count, CharT ch, [[maybe_unused]] const Allocator& alloc = Allocator() )
        {
            fillGap( 0, 0, count, ch );
        }

        basic_string( const basic_string& other, size_type position, [[maybe_unused]] const Allocator& alloc = Allocator() )
        {
            SW_SCOPED_RACE( Read, other );
            const View source = slice( other.viewInternal(), position, npos );
            _storage.initialize( source.data(), source.size() );
        }

        basic_string( const basic_string& other, size_type position, size_type count, [[maybe_unused]] const Allocator& alloc = Allocator() )
        {
            SW_SCOPED_RACE( Read, other );
            const View source = slice( other.viewInternal(), position, count );
            _storage.initialize( source.data(), source.size() );
        }

        basic_string( const CharT* pS, size_type count, [[maybe_unused]] const Allocator& alloc = Allocator() ) { _storage.initialize( pS, count ); }
        basic_string( const CharT* pS, [[maybe_unused]] const Allocator& alloc = Allocator() ) { _storage.initialize( pS, Traits::length( pS ) ); } // NOLINT(misc-explicit-constructor): std::string 처럼 글자 리터럴을 그대로 받는다

        /**
         * @brief 뷰의 문자를 복사해 소유합니다.
         * @details std 와 마찬가지로 explicit 입니다. 뷰를 반환하는 API 의 결과를 담을 때는 `string{ view }` 로 씁니다.
         */
        template <typename T, EnableIfViewLike<T> = 0>
        explicit basic_string( const T& text, [[maybe_unused]] const Allocator& alloc = Allocator() )
        {
            const View source = text;
            _storage.initialize( source.data(), source.size() );
        }

        template <typename T, EnableIfViewLike<T> = 0>
        basic_string( const T& text, size_type position, size_type count, [[maybe_unused]] const Allocator& alloc = Allocator() )
        {
            const View source = slice( View( text ), position, count );
            _storage.initialize( source.data(), source.size() );
        }

        template <typename InputIt, EnableIfIterator<InputIt> = 0>
        basic_string( InputIt first, InputIt last, [[maybe_unused]] const Allocator& alloc = Allocator() )
        {
            appendRange( first, last );
        }

        basic_string( std::initializer_list<CharT> ilist, [[maybe_unused]] const Allocator& alloc = Allocator() ) { _storage.initialize( ilist.begin(), ilist.size() ); }

        basic_string( const basic_string& other )
        {
            SW_SCOPED_RACE( Read, other );
            _storage.initialize( other.dataInternal(), other.sizeInternal() );
        }

        basic_string( const basic_string& other, [[maybe_unused]] const Allocator& alloc )
        {
            SW_SCOPED_RACE( Read, other );
            _storage.initialize( other.dataInternal(), other.sizeInternal() );
        }

        basic_string( basic_string&& other ) noexcept
        {
            SW_SCOPED_RACE( Write, other );
            // NOLINTNEXTLINE(cppcoreguidelines-prefer-member-initializer): 검사 구성에서는 위 레이스 범위가 선 뒤에 옮겨야 한다
            _storage = std::move( other._storage );
        }

        basic_string( basic_string&& other, [[maybe_unused]] const Allocator& alloc ) noexcept
        {
            SW_SCOPED_RACE( Write, other );
            // NOLINTNEXTLINE(cppcoreguidelines-prefer-member-initializer): 검사 구성에서는 위 레이스 범위가 선 뒤에 옮겨야 한다
            _storage = std::move( other._storage );
        }

        ~basic_string() = default;

        basic_string& operator=( const basic_string& other )
        {
            if ( this != &other )
            {
                SW_SCOPED_RACE( Write, *this );
                SW_SCOPED_RACE( Read, other );
                replaceGap( 0, sizeInternal(), other.dataInternal(), other.sizeInternal() );
            }
            return *this;
        }

        basic_string& operator=( basic_string&& other ) noexcept
        {
            if ( this != &other )
            {
                SW_SCOPED_RACE( Write, *this );
                SW_SCOPED_RACE( Write, other );
                _storage = std::move( other._storage );
            }
            return *this;
        }

        basic_string& operator=( const CharT* pS )
        {
            assign( pS );
            return *this;
        }
        basic_string& operator=( CharT ch )
        {
            assign( 1, ch );
            return *this;
        }
        basic_string& operator=( std::initializer_list<CharT> ilist )
        {
            assign( ilist );
            return *this;
        }

        template <typename T, EnableIfViewLike<T> = 0>
        basic_string& operator=( const T& text )
        {
            assign( text );
            return *this;
        }

        basic_string& assign( const basic_string& str ) { return *this = str; }
        basic_string& assign( basic_string&& str ) noexcept { return *this = std::move( str ); }
        basic_string& assign( size_type count, CharT ch )
        {
            SW_SCOPED_RACE( Write, *this );
            fillGap( 0, sizeInternal(), count, ch );
            return *this;
        }

        basic_string& assign( const CharT* pS, size_type count )
        {
            SW_SCOPED_RACE( Write, *this );
            replaceGap( 0, sizeInternal(), pS, count );
            return *this;
        }

        basic_string& assign( const CharT* pS ) { return assign( pS, Traits::length( pS ) ); }
        basic_string& assign( std::initializer_list<CharT> ilist ) { return assign( ilist.begin(), ilist.size() ); }
        basic_string& assign( const basic_string& str, size_type position, size_type count = npos )
        {
            const View source = slice( View( str ), position, count );
            return assign( source.data(), source.size() );
        }

        template <typename T, EnableIfViewLike<T> = 0>
        basic_string& assign( const T& text )
        {
            const View source = text;
            return assign( source.data(), source.size() );
        }

        template <typename T, EnableIfViewLike<T> = 0>
        basic_string& assign( const T& text, size_type position, size_type count = npos )
        {
            const View source = slice( View( text ), position, count );
            return assign( source.data(), source.size() );
        }

        template <typename InputIt, EnableIfIterator<InputIt> = 0>
        basic_string& assign( InputIt first, InputIt last )
        {
            SW_SCOPED_RACE( Write, *this );
            replaceRange( 0, sizeInternal(), first, last );
            return *this;
        }

        allocator_type get_allocator() const noexcept { return Allocator(); }

        // ------------------------------------------------------------------------------
        // 2) 조회 — 문자 · 이터레이터 · 크기. const 가 아닌 문자 접근도 읽기 가드다(`vector::at` 의 주석과 같은 까닭: 가드는 반환과 함께
        //    끝나 밖으로 나간 참조를 덮지 못하고, 표준이 레이스 판정에서 const 로 보는 연산이다)
        // ------------------------------------------------------------------------------
        /** @brief position 위치의 문자를 반환합니다(범위는 개발 구성에서만 확인 — `vector::at` 과 같다). */
        reference at( size_type position )
        {
            SW_SCOPED_RACE( Read, *this );
            SW_CHECK_INDEX( position, sizeInternal() );
            return dataInternal()[position];
        }

        /** @brief position 위치의 문자를 반환합니다(범위는 개발 구성에서만 확인 — `vector::at` 과 같다). */
        const_reference at( size_type position ) const
        {
            SW_SCOPED_RACE( Read, *this );
            SW_CHECK_INDEX( position, sizeInternal() );
            return dataInternal()[position];
        }

        /** @brief position 위치의 문자를 반환합니다(범위는 개발 구성에서만 확인). */
        reference operator[]( size_type position )
        {
            SW_SCOPED_RACE( Read, *this );
            SW_CHECK_INDEX_OR_END( position, sizeInternal() ); // 끝 자리(널 문자)까지 읽을 수 있다(std 와 같다)
            return dataInternal()[position];
        }

        /** @brief position 위치의 문자를 반환합니다(범위는 개발 구성에서만 확인). */
        const_reference operator[]( size_type position ) const
        {
            SW_SCOPED_RACE( Read, *this );
            SW_CHECK_INDEX_OR_END( position, sizeInternal() ); // 끝 자리(널 문자)까지 읽을 수 있다(std 와 같다)
            return dataInternal()[position];
        }

        reference front()
        {
            SW_SCOPED_RACE( Read, *this );
            SW_CHECK_INDEX( 0, sizeInternal() );
            return dataInternal()[0];
        }

        const_reference front() const
        {
            SW_SCOPED_RACE( Read, *this );
            SW_CHECK_INDEX( 0, sizeInternal() );
            return dataInternal()[0];
        }

        reference back()
        {
            SW_SCOPED_RACE( Read, *this );
            SW_CHECK_INDEX( 0, sizeInternal() );
            return dataInternal()[sizeInternal() - 1];
        }

        const_reference back() const
        {
            SW_SCOPED_RACE( Read, *this );
            SW_CHECK_INDEX( 0, sizeInternal() );
            return dataInternal()[sizeInternal() - 1];
        }

        const CharT* data() const noexcept
        {
            SW_SCOPED_RACE( Read, *this );
            return dataInternal();
        }

        CharT* data() noexcept
        {
            SW_SCOPED_RACE( Read, *this );
            return dataInternal();
        }

        const CharT* c_str() const noexcept
        {
            SW_SCOPED_RACE( Read, *this );
            return dataInternal();
        }

        /** @brief string_view 로 변환합니다. */
        operator View() const noexcept // NOLINT(misc-explicit-constructor): std::string 처럼 뷰로 암시 변환된다
        {
            SW_SCOPED_RACE( Read, *this );
            return viewInternal();
        }

        // 이터레이터
        iterator begin() noexcept
        {
            SW_SCOPED_RACE( Read, *this );
            return dataInternal();
        }

        const_iterator begin() const noexcept
        {
            SW_SCOPED_RACE( Read, *this );
            return dataInternal();
        }

        const_iterator cbegin() const noexcept
        {
            SW_SCOPED_RACE( Read, *this );
            return dataInternal();
        }

        iterator end() noexcept
        {
            SW_SCOPED_RACE( Read, *this );
            return dataInternal() + sizeInternal();
        }

        const_iterator end() const noexcept
        {
            SW_SCOPED_RACE( Read, *this );
            return dataInternal() + sizeInternal();
        }

        const_iterator cend() const noexcept
        {
            SW_SCOPED_RACE( Read, *this );
            return dataInternal() + sizeInternal();
        }

        reverse_iterator       rbegin() noexcept { return reverse_iterator( end() ); }
        const_reverse_iterator rbegin() const noexcept { return const_reverse_iterator( end() ); }
        const_reverse_iterator crbegin() const noexcept { return const_reverse_iterator( cend() ); }
        reverse_iterator       rend() noexcept { return reverse_iterator( begin() ); }
        const_reverse_iterator rend() const noexcept { return const_reverse_iterator( begin() ); }
        const_reverse_iterator crend() const noexcept { return const_reverse_iterator( cbegin() ); }

        // 크기
        bool empty() const noexcept
        {
            SW_SCOPED_RACE( Read, *this );
            return sizeInternal() == 0;
        }

        size_type size() const noexcept
        {
            SW_SCOPED_RACE( Read, *this );
            return sizeInternal();
        }

        /** @brief 문자 수를 반환합니다(size() 와 같습니다). */
        size_type length() const noexcept
        {
            SW_SCOPED_RACE( Read, *this );
            return sizeInternal();
        }

        /** @brief 담을 수 있는 가장 긴 글자 수입니다. */
        size_type max_size() const noexcept { return _storage.max_size(); }

        size_type capacity() const noexcept
        {
            SW_SCOPED_RACE( Read, *this );
            return _storage.capacity();
        }

        /** @brief 글자 @p newCapacity 개를 더 할당하지 않고 담게 합니다. 줄이지 않습니다. */
        void reserve( size_type newCapacity )
        {
            SW_SCOPED_RACE( Write, *this );
            if ( newCapacity > _storage.capacity() )
                _storage.reserve( newCapacity );
        }

        /** @brief 남는 용량을 놓습니다. 짧은 글 버퍼에 들면 힙 버퍼를 놓습니다. */
        void shrink_to_fit()
        {
            SW_SCOPED_RACE( Write, *this );
            _storage.shrink_to_fit();
        }

        // ------------------------------------------------------------------------------
        // 3) 변경 — append/insert/erase/replace. 쓰기 가드를 잡는다. 넣는 글이 자기 글의 일부여도 된다(std 와 같다)
        // ------------------------------------------------------------------------------
        /** @brief 글을 비웁니다. 용량은 남깁니다. */
        void clear() noexcept
        {
            SW_SCOPED_RACE( Write, *this );
            _storage.truncate( 0 );
        }

        void resize( size_type count ) { resize( count, CharT() ); }
        /** @brief 글자 수를 @p count 로 맞춥니다. 늘어난 자리는 @p ch 로 채웁니다. */
        void resize( size_type count, CharT ch )
        {
            SW_SCOPED_RACE( Write, *this );
            const size_type size = sizeInternal();
            if ( count <= size )
                _storage.truncate( count );
            else
                fillGap( size, 0, count - size, ch );
        }

        void swap( basic_string& other ) noexcept
        {
            if ( this == &other )
                return;
            SW_SCOPED_RACE( Write, *this );
            SW_SCOPED_RACE( Write, other );
            _storage.swap( other._storage );
        }

        basic_string& insert( size_type index, size_type count, CharT ch )
        {
            SW_SCOPED_RACE( Write, *this );
            fillGap( clampPosition( index ), 0, count, ch );
            return *this;
        }

        basic_string& insert( size_type index, const CharT* pS ) { return insert( index, pS, Traits::length( pS ) ); }
        basic_string& insert( size_type index, const CharT* pS, size_type count )
        {
            SW_SCOPED_RACE( Write, *this );
            replaceGap( clampPosition( index ), 0, pS, count );
            return *this;
        }

        basic_string& insert( size_type index, const basic_string& str ) { return insert( index, str.data(), str.size() ); }
        basic_string& insert( size_type index, const basic_string& str, size_type indexString, size_type count = npos )
        {
            const View source = slice( View( str ), indexString, count );
            return insert( index, source.data(), source.size() );
        }

        template <typename T, EnableIfViewLike<T> = 0>
        basic_string& insert( size_type index, const T& text )
        {
            const View source = text;
            return insert( index, source.data(), source.size() );
        }

        template <typename T, EnableIfViewLike<T> = 0>
        basic_string& insert( size_type index, const T& text, size_type indexText, size_type count = npos )
        {
            const View source = slice( View( text ), indexText, count );
            return insert( index, source.data(), source.size() );
        }

        template <typename It, EnableIfOwnIterator<It> = 0>
        iterator insert( It position, CharT ch )
        {
            return insert( position, 1, ch );
        }

        template <typename It, EnableIfOwnIterator<It> = 0>
        iterator insert( It position, size_type count, CharT ch )
        {
            SW_SCOPED_RACE( Write, *this );
            const size_type index = clampPosition( static_cast<size_type>( position - dataInternal() ) );
            fillGap( index, 0, count, ch );
            return dataInternal() + index;
        }

        template <typename It, typename InputIt, EnableIfOwnIterator<It> = 0, EnableIfIterator<InputIt> = 0>
        iterator insert( It position, InputIt first, InputIt last )
        {
            SW_SCOPED_RACE( Write, *this );
            const size_type index = clampPosition( static_cast<size_type>( position - dataInternal() ) );
            replaceRange( index, 0, first, last );
            return dataInternal() + index;
        }

        template <typename It, EnableIfOwnIterator<It> = 0>
        iterator insert( It position, std::initializer_list<CharT> ilist )
        {
            return insert( position, ilist.begin(), ilist.end() );
        }

        /** @brief @p index 부터 @p count 글자를 지웁니다(한 번 민다). */
        basic_string& erase( size_type index = 0, size_type count = npos )
        {
            SW_SCOPED_RACE( Write, *this );
            const size_type position = clampPosition( index );
            (void)_storage.openGap( position, clampCount( position, count ), 0 );
            return *this;
        }

        template <typename It, EnableIfOwnIterator<It> = 0>
        iterator erase( It position )
        {
            SW_SCOPED_RACE( Write, *this );
            const size_type offset = static_cast<size_type>( position - dataInternal() );
            const size_type size   = sizeInternal();
            SW_CHECK_INDEX( offset, size );
            // 검사는 배포(Shipping)에서 사라진다. 범위 밖 반복자면 openGap 의 뒤쪽 글자 수가 언더플로하므로 끝을 돌려준다(vector::erase 와 같다).
            if ( offset >= size )
                return dataInternal() + size;
            return _storage.openGap( offset, 1, 0 );
        }

        template <typename ItFirst, typename ItLast, EnableIfOwnIterator<ItFirst> = 0, EnableIfOwnIterator<ItLast> = 0>
        iterator erase( ItFirst first, ItLast last )
        {
            SW_SCOPED_RACE( Write, *this );
            const size_type offset = static_cast<size_type>( first - dataInternal() );
            const size_type count  = static_cast<size_type>( last - first );
            const size_type size   = sizeInternal();
            SW_CHECK_INDEX_OR_END( offset, size );
            if ( offset <= size )
                SW_CHECK_INDEX_OR_END( count, size - offset );
            // 뺄셈으로 견준다. `last < first` 면 `offset + count` 가 감겨 가드를 지난다(vector::erase 와 같다).
            if ( offset > size || count > size - offset )
                return dataInternal() + size;
            return _storage.openGap( offset, count, 0 );
        }

        void push_back( CharT ch )
        {
            SW_SCOPED_RACE( Write, *this );
            _storage.push_back( ch );
        }

        void pop_back()
        {
            SW_SCOPED_RACE( Write, *this );
            const size_type size = sizeInternal();
            SW_CHECK_INDEX( 0, size );
            // 검사는 배포에서 사라진다. 빈 글이면 `size - 1` 이 SIZE_MAX 가 되어 범위 밖에 널 문자를 쓴다.
            if ( size == 0 )
                return;
            _storage.truncate( size - 1 );
        }

        basic_string& append( size_type count, CharT ch )
        {
            SW_SCOPED_RACE( Write, *this );
            fillGap( sizeInternal(), 0, count, ch );
            return *this;
        }

        basic_string& append( const CharT* pS, size_type count )
        {
            SW_SCOPED_RACE( Write, *this );
            replaceGap( sizeInternal(), 0, pS, count );
            return *this;
        }

        basic_string& append( const CharT* pS ) { return append( pS, Traits::length( pS ) ); }
        basic_string& append( const basic_string& str ) { return append( str.data(), str.size() ); }
        basic_string& append( const basic_string& str, size_type position, size_type count = npos )
        {
            const View source = slice( View( str ), position, count );
            return append( source.data(), source.size() );
        }

        basic_string& append( std::initializer_list<CharT> ilist ) { return append( ilist.begin(), ilist.size() ); }

        /** @brief 뷰의 글자를 이어 붙입니다(`std::string::append( string_view )` 와 같다). */
        template <typename T, EnableIfViewLike<T> = 0>
        basic_string& append( const T& text )
        {
            const View source = text;
            return append( source.data(), source.size() );
        }

        template <typename T, EnableIfViewLike<T> = 0>
        basic_string& append( const T& text, size_type position, size_type count = npos )
        {
            const View source = slice( View( text ), position, count );
            return append( source.data(), source.size() );
        }

        template <typename InputIt, EnableIfIterator<InputIt> = 0>
        basic_string& append( InputIt first, InputIt last )
        {
            SW_SCOPED_RACE( Write, *this );
            appendRange( first, last );
            return *this;
        }

        basic_string& operator+=( const basic_string& str ) { return append( str ); }
        basic_string& operator+=( const CharT* pS ) { return append( pS ); }
        basic_string& operator+=( std::initializer_list<CharT> ilist ) { return append( ilist ); }
        basic_string& operator+=( CharT ch )
        {
            push_back( ch );
            return *this;
        }

        template <typename T, EnableIfViewLike<T> = 0>
        basic_string& operator+=( const T& text )
        {
            return append( text );
        }

        basic_string& replace( size_type position, size_type count, const CharT* pS, size_type countS )
        {
            SW_SCOPED_RACE( Write, *this );
            const size_type index = clampPosition( position );
            replaceGap( index, clampCount( index, count ), pS, countS );
            return *this;
        }

        basic_string& replace( size_type position, size_type count, const CharT* pS ) { return replace( position, count, pS, Traits::length( pS ) ); }
        basic_string& replace( size_type position, size_type count, const basic_string& str ) { return replace( position, count, str.data(), str.size() ); }
        basic_string& replace( size_type position, size_type count, const basic_string& str, size_type positionString, size_type countString = npos )
        {
            const View source = slice( View( str ), positionString, countString );
            return replace( position, count, source.data(), source.size() );
        }

        basic_string& replace( size_type position, size_type count, size_type countCh, CharT ch )
        {
            SW_SCOPED_RACE( Write, *this );
            const size_type index = clampPosition( position );
            fillGap( index, clampCount( index, count ), countCh, ch );
            return *this;
        }

        template <typename T, EnableIfViewLike<T> = 0>
        basic_string& replace( size_type position, size_type count, const T& text )
        {
            const View source = text;
            return replace( position, count, source.data(), source.size() );
        }

        template <typename T, EnableIfViewLike<T> = 0>
        basic_string& replace( size_type position, size_type count, const T& text, size_type positionText, size_type countText = npos )
        {
            const View source = slice( View( text ), positionText, countText );
            return replace( position, count, source.data(), source.size() );
        }

        /** @brief [position, position + count) 를 @p pDestination 에 복사하고 복사한 글자 수를 돌려줍니다(널 문자를 붙이지 않는다 — std 와 같다). */
        size_type copy( CharT* pDestination, size_type count, size_type position = 0 ) const
        {
            const View source = slice( View( *this ), position, count );
            Storage::copyChars( pDestination, source.data(), source.size() );
            return source.size();
        }

        // ------------------------------------------------------------------------------
        // 4) 비교 · 검색 — 뷰의 것을 그대로 쓴다
        // ------------------------------------------------------------------------------
        int32 compare( const basic_string& str ) const noexcept { return View( *this ).compare( View( str ) ); }
        int32 compare( const CharT* pS ) const { return View( *this ).compare( View( pS ) ); }
        int32 compare( size_type position, size_type count, const basic_string& str ) const { return slice( View( *this ), position, count ).compare( View( str ) ); }
        int32 compare( size_type position, size_type count, const CharT* pS ) const { return slice( View( *this ), position, count ).compare( View( pS ) ); }
        int32 compare( size_type position, size_type count, const CharT* pS, size_type countS ) const { return slice( View( *this ), position, count ).compare( View( pS, countS ) ); }
        int32 compare( size_type position, size_type count, const basic_string& str, size_type positionString, size_type countString = npos ) const
        {
            return slice( View( *this ), position, count ).compare( slice( View( str ), positionString, countString ) );
        }

        template <typename T, EnableIfViewLike<T> = 0>
        int32 compare( const T& text ) const noexcept
        {
            return View( *this ).compare( View( text ) );
        }

        template <typename T, EnableIfViewLike<T> = 0>
        int32 compare( size_type position, size_type count, const T& text ) const
        {
            return slice( View( *this ), position, count ).compare( View( text ) );
        }

        bool operator==( const basic_string& rhs ) const noexcept { return View( *this ) == View( rhs ); }
        bool operator!=( const basic_string& rhs ) const noexcept { return View( *this ) != View( rhs ); }
        bool operator<( const basic_string& rhs ) const noexcept { return compare( rhs ) < 0; }
        bool operator<=( const basic_string& rhs ) const noexcept { return compare( rhs ) <= 0; }
        bool operator>( const basic_string& rhs ) const noexcept { return compare( rhs ) > 0; }
        bool operator>=( const basic_string& rhs ) const noexcept { return compare( rhs ) >= 0; }

        bool operator==( const CharT* pRhs ) const noexcept { return View( *this ) == View( pRhs ); }
        bool operator!=( const CharT* pRhs ) const noexcept { return View( *this ) != View( pRhs ); }
        bool operator<( const CharT* pRhs ) const noexcept { return compare( pRhs ) < 0; }
        bool operator<=( const CharT* pRhs ) const noexcept { return compare( pRhs ) <= 0; }
        bool operator>( const CharT* pRhs ) const noexcept { return compare( pRhs ) > 0; }
        bool operator>=( const CharT* pRhs ) const noexcept { return compare( pRhs ) >= 0; }

        /** @brief position 부터 찾습니다. 없으면 npos 입니다(아래 검색 함수 모두). */
        size_type find( const basic_string& str, size_type position = 0 ) const noexcept { return View( *this ).find( View( str ), position ); }
        size_type find( View text, size_type position = 0 ) const noexcept { return View( *this ).find( text, position ); }
        size_type find( const CharT* pS, size_type position, size_type count ) const { return View( *this ).find( pS, position, count ); }
        size_type find( const CharT* pS, size_type position = 0 ) const { return View( *this ).find( pS, position ); }
        size_type find( CharT ch, size_type position = 0 ) const noexcept { return View( *this ).find( ch, position ); }

        size_type rfind( const basic_string& str, size_type position = npos ) const noexcept { return View( *this ).rfind( View( str ), position ); }
        size_type rfind( View text, size_type position = npos ) const noexcept { return View( *this ).rfind( text, position ); }
        size_type rfind( const CharT* pS, size_type position, size_type count ) const { return View( *this ).rfind( pS, position, count ); }
        size_type rfind( const CharT* pS, size_type position = npos ) const { return View( *this ).rfind( pS, position ); }
        size_type rfind( CharT ch, size_type position = npos ) const noexcept { return View( *this ).rfind( ch, position ); }

        size_type find_first_of( const basic_string& str, size_type position = 0 ) const noexcept { return View( *this ).find_first_of( View( str ), position ); }
        size_type find_first_of( View text, size_type position = 0 ) const noexcept { return View( *this ).find_first_of( text, position ); }
        size_type find_first_of( const CharT* pS, size_type position, size_type count ) const { return View( *this ).find_first_of( pS, position, count ); }
        size_type find_first_of( const CharT* pS, size_type position = 0 ) const { return View( *this ).find_first_of( pS, position ); }
        size_type find_first_of( CharT ch, size_type position = 0 ) const noexcept { return View( *this ).find_first_of( ch, position ); }

        size_type find_last_of( const basic_string& str, size_type position = npos ) const noexcept { return View( *this ).find_last_of( View( str ), position ); }
        size_type find_last_of( View text, size_type position = npos ) const noexcept { return View( *this ).find_last_of( text, position ); }
        size_type find_last_of( const CharT* pS, size_type position, size_type count ) const { return View( *this ).find_last_of( pS, position, count ); }
        size_type find_last_of( const CharT* pS, size_type position = npos ) const { return View( *this ).find_last_of( pS, position ); }
        size_type find_last_of( CharT ch, size_type position = npos ) const noexcept { return View( *this ).find_last_of( ch, position ); }

        size_type find_first_not_of( const basic_string& str, size_type position = 0 ) const noexcept { return View( *this ).find_first_not_of( View( str ), position ); }
        size_type find_first_not_of( View text, size_type position = 0 ) const noexcept { return View( *this ).find_first_not_of( text, position ); }
        size_type find_first_not_of( const CharT* pS, size_type position, size_type count ) const { return View( *this ).find_first_not_of( pS, position, count ); }
        size_type find_first_not_of( const CharT* pS, size_type position = 0 ) const { return View( *this ).find_first_not_of( pS, position ); }
        size_type find_first_not_of( CharT ch, size_type position = 0 ) const noexcept { return View( *this ).find_first_not_of( ch, position ); }

        size_type find_last_not_of( const basic_string& str, size_type position = npos ) const noexcept { return View( *this ).find_last_not_of( View( str ), position ); }
        size_type find_last_not_of( View text, size_type position = npos ) const noexcept { return View( *this ).find_last_not_of( text, position ); }
        size_type find_last_not_of( const CharT* pS, size_type position, size_type count ) const { return View( *this ).find_last_not_of( pS, position, count ); }
        size_type find_last_not_of( const CharT* pS, size_type position = npos ) const { return View( *this ).find_last_not_of( pS, position ); }
        size_type find_last_not_of( CharT ch, size_type position = npos ) const noexcept { return View( *this ).find_last_not_of( ch, position ); }

        /** @brief position 부터 count 문자를 새 문자열로 돌려줍니다. */
        basic_string substr( size_type position = 0, size_type count = npos ) const { return basic_string( *this, position, count ); }

    private:
        const CharT* dataInternal() const noexcept { return _storage.data(); }
        CharT*       dataInternal() noexcept { return _storage.data(); }
        size_type    sizeInternal() const noexcept { return _storage.size(); }
        View         viewInternal() const noexcept { return View( _storage.data(), _storage.size() ); }

        size_type clampPosition( size_type position ) const noexcept
        {
            const size_type size = sizeInternal();
            SW_CHECK_INDEX_OR_END( position, size );
            return position < size ? position : size;
        }

        size_type clampCount( size_type position, size_type count ) const noexcept
        {
            const size_type remaining = sizeInternal() - position;
            return count < remaining ? count : remaining;
        }

        /** @brief 뷰의 [position, position + count) 입니다(`count` 는 끝에서 잘린다). 예외를 던지지 않는 `string_view::substr` 다. */
        static View slice( View text, size_type position, size_type count ) noexcept
        {
            SW_CHECK_INDEX_OR_END( position, text.size() );
            const size_type first = position < text.size() ? position : text.size();
            return View( text.data() + first, count < text.size() - first ? count : text.size() - first );
        }

        /** @brief 자기 글의 일부면 참입니다 — 그 글을 넣으려면 미리 떠 둔다(키우기는 옛 버퍼를 놓고 밀기는 덮는다). */
        bool isOwnText( const CharT* pChars ) const noexcept
        {
            const CharT* const pData = dataInternal();
            return std::less_equal<const CharT*>{}( pData, pChars ) && std::less_equal<const CharT*>{}( pChars, pData + sizeInternal() );
        }

        void replaceGap( size_type position, size_type removeCount, const CharT* pSource, size_type sourceCount )
        {
            if ( sourceCount > 0 && isOwnText( pSource ) )
            {
                const basic_string copied( pSource, sourceCount );
                Storage::copyChars( _storage.openGap( position, removeCount, sourceCount ), copied.dataInternal(), sourceCount );
                return;
            }
            Storage::copyChars( _storage.openGap( position, removeCount, sourceCount ), pSource, sourceCount );
        }

        void fillGap( size_type position, size_type removeCount, size_type fillCount, CharT ch )
        {
            CharT* const pGap = _storage.openGap( position, removeCount, fillCount );
            if ( fillCount > 0 )
                Traits::assign( pGap, fillCount, ch );
        }

        /** @brief 반복자 구간으로 바꿉니다. 글자 포인터 구간은 그대로, 나머지는 한 번 모은 뒤 한 번에 넣는다(글자마다 밀지 않는다). */
        template <typename InputIt>
        void replaceRange( size_type position, size_type removeCount, InputIt first, InputIt last )
        {
            if constexpr ( std::is_same_v<InputIt, CharT*> || std::is_same_v<InputIt, const CharT*> )
            {
                replaceGap( position, removeCount, first, static_cast<size_type>( last - first ) );
            }
            else
            {
                basic_string gathered;
                gathered.appendRange( first, last );
                replaceGap( position, removeCount, gathered.dataInternal(), gathered.sizeInternal() );
            }
        }

        /** @brief 반복자 구간을 끝에 붙입니다. 순방향 반복자면 길이를 먼저 세어 한 번만 키운다. */
        template <typename InputIt>
        void appendRange( InputIt first, InputIt last )
        {
            if constexpr ( std::is_same_v<InputIt, CharT*> || std::is_same_v<InputIt, const CharT*> )
            {
                replaceGap( sizeInternal(), 0, first, static_cast<size_type>( last - first ) );
            }
            else
            {
                if constexpr ( std::is_convertible_v<typename std::iterator_traits<InputIt>::iterator_category, std::forward_iterator_tag> )
                {
                    const size_type required = sizeInternal() + static_cast<size_type>( std::distance( first, last ) );
                    if ( required > _storage.capacity() )
                        _storage.reserve( _storage.computeGrowth( required ) );
                }
                for ( ; first != last; ++first )
                {
                    push_back( static_cast<CharT>( *first ) );
                }
            }
        }

    private:
        internal::StringStorage<CharT, Traits, Allocator> _storage; ///< 글자(`StringStorage` 세 칸 배치)
        SW_RACE_CTX_MEMBER
    };

    /** @brief 저장 형식이 바이트로 옮겨도 되면 문자열도 그렇다(나머지 칸은 검사 구성의 레이스 컨텍스트뿐이다). */
    template <typename CharT, typename Traits, typename Allocator>
    struct is_bitwise_relocatable<basic_string<CharT, Traits, Allocator>> : std::bool_constant<internal::StringStorage<CharT, Traits, Allocator>::kBitwiseRelocatable>
    {
    };

    // C 문자열이 왼쪽인 비교. 뷰와의 비교는 std 의 `basic_string_view` 비교가 암시적 뷰 변환으로 받는다.
    template <typename CharT, typename Traits, typename Allocator>
    bool operator==( const CharT* pLhs, const basic_string<CharT, Traits, Allocator>& rhs ) noexcept
    {
        return rhs == pLhs;
    }
    template <typename CharT, typename Traits, typename Allocator>
    bool operator!=( const CharT* pLhs, const basic_string<CharT, Traits, Allocator>& rhs ) noexcept
    {
        return rhs != pLhs;
    }
    template <typename CharT, typename Traits, typename Allocator>
    bool operator<( const CharT* pLhs, const basic_string<CharT, Traits, Allocator>& rhs ) noexcept
    {
        return rhs > pLhs;
    }
    template <typename CharT, typename Traits, typename Allocator>
    bool operator<=( const CharT* pLhs, const basic_string<CharT, Traits, Allocator>& rhs ) noexcept
    {
        return rhs >= pLhs;
    }
    template <typename CharT, typename Traits, typename Allocator>
    bool operator>( const CharT* pLhs, const basic_string<CharT, Traits, Allocator>& rhs ) noexcept
    {
        return rhs < pLhs;
    }
    template <typename CharT, typename Traits, typename Allocator>
    bool operator>=( const CharT* pLhs, const basic_string<CharT, Traits, Allocator>& rhs ) noexcept
    {
        return rhs <= pLhs;
    }

    // 이어 붙이기(`+`)는 두지 않는다 — 식마다 임시 문자열을 할당했다 버린다(사용자 지적 2026-11-20). 한 번 쓰는 글은 `formatstring( fixed_string&, … )`, 남기는 글은
    // `StringBuilder::appendFormat` 으로 스택에서 짓고 한 번만 할당한다(docs/agents/CppStyle.md Strings). `+=` 로 한 조각씩 덧붙이는 것은 임시를 만들지 않아 남긴다.
#endif

    using string  = basic_string<utf8>;
    using wstring = basic_string<utf16>;
#if defined( __cpp_char8_t )
    using u8string = basic_string<char8_t>;
#endif
    using u16string = basic_string<char16_t>;
    using u32string = basic_string<char32_t>;

    /**
     * @struct RuntimeStringHash
     * @brief 프로세스 안에서만 쓰는 바이트 해시입니다. 해시 컨테이너의 `std::hash<sw::string>` · `std::hash<sw::wstring>` · `std::hash<fixed_string>` 이 씁니다.
     * @details 파일이나 네트워크에 남기지 마십시오. 이 구현이 바뀌면 값도 달라집니다. 밖에 남는 해시(쿠킹 산출물 · intern
     *          이름)의 기준은 `Hash::compute`(FNV-1a)이고, 그쪽은 바꾸지 않습니다.
     *          `std::hash<std::string_view>` 로 넘기지 않습니다. MSVC STL 의 그 구현은 바이트마다 앞 결과를 기다리는 곱셈이
     *          하나씩 있는 FNV-1a 라서, 35자짜리 경로 키 하나에 곱셈 35번이 줄지어 이어집니다.
     *          여기서는 8바이트씩 읽어 섞으므로 기다리는 곱셈이 8분의 1 입니다. 마지막에 splitmix64 의 마무리 단계로 비트를 고르게
     *          흩어서, 버킷 번호를 어느 비트에서 뽑아도 됩니다. 길이를 씨앗에 넣어, 끝의 0 바이트만 다른 두 키도 구별됩니다.
     *          시작 값에 프로세스마다 운영체제 난수로 뽑은 씨앗(`getProcessSeed`)을 섞는다. 씨앗이 없으면 블록마다 되돌릴 수 있는 섞기라 클라이언트가 정하는
     *          키(로그인 이름 · 채팅 채널)를 한 버킷 사슬에 모을 수 있다(HashDoS, 언리얼 · Rust `HashMap` 의 무작위 씨앗과 같은 자리).
     */
    struct SW_API RuntimeStringHash
    {
        /** @brief @p pData 의 @p byteCount 바이트를 해시합니다. */
        static uint64 compute( const void* pData, size_t byteCount ) noexcept
        {
            const uint8* pByte = static_cast<const uint8*>( pData );
            uint64       hash  = getProcessSeed() ^ RandomMix::kGoldenRatio64 ^ ( static_cast<uint64>( byteCount ) * RandomMix::kFieldMultiplier64 );
            while ( byteCount >= 8 )
            {
                uint64 word = 0;
                // 정렬되지 않은 8바이트 읽기. 크기가 상수라 load 한 번으로 접힌다.
                Memory::copy( &word, pByte, 8 );
                hash = absorbWord( hash, word );
                pByte += 8;
                byteCount -= 8;
            }
            if ( byteCount > 0 )
            {
                uint64 word = 0;
                for ( size_t byteIndex = 0; byteIndex < byteCount; ++byteIndex )
                {
                    word |= static_cast<uint64>( pByte[byteIndex] ) << ( byteIndex * 8 );
                }
                hash = absorbWord( hash, word );
            }
            return RandomMix::mix64( hash );
        }

        /**
         * @brief 이 프로세스의 해시 씨앗입니다. 처음 부를 때 운영체제 난수로 한 번 뽑는다(`SecureRandom`, 난수가 없으면 멈춘다).
         * @details 함수 지역 정적 값이라 정적 초기화 중의 등록 표가 먼저 불러도 같은 값을 받는다. 줄 밖(string.cpp)에 두어 모듈 DLL 마다 사본이 생기지 않는다.
         */
        static uint64 getProcessSeed() noexcept;

    private:
        /** @brief 8 바이트 낱말 하나를 해시에 섞습니다(곱 · 회전 · 곱). 꽉 찬 낱말과 꼬리 낱말이 같은 걸음을 쓴다. */
        static uint64 absorbWord( const uint64 hash, const uint64 word ) noexcept
        {
            const uint64 mixed = hash ^ ( word * RandomMix::kSplitMixMultiplier0 );
            return ( ( mixed << 27 ) | ( mixed >> 37 ) ) * RandomMix::kSplitMixMultiplier1;
        }
    };

    /**
     * @brief sw::string 을 해시 컨테이너 키로 쓸 때의 기본 해시(`sw::RuntimeStringHash`)입니다. 세 오버로드가 같은 바이트에 같은 값을 내므로 이종 조회가 됩니다.
     * @details 원본은 `std::hash` 특수화가 아니라 이 `DefaultHash` 특수화입니다. 표준 해시에는 `string_view` 오버로드가 없어 이종 조회가 안 되므로 여기 둡니다.
     */
    template <>
    struct DefaultHash<string>
    {
        using is_transparent = void;
        /** @brief 내용 바이트를 해시합니다. */
        [[nodiscard]] size_t operator()( string_view s ) const noexcept { return static_cast<size_t>( RuntimeStringHash::compute( s.data(), s.size() ) ); }
        /** @brief 내용 바이트를 해시합니다. */
        [[nodiscard]] size_t operator()( const string& s ) const noexcept { return operator()( string_view{ s.data(), s.size() } ); }
        /** @brief 널 종료 문자열의 바이트를 해시합니다. */
        [[nodiscard]] size_t operator()( const utf8* pText ) const noexcept { return operator()( string_view{ pText } ); }
    };

    /**
     * @brief sw::wstring 을 해시 컨테이너 키로 쓸 때의 기본 해시입니다. 문자 바이트를 `sw::RuntimeStringHash` 로 해시합니다(`DefaultHash<string>` 과 같은 이유로 여기 둡니다).
     */
    template <>
    struct DefaultHash<wstring>
    {
        using is_transparent = void;
        /** @brief 내용 바이트를 해시합니다. */
        [[nodiscard]] size_t operator()( wstring_view s ) const noexcept
        {
            return static_cast<size_t>( RuntimeStringHash::compute( s.data(), s.size() * sizeof( utf16 ) ) );
        }
        /** @brief 내용 바이트를 해시합니다. */
        [[nodiscard]] size_t operator()( const wstring& s ) const noexcept { return operator()( wstring_view{ s.data(), s.size() } ); }
        /** @brief 널 종료 문자열의 바이트를 해시합니다. */
        [[nodiscard]] size_t operator()( const utf16* pText ) const noexcept { return operator()( wstring_view{ pText } ); }
    };
} // namespace sw

// `std::hash` 로 직접 부르는 쪽(std 컨테이너 등)도 같은 값을 받게 합니다. std 구성의 `sw::string` 은 `std::string` 이라 표준의 것을 쓴다(값은 프로세스 안에서만 쓴다).
#if !defined( SW_ENABLE_STL_CONTAINER )
namespace std
{
    /** @brief sw::string 의 `std::hash` 입니다. 본문은 `sw::DefaultHash<sw::string>` 입니다. */
    template <>
    struct hash<sw::string> : sw::DefaultHash<sw::string>
    {
    };

    /** @brief sw::wstring 의 `std::hash` 입니다. 본문은 `sw::DefaultHash<sw::wstring>` 입니다. */
    template <>
    struct hash<sw::wstring> : sw::DefaultHash<sw::wstring>
    {
    };
} // namespace std
#endif
