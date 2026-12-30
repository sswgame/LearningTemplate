#include "pch.h"

#include "Core/Math/OrientationUtil.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/PortalLauncherComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct PortalLauncherDevEntries
     * @brief `PortalLauncherComponent` 의 개발 명령 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct PortalLauncherDevEntries final : DevEntryExtension<PortalLauncherDevEntries, PortalLauncherComponent>
    {
        REFLECT_BODY();

        /** @brief 요 · 피치(도, 피치는 위가 +)로 @p portal(0 · 1)을 쏩니다. 면에 놓았으면 true 입니다. */
        FUNCTION( DevCommand = "portalgun.shoot", Tooltip = "portal(0|1) yawDegrees pitchDegrees" )
        bool shoot( int32 portal, float32 yawDegree, float32 pitchDegree )
        {
            return ReflectedMethod<bool( int32, const float3& )>::call( getTarget(), "shootDirection", portal, OrientationUtil::computeLookDirection( yawDegree * MathUtil::kDegreeToRadian, pitchDegree * MathUtil::kDegreeToRadian ) );
        }
    };
} // namespace sw

#include "PortalLauncherDevEntries.cpp.gen.inl"
