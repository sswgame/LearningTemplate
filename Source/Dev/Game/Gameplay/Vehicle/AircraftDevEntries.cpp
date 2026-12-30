#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/AircraftComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct AircraftDevEntries
     * @brief `AircraftComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct AircraftDevEntries final : DevEntryExtension<AircraftDevEntries, AircraftComponent>
    {
        REFLECT_BODY();

        /** @brief 지금 대기 속력(m/s)입니다. */
        FUNCTION( Watch = "Aircraft.Airspeed", Tooltip = "Speed of the aircraft body in m/s" )
        float32 getAirspeed() const
        {
            const RigidBodyComponent* pBody = getTarget().getOwner().getComponent<RigidBodyComponent>();
            return pBody != nullptr ? pBody->getLinearVelocity().getLength() : 0.0f;
        }
    };
} // namespace sw

#include "AircraftDevEntries.cpp.gen.inl"
