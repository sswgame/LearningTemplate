/**
 * @file IBodyScaleSource.h
 * @brief 개체마다 다른 몸 크기를 내보내는 리플렉션 인터페이스입니다.
 */
#pragma once

#include "Core/Base/Macros.h"
#include "Core/CoreFwd.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;

    /**
     * @class IBodyScaleSource
     * @brief 이 오브젝트의 몸이 원래 크기의 몇 배인지 답하는 계약입니다. 걷기 애니메이션(속도)과 추적 카메라(오프셋)가 `read` 로 묻습니다.
     * @details 루트의 로컬 배율로 대신하지 않는다 — 원래 크기를 맞추려고 저작한 배율(작은 메시를 2 배로 놓은 프리팹)과 개체 크기를 가릴 수 없다.
     */
    REFLECT( Interface, Category = "Movement", DisplayName = "Body Scale Source", Tooltip = "Contract of components that know how much bigger this body is than its authored size" )
    struct SW_GAME_API IBodyScaleSource
    {
        REFLECT_BODY();

        virtual ~IBodyScaleSource() = default;

        /** @brief 원래 크기에 대한 몸 배율입니다. 0 보다 큽니다. */
        [[nodiscard]] virtual float32 getBodyScale() const = 0;

        /** @brief @p owner 의 몸 배율입니다. 원천이 여럿이면(개체 크기 · 파워업) 곱하고, 없으면 1 입니다. */
        [[nodiscard]] static float32 read( const GameObject& owner );
    };

    /** @brief 주인 @p TOwner 의 공개 `getBodyScale` 로 계약을 넘기는 포트입니다. 주인은 `PROPERTY( Interface = IBodyScaleSource )` 를 붙인 멤버 하나로 내보낸다. */
    template <typename TOwner>
    struct BodyScaleSourcePort final : IBodyScaleSource
    {
        explicit BodyScaleSourcePort( TOwner& owner ) noexcept
            : _owner{ owner }
        {
        }

        [[nodiscard]] float32 getBodyScale() const override { return _owner->getBodyScale(); }

    private:
        InterfacePortOwner<TOwner> _owner;
    };
} // namespace sw
