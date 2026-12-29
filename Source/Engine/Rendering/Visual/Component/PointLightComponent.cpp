#include "pch.h"

#include "Engine/Rendering/Visual/Component/PointLightComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Rendering/Graphics/Shader/Binding/GPULight.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

namespace sw
{
    namespace
    {
        /// @brief 기본 점광 값입니다. 주광(따뜻한 색)과 구분되도록 차가운 색에서 출발합니다.
        constexpr SRGBColor kPointLightDefaultColor{ 0.55f, 0.75f, 1.0f };
        constexpr float32   kPointLightDefaultIntensity{ 2.0f };
    } // namespace

    PointLightComponent::PointLightComponent( GameObject& owner )
        : LocalShadowLightComponent( owner, shaderslot::kLightTypePoint, kPointLightDefaultColor, kPointLightDefaultIntensity )
    {
    }

    void PointLightComponent::setRadius( float32 radius )
    {
        _radius = MathUtil::max( radius, kMinRadius );
        onPropertyChanged( SW_PROPERTY_NAME( PointLightComponent, _radius ) );
    }

    void PointLightComponent::writeGPULightTypeProperties( GPULight& outLight ) const
    {
        const float3 position    = getLightPosition();
        outLight._positionRadius = float4{ position._x, position._y, position._z, _radius };
    }
} // namespace sw
