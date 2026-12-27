/**
 * @file NearestTracker.h
 * @brief 후보를 하나씩 받아 키(거리)가 가장 작은 것 하나(`NearestTracker`)나 가까운 몇 개(`NearestList`)만 쥐는 도우미입니다. 후보 목록 · 임시 vector 를 만들지 않아 걸음 · 프레임 경로에 쓴다.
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
        First, ///< 먼저 받은 쪽이 이긴다(더 작을 때만 바꾼다)
        Last,  ///< 나중에 받은 쪽이 이긴다(같거나 더 작으면 바꾼다)
    };

    /**
     * @class NearestTracker
     * @brief 키가 한계 @p limit 이하인 후보 중 가장 작은 것 하나를 쥡니다. 한계를 안 주면 무제한입니다.
     */
    template <typename TValue, NearestTie kTie>
    class NearestTracker
    {
    public:
        explicit NearestTracker( float32 limit = MathUtil::kMaxFloat )
            : _bestKey{ limit }
            , _best{}
        {
        }

        /** @brief 후보 하나를 내밀어 지금까지의 가장 가까운 것보다 가까우면(키가 같을 때는 `kTie` 대로) 바꿉니다. */
        void offer( float32 key, const TValue& value )
        {
            if ( isBetter( key ) == false )
                return;
            _bestKey = key;
            _best    = value;
        }

        /** @brief 지금까지 받은 후보 중 가장 가까운 것입니다. 한계 안의 후보가 없었으면 빈 값입니다. */
        [[nodiscard]] const optional<TValue>& getBest() const { return _best; }

    private:
        bool isBetter( float32 key ) const
        {
            // 첫 후보는 한계와 같아도 받는다. 그 뒤로는 `kTie` 가 같은 키의 승자를 정한다.
            if constexpr ( kTie == NearestTie::Last )
                return key <= _bestKey;
            else
                return _best.has_value() ? key < _bestKey : key <= _bestKey;
        }

    private:
        float32          _bestKey;
        optional<TValue> _best;
    };

    /**
     * @class NearestList
     * @brief 후보를 하나씩 받아 키(거리)가 작은 것부터 @p kCapacity 개를 가까운 순서로 쥡니다. 힙을 쓰지 않습니다.
     * @details 후보를 모두 모아 정렬한 뒤 앞만 쓰는 꼴(임시 vector · 정렬 버퍼)을 대신한다. 키가 같으면 먼저 받은 쪽이 앞이고(안정 정렬과 같은 차례),
     *          가득 찼으면 가장 먼 것이 빠진다. 키는 후보마다 한 번만 구해 넘긴다.
     */
    template <typename TValue, uint32 kCapacity>
    class NearestList
    {
        static_assert( kCapacity > 0, "NearestList 는 칸이 하나 이상이어야 한다" );

    public:
        /** @brief 후보 하나를 가까운 순서 자리에 끼웁니다. 가득 찼고 가장 먼 것보다 가깝지 않으면 받지 않습니다. */
        void offer( float32 key, const TValue& value )
        {
            const bool bFull = _count == kCapacity;
            if ( bFull && key >= _keyArray[_count - 1u] )
                return;
            uint32 slot = bFull ? _count - 1u : _count;
            for ( ; slot > 0u && key < _keyArray[slot - 1u]; --slot )
            {
                _keyArray[slot]   = _keyArray[slot - 1u];
                _valueArray[slot] = _valueArray[slot - 1u];
            }
            _keyArray[slot]   = key;
            _valueArray[slot] = value;
            if ( bFull == false )
                ++_count;
        }

        /** @brief 쥔 후보 수입니다(`kCapacity` 이하). */
        [[nodiscard]] uint32 size() const { return _count; }
        /** @brief 가까운 순서로 @p index 번째 후보입니다. @p index 는 `size()` 보다 작아야 합니다. */
        [[nodiscard]] const TValue& operator[]( uint32 index ) const
        {
            SW_CHECK_INDEX( index, _count );
            return _valueArray[index];
        }

    private:
        float32 _keyArray[kCapacity]{};
        TValue  _valueArray[kCapacity]{};
        uint32  _count{ 0 };
    };
} // namespace sw
