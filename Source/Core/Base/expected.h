/**
 * @file expected.h
 * @brief 값 또는 실패 이유를 돌려주는 한 벌의 결과 형식 `sw::expected<T, E>` 와 "없음이 정상" 인 조회 별칭 `sw::optional<T>` 입니다.
 * @details C++17 이라 `std::expected`(C++23)를 못 쓴다 — 인터페이스(has_value · operator bool · value · error · value_or · operator* ·
 *          operator-> · and_then · transform · or_else · `unexpected<E>`)는 그것과 같게 두었다. "없음" 도 실패 이유가 하나뿐인 경우라
 *          `optional<T>` 는 `expected<T, Absent>` 의 별칭이다(사용자 결정 2026-11-08 — 언리얼은 `TValueOrError` · `TOptional` 두 벌, 여기는 한 벌).
 *          자리는 Base(층 0 — 언리얼 Core/Templates): 형식 · 매크로만 쓰고 모든 층이 반환 형식으로 쓴다.
 *
 *          std 와 다른 점(모두 의도):
 *          - `expected<T, E>` 는 기본 생성자가 없다(언리얼 `TValueOrError` 와 같다 — "아직 아무것도 아닌 결과" 를 만들지 못하게). `optional<T>` 만
 *            기본 생성이 "없음" 이다(`TOptional` · `std::optional` 과 같다).
 *          - 예외를 쓰지 않는다: 틀린 쪽의 `value()` · `error()` 는 `bad_expected_access` 대신 프로세스를 멈춘다(`SW_LOW_LEVEL_FATAL`).
 *            `operator*` · `operator->` 는 Debug 단언만 한다(std 도 미정의 동작).
 *          - 형식 자체가 `[[nodiscard]]` 다 — 결과를 버리는 호출은 컴파일 경고(오류)다. 정말 버릴 때만 `(void)` 로 적는다.
 * @note 규칙(언제 expected · 언제 optional · outError 출력 인자 금지)은 `docs/agents/CppStyle.md "Errors"` 다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include <cstdlib>
#include <cstring>
#include <functional>
#include <limits>
#include <new>
#include <type_traits>
#include <utility>

namespace sw
{
    // ------------------------------------------------------------------------------
    // 1) 없음 · 실패 꼬리표
    // ------------------------------------------------------------------------------

    /** @brief "찾지 못했다 · 아직 없다" 처럼 이유가 하나뿐인 실패입니다. `optional<T>` 의 오류 형식입니다. */
    struct Absent
    {
        constexpr bool operator==( const Absent& ) const noexcept { return true; }
        constexpr bool operator!=( const Absent& ) const noexcept { return false; }
    };

    /** @brief `optional<T>` 를 "없음" 으로 만드는 꼬리표 형식입니다(`std::nullopt_t` 대응). */
    struct nullopt_t
    {
        explicit constexpr nullopt_t( int32 ) noexcept {}
    };
    /** @brief `return nullopt;` 로 "없음" 을 돌려줍니다. */
    inline constexpr nullopt_t nullopt{ 0 };

    /**
     * @class unexpected
     * @brief `expected` 를 실패 쪽으로 만드는 감싸개입니다(`std::unexpected` 대응). `return unexpected( Error{ … } );`
     */
    template <typename E>
    class unexpected
    {
        static_assert( std::is_object_v<E> && std::is_array_v<E> == false && std::is_const_v<E> == false, "unexpected<E> needs a plain object type" );

    public:
        template <typename G = E, std::enable_if_t<std::is_constructible_v<E, G&&> && std::is_same_v<std::decay_t<G>, unexpected> == false, int32> = 0>
        constexpr explicit unexpected( G&& error )
            : _error( std::forward<G>( error ) )
        {
        }

        constexpr const E& error() const& noexcept { return _error; }
        constexpr E&       error() & noexcept { return _error; }
        constexpr E&&      error() && noexcept { return std::move( _error ); }

    private:
        E _error;
    };

    template <typename E>
    unexpected( E ) -> unexpected<E>;

    // ------------------------------------------------------------------------------
    // 2) Error — 기본 오류 형식(종류 + 리터럴 문장 + 할당 없는 짧은 대상)
    // ------------------------------------------------------------------------------

    /**
     * @class Error
     * @brief `expected<T>` 의 기본 오류입니다. 힙을 쓰지 않습니다.
     * @details - 문장(`message`)은 문자열 리터럴 포인터다 — 로그 id 처럼 고정된 영어 한 마디("not a boolean").
     *          - 대상(`detail`)은 무엇이 틀렸는지(키 · 값 · 이름)를 안에 복사해 둔다. `kDetailCapacity` 를 넘으면 자른다 —
     *            입력의 수명과 상관없이 오류만 들고 다녀도 되게(string_view 로 입력을 가리키면 입력이 먼저 사라질 수 있다).
     *          - 길이가 정해지지 않은 자료(목록 · 여러 줄 보고)를 그대로 넘겨야 하면 이 형식 대신 그 도메인의 오류 형식을 `E` 로 쓴다.
     *          언리얼은 오류 쪽에 `FText` · `FString` 을 담는다(할당). 여기는 실패 경로도 할당 없이 두고, 글로 만드는 일은 로그 자리에서 한다.
     */
    class Error
    {
    public:
        /** @brief 실패의 종류입니다. 부르는 쪽이 갈래를 나눌 때 문장 대신 이것을 봅니다. */
        enum class Type : uint8
        {
            InvalidArgument, ///< 입력이 형식 · 범위에 맞지 않는다
            NotFound,        ///< 가리킨 대상(이름 · 파일 · 키)이 없다
            AlreadyExists,   ///< 같은 이름 · 키가 이미 있다
            Cycle,           ///< 의존이 순환한다
            Unsupported,     ///< 이 구성 · 형식에서 하지 않는 일이다
            ExternalFailure, ///< 바깥 라이브러리 · OS 호출이 실패했다(대상에 그 쪽 오류 글)
            AccessDenied,    ///< 정책 · 잠금이 그 일을 허락하지 않았다(쓰기 정책 · 체크아웃하지 않은 파일 — Win32 `ERROR_ACCESS_DENIED` · POSIX `EACCES` 자리)
            Conflict,        ///< 다른 쪽이 같은 대상을 함께 쥐거나 막 바꿔 이번 변경이 졌다. 다시 보면 풀릴 수 있다(Win32 `ERROR_SHARING_VIOLATION` · HTTP 409 자리)
        };

        /** @brief 대상(detail)에 담는 최대 바이트 수입니다. 넘치면 자릅니다. 파일 경로(Windows 260 자) 하나와 바깥 라이브러리의 까닭 한 줄이 함께 들어가는 크기다 — 159 일 때 긴 경로의 끝(파일 이름)이 잘렸다. */
        static constexpr size_t kDetailCapacity = 383;

        /**
         * @param type 실패의 종류
         * @param pMessage 고정 문장(문자열 리터럴 — 정적 수명이어야 한다)
         * @param detail 무엇이 틀렸는지(복사한다)
         */
        Error( Type type, const utf8* pMessage, string_view detail = {} ) noexcept
            : _pMessage{ pMessage }
            , _type{ type }
            , _detailSize{ 0 }
            , _arrDetail{}
        {
            SW_ASSERT( pMessage != nullptr );
            appendDetail( detail );
        }

        /**
         * @brief 안쪽 오류 @p cause 를 대상으로 싣는 바깥 오류입니다. 대상은 `안쪽 문장: 안쪽 대상`(로그 `%#` 의 Error 꼴과 같다, 대상이 비면 문장만)이고 넘치면 자릅니다.
         * @details 부르는 쪽이 `Error{ …, cause.message() }.appendDetail( cause.detail() )` 로 이으면 사이 글 없이 붙고, 한쪽만 넘기면 나머지를 잃는다.
         */
        Error( Type type, const utf8* pMessage, const Error& cause ) noexcept
            : Error{ type, pMessage, cause.message() }
        {
            if ( cause.detail().empty() == false )
                appendDetail( ": " ).appendDetail( cause.detail() );
        }

        /** @brief 대상 뒤에 @p text 를 덧붙입니다. 용량을 넘는 부분은 버립니다. */
        Error& appendDetail( string_view text ) noexcept
        {
            const size_t room  = kDetailCapacity - _detailSize;
            const size_t count = text.size() < room ? text.size() : room;
            if ( count > 0 )
                std::memcpy( _arrDetail + _detailSize, text.data(), count );
            _detailSize = static_cast<uint16>( _detailSize + count );
            return *this;
        }

        /**
         * @brief 대상 앞에 @p text 를 붙입니다(바깥 함수가 어느 원소 · 파일인지를 더할 때 — 문장은 안쪽 리터럴 그대로). 용량을 넘으면 뒤쪽(원래 대상의 끝)을 버립니다.
         * @details 언리얼은 바깥에서 `FText::Format` 으로 새 글을 짓는다(할당). 여기는 같은 고정 칸 안에서 옮긴다.
         */
        Error& prependDetail( string_view text ) noexcept
        {
            const size_t count = text.size() < kDetailCapacity ? text.size() : kDetailCapacity;
            const size_t kept  = _detailSize + count <= kDetailCapacity ? _detailSize : kDetailCapacity - count;
            if ( kept > 0 )
                std::memmove( _arrDetail + count, _arrDetail, kept );
            if ( count > 0 )
                std::memcpy( _arrDetail, text.data(), count );
            _detailSize = static_cast<uint16>( count + kept );
            return *this;
        }

        [[nodiscard]] Type        type() const noexcept { return _type; }
        [[nodiscard]] string_view message() const noexcept { return _pMessage; }
        /** @brief 문장을 널로 끝나는 글로 줍니다. 문장을 새 `Error` 로 옮기거나 C 문자열을 받는 함수에 넘길 때 쓴다(`message().data()` 는 널 끝을 형식이 보장하지 않는다). */
        [[nodiscard]] const utf8* messageText() const noexcept { return _pMessage; }
        [[nodiscard]] string_view detail() const noexcept { return string_view{ _arrDetail, _detailSize }; }

    private:
        static_assert( kDetailCapacity <= std::numeric_limits<uint16>::max(), "the detail size is stored in a uint16" );

        const utf8* _pMessage;                       ///< 고정 문장(리터럴)
        Type        _type;                           ///< 실패의 종류
        uint16      _detailSize;                     ///< `_arrDetail` 에 쓴 바이트 수
        utf8        _arrDetail[kDetailCapacity + 1]; ///< 대상 사본(널 종료하지 않는다 — `detail()` 로 읽는다)
    };

    // ------------------------------------------------------------------------------
    // 3) expected<T, E>
    // ------------------------------------------------------------------------------

    template <typename T, typename E = Error>
    class expected;

    /** @brief "없음이 정상" 인 조회의 결과입니다(`TOptional` · `std::optional` 대응). 이유가 둘 이상이면 `expected<T, E>` 를 쓴다. */
    template <typename T>
    using optional = expected<T, Absent>;

    namespace constant
    {
        template <typename T>
        struct InvalidIndexValue; // Core/Base/Constants.h
    } // namespace constant

    namespace internal
    {
        /** @brief 무효 인덱스 표지(`constant::InvalidIndex::k*`)인지 봅니다 — `expected` 는 그것을 값으로 받지 않는다(없음은 `nullopt` · `unexpected`). */
        template <typename T>
        struct InvalidIndexTraits : std::false_type
        {
        };
        template <typename T>
        struct InvalidIndexTraits<constant::InvalidIndexValue<T>> : std::true_type
        {
        };

        template <typename T>
        struct ExpectedTraits : std::false_type
        {
        };
        template <typename T, typename E>
        struct ExpectedTraits<expected<T, E>> : std::true_type
        {
        };

        template <typename T>
        struct UnexpectedTraits : std::false_type
        {
        };
        template <typename E>
        struct UnexpectedTraits<unexpected<E>> : std::true_type
        {
        };

        /** @brief `expected` 이 틀린 쪽을 읽었을 때의 멈춤입니다. */
        struct ExpectedUtil
        {
            /** @brief 틀린 쪽을 읽었을 때 멈춥니다(std 는 `bad_expected_access` 를 던진다 — 엔진은 예외를 쓰지 않는다). */
            [[noreturn]] static void failAccess( const utf8* pWhat )
            {
                SW_LOW_LEVEL_FATAL( "sw::expected: %s", pWhat );
            }
        };

        /**
         * @class ExpectedStorage
         * @brief `expected<T, E>` 의 저장소와 복사 · 이동 · 대입 · 소멸입니다. `T` · `E` 가 모두 자명 복사면 아래 특수화가 골라져 특수 멤버가 자명하다.
         * @details C++17 은 특수 멤버를 조건에 따라 자명하게 둘 수 없어(C++20 `requires`) 기반 형식을 갈라 고른다 — `std::optional` 구현(libstdc++ `_Optional_payload` ·
         *          MSVC `_Optional_destruct_base`)과 같은 꼴이고 `std::expected` 도 같은 조건에서 자명 복사다. 손으로 쓴 복사 생성자가 있으면 `optional<uint32>` 도
         *          자명 복사가 아니라 레지스터로 넘기지 못하고 `vector` 가 원소를 하나씩 옮긴다.
         */
        template <typename T, typename E, bool kBitwiseCopyable = std::is_trivially_copyable_v<T> && std::is_trivially_copyable_v<E>>
        class ExpectedStorage
        {
        protected:
            explicit ExpectedStorage( uint8 bHasValue ) noexcept
                : _bHasValue{ bHasValue }
            {
            }

            ExpectedStorage( const ExpectedStorage& other )
                : _bHasValue{ other._bHasValue }
            {
                if ( _bHasValue )
                    ::new ( static_cast<void*>( &_storage._value ) ) T( other._storage._value );
                else
                    ::new ( static_cast<void*>( &_storage._error ) ) E( other._storage._error );
            }

            ExpectedStorage( ExpectedStorage&& other ) noexcept( std::is_nothrow_move_constructible_v<T> && std::is_nothrow_move_constructible_v<E> )
                : _bHasValue{ other._bHasValue }
            {
                if ( _bHasValue )
                    ::new ( static_cast<void*>( &_storage._value ) ) T( std::move( other._storage._value ) );
                else
                    ::new ( static_cast<void*>( &_storage._error ) ) E( std::move( other._storage._error ) );
            }

            ~ExpectedStorage() { destroy(); }

            ExpectedStorage& operator=( const ExpectedStorage& other )
            {
                if ( this == &other )
                    return *this;
                if ( _bHasValue && other._bHasValue )
                {
                    _storage._value = other._storage._value;
                }
                else if ( _bHasValue == false && other._bHasValue == false )
                {
                    _storage._error = other._storage._error;
                }
                else
                {
                    destroy();
                    constructFrom( other );
                }
                return *this;
            }

            ExpectedStorage& operator=( ExpectedStorage&& other ) noexcept( std::is_nothrow_move_constructible_v<T> && std::is_nothrow_move_constructible_v<E> &&
                                                                            std::is_nothrow_move_assignable_v<T> && std::is_nothrow_move_assignable_v<E> )
            {
                if ( this == &other )
                    return *this;
                if ( _bHasValue && other._bHasValue )
                {
                    _storage._value = std::move( other._storage._value );
                }
                else if ( _bHasValue == false && other._bHasValue == false )
                {
                    _storage._error = std::move( other._storage._error );
                }
                else
                {
                    destroy();
                    constructFrom( std::move( other ) );
                }
                return *this;
            }

            void destroy() noexcept
            {
                if ( _bHasValue )
                    _storage._value.~T();
                else
                    _storage._error.~E();
            }

        private:
            template <typename Other>
            void constructFrom( Other&& other )
            {
                _bHasValue = other._bHasValue;
                if ( _bHasValue )
                    ::new ( static_cast<void*>( &_storage._value ) ) T( std::forward<Other>( other )._storage._value );
                else
                    ::new ( static_cast<void*>( &_storage._error ) ) E( std::forward<Other>( other )._storage._error );
            }

        protected:
            union Storage
            {
            public:
                T _value;
                E _error;

            public:
                Storage() noexcept {}
                ~Storage() {}
            };

            Storage _storage;       ///< 값 또는 오류(`_bHasValue` 가 고른다)
            uint8   _bHasValue : 1; ///< `_storage` 가 값이면 true
        };

        /** @brief `T` · `E` 가 모두 자명 복사인 저장소입니다. 복사 · 이동 · 대입 · 소멸을 선언하지 않아 모두 자명하다(바이트 복사). */
        template <typename T, typename E>
        class ExpectedStorage<T, E, true>
        {
        protected:
            explicit ExpectedStorage( uint8 bHasValue ) noexcept
                : _bHasValue{ bHasValue }
            {
            }

            /** @brief 자명 복사 형식은 소멸자도 자명하다(할 일이 없다). */
            void destroy() noexcept {}

        protected:
            union Storage
            {
            public:
                T _value;
                E _error;

            public:
                Storage() noexcept {}
            };

            Storage _storage;       ///< 값 또는 오류(`_bHasValue` 가 고른다)
            uint8   _bHasValue : 1; ///< `_storage` 가 값이면 true
        };

    } // namespace internal

    /**
     * @class expected
     * @brief 값 `T` 또는 실패 이유 `E` 중 하나를 듭니다(`std::expected` · 언리얼 `TValueOrError` 대응).
     * @tparam T 값 형식(참조 · 배열 불가). 값이 없는 성공은 `expected<void, E>`
     * @tparam E 실패 형식. 기본은 `Error`, "없음" 하나뿐이면 `Absent`(`optional<T>`)
     */
    template <typename T, typename E>
    class [[nodiscard]] expected : private internal::ExpectedStorage<T, E>
    {
        static_assert( std::is_object_v<T> && std::is_array_v<T> == false && internal::UnexpectedTraits<std::remove_cv_t<T>>::value == false &&
                           std::is_same_v<std::remove_cv_t<T>, nullopt_t> == false,
                       "expected<T, E>: T must be a plain object type" );
        static_assert( std::is_object_v<E> && std::is_array_v<E> == false && std::is_const_v<E> == false, "expected<T, E>: E must be a plain object type" );

        // 저장소 · 복사 · 이동 · 대입 · 소멸은 기반이 맡는다(`T` · `E` 가 자명 복사면 자명). 여기서 특수 멤버를 정의하면 자명 복사가 깨진다.
        using Base = internal::ExpectedStorage<T, E>;
        using Base::_bHasValue;
        using Base::_storage;
        using Base::destroy;

        template <typename U>
        static constexpr bool kIsValueArgument = std::is_constructible_v<T, U&&> && std::is_same_v<std::decay_t<U>, expected> == false &&
                                                 internal::UnexpectedTraits<std::decay_t<U>>::value == false && std::is_same_v<std::decay_t<U>, std::in_place_t> == false &&
                                                 std::is_same_v<std::decay_t<U>, nullopt_t> == false && internal::InvalidIndexTraits<std::decay_t<U>>::value == false;

    public:
        using value_type      = T;
        using error_type      = E;
        using unexpected_type = unexpected<E>;
        template <typename U>
        using rebind = expected<U, E>;

        /** @brief `optional<T>` 만: "없음" 으로 만듭니다. `expected<T, E>` 는 기본 생성자가 없다(파일 머리 참고). */
        template <typename G = E, std::enable_if_t<std::is_same_v<G, Absent>, int32> = 0>
        expected() noexcept
            : Base{ SW_FALSE }
        {
            ::new ( static_cast<void*>( &_storage._error ) ) E{};
        }

        /** @brief `optional<T>` 만: `return nullopt;` */
        template <typename G = E, std::enable_if_t<std::is_same_v<G, Absent>, int32> = 0>
        expected( nullopt_t ) noexcept // NOLINT(misc-explicit-constructor): `return nullopt;` 자리
            : expected()
        {
        }

        /** @brief 값으로 만듭니다. `return value;` 가 되도록 암시 변환이다. */
        template <typename U = T, std::enable_if_t<kIsValueArgument<U> && std::is_convertible_v<U&&, T>, int32> = 0>
        expected( U&& value ) // NOLINT(misc-explicit-constructor): `return value;` 자리(위 주석)
            : Base{ SW_TRUE }
        {
            ::new ( static_cast<void*>( &_storage._value ) ) T( std::forward<U>( value ) );
        }

        /** @brief 암시 변환이 안 되는 값은 명시적으로 만듭니다. */
        template <typename U = T, std::enable_if_t<kIsValueArgument<U> && std::is_convertible_v<U&&, T> == false, int32> = 0>
        explicit expected( U&& value )
            : Base{ SW_TRUE }
        {
            ::new ( static_cast<void*>( &_storage._value ) ) T( std::forward<U>( value ) );
        }

        /**
         * @brief 인자로 값을 그 자리에 만듭니다(`std::optional` · `std::expected` 의 같은 생성자).
         * @details 채워 돌려줄 값은 이것으로 만들고 `return 이름;` 으로 낸다. `T` 지역을 만들어 `return` 하면 감싸는 이동이 한 번 든다(형식이 달라 NRVO 가 되지 않는다).
         */
        template <typename... Args>
        explicit expected( std::in_place_t, Args&&... args )
            : Base{ SW_TRUE }
        {
            if constexpr ( std::is_constructible_v<T, Args&&...> )
                ::new ( static_cast<void*>( &_storage._value ) ) T( std::forward<Args>( args )... );
            else
                ::new ( static_cast<void*>( &_storage._value ) ) T{ std::forward<Args>( args )... }; // 집합체는 C++17 에서 중괄호로만 만든다
        }

        /** @brief 무효 인덱스 표지를 값으로 넣지 못한다 — "없음" 은 `nullopt`(optional) · `unexpected`(expected) 다. -1 이 값으로 들어가 `_list[-1]` 로 죽던 결함을 컴파일에서 막는다. */
        template <typename U>
        expected( const constant::InvalidIndexValue<U>& ) = delete;

        template <typename G, std::enable_if_t<std::is_constructible_v<E, const G&>, int32> = 0>
        expected( const unexpected<G>& failure ) // NOLINT(misc-explicit-constructor): `return unexpected( … );` 자리(std::expected)
            : Base{ SW_FALSE }
        {
            ::new ( static_cast<void*>( &_storage._error ) ) E( failure.error() );
        }

        template <typename G, std::enable_if_t<std::is_constructible_v<E, G&&>, int32> = 0>
        expected( unexpected<G>&& failure ) // NOLINT(misc-explicit-constructor): `return unexpected( … );` 자리(std::expected)
            : Base{ SW_FALSE }
        {
            ::new ( static_cast<void*>( &_storage._error ) ) E( std::move( failure ).error() );
        }

        expected( const expected& )            = default;
        expected( expected&& )                 = default;
        ~expected()                            = default;
        expected& operator=( const expected& ) = default;
        expected& operator=( expected&& )      = default;

        template <typename U = T, std::enable_if_t<kIsValueArgument<U> && std::is_assignable_v<T&, U&&>, int32> = 0>
        expected& operator=( U&& value )
        {
            if ( _bHasValue )
                _storage._value = std::forward<U>( value );
            else
                emplace( std::forward<U>( value ) );
            return *this;
        }

        template <typename U>
        expected& operator=( const constant::InvalidIndexValue<U>& ) = delete;

        template <typename G, std::enable_if_t<std::is_constructible_v<E, G&&>, int32> = 0>
        expected& operator=( unexpected<G>&& failure )
        {
            destroy();
            ::new ( static_cast<void*>( &_storage._error ) ) E( std::move( failure ).error() );
            _bHasValue = SW_FALSE;
            return *this;
        }

        /** @brief `optional<T>` 만: 비웁니다(`x = nullopt;`). */
        template <typename G = E, std::enable_if_t<std::is_same_v<G, Absent>, int32> = 0>
        expected& operator=( nullopt_t ) noexcept
        {
            reset();
            return *this;
        }

        /** @brief `optional<T>` 만: 비웁니다(`TOptional::Reset` · `std::optional::reset`). */
        template <typename G = E, std::enable_if_t<std::is_same_v<G, Absent>, int32> = 0>
        void reset() noexcept
        {
            destroy();
            ::new ( static_cast<void*>( &_storage._error ) ) E{};
            _bHasValue = SW_FALSE;
        }

        /** @brief 있던 것을 지우고 그 자리에 값을 만듭니다. */
        template <typename... Args>
        T& emplace( Args&&... args )
        {
            static_assert( ( internal::InvalidIndexTraits<std::decay_t<Args>>::value || ... ) == false, "expected::emplace: an InvalidIndex marker is not a value - use reset() / nullopt" );
            destroy();
            ::new ( static_cast<void*>( &_storage._value ) ) T( std::forward<Args>( args )... );
            _bHasValue = SW_TRUE;
            return _storage._value;
        }

        // --- 관찰 ---

        [[nodiscard]] bool has_value() const noexcept { return _bHasValue; }
        explicit           operator bool() const noexcept { return _bHasValue; }

        [[nodiscard]] const T* operator->() const noexcept
        {
            SW_ASSERT( _bHasValue );
            return &_storage._value;
        }
        [[nodiscard]] T* operator->() noexcept
        {
            SW_ASSERT( _bHasValue );
            return &_storage._value;
        }
        [[nodiscard]] const T& operator*() const& noexcept
        {
            SW_ASSERT( _bHasValue );
            return _storage._value;
        }
        [[nodiscard]] T& operator*() & noexcept
        {
            SW_ASSERT( _bHasValue );
            return _storage._value;
        }
        [[nodiscard]] T&& operator*() && noexcept
        {
            SW_ASSERT( _bHasValue );
            return std::move( _storage._value );
        }
        /** @brief 값이 있으면 그 주소이고 없으면 nullptr 입니다. 포인터로 받는 인자 · `findX()` 접근자에 `has_value() ? &*x : nullptr` 를 적지 않으려고 둡니다(`std::optional` 에는 없다). */
        [[nodiscard]] const T* findValue() const noexcept { return _bHasValue ? &_storage._value : nullptr; }
        [[nodiscard]] T*       findValue() noexcept { return _bHasValue ? &_storage._value : nullptr; }

        [[nodiscard]] const T& value() const&
        {
            requireValue();
            return _storage._value;
        }
        [[nodiscard]] T& value() &
        {
            requireValue();
            return _storage._value;
        }
        [[nodiscard]] T&& value() &&
        {
            requireValue();
            return std::move( _storage._value );
        }

        /**
         * @brief 값이 있어야 하는 호출입니다. 없으면 부른 쪽이 호출 순서를 깬 것이라 모든 구성에서 `internal::LowLevelReportUtil::reportContractViolation` 으로 멈춥니다.
         * @param pSubject 보고 글에 들어가는 어느 호출이었는지의 글(대개 `SW_FUNCTION_SIGNATURE`). 인자 없는 `value()` 는 호출한 곳을 알리지 못한다.
         * @details 열린 판 · 만든 상태처럼 "열기 전에 부르면 결함" 인 `optional` 의 `requireX()` 접근자가 쓴다. 테스트 단언 가로채기 아래서는 멈추지 않고 세므로 반환 뒤의 값은 읽지 않는다.
         */
        [[nodiscard]] const T& value( const utf8* pSubject ) const&
        {
            reportMissingValue( pSubject );
            return _storage._value;
        }
        [[nodiscard]] T& value( const utf8* pSubject ) &
        {
            reportMissingValue( pSubject );
            return _storage._value;
        }
        [[nodiscard]] T&& value( const utf8* pSubject ) &&
        {
            reportMissingValue( pSubject );
            return std::move( _storage._value );
        }

        [[nodiscard]] const E& error() const&
        {
            requireError();
            return _storage._error;
        }
        [[nodiscard]] E& error() &
        {
            requireError();
            return _storage._error;
        }
        [[nodiscard]] E&& error() &&
        {
            requireError();
            return std::move( _storage._error );
        }

        /** @brief 값이 있으면 값, 없으면 @p fallback 입니다. 필수 값의 폴백으로 쓰지 않는다 — "없음이 정상" 인 조회에서 기본을 고를 때만. */
        template <typename U>
        [[nodiscard]] T value_or( U&& fallback ) const&
        {
            return _bHasValue ? _storage._value : static_cast<T>( std::forward<U>( fallback ) );
        }
        template <typename U>
        [[nodiscard]] T value_or( U&& fallback ) &&
        {
            return _bHasValue ? std::move( _storage._value ) : static_cast<T>( std::forward<U>( fallback ) );
        }

        // --- 잇기(C++23 단항 연산) ---

        /** @brief 값이 있으면 `f( value )`(같은 `E` 의 `expected` 를 돌려줘야 한다), 없으면 오류를 그대로 넘깁니다. */
        template <typename F>
        auto and_then( F&& f ) &
        {
            return chainValue( *this, std::forward<F>( f ) );
        }
        template <typename F>
        auto and_then( F&& f ) const&
        {
            return chainValue( *this, std::forward<F>( f ) );
        }
        template <typename F>
        auto and_then( F&& f ) &&
        {
            return chainValue( std::move( *this ), std::forward<F>( f ) );
        }

        /** @brief 값이 있으면 `f( value )` 를 값으로 담은 `expected<U, E>`, 없으면 오류를 그대로 넘깁니다. */
        template <typename F>
        auto transform( F&& f ) &
        {
            return transformImpl( *this, std::forward<F>( f ) );
        }
        template <typename F>
        auto transform( F&& f ) const&
        {
            return transformImpl( *this, std::forward<F>( f ) );
        }
        template <typename F>
        auto transform( F&& f ) &&
        {
            return transformImpl( std::move( *this ), std::forward<F>( f ) );
        }

        /**
         * @brief 값이 있으면 `std::invoke( f, object )` 를 값으로 담은 `expected<U, E>`, 없으면 오류를 그대로 넘깁니다(담은 값 자체는 쓰지 않는다).
         * @details 열린 판이 있을 때만 읽는 감시 값 `find…` 가 같은 컴포넌트의 getter 를 부르는 꼴이다: `_run.transformWith( *this, &Comp::getX )`.
         *          가드와 getter 식을 따로 적지 않고 결과 형식을 두 번 쓰지 않는다. 값의 멤버를 읽는 것은 `transform( &Value::getX )` 다.
         */
        template <typename TObject, typename F>
        auto transformWith( const TObject& object, F&& f ) const
        {
            return transformImpl( *this, [&]( const T& )
            { return std::invoke( std::forward<F>( f ), object ); } );
        }

        /** @brief 실패면 `f( error )`(같은 `T` 의 `expected` 를 돌려줘야 한다), 값이면 그대로 넘깁니다. */
        template <typename F>
        auto or_else( F&& f ) &
        {
            return recoverError( *this, std::forward<F>( f ) );
        }
        template <typename F>
        auto or_else( F&& f ) const&
        {
            return recoverError( *this, std::forward<F>( f ) );
        }
        template <typename F>
        auto or_else( F&& f ) &&
        {
            return recoverError( std::move( *this ), std::forward<F>( f ) );
        }

        // --- 비교 ---

        template <typename U, std::enable_if_t<internal::ExpectedTraits<std::decay_t<U>>::value == false && internal::UnexpectedTraits<std::decay_t<U>>::value == false &&
                                                   std::is_same_v<std::decay_t<U>, nullopt_t> == false && internal::InvalidIndexTraits<std::decay_t<U>>::value == false,
                                               int32> = 0>
        friend bool operator==( const expected& self, const U& value )
        {
            return self._bHasValue && static_cast<bool>( self._storage._value == value );
        }
        template <typename U, std::enable_if_t<internal::ExpectedTraits<std::decay_t<U>>::value == false && internal::UnexpectedTraits<std::decay_t<U>>::value == false &&
                                                   std::is_same_v<std::decay_t<U>, nullopt_t> == false && internal::InvalidIndexTraits<std::decay_t<U>>::value == false,
                                               int32> = 0>
        friend bool operator!=( const expected& self, const U& value )
        {
            return ( self == value ) == false;
        }
        friend bool operator==( const expected& self, const expected& other )
        {
            if ( self._bHasValue != other._bHasValue )
                return false;
            return self._bHasValue ? static_cast<bool>( self._storage._value == other._storage._value ) : static_cast<bool>( self._storage._error == other._storage._error );
        }
        friend bool operator!=( const expected& self, const expected& other ) { return ( self == other ) == false; }
        friend bool operator==( const expected& self, nullopt_t ) noexcept { return self._bHasValue == false; }
        friend bool operator!=( const expected& self, nullopt_t ) noexcept { return self._bHasValue; }

    private:
        template <typename Self, typename F>
        static auto chainValue( Self&& self, F&& f )
        {
            // NOLINTNEXTLINE(readability-redundant-parentheses): 오탐 — `decltype( ( 식 ) )` 의 괄호가 값 범주(참조)를 고른다. 빼면 칸의 선언 형식이 된다
            using Result = std::remove_cv_t<std::remove_reference_t<std::invoke_result_t<F, decltype( ( std::forward<Self>( self )._storage._value ) )>>>;
            static_assert( internal::ExpectedTraits<Result>::value, "and_then: the function must return an expected" );
            static_assert( std::is_same_v<typename Result::error_type, E>, "and_then: the function must return the same error type" );
            if ( self._bHasValue )
                return Result( std::invoke( std::forward<F>( f ), std::forward<Self>( self )._storage._value ) );
            return Result( unexpected<E>( std::forward<Self>( self )._storage._error ) );
        }

        template <typename Self, typename F>
        static auto transformImpl( Self&& self, F&& f )
        {
            // NOLINTNEXTLINE(readability-redundant-parentheses): 오탐 — 위 `chainValue` 와 같다
            using U      = std::remove_cv_t<std::remove_reference_t<std::invoke_result_t<F, decltype( ( std::forward<Self>( self )._storage._value ) )>>>;
            using Result = expected<U, E>;
            if ( self._bHasValue == false )
                return Result( unexpected<E>( std::forward<Self>( self )._storage._error ) );
            if constexpr ( std::is_void_v<U> )
            {
                std::invoke( std::forward<F>( f ), std::forward<Self>( self )._storage._value );
                return Result();
            }
            else
            {
                return Result( std::invoke( std::forward<F>( f ), std::forward<Self>( self )._storage._value ) );
            }
        }

        template <typename Self, typename F>
        static auto recoverError( Self&& self, F&& f )
        {
            using Result = std::remove_cv_t<std::remove_reference_t<std::invoke_result_t<F, decltype( ( std::forward<Self>( self )._storage._error ) )>>>;
            static_assert( internal::ExpectedTraits<Result>::value, "or_else: the function must return an expected" );
            static_assert( std::is_same_v<typename Result::value_type, T>, "or_else: the function must return the same value type" );
            if ( self._bHasValue )
                return Result( std::forward<Self>( self )._storage._value );
            return Result( std::invoke( std::forward<F>( f ), std::forward<Self>( self )._storage._error ) );
        }

        void requireValue() const
        {
            if ( _bHasValue == false )
                internal::ExpectedUtil::failAccess( "value() on a result that holds an error" );
        }

        void reportMissingValue( const utf8* pSubject ) const
        {
            if ( _bHasValue == false )
                internal::LowLevelReportUtil::reportContractViolation( pSubject );
        }

        void requireError() const
        {
            if ( _bHasValue )
                internal::ExpectedUtil::failAccess( "error() on a result that holds a value" );
        }
    };

    static_assert( std::is_trivially_copyable_v<optional<uint32>>, "a result of plain values copies as bytes (passes in a register, moves in a vector with one copy)" );

    /**
     * @class expected<void, E>
     * @brief 값 없는 성공 또는 실패 이유입니다(`bool f( …, string& outError )` 의 자리).
     */
    template <typename E>
    class [[nodiscard]] expected<void, E>
    {
        static_assert( std::is_object_v<E> && std::is_array_v<E> == false && std::is_const_v<E> == false, "expected<void, E>: E must be a plain object type" );
        static_assert( std::is_same_v<E, Absent> == false, "expected<void, Absent> says nothing: use bool" );

    public:
        using value_type      = void;
        using error_type      = E;
        using unexpected_type = unexpected<E>;
        template <typename U>
        using rebind = expected<U, E>;

        /** @brief 성공입니다(`return {};`). */
        expected() noexcept
            : _bHasValue{ SW_TRUE }
        {
        }

        template <typename G, std::enable_if_t<std::is_constructible_v<E, const G&>, int32> = 0>
        expected( const unexpected<G>& failure ) // NOLINT(misc-explicit-constructor): `return unexpected( … );` 자리(std::expected)
            : _bHasValue{ SW_FALSE }
        {
            ::new ( static_cast<void*>( &_storage._error ) ) E( failure.error() );
        }

        template <typename G, std::enable_if_t<std::is_constructible_v<E, G&&>, int32> = 0>
        expected( unexpected<G>&& failure ) // NOLINT(misc-explicit-constructor): `return unexpected( … );` 자리(std::expected)
            : _bHasValue{ SW_FALSE }
        {
            ::new ( static_cast<void*>( &_storage._error ) ) E( std::move( failure ).error() );
        }

        expected( const expected& other )
            : _bHasValue{ other._bHasValue }
        {
            if ( _bHasValue == false )
                ::new ( static_cast<void*>( &_storage._error ) ) E( other._storage._error );
        }

        expected( expected&& other ) noexcept( std::is_nothrow_move_constructible_v<E> )
            : _bHasValue{ other._bHasValue }
        {
            if ( _bHasValue == false )
                ::new ( static_cast<void*>( &_storage._error ) ) E( std::move( other._storage._error ) );
        }

        ~expected() { destroy(); }

        expected& operator=( const expected& other )
        {
            if ( this != &other )
            {
                destroy();
                _bHasValue = other._bHasValue;
                if ( _bHasValue == false )
                    ::new ( static_cast<void*>( &_storage._error ) ) E( other._storage._error );
            }
            return *this;
        }

        expected& operator=( expected&& other ) noexcept( std::is_nothrow_move_constructible_v<E> )
        {
            if ( this != &other )
            {
                destroy();
                _bHasValue = other._bHasValue;
                if ( _bHasValue == false )
                    ::new ( static_cast<void*>( &_storage._error ) ) E( std::move( other._storage._error ) );
            }
            return *this;
        }

        /** @brief 성공으로 되돌립니다. */
        void emplace() noexcept
        {
            destroy();
            _bHasValue = SW_TRUE;
        }

        [[nodiscard]] bool has_value() const noexcept { return _bHasValue; }
        explicit           operator bool() const noexcept { return _bHasValue; }
        void               operator*() const noexcept { SW_ASSERT( _bHasValue ); }

        void value() const
        {
            if ( _bHasValue == false )
                internal::ExpectedUtil::failAccess( "value() on a result that holds an error" );
        }

        [[nodiscard]] const E& error() const&
        {
            requireError();
            return _storage._error;
        }
        [[nodiscard]] E& error() &
        {
            requireError();
            return _storage._error;
        }
        [[nodiscard]] E&& error() &&
        {
            requireError();
            return std::move( _storage._error );
        }

        /** @brief 성공이면 `f()`(같은 `E` 의 `expected` 를 돌려줘야 한다), 실패면 오류를 넘깁니다. */
        template <typename F>
        auto and_then( F&& f ) const&
        {
            using Result = std::remove_cv_t<std::remove_reference_t<std::invoke_result_t<F>>>;
            static_assert( internal::ExpectedTraits<Result>::value, "and_then: the function must return an expected" );
            static_assert( std::is_same_v<typename Result::error_type, E>, "and_then: the function must return the same error type" );
            if ( _bHasValue )
                return Result( std::invoke( std::forward<F>( f ) ) );
            return Result( unexpected<E>( _storage._error ) );
        }

        /** @brief 성공이면 `f()` 를 값으로 담은 `expected<U, E>`, 실패면 오류를 넘깁니다. */
        template <typename F>
        auto transform( F&& f ) const&
        {
            using U      = std::remove_cv_t<std::remove_reference_t<std::invoke_result_t<F>>>;
            using Result = expected<U, E>;
            if ( _bHasValue == false )
                return Result( unexpected<E>( _storage._error ) );
            if constexpr ( std::is_void_v<U> )
            {
                std::invoke( std::forward<F>( f ) );
                return Result();
            }
            else
            {
                return Result( std::invoke( std::forward<F>( f ) ) );
            }
        }

        /** @brief 실패면 `f( error )`(`expected<void, G>` 를 돌려줘야 한다), 성공이면 성공을 넘깁니다. */
        template <typename F>
        auto or_else( F&& f ) const&
        {
            using Result = std::remove_cv_t<std::remove_reference_t<std::invoke_result_t<F, const E&>>>;
            static_assert( internal::ExpectedTraits<Result>::value && std::is_void_v<typename Result::value_type>, "or_else: the function must return an expected<void, G>" );
            if ( _bHasValue )
                return Result();
            return Result( std::invoke( std::forward<F>( f ), _storage._error ) );
        }

    private:
        void requireError() const
        {
            if ( _bHasValue )
                internal::ExpectedUtil::failAccess( "error() on a result that holds a value" );
        }

        void destroy() noexcept
        {
            if ( _bHasValue == false )
                _storage._error.~E();
        }

    private:
        union Storage
        {
        public:
            E _error;

        public:
            Storage() noexcept {}
            ~Storage() {}
        };

        Storage _storage;       ///< 실패일 때만 오류가 산다
        uint8   _bHasValue : 1; ///< 성공이면 true
    };
} // namespace sw
