/**
 * @file ICityAutoPlanner.h
 * @brief 도시 디렉터가 자동 계획을 켜고 끄는 리플렉션 인터페이스입니다.
 */
#pragma once
#include "Core/Base/Macros.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class ICityAutoPlanner
     * @brief 자동 계획을 가진 디렉터가 포트 멤버로 내보내고(`PROPERTY( Interface )`), 입력 컴포넌트가 같은 오브젝트에서 `GameObject::findInterface<ICityAutoPlanner>()` 로 찾습니다.
     * @details 자동 계획이 없는 디렉터는 내보내지 않는다 — 디렉터 바탕에 샘플 하나의 기능을 거절 상수 가상 함수로 두지 않으려고 인터페이스로 찾는다(유니티 `GetComponent<IFoo>()` 자리).
     */
    REFLECT( Interface, Category = "CityBuilder", DisplayName = "City Auto Plan", Tooltip = "Contract of the city game modes that build by an auto plan the player can switch" )
    struct SW_KIT_API ICityAutoPlanner
    {
        REFLECT_BODY();

        virtual ~ICityAutoPlanner() = default;

        /** @brief 자동 계획을 켜고 끕니다. 판이 열리기 전이면 false 입니다. */
        [[nodiscard]] virtual bool submitAutoPlanToggle() = 0;
    };

    /**
     * @brief 주인 @p TOwner 의 공개 `submitAutoPlanToggle` 로 자동 계획 계약을 넘기는 포트입니다. 주인은 `PROPERTY( Interface = ICityAutoPlanner )` 를 붙인
     *        `CityAutoPlannerPort<TOwner> _port{ *this };` 멤버 하나로 계약을 내보낸다(포트 몸통을 클래스마다 다시 쓰지 않는다).
     */
    template <typename TOwner>
    struct CityAutoPlannerPort final : ICityAutoPlanner
    {
        explicit CityAutoPlannerPort( TOwner& owner ) noexcept
            : _owner{ owner }
        {
        }

        [[nodiscard]] bool submitAutoPlanToggle() override { return _owner->submitAutoPlanToggle(); }

    private:
        InterfacePortOwner<TOwner> _owner;
    };
} // namespace sw
