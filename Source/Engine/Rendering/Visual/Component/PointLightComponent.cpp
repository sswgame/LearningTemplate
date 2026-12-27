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
        /**
         * @brief 이 TU 의 기본값 모음입니다. 익명 네임스페이스에 상수를 그냥 두면 안 됩니다.
         *        유니티 빌드(CI-*)는 여러 .cpp 를 한 TU 로 합치고, 그러면 세 라이트 컴포넌트의
         *        `kDefaultColor` 가 같은 익명 네임스페이스에서 재정의됩니다(docs/agents/CppStyle.md 의 Internal 규칙).
         */
        struct PointLightComponentInternal
        {
            /// @brief 기본 점광 값입니다. 주광(따뜻한 색)과 구분되도록 차가운 색에서 출발합니다.
            static constexpr SRGBColor kDefaultColor{ 0.55f, 0.75f, 1.0f };
            static constexpr float32   kDefaultIntensity{ 2.0f };
        };
    } // namespace

    PointLightComponent::PointLightComponent( GameObject& owner )
        : LocalShadowLightComponent( owner, shaderslot::kLightTypePoint, PointLightComponentInternal::kDefaultColor, PointLightComponentInternal::kDefaultIntensity )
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
