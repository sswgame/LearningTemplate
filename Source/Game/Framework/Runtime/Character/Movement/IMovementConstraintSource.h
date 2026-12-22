/**
 * @file IMovementConstraintSource.h
 * @brief 이동 제약(`MovementConstraint`)을 내는 컴포넌트가 포트 멤버로 내보내는 리플렉션 인터페이스입니다.
 * @details 이동기(캐릭터 층)는 이것만 찾고 어빌리티 시스템(Gameplay 층)을 모른다 — 언리얼 CMC 가 GAS 를 링크하지 않고 값만 받는 나눔이다.
 */
#pragma once
#include "Core/Base/Macros.h"

#include "Game/Framework/Runtime/Character/Movement/MovementConstraint.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class IMovementConstraintSource
     * @brief 이동 제약 읽기 계약입니다. 어빌리티 시스템이 태그 · 속성에서 지금 제약을 계산해 내보냅니다(`PROPERTY( Interface = IMovementConstraintSource )`).
     */
    REFLECT( Interface, Category = "Movement", DisplayName = "Movement Constraint Source", Tooltip = "Contract of the component that constrains its object's movement (ability system)" )
    struct SW_GAME_API IMovementConstraintSource
    {
        REFLECT_BODY();

        virtual ~IMovementConstraintSource() = default;

        /** @brief 지금 이동 제약입니다. */
        virtual MovementConstraint readMovementConstraint() const = 0;
    };

    /**
     * @brief 주인 @p TOwner 의 공개 `readMovementConstraint` 로 이동 제약 계약을 넘기는 포트입니다. 주인은 `PROPERTY( Interface = IMovementConstraintSource )` 를 붙인
     *        `MovementConstraintPort<TOwner> _port{ *this };` 멤버 하나로 계약을 내보낸다(포트 몸통을 클래스마다 다시 쓰지 않는다).
     */
    template <typename TOwner>
    struct MovementConstraintPort final : IMovementConstraintSource
    {
        explicit MovementConstraintPort( TOwner& owner ) noexcept
            : _owner{ owner }
        {
        }

        MovementConstraint readMovementConstraint() const override { return _owner->readMovementConstraint(); }

    private:
        InterfacePortOwner<TOwner> _owner;
    };
} // namespace sw
