#include "pch.h"

#include "Engine/Rendering/Graphics/View/DepthOfFieldSettings.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Foundation/Reflection/PropertyRoleUtil.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    DepthOfFieldSettings DepthOfFieldSettings::blend( const DepthOfFieldSettings& from, const DepthOfFieldSettings& to, float32 weight )
    {
        DepthOfFieldSettings values = PropertyRoleUtil::blendValues( from, to, weight, engine::EngineScopeUtil::getSubsystem<TypeRegistry>() );
        // 흐림은 구경(초점 길이 / f 값)에 비례하므로 f 값의 역수를 섞는다. 0 은 역수 0(핀홀)이라 켜고 끄는 블렌드가 점점 흐려지고 점점 맑아진다.
        const float32 fromOpening = from._aperture > 0.0f ? 1.0f / from._aperture : 0.0f;
        const float32 toOpening   = to._aperture > 0.0f ? 1.0f / to._aperture : 0.0f;
        const float32 opening     = MathUtil::lerp( fromOpening, toOpening, weight );
        values._aperture          = opening > 0.0f ? 1.0f / opening : 0.0f;
        return values;
    }
} // namespace sw
