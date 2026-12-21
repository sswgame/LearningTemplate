/**
 * @file NearestTracker.h
 * @brief 후보를 하나씩 받아 키(거리)가 가장 작은 것 하나만 쥐는 도우미입니다. 후보 목록 · 임시 vector 를 만들지 않아 걸음 · 프레임 경로에 쓴다.
 * @details 키가 같을 때 어느 쪽이 이기는지(`NearestTie`)는 형식 인자로 드러낸다. 같은 판이 같은 고르기를 하려면(결정적 재현) 훑는 순서와 동률 규칙이 곧 결과다.
 */
#pragma once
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
} // namespace sw
