#include "pch.h"

#include "Core/Math/OrientationUtil.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/ForceGrabComponent.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct ForceGrabDevEntries
     * @brief `ForceGrabComponent` 의 개발 명령 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct ForceGrabDevEntries final : DevEntryExtension<ForceGrabDevEntries, ForceGrabComponent>
    {
        REFLECT_BODY();

        /** @brief 요 · 피치(도)로 한 번 씁니다. 쥐고 있으면 던지고, 아니면 광선이 맞힌 동적 강체를 끌기 시작합니다. 무엇을 했으면 true 입니다. */
        FUNCTION( DevCommand = "gravitygun.use", Tooltip = "yawDegrees pitchDegrees" )
        bool use( float32 yawDegree, float32 pitchDegree )
        {
            return ReflectedMethod<bool( const float3& )>::call( getTarget(), "useDirection", OrientationUtil::computeLookDirection( yawDegree * MathUtil::kDegreeToRadian, pitchDegree * MathUtil::kDegreeToRadian ) );
        }
    };
} // namespace sw

#include "ForceGrabDevEntries.cpp.gen.inl"
