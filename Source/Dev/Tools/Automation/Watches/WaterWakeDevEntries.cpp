#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Engine/World/Environment/Water/WaterWakeComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @struct WaterWakeDevEntries @brief 항적 원천의 감시 값입니다. */
    REFLECT()
    struct WaterWakeDevEntries final : DevEntryExtension<WaterWakeDevEntries, WaterWakeComponent>
    {
        REFLECT_BODY();

        /** @brief 대상이 이번에 그리기 값을 내면 true 입니다. 렌더러가 받는 목록(`collectDrawData`)으로 판정한다. */
        FUNCTION( Watch = "Water.WakeOnSurface", Tooltip = "1 while the wake source on target is close enough to a water surface to leave a wake when it moves" )
        bool isOnWaterSurface() const
        {
            const GameObjectManager* const pManager = getTarget().getOwner().getManager();
            if ( pManager == nullptr )
                return false;
            vector<WaterWakeDrawData> listSource;
            WaterWakeComponent::collectDrawData( *pManager, listSource );
            for ( const WaterWakeDrawData& source : listSource )
            {
                if ( source._key == getTarget().getComponentID() )
                    return true;
            }
            return false;
        }
    };
} // namespace sw

#include "WaterWakeDevEntries.cpp.gen.inl"
