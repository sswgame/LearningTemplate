/**
 * @file KeyedRingBuffer.h
 * @brief 키(틱 · 시퀀스 번호)로 칸을 찾는 링 버퍼입니다. 칸은 키 % 용량이고, 칸마다 들어 있는 키를 함께 적어 한 바퀴 뒤의 키가 덮은 칸은 없다고 답합니다.
 * @details 키 정책(`TKeyPolicy`)이 키 형식과 감김을 정합니다.
 *          - `MonotonicRingKey`(기본): 32 비트 단조 번호(틱, 프레임, 사건 수). 감기지 않아 비교가 그대로이고 건너뛴 칸을 비울 필요가 없다.
 *            어디부터 너무 낡았다고 볼지는 쓰는 쪽마다 달라(가장 새 틱 기준, 현재 프레임 ± 윈도우, 확인한 틱의 나이) 넣기 전에 쓰는 쪽이 본다.
 *            `claim` 은 칸의 옛 값을 비우지 않는다. 값 안의 버퍼(스냅샷 씬 오브젝트, 상태 바이트) 용량을 다시 쓰려는 것이라 부르는 쪽이 값을 모두 덮어쓴다.
 *            언리얼 `FRepChangelistState` 의 변경 기록 링, GGPO 의 입력 큐와 저장 상태 링, 유니티 Netcode `CommandDataUtility` 에 해당한다.
 *          - 감기는 키(`NetSequence`, 16 비트 패킷 · 메시지 시퀀스): 용량은 형식의 일부이고 2 의 거듭제곱, 키 공간의 절반 이하다. 키 공간의 약수가 아니면
 *            65535 → 0 으로 감길 때 칸 위치가 이어지지 않아 감김 직전과 직후가 같은 칸을 덮는다. `insert` 가 낡은 키를 거절하고 건너뛴 칸을 비우며,
 *            원소가 밝힌 `RingSlotReset` 으로 칸을 되돌린다(Glenn Fiedler 의 sequence buffer).
 *          - `kEmpty` 키는 빈 칸 표시라 넣어도 찾을 수 없다.
 *          - 스레드 안전하지 않다(쓰는 쪽 하나). 읽기만 하는 `find` · `get*` 는 쓰기와 겹치지 않으면 여러 스레드가 함께 불러도 된다.
 *          넣은 차례로 다루는 링은 `RingBuffer` 다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/RingBuffer.h"
#include "Core/Container/vector.h"

#include <type_traits>

namespace sw
{
    /** @brief 감기지 않는 32 비트 단조 번호를 키로 쓰는 정책입니다(틱, 프레임, 사건 수). */
    struct MonotonicRingKey
    {
        using Key                    = uint32;
        static constexpr bool kWraps = false;
    };

    /**
     * @brief 감기는 키의 `KeyedRingBuffer` 가 칸을 다시 쓸 때(`insert`) 원소를 되돌리는 방법입니다. 원소 형식이 `static constexpr RingSlotReset kSlotReset` 로 고릅니다.
     * @details 이름으로 찾아(SFINAE) 고르면 함수 이름을 틀렸을 때 조용히 `T{}` 대입으로 돌아가 버퍼를 놓는다. 그래서 원소가 방법을 밝히고,
     *          `ReuseBuffer` 를 밝힌 원소에 `resetForReuse` 가 없으면 컴파일 오류로 멈춘다(`IsKeyedRingElement`).
     */
    enum class RingSlotReset : uint8
    {
        Assign,      ///< `T{}` 를 대입한다. 버퍼가 없는 원소.
        ReuseBuffer, ///< `void resetForReuse()` 를 부른다. 모든 필드를 기본값으로 되돌리되 버퍼 용량은 남긴다(칸을 다시 쓸 때마다 할당하지 않게).
    };

    namespace internal
    {
        /** @brief 감기는 키의 `KeyedRingBuffer` 원소가 밝힌 칸 재사용 방법을 읽습니다. */
        struct KeyedRingElementUtil
        {
            template <typename T, typename = void>
            struct HasResetForReuse : std::false_type
            {
            };
            template <typename T>
            struct HasResetForReuse<T, std::void_t<decltype( std::declval<T&>().resetForReuse() )>> : std::true_type
            {
            };

            template <typename T, typename = void>
            struct DeclaresSlotReset : std::false_type
            {
            };
            template <typename T>
            struct DeclaresSlotReset<T, std::void_t<decltype( T::kSlotReset )>>
                : std::is_same<std::remove_cv_t<decltype( T::kSlotReset )>, RingSlotReset>
            {
            };

            template <typename T>
            static constexpr bool isKeyedRingElement()
            {
                // 스칼라(정수 · 포인터)는 버퍼도 함수도 가질 수 없어 대입뿐이다. 이름을 틀릴 곳이 없다.
                if constexpr ( std::is_scalar_v<T> )
                    return true;
                else if constexpr ( DeclaresSlotReset<T>::value )
                    return T::kSlotReset == RingSlotReset::Assign || HasResetForReuse<T>::value;
                else
                    return false;
            }

            /** @brief 원소가 밝힌 칸 재사용 방법입니다. 스칼라는 대입입니다. */
            template <typename T>
            static constexpr RingSlotReset getSlotReset()
            {
                if constexpr ( std::is_scalar_v<T> )
                    return RingSlotReset::Assign;
                else
                    return T::kSlotReset;
            }
        };

    } // namespace internal

    /**
     * @brief 원소 형식이 `kSlotReset` 을 밝혔고, `ReuseBuffer` 면 `resetForReuse()` 를 가졌는지입니다. 하나라도 어기면 false 이고
     *        감기는 키의 `KeyedRingBuffer` 가 컴파일 오류로 멈춥니다. 감지(SFINAE)는 이 검사에만 쓰고, 고르는 것은 원소가 밝힌 `kSlotReset` 입니다.
     */
    template <typename T>
    struct IsKeyedRingElement : std::bool_constant<internal::KeyedRingElementUtil::isKeyedRingElement<T>()>
    {
    };

    /**
     * @class KeyedRingBuffer
     * @tparam T          원소. 감기는 키면 클래스 원소는 `static constexpr RingSlotReset kSlotReset` 로 칸 재사용 방법을 밝힌다
     * @tparam TKeyPolicy 키 정책. `Key` 형식과 `kWraps` 를 두고, 감기면 `kHalfRange` · `isGreater` · `computeDifference` 도 둔다(`NetSequence`)
     * @tparam TCapacity  칸 수(2 의 거듭제곱). `kRingDynamicCapacity` 면 `initialize` 가 정하며 아무 크기나 된다(칸 = 키 % 크기)
     */
    template <typename T, typename TKeyPolicy = MonotonicRingKey, uint32 TCapacity = kRingDynamicCapacity>
    class KeyedRingBuffer
    {
        using Key                      = typename TKeyPolicy::Key;
        static constexpr bool kIsFixed = TCapacity != kRingDynamicCapacity;
        static constexpr bool kWraps   = TKeyPolicy::kWraps;
        static_assert( ( TCapacity & ( TCapacity - 1 ) ) == 0, "a fixed KeyedRingBuffer capacity must be a power of 2" );
        static_assert( kWraps == false || kIsFixed, "a wrapping key needs a fixed power-of-2 capacity (a divisor of the key space)" );

    public:
        static constexpr uint32 kEmpty = constant::invalid_index::kUint32;

        KeyedRingBuffer()
            : _listEntry{}
            , _listKey{}
            , _count{ 0 }
            , _newest{ 0 }
            , _bHasNewest{ SW_FALSE }
        {
            // 감기는 키의 검사는 형식을 만드는 순간 한다. 단조 키 정책에는 `kHalfRange` 가 없다.
            if constexpr ( kWraps )
            {
                static_assert( TCapacity <= static_cast<uint32>( TKeyPolicy::kHalfRange ), "a wrapping KeyedRingBuffer must not exceed half the key space" );
                static_assert( IsKeyedRingElement<T>::value,
                               "a wrapping KeyedRingBuffer element must declare static constexpr RingSlotReset kSlotReset (ReuseBuffer requires void resetForReuse())" );
            }
            if constexpr ( kIsFixed )
            {
                _listEntry.resize( TCapacity );
                _listKey.assign( TCapacity, kEmpty );
            }
        }

        /** @brief (실행 중 용량) @p capacity 개(1 보다 작으면 1)의 칸을 새 값으로 만들고 비웁니다. 그 전에는 칸이 없어 무엇도 찾을 수 없습니다. */
        void initialize( int32 capacity )
        {
            static_assert( kIsFixed == false, "a fixed-capacity KeyedRingBuffer is sized by its type" );
            const size_t size = static_cast<size_t>( capacity > 0 ? capacity : 1 );
            _listEntry.assign( size, T{} );
            _listKey.assign( size, kEmpty );
            _count      = 0;
            _newest     = 0;
            _bHasNewest = SW_FALSE;
        }

        /** @brief 넣은 키를 모두 잊습니다. 값(버퍼 용량)은 칸에 남아 다음 넣기가 다시 씁니다. */
        void reset()
        {
            _listKey.assign( _listKey.size(), kEmpty );
            _count      = 0;
            _newest     = 0;
            _bHasNewest = SW_FALSE;
        }

        /**
         * @brief (단조 키) @p key 의 칸을 잡아 반환합니다. 그 칸의 다른 키(한 바퀴 앞)는 잊습니다. 옛 값은 비우지 않으므로 부르는 쪽이 모두 덮어써야 합니다.
         * @warning 실행 중 용량이면 `initialize` 전에는 부르지 않는다(칸이 없다).
         */
        T& claim( Key key )
        {
            static_assert( kWraps == false, "a wrapping key can be stale - use insert" );
            SW_ASSERT( _listKey.empty() == false );
            const size_t index = claimSlot( key );
            if ( _bHasNewest == false || key > _newest )
            {
                _newest     = key;
                _bHasNewest = SW_TRUE;
            }
            return _listEntry[index];
        }

        /** @brief (감기는 키) 넣고 그 칸을 원소가 밝힌 방법으로 되돌려 돌려줍니다. 지금 가장 새 것보다 크기 이상 낡았으면 nullptr 입니다. */
        T* insert( Key key )
        {
            static_assert( kWraps, "a monotonic key never goes stale - use claim" );
            if ( isStale( key ) )
                return nullptr;
            if ( _bHasNewest == false || TKeyPolicy::isGreater( key, _newest ) )
            {
                // 새로 앞선 만큼 사이의 칸을 비운다(건너뛴 키가 옛 값으로 남지 않게).
                if ( _bHasNewest )
                {
                    const int32 gap = TKeyPolicy::computeDifference( key, _newest );
                    for ( int32 offset = 1; offset < gap && offset <= static_cast<int32>( TCapacity ); ++offset )
                    {
                        clearSlot( computeIndex( static_cast<Key>( _newest + offset ) ) );
                    }
                }
                _newest     = key;
                _bHasNewest = SW_TRUE;
            }
            const size_t index = claimSlot( key );
            if constexpr ( internal::KeyedRingElementUtil::getSlotReset<T>() == RingSlotReset::ReuseBuffer )
                _listEntry[index].resetForReuse();
            else
                _listEntry[index] = T{};
            return &_listEntry[index];
        }

        /**
         * @brief (감기는 키) 넣으려 해도 너무 낡아(가장 새 것보다 크기 이상 뒤) `insert` 가 거절할 키면 true 입니다.
         * @details 창은 (가장 새 것 - 크기, 가장 새 것] 이다. 딱 크기만큼 뒤인 번호는 가장 새 것과 같은 칸이라 받으면 가장 새 칸을 덮는다.
         */
        bool isStale( Key key ) const
        {
            static_assert( kWraps, "a monotonic key has no stale window - the caller checks its own window" );
            return _bHasNewest && TKeyPolicy::isGreater( key, static_cast<Key>( _newest - static_cast<Key>( TCapacity ) ) ) == false;
        }

        /** @brief 그 키를 잊습니다. 없거나 덮였으면 그대로 둡니다. 가장 새 키는 줄지 않습니다. */
        void remove( Key key )
        {
            if ( static_cast<uint32>( key ) == kEmpty || _listKey.empty() )
                return;
            const size_t index = computeIndex( key );
            if ( _listKey[index] == static_cast<uint32>( key ) )
                clearSlot( index );
        }

        /** @brief 그 키의 값을 반환합니다. 넣은 적이 없거나 한 바퀴 뒤의 키가 덮어썼으면 nullptr 입니다. */
        T* find( Key key )
        {
            if ( static_cast<uint32>( key ) == kEmpty || _listKey.empty() )
                return nullptr;
            const size_t index = computeIndex( key );
            return _listKey[index] == static_cast<uint32>( key ) ? &_listEntry[index] : nullptr;
        }
        const T* find( Key key ) const { return const_cast<KeyedRingBuffer*>( this )->find( key ); }
        bool     contains( Key key ) const { return find( key ) != nullptr; }

        /** @brief (단조 키) 가장 새 키 기준으로 보관할 수 있는 가장 오래된 키입니다(가장 새 키 - (크기 - 1), 0 아래로 내려가지 않습니다). 그 사이에도 빈 키는 있을 수 있습니다. */
        Key computeOldest() const
        {
            static_assert( kWraps == false, "a wrapping key has no oldest below zero - use isStale" );
            const Key span = _listKey.empty() ? Key{ 0 } : static_cast<Key>( _listKey.size() - 1 );
            return _newest >= span ? static_cast<Key>( _newest - span ) : Key{ 0 };
        }
        /** @brief 넣은 키 중 가장 새 것입니다. 지운 뒤에도 줄지 않으며 `reset` 만 0 으로 되돌립니다. */
        Key   getNewest() const { return _newest; }
        bool  hasNewest() const { return _bHasNewest; }
        int32 getCapacity() const { return static_cast<int32>( _listKey.size() ); }
        /** @brief 지금 들어 있는(덮이지도 지워지지도 않은) 키 수입니다. */
        int32 getCount() const { return _count; }

    private:
        size_t computeIndex( Key key ) const
        {
            if constexpr ( kIsFixed )
                return static_cast<size_t>( static_cast<uint32>( key ) & ( TCapacity - 1 ) );
            else
                return static_cast<size_t>( static_cast<uint32>( key ) % static_cast<uint32>( _listKey.size() ) );
        }

        /** @brief @p key 를 그 칸에 적고 칸 번호를 돌려줍니다. 그 칸에 있던 다른 키는 잊습니다. */
        size_t claimSlot( Key key )
        {
            const size_t index    = computeIndex( key );
            const bool   bWasLive = _listKey[index] != kEmpty;
            const bool   bIsLive  = static_cast<uint32>( key ) != kEmpty;
            _listKey[index]       = static_cast<uint32>( key );
            _count += ( bIsLive ? 1 : 0 ) - ( bWasLive ? 1 : 0 );
            return index;
        }

        void clearSlot( size_t index )
        {
            if ( _listKey[index] == kEmpty )
                return;
            _listKey[index] = kEmpty;
            --_count;
        }

    private:
        vector<T>      _listEntry;
        vector<uint32> _listKey; ///< 칸마다 들어 있는 키(`kEmpty` 는 빈 칸)
        int32          _count;
        Key            _newest;
        uint8          _bHasNewest : 1;
    };
} // namespace sw
