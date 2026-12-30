#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Gameplay/Vehicle/VehicleDamageComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct VehicleDamageDevEntries
     * @brief `VehicleDamageComponent` 의 개발 명령 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct VehicleDamageDevEntries final : DevEntryExtension<VehicleDamageDevEntries, VehicleDamageComponent>
    {
        REFLECT_BODY();

        /** @brief 이름이 @p partName 인 자식 부위에 피해를 줍니다. 그런 부위가 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( DevCommand = "vehicle.damage", Tooltip = "Damage the named part of the vehicle on the object" )
        bool damagePart( const hashed_string& partName, float32 amount )
        {
            vector<GameObject*> listChild;
            getTarget().getOwner().getChildren( listChild );
            for ( GameObject* pChild : listChild )
            {
                VehiclePartComponent* pPart = pChild->getName() == partName ? pChild->getComponent<VehiclePartComponent>() : nullptr;
                if ( pPart == nullptr )
                    continue;
                ReflectedMethod<void( VehiclePartComponent&, float32 )>::call( getTarget(), "damage", *pPart, amount );
                return true;
            }
            return false;
        }
    };
} // namespace sw

#include "VehicleDamageDevEntries.cpp.gen.inl"
