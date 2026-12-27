/**
 * @file ITimeOfDaySource.h
 * @brief 하루의 지금 시각을 내는 리플렉션 인터페이스입니다.
 * @details 시각을 쥔 쪽은 게임마다 달력이 다른 디렉터이고 읽는 쪽은 `DaylightComponent`(Runtime)라, 층 때문에 읽는 쪽이 디렉터 형식을 직접 부를 수 없다.
 *          디렉터 기반(`GameModeComponent`)에 가상 함수를 두지 않고 시각이 있는 디렉터가 포트로 내보낸다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class ITimeOfDaySource
     * @brief 지금 시각 읽기 계약입니다(`PROPERTY( Interface = ITimeOfDaySource )`). 찾기는 `GameObject::findTickSafeInterface` 다.
     */
    REFLECT( Interface, Category = "Environment", DisplayName = "Hour Of Day Source", Tooltip = "Contract of the component that owns the time of day (the daylight sun reads it)" )
    struct SW_GAME_API ITimeOfDaySource
    {
        REFLECT_BODY();

        /** @brief 병렬 틱 중 남이 읽어도 됩니다. 구현은 디렉터라 틱 뒤에만 씁니다(`GameModeComponent::kTickReadSafe`). */
        static constexpr bool kTickReadSafe = true;

        virtual ~ITimeOfDaySource() = default;

        /** @brief 지금 시각(0~24)을 답합니다. @p outHourOfDay 는 true 일 때만 채운다. */
        [[nodiscard]] virtual bool tryGetHourOfDay( float32& outHourOfDay ) const = 0;
    };

    /** @brief 주인 @p TOwner 의 공개 `tryGetHourOfDay` 로 시각 계약을 넘기는 포트입니다. 주인은 `PROPERTY( Interface = ITimeOfDaySource )` 를 붙인 `TimeOfDayPort<TOwner> _port{ *this };` 를 둔다. */
    template <typename TOwner>
    struct TimeOfDayPort final : ITimeOfDaySource
    {
        explicit TimeOfDayPort( TOwner& owner ) noexcept
            : _owner{ owner }
        {
        }

        [[nodiscard]] bool tryGetHourOfDay( float32& outHourOfDay ) const override { return _owner->tryGetHourOfDay( outHourOfDay ); }

    private:
        InterfacePortOwner<TOwner> _owner;
    };
} // namespace sw
