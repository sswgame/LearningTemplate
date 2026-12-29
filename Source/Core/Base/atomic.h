/**
 * @file atomic.h
 * @brief 엔진 기본 원자 값(`sw::atomic`)과, PROPERTY 로 노출 · 직렬화하는 복사되는 원자 값(`sw::reflected_atomic`)입니다.
 * @details `sw::atomic` 은 `std::atomic` 처럼 복사되지 않습니다 — 다른 스레드가 쓰는 칸을 복사하면 두 읽기 사이의 값을 말없이 찢어 옮긴다.
 *          예전에는 리플렉션 프로퍼티 때문에 모든 원자 값이 복사돼 엔진 전체(약 900곳)의 원자 칸이 말없이 복사될 수 있었다.
 *          이동은 남긴다 — 칸을 홀로 쥔 주인이 컨테이너 재배치 · 이름 있는 값 반환으로 옮기는 자리다(`std::move` 가 부른 자리에 보인다).
 *          리플렉션 프로퍼티(`PROPERTY()` 칸, 리플렉션 기본형 `atomic_bool`)는 대입으로 값을 옮겨야 해서 복사되는 `reflected_atomic` 을 쓴다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include <atomic>

namespace sw
{
    /**
     * @brief std::atomic<T> 를 감싼 값입니다. 복사는 막고 이동은 저장된 값만 옮깁니다.
     */
    template <typename T>
    class atomic
    {
    public:
        constexpr atomic() noexcept
            : _value{ T{} }
        {
        }

        constexpr atomic( T desired ) noexcept // NOLINT(misc-explicit-constructor): std::atomic 처럼 값을 그대로 받는다
            : _value{ desired }
        {
        }

        atomic( const atomic& ) = delete;

        atomic( atomic&& other ) noexcept
            : _value{ other.load() }
        {
        }

        ~atomic() = default;

        atomic& operator=( const atomic& ) = delete;

        atomic& operator=( atomic&& other ) noexcept
        {
            store( other.load() );
            return *this;
        }

        atomic& operator=( T desired ) noexcept
        {
            store( desired );
            return *this;
        }

        T load( std::memory_order order = std::memory_order_seq_cst ) const noexcept
        {
            return _value.load( order );
        }

        void store( T desired, std::memory_order order = std::memory_order_seq_cst ) noexcept
        {
            _value.store( desired, order );
        }

        T exchange( T desired, std::memory_order order = std::memory_order_seq_cst ) noexcept
        {
            return _value.exchange( desired, order );
        }

        bool compare_exchange_weak( T& expected, T desired,
                                    std::memory_order success = std::memory_order_seq_cst,
                                    std::memory_order failure = std::memory_order_seq_cst ) noexcept
        {
            return _value.compare_exchange_weak( expected, desired, success, failure );
        }

        bool compare_exchange_strong( T& expected, T desired,
                                      std::memory_order success = std::memory_order_seq_cst,
                                      std::memory_order failure = std::memory_order_seq_cst ) noexcept
        {
            return _value.compare_exchange_strong( expected, desired, success, failure );
        }

        /** @brief 더하고 바꾸기 전의 값을 반환합니다. 실수는 C++20 에야 `std::atomic::fetch_add` 가 있어 CAS 루프로 같은 뜻을 냅니다. */
        T fetch_add( T argument, std::memory_order order = std::memory_order_seq_cst ) noexcept
        {
            if constexpr ( std::is_floating_point_v<T> )
            {
                T current = _value.load( std::memory_order_relaxed );
                while ( _value.compare_exchange_weak( current, current + argument, order, std::memory_order_relaxed ) == false )
                {
                }
                return current;
            }
            else
            {
                return _value.fetch_add( argument, order );
            }
        }

        /**
         * @brief 값이 @p value 보다 작으면 @p value 로 올리고, 바꾸기 전의 값을 반환합니다(C++26 `std::atomic::fetch_max` 와 같습니다).
         * @details CAS 루프로 구현합니다. 복원한 ID 뒤로 발급 카운터를 밀어 두는 곳처럼 드물게 쓰는 용도입니다.
         */
        T fetch_max( T value, std::memory_order order = std::memory_order_seq_cst ) noexcept
        {
            T current = _value.load( std::memory_order_relaxed );
            while ( current < value && _value.compare_exchange_weak( current, value, order, std::memory_order_relaxed ) == false )
            {
            }
            return current;
        }

        T fetch_sub( T argument, std::memory_order order = std::memory_order_seq_cst ) noexcept
        {
            return _value.fetch_sub( argument, order );
        }

        T fetch_or( T argument, std::memory_order order = std::memory_order_seq_cst ) noexcept
        {
            return _value.fetch_or( argument, order );
        }

        T fetch_and( T argument, std::memory_order order = std::memory_order_seq_cst ) noexcept
        {
            return _value.fetch_and( argument, order );
        }

        T fetch_xor( T argument, std::memory_order order = std::memory_order_seq_cst ) noexcept
        {
            return _value.fetch_xor( argument, order );
        }

        T operator++() noexcept { return fetch_add( 1 ) + 1; }
        T operator++( int32 ) noexcept { return fetch_add( 1 ); }
        T operator--() noexcept { return fetch_sub( 1 ) - 1; }
        T operator--( int32 ) noexcept { return fetch_sub( 1 ); }

        operator T() const noexcept { return load(); } // NOLINT(misc-explicit-constructor): std::atomic 처럼 값으로 읽힌다

        bool operator==( const atomic& other ) const noexcept { return load() == other.load(); }
        bool operator!=( const atomic& other ) const noexcept { return ( *this == other ) == false; }
        bool operator==( T other ) const noexcept { return load() == other; }
        bool operator!=( T other ) const noexcept { return ( *this == other ) == false; }

    private:
        std::atomic<T> _value;
    };

    /**
     * @brief 복사되는 원자 값입니다(`PROPERTY()` 칸 · 리플렉션 기본형 `atomic_bool` · 값째 복사되는 기록의 원자 칸). 복사 · 대입은 저장된 값만 옮깁니다.
     * @details 리플렉션의 값 복사(`TypeInfo` 의 칸 대입) · 스키마 이전 · 목록 재배치가 칸을 대입으로 옮긴다(`Component::SubTickRecord::_bRunnable`). 일반 원자 칸은 `sw::atomic` 을 쓴다 — 이 이름이 복사됨을 알린다.
     */
    template <typename T>
    class reflected_atomic final : public atomic<T>
    {
    public:
        constexpr reflected_atomic() noexcept
            : atomic<T>{}
        {
        }

        constexpr reflected_atomic( T desired ) noexcept // NOLINT(misc-explicit-constructor): std::atomic 처럼 값을 그대로 받는다
            : atomic<T>{ desired }
        {
        }

        reflected_atomic( const reflected_atomic& other ) noexcept
            : atomic<T>{ other.load() }
        {
        }

        reflected_atomic( reflected_atomic&& other ) noexcept
            : atomic<T>{ other.load() }
        {
        }

        ~reflected_atomic() = default;

        reflected_atomic& operator=( const reflected_atomic& other ) noexcept
        {
            this->store( other.load() );
            return *this;
        }

        reflected_atomic& operator=( reflected_atomic&& other ) noexcept
        {
            this->store( other.load() );
            return *this;
        }

        reflected_atomic& operator=( T desired ) noexcept
        {
            this->store( desired );
            return *this;
        }
    };
} // namespace sw
