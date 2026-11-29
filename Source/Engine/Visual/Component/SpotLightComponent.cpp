#include "pch.h"

#include "Engine/Visual/Component/SpotLightComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Graphics/Shader/Binding/GPULight.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 이 TU 의 기본값 모음입니다. 익명 네임스페이스에 상수를 그냥 두면 안 됩니다.
         *        유니티 빌드(CI-*)는 여러 .cpp 를 한 TU 로 합치고, 그러면 세 라이트 컴포넌트의
         *        `kDefaultColor` 가 같은 익명 네임스페이스에서 재정의됩니다(docs/agents/CppStyle.md 의 Internal 규칙).
         */
        struct SpotLightComponentInternal
        {
            /// @brief 기본 스포트 값입니다. 점광(차가운 색) · 주광(따뜻한 색)과 구분되도록 중간 색에서 출발합니다.
            static constexpr float3  kDefaultColor{ 1.0f, 0.95f, 0.7f };
            static constexpr float32 kDefaultIntensity{ 3.0f };
            static constexpr float32 kDefaultRadius{ 8.0f };
            /// @brief 기본 원뿔 각도입니다. 안쪽 15도, 바깥 30도(라디안).
            static constexpr float32 kDefaultInnerCone{ 0.262f };
            static constexpr float32 kDefaultOuterCone{ 0.524f };
            /// @brief 원뿔 반각의 상한입니다. 90도를 넘으면 원뿔이 뒤집혀 "빛이 뒤로도 나갑니다".
            static constexpr float32 kMaxConeAngle{ 1.5533f }; // 89도
        };
    } // namespace

    SpotLightComponent::SpotLightComponent()
        : LightComponent( shaderslot::kLightTypeSpot, SpotLightComponentInternal::kDefaultColor, SpotLightComponentInternal::kDefaultIntensity )
        , _radius{ SpotLightComponentInternal::kDefaultRadius }
        , _innerConeAngle{ Radians::fromRadians( SpotLightComponentInternal::kDefaultInnerCone ) }
        , _outerConeAngle{ Radians::fromRadians( SpotLightComponentInternal::kDefaultOuterCone ) }
        , _shadowSettings{}
        , _cookieTexturePath{}
        , _bCastShadow{ SW_FALSE }
        , _reservedSpotLight{ 0 }
    {
    }

    void SpotLightComponent::setShadowSettings( const LightShadowSettings& settings )
    {
        _shadowSettings                      = settings;
        _shadowSettings._sourceSize          = MathUtil::max( settings._sourceSize, 0.0f );
        _shadowSettings._contactShadowLength = MathUtil::max( settings._contactShadowLength, 0.0f );
        onPropertyChanged( hashed_string( "_shadowSettings" ) );
    }

    void SpotLightComponent::setCookieTexturePath( string_view path )
    {
        _cookieTexturePath = path;
        onPropertyChanged( hashed_string( "_cookieTexturePath" ) );
    }

    void SpotLightComponent::setCastShadow( bool bCastShadow )
    {
        _bCastShadow = bCastShadow ? SW_TRUE : SW_FALSE;
        onPropertyChanged( hashed_string( "_bCastShadow" ) );
    }

    void SpotLightComponent::setRadius( float32 radius )
    {
        // 반경 0 은 셰이더에서 0 으로 나누는 자리다. 아주 작은 값으로 막는다.
        _radius = MathUtil::max( radius, 0.01f );
        onPropertyChanged( hashed_string( "_radius" ) );
    }

    void SpotLightComponent::setInnerConeAngle( float32 radians )
    {
        // 안쪽이 바깥쪽보다 크면 감쇠 분모가 음수가 되어 원뿔이 뒤집힌다. 여기서 자른다.
        _innerConeAngle = Radians::fromRadians( MathUtil::clamp( radians, 0.0f, _outerConeAngle.radians() ) );
        onPropertyChanged( hashed_string( "_innerConeAngle" ) );
    }

    void SpotLightComponent::setOuterConeAngle( float32 radians )
    {
        _outerConeAngle = Radians::fromRadians( MathUtil::clamp( radians, 0.0f, SpotLightComponentInternal::kMaxConeAngle ) );
        if ( _innerConeAngle > _outerConeAngle )
            _innerConeAngle = _outerConeAngle;
        onPropertyChanged( hashed_string( "_outerConeAngle" ) );
    }

    float3 SpotLightComponent::getLightDirection() const
    {
        return computeLightDirection( float3::Forward );
    }

    void SpotLightComponent::writeGPULightKindProperties( GPULight& outLight ) const
    {
        const float3 position      = getLightPosition();
        const float3 direction     = getLightDirection();
        outLight._positionRadius   = float4{ position._x, position._y, position._z, _radius };
        outLight._directionType._x = direction._x;
        outLight._directionType._y = direction._y;
        outLight._directionType._z = direction._z;
        // 원뿔은 코사인으로 보낸다. 셰이더가 픽셀마다 acos 를 하지 않게 하려는 것이다.
        outLight._params._y = MathUtil::cos( _outerConeAngle.radians() );
        outLight._params._z = MathUtil::cos( _innerConeAngle.radians() );
        _shadowSettings.writeGPULightProperties( outLight );
    }
} // namespace sw
