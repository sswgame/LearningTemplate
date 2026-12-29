/**
 * @file NearestList.h
 * @brief 후보를 하나씩 받아 키(거리)가 작은 것부터 몇 개(칸 하나면 가장 가까운 것 하나)만 쥐는 도우미입니다. 후보 목록 · 임시 vector 를 만들지 않아 걸음 · 프레임 경로에 쓴다.
 * @details 키가 같을 때 어느 쪽이 이기는지(`NearestTie`)는 형식 인자로 드러낸다. 같은 판이 같은 고르기를 하려면(결정적 재현) 훑는 순서와 동률 규칙이 곧 결과다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    /** @brief 키가 같을 때 이기는 쪽입니다. */
    enum class NearestTie : uint8
    {
        First, ///< 먼저 받은 쪽이 이긴다(앞에 서고, 가득 찼으면 더 작을 때만 받는다)
        Last,  ///< 나중에 받은 쪽이 이긴다(앞에 서고, 가득 찼으면 같아도 받는다)
    };

    /**
     * @class NearestList
     * @brief 키가 한계 이하인 후보 중 작은 것부터 @p kCapacity 개를 가까운 순서로 쥡니다. 힙을 쓰지 않습니다.
     * @details 후보를 모두 모아 정렬한 뒤 앞만 쓰는 꼴(임시 vector · 정렬 버퍼)을 대신한다. 가득 찼으면 가장 먼 것이 빠진다.
     *          한계를 안 주면 `MathUtil::kMaxFloat` 이고 NaN · 무한 키는 받지 않는다. 키는 후보마다 한 번만 구해 넘긴다.
     */
    template <typename TValue, uint32 kCapacity, NearestTie kTie = NearestTie::First>
    class NearestList
    {
        static_assert( kCapacity > 0, "NearestList 는 칸이 하나 이상이어야 한다" );

    public:
        explicit NearestList( float32 limit = MathUtil::kMaxFloat )
            : _arrKey{}
            , _arrValue{}
            , _count{ 0 }
        {
            // 빈 칸의 키를 한계로 두면 마지막 칸의 키가 늘 "받을 수 있는 가장 먼 키" 다.
            for ( float32& key : _arrKey )
            {
                key = limit;
            }
        }

        /** @brief 후보 하나를 가까운 순서 자리에 끼웁니다. 한계 밖이거나, 가득 찼고 가장 먼 것을 `kTie` 로 이기지 못하면 받지 않습니다. */
        void offer( float32 key, const TValue& value )
        {
            const bool    bFull    = _count == kCapacity;
            const float32 worstKey = _arrKey[kCapacity - 1u];
            // 자리가 남으면 한계와 같아도 받는다. 가득 찼을 때 가장 먼 것과 같은 키의 승자는 `kTie` 가 정한다.
            const bool bAccepted = bFull ? isAhead( key, worstKey ) : key <= worstKey;
            if ( bAccepted == false )
                return;
            uint32 slot = 0;
            if constexpr ( kCapacity > 1 )
            {
                slot = bFull ? kCapacity - 1u : _count;
                for ( ; slot > 0u && isAhead( key, _arrKey[slot - 1u] ); --slot )
                {
                    _arrKey[slot]   = _arrKey[slot - 1u];
                    _arrValue[slot] = _arrValue[slot - 1u];
                }
            }
            _arrKey[slot]   = key;
            _arrValue[slot] = value;
            if ( bFull == false )
                ++_count;
        }

        /** @brief 쥔 후보 수입니다(`kCapacity` 이하). */
        [[nodiscard]] uint32 size() const { return _count; }
        /** @brief 가까운 순서로 @p index 번째 후보입니다. @p index 는 `size()` 보다 작아야 합니다. */
        [[nodiscard]] const TValue& operator[]( uint32 index ) const
        {
            SW_CHECK_INDEX( index, _count );
            return _arrValue[index];
        }
        /** @brief 칸이 하나일 때 가장 가까운 것입니다. 한계 안의 후보가 없었으면 빈 값입니다. */
        [[nodiscard]] optional<TValue> getBest() const
        {
            static_assert( kCapacity == 1, "getBest 는 칸이 하나일 때만 쓴다(여럿이면 size 와 operator[])" );
            if ( _count == 0u )
                return nullopt;
            return _arrValue[0];
        }

    private:
        /** @brief 새 후보의 키 @p key 가 먼저 받은 후보의 키 @p heldKey 보다 앞서는지입니다. */
        static bool isAhead( float32 key, float32 heldKey )
        {
            if constexpr ( kTie == NearestTie::Last )
                return key <= heldKey;
            else
                return key < heldKey;
        }

    private:
        float32 _arrKey[kCapacity];
        TValue  _arrValue[kCapacity];
        uint32  _count;
    };
} // namespace sw
