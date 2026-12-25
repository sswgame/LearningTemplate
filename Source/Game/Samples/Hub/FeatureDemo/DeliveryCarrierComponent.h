/**
 * @file DeliveryCarrierComponent.h
 * @brief 배달 화물을 싣고 가는 오브젝트(동료 · 수레)의 빠르기와 화물 손상 값입니다. 검은사막의 운송 수단 고르기를 빌렸다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/ParcelTracker.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @class DeliveryCarrierComponent @brief 값만 든 컴포넌트입니다. 의뢰에 싣는 쪽은 `CommerceDemoComponent` 입니다. */
    REFLECT( Category = "FeatureDemo", DisplayName = "Delivery Carrier", Tooltip = "Companion or cart that hauls delivery cargo" )
    class DeliveryCarrierComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit DeliveryCarrierComponent( GameObject& owner );

        /** @brief 이 오브젝트 이름과 값으로 만든 운반자 정의입니다. */
        DeliveryCarrierDef makeDef() const;

    private:
        PROPERTY( Category = "Carrier", DisplayName = "Walk Speed", Min = 0, Tooltip = "Meters per second" )
        float32 _walkSpeed{ 2.0f };
        PROPERTY( Category = "Carrier", DisplayName = "Run Speed", Min = 0, Tooltip = "Meters per second" )
        float32 _runSpeed{ 4.0f };
        PROPERTY( Category = "Carrier", DisplayName = "Run Impact Per Meter", Min = 0, Tooltip = "Cargo damage per meter while running" )
        float32 _runImpact{ 0.0f };
    };
} // namespace sw
