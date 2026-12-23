#include "pch.h"

#include "Engine/Rendering/Visual/Component/ShadowCastingLightComponent.h"

namespace sw
{
    ShadowCastingLightComponent::ShadowCastingLightComponent( GameObject& owner, uint32 lightType, const SRGBColor& defaultColor, float32 defaultIntensity, bool bDefaultCastShadow,
                                                              const LightShadowSettings& defaultShadowSettings )
        : LightComponent( owner, lightType, defaultColor, defaultIntensity )
        , _shadowSettings{ defaultShadowSettings }
        , _bCastShadow{ bDefaultCastShadow ? SW_TRUE : SW_FALSE }
        , _reservedShadowCastingLight{ 0 }
    {
    }

    void ShadowCastingLightComponent::setShadowSettings( const LightShadowSettings& settings )
    {
        _shadowSettings = settings.makeClamped();
        onPropertyChanged( hashed_string( "_shadowSettings" ) );
    }

    void ShadowCastingLightComponent::setCastShadow( bool bCastShadow )
    {
        _bCastShadow = bCastShadow ? SW_TRUE : SW_FALSE;
        onPropertyChanged( hashed_string( "_bCastShadow" ) );
    }
} // namespace sw
