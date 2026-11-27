#include "pch.h"

#include "Engine/Visual/Component/RectLightComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Graphics/Shader/Binding/GPULight.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"

namespace sw
{
    namespace
    {
        /** @brief 이 TU 의 기본값 모음입니다(유니티 빌드에서 다른 라이트의 `kDefaultColor` 와 겹치지 않게 — docs/agents/CppStyle.md 의 Internal 규칙). */
        struct RectLightComponentInternal
        {
            /// @brief 기본 면광원 값입니다. 사무실 형광판처럼 조금 따뜻한 흰색이고, 크기는 1 m 정사각형이다.
            static constexpr float3  kDefaultColor{ 1.0f, 0.95f, 0.85f };
            static constexpr float32 kDefaultIntensity{ 8.0f };
            static constexpr float32 kDefaultSize{ 1.0f };
            static constexpr float32 kDefaultRadius{ 8.0f };
            /// @brief 반경의 하한(m)입니다. 0 은 셰이더의 창 함수가 0 으로 나누는 자리라 점광과 같은 값으로 막는다.
            static constexpr float32 kMinRadius{ 0.01f };
            /// @brief LTC 표가 붙지 않은 원소의 표 자리입니다(셰이더가 그 빛을 0 으로 본다).
            static constexpr float32 kNoTable{ -1.0f };
        };
    } // namespace

    static_assert( static_cast<uint32>( LightKind::Rect ) == shaderslot::kLightTypeRect, "LightKind::Rect 는 셰이더의 면광원 종류 값과 같아야 한다" );

    RectLightComponent::RectLightComponent()
        : LightComponent( shaderslot::kLightTypeRect, RectLightComponentInternal::kDefaultColor, RectLightComponentInternal::kDefaultIntensity )
        , _sourceWidth{ RectLightComponentInternal::kDefaultSize }
        , _sourceHeight{ RectLightComponentInternal::kDefaultSize }
        , _radius{ RectLightComponentInternal::kDefaultRadius }
        , _bTwoSided{ SW_FALSE }
        , _reservedRectLight{ 0 }
    {
    }

    void RectLightComponent::setSourceWidth( float32 width )
    {
        _sourceWidth = MathUtil::max( width, kMinSourceSize );
        onPropertyChanged( hashed_string( "_sourceWidth" ) );
    }

    void RectLightComponent::setSourceHeight( float32 height )
    {
        _sourceHeight = MathUtil::max( height, kMinSourceSize );
        onPropertyChanged( hashed_string( "_sourceHeight" ) );
    }

    void RectLightComponent::setRadius( float32 radius )
    {
        _radius = MathUtil::max( radius, RectLightComponentInternal::kMinRadius );
        onPropertyChanged( hashed_string( "_radius" ) );
    }

    void RectLightComponent::setTwoSided( bool bTwoSided )
    {
        _bTwoSided = bTwoSided ? SW_TRUE : SW_FALSE;
        onPropertyChanged( hashed_string( "_bTwoSided" ) );
    }

    float3 RectLightComponent::getLightDirection() const
    {
        return computeLightDirection( float3::Forward );
    }

    void RectLightComponent::writeGPULightKindProperties( GPULight& outLight ) const
    {
        const float3 position   = getLightPosition();
        const float3 normal     = getLightDirection();
        const float3 widthWorld = computeLightDirection( float3::UnitX );
        // 부모 배율이 고르지 않으면 돌린 X 가 노멀과 직각이 아닐 수 있다. 셰이더는 높이 축을 cross( 노멀, 너비 축 ) 으로 만들므로 여기서 직각으로 맞춘다.
        const float3  widthAxis  = ( widthWorld - normal * widthWorld.dot( normal ) ).normalizeOr( normal.cross( float3::Up ).normalizeOr( float3::UnitX, MathUtil::kEpsilon ), MathUtil::kEpsilon );
        const float32 halfWidth  = MathUtil::max( _sourceWidth, kMinSourceSize ) * 0.5f;
        const float32 halfHeight = MathUtil::max( _sourceHeight, kMinSourceSize ) * 0.5f;
        // 경계 구는 사각형에서 반경 안의 모든 점을 덮는다 — 라이트 그리드 · 빛 고르기가 점광과 같은 식으로 본다.
        const float32 boundRadius  = _radius + MathUtil::sqrt( halfWidth * halfWidth + halfHeight * halfHeight );
        outLight._positionRadius   = float4{ position._x, position._y, position._z, boundRadius };
        outLight._directionType._x = normal._x;
        outLight._directionType._y = normal._y;
        outLight._directionType._z = normal._z;
        outLight._params           = float4{ 0.0f, halfHeight, isTwoSided() ? 1.0f : 0.0f, RectLightComponentInternal::kNoTable };
        outLight._extra            = float4{ widthAxis._x, widthAxis._y, widthAxis._z, halfWidth };
    }
} // namespace sw
