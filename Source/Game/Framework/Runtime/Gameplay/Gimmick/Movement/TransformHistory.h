#pragma once
/**
 * @file TransformHistory.h
 * @brief 물체에 거는 시간 능력의 규칙입니다: 지나온 길(`TransformHistory`, 되감기)과 멈춘 동안 모은 충격(`StasisCharge`). 컴포넌트는 `TimeAbilityComponent` 입니다.
 * @details 젤다 되돌리기 · 정지의 자리입니다. 규칙만 두어 씬 없이 테스트합니다.
 */
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Time/Duration.h"

#include <cmath>

namespace sw
{
    /** @brief 되감기 표본 하나입니다. */
    struct TransformSample
    {
        float3   _position{};
        float3   _rotation{}; ///< 로컬 오일러(`SceneComponent::getLocalRotation`)
        Duration _step{};     ///< 앞 표본에서 이 표본까지의 시간
    };

    /**
     * @class TransformHistory
     * @brief 움직인 자리를 최근 `capacity` 만큼 담고 거꾸로 꺼냅니다.
     * @details 멈춰 있던 시간은 담지 않는다 — 되감기는 움직인 길만 거슬러 간다(1 mm 미만은 멈춤).
     */
    class TransformHistory
    {
    public:
        static constexpr float32 kMinMove = MathUtil::kCoarseEpsilon;

        void setCapacity( Duration capacity ) { _capacity = capacity; }

        void record( const float3& position, const float3& rotation, Duration step )
        {
            const bool bStill = _listSample.empty() == false && ( position - _listSample.back()._position ).getLengthSquared() < kMinMove * kMinMove;
            if ( bStill || step <= Duration::zero() )
                return;
            _listSample.push_back( TransformSample{ position, rotation, step } );
            _recorded += step;
            // 가장 오래된 것부터 버린다. 하나는 남긴다.
            size_t dropped = 0;
            while ( _recorded > _capacity && dropped + 1 < _listSample.size() )
            {
                _recorded -= _listSample[dropped]._step;
                ++dropped;
            }
            if ( dropped > 0 )
                _listSample.erase( _listSample.begin(), _listSample.begin() + static_cast<ptrdiff_t>( dropped ) );
        }

        /** @brief @p span 만큼 거슬러 간 자리를 @p outSample 에 냅니다. 남은 길이 없으면 false 이고 @p outSample 은 그대로입니다. */
        [[nodiscard]] bool rewind( Duration span, TransformSample& outSample )
        {
            if ( _listSample.empty() )
                return false;
            Duration left = span;
            do
            {
                outSample = _listSample.back();
                _listSample.pop_back();
                _recorded -= outSample._step;
                left -= outSample._step;
            } while ( left > Duration::zero() && _listSample.empty() == false );
            return true;
        }

        Duration getRecorded() const { return _recorded; }
        bool     isEmpty() const { return _listSample.empty(); }

    private:
        vector<TransformSample> _listSample{};
        Duration                _capacity{ Duration::fromSeconds( 6 ) };
        Duration                _recorded{};
    };

    /**
     * @class StasisCharge
     * @brief 멈춘 동안 맞은 충격량을 모읍니다. 풀 때 한 번에 돌려줍니다.
     */
    class StasisCharge
    {
    public:
        /** @brief 충격량 @p impulse(N·s)를 더하고, 합이 @p maxMagnitude 를 넘으면 방향을 두고 줄입니다. */
        void add( const float3& impulse, float32 maxMagnitude )
        {
            _impulse               = _impulse + impulse;
            const float32 squared  = _impulse.getLengthSquared();
            const bool    bTooLong = squared > maxMagnitude * maxMagnitude;
            if ( bTooLong )
                _impulse = _impulse * ( maxMagnitude / MathUtil::sqrt( squared ) );
        }

        float3 take()
        {
            const float3 impulse = _impulse;
            _impulse             = float3{};
            return impulse;
        }

        float32 getMagnitude() const { return MathUtil::sqrt( _impulse.getLengthSquared() ); }

    private:
        float3 _impulse{};
    };
} // namespace sw
