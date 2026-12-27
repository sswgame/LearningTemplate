/**
 * @file NetStickAxis.h
 * @brief 선 위에 실리는 스틱 축 하나의 양자화입니다 — 받는 쪽이 읽는 값과 "같은 바이트로 실리는가" 판정을 한 곳에 둡니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"

#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"

namespace sw
{
    /**
     * @brief 조작 메시지의 스틱 축 칸(`PROPERTY( Step = 0.05, Min = -1, Max = 1 ) float32`) 하나입니다.
     * @details 축을 보내는 키트마다 `round( v / step ) * step` 을 다시 적으면 직렬화의 칸 식(`min + 칸 * step`, 범위 밖은 경계)과 끝 비트 · 범위 밖 값에서 어긋난다.
     *          여기는 직렬화의 식(`LayoutSerializer::findSteppedValue`)을 그대로 부른다. 칸 선언의 숫자는 리플렉션 파서가 리터럴만 받아 아래 상수와 따로 적히고,
     *          메시지 형식마다의 테스트(`SeaCrewInputTest` · `BossRaidEncounterTest` 의 `SticksArriveAsNetStickAxisSays`)가 둘을 맞춘다.
     */
    struct NetStickAxis
    {
        static constexpr float32 kStep = 0.05f;
        static constexpr float32 kMin  = -1.0f;
        static constexpr float32 kMax  = 1.0f;

        /** @brief 받는 쪽이 읽는 값입니다. 보내는 쪽의 자기 몸 예측이 이 값으로 걸어야 호스트와 같은 자리에 선다. 실리지 않는 값(NaN · 무한대 — 쓰기가 거절한다)은 그대로 돌려줍니다. */
        static float32 toReceived( const float32 value )
        {
            const optional<float32> received = LayoutSerializer::findSteppedValue( value, kMin, kMax, kStep );
            return received.has_value() ? *received : value;
        }

        /** @brief 두 값이 같은 칸으로 실리면 true 입니다(받는 값이 같다). 다시 보낼지 가릴 때 씁니다 — 날 값을 허용 오차로 견주면 한 칸 안에서 떨리는 스틱이 프레임마다 새 입력이 된다. */
        static bool isSameOnWire( const float32 a, const float32 b ) { return toReceived( a ) == toReceived( b ); }
    };
} // namespace sw
