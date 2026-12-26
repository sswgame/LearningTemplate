/**
 * @file HourKeyBlend.h
 * @brief 하루를 도는 시각 키 표에서 지금 시각의 앞 · 뒤 키와 섞을 비율을 찾습니다. 자정을 넘어 이어집니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    /**
     * @class HourKeyBlend
     * @brief 시각 칸 `_hour`(0 이상 24 미만)를 가진 키를 하나씩 받아 앞 · 뒤 키를 고릅니다. 키가 놓인 차례는 상관없고, 키는 부르는 쪽이 쥐고 있어야 합니다.
     */
    template <typename TKey>
    class HourKeyBlend
    {
    public:
        static constexpr float32 kHoursPerDay = 24.0f;

        explicit HourKeyBlend( float32 hour )
            : _pBefore{ nullptr }
            , _pAfter{ nullptr }
            , _hour{ hour }
            , _sinceKey{ 0.0f }
            , _untilKey{ 0.0f }
        {
        }

        void add( const TKey& key )
        {
            const float32 hours = key._hour - _hour;
            const float32 until = hours > 0.0f ? hours : hours + kHoursPerDay; // 0 < 값 <= 24. 같은 시각은 한 바퀴다
            const float32 since = kHoursPerDay - until;                        // 키 시각이 지금이면 0 이다
            if ( _pBefore == nullptr || since < _sinceKey )
            {
                _pBefore  = &key;
                _sinceKey = since;
            }
            if ( _pAfter == nullptr || until < _untilKey )
            {
                _pAfter   = &key;
                _untilKey = until;
            }
        }

        bool isEmpty() const { return _pBefore == nullptr; }
        /** @brief 지금 시각이거나 그 앞의 가장 가까운 키입니다. 받은 키가 없으면 nullptr 입니다. */
        const TKey* getBefore() const { return _pBefore; }
        /** @brief 지금 시각 뒤의 가장 가까운 키입니다. 받은 키가 하나면 앞 키와 같습니다. */
        const TKey* getAfter() const { return _pAfter; }
        /** @brief 앞 키(0)에서 뒤 키(1)로 섞을 비율입니다. */
        float32 getBlend() const { return isEmpty() ? 0.0f : _sinceKey / ( _sinceKey + _untilKey ); } // 뒤 키까지는 0 보다 커서 나눌 수 있다

    private:
        const TKey* _pBefore;
        const TKey* _pAfter;
        float32     _hour;
        float32     _sinceKey; ///< 앞 키에서 지금까지
        float32     _untilKey; ///< 지금에서 뒤 키까지
    };
} // namespace sw
