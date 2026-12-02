/**
 * @file Core/Subsystem/ToolState.h
 * @brief 디버그 도구(에디터 창 · 콘솔 명령)가 바꾸는 서브시스템 값 칸입니다. 시작 값을 기억하고 `Subsystem::resetToolState` 가 한 번에 되돌린다.
 * @details 언리얼 콘솔 변수의 SetBy 층과 같은 자리다. 시작 층(`setStart` — 기동 인자 · 사용자 설정)과 도구 층(`set`)을 두고 읽기는 도구 층이 있으면 그 값이다.
 *          되돌리기는 도구 층만 지운다. 그래서 믹서 창이 건 볼륨이 지워져도 사용자 설정 볼륨은 남는다.
 *          서브시스템마다 손으로 쓰는 되돌리기 재정의는 빠뜨려도 컴파일이 잡지 못했다. 값을 이 칸으로 쥐면 되돌리기가 함께 걸린다.
 */
#pragma once
#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Foundation/Macros.h"
#include "Core/Subsystem/Subsystem.h"

#include <type_traits>
#include <utility>

namespace sw
{
    /**
     * @brief 서브시스템 하나가 쥔 도구 상태 값입니다. 주인의 멤버로 두고 주인을 생성자로 받는다(주인보다 먼저 만들어지는 칸은 `registerOwner`).
     * @details - 작은 복사형(열거 · bool · float)은 원자 값이라 어느 스레드에서 읽어도 된다(렌더 · 계측 스코프가 잠금 없이 읽는다).
     *          - 그 밖의 형식(문자열 · 목록)은 주인의 잠금 @p pOwnerLock 아래에서 읽고 쓴다. 되돌리기도 그 잠금을 잡는다.
     *          - 원자 형식의 `set` 은 아무 스레드에서 해도 된다(렌더 스레드가 세는 창). `setStart` 와 되돌리기는 게임 스레드다. 다른 스레드에 값을 넘기는 주인(오디오)은 판(`getRevision`)이 바뀌면 다시 보낸다.
     */
    template <typename T>
    class ToolState final : public ToolStateSlot
    {
    public:
        /** @brief 원자 값으로 쥐는 형식이면 true 입니다. */
        static constexpr bool kAtomic = std::is_trivially_copyable_v<T> && sizeof( T ) <= sizeof( uint64 );
        using ReadType                = std::conditional_t<kAtomic, T, const T&>;

        /** @brief 주인 @p owner 의 목록에 걸고 시작 값 @p startValue 로 둡니다. @p pOwnerLock 은 원자가 아닌 형식의 값을 지키는 주인의 잠금입니다. */
        ToolState( Subsystem& owner, T startValue, mutex* pOwnerLock = nullptr )
            : ToolState( std::move( startValue ), pOwnerLock )
        {
            registerOwner( owner );
        }
        /** @brief 주인 없이 만듭니다. 주인이 생기면 `registerOwner` 를 부른다. 그 전에 `set` 하면 단언이다. */
        explicit ToolState( T startValue, mutex* pOwnerLock = nullptr )
            : _start{ startValue }
            , _value{ std::move( startValue ) }
            , _pOwnerLock{ pOwnerLock }
            , _revision{ 0u }
            , _bOverridden{ SW_FALSE }
        {
        }
        ~ToolState() override = default;

        /** @brief 지금 값(도구 층이 있으면 그 값, 없으면 시작 값)입니다. 원자가 아닌 형식은 주인 잠금을 쥐고 부른다. */
        ReadType get() const
        {
            if constexpr ( kAtomic )
                return _value.load( std::memory_order_relaxed );
            else
                return _value;
        }
        /** @brief 도구 층에 @p value 를 씁니다(에디터 창 · 콘솔 명령). `Subsystem::resetToolState` 가 지운다. */
        void set( T value )
        {
            SW_ASSERT( isRegistered() ); // 주인 목록에 없는 칸은 되돌릴 길이 없다
            store( std::move( value ) );
            _bOverridden.store( SW_TRUE, std::memory_order_relaxed );
            _revision.fetch_add( 1u, std::memory_order_relaxed );
        }
        /** @brief 원자가 아닌 형식의 도구 층 값을 그 자리에서 고칩니다(목록에 더하기 · 빼기). 주인 잠금을 쥐고 부른다. */
        template <typename F>
        void edit( F&& editor )
        {
            static_assert( kAtomic == false, "atomic values are replaced with set" );
            SW_ASSERT( isRegistered() );
            editor( _value );
            _bOverridden.store( SW_TRUE, std::memory_order_relaxed );
            _revision.fetch_add( 1u, std::memory_order_relaxed );
        }
        /** @brief 시작 층 값을 바꿉니다(기동 인자 · 사용자 설정). 도구 층이 없으면 지금 값도 바뀐다. */
        void setStart( T value )
        {
            if ( isOverridden() == false )
                store( value );
            _start = std::move( value );
            _revision.fetch_add( 1u, std::memory_order_relaxed );
        }
        /** @brief 시작 층 값입니다. */
        const T& getStart() const { return _start; }
        /** @brief 도구 층이 값을 쥐었으면 true 입니다. */
        bool isOverridden() const { return _bOverridden.load( std::memory_order_relaxed ) != SW_FALSE; }
        /** @brief 값이 바뀔 때마다(쓰기 · 시작 값 · 되돌리기) 느는 판입니다. 값을 다른 스레드에 넘기는 주인이 다시 보낼지 고른다. */
        uint32 getRevision() const { return _revision.load( std::memory_order_relaxed ); }

    private:
        void resetToStart() override
        {
            if constexpr ( kAtomic )
            {
                _value.store( _start, std::memory_order_relaxed );
            }
            else
            {
                if ( _pOwnerLock != nullptr )
                {
                    ScopedLock<mutex> lock{ *_pOwnerLock };
                    _value = _start;
                }
                else
                {
                    _value = _start; // 주인이 게임 스레드에서만 읽는 값
                }
            }
            _bOverridden.store( SW_FALSE, std::memory_order_relaxed );
            _revision.fetch_add( 1u, std::memory_order_relaxed );
        }

        void store( T value )
        {
            if constexpr ( kAtomic )
                _value.store( value, std::memory_order_relaxed );
            else
                _value = std::move( value );
        }

    private:
        T                                         _start;
        std::conditional_t<kAtomic, atomic<T>, T> _value;
        mutex*                                    _pOwnerLock;
        atomic<uint32>                            _revision;
        atomic<uint8>                             _bOverridden;
    };
} // namespace sw
