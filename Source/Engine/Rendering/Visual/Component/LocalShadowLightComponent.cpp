#include "pch.h"

#include "Engine/Rendering/Visual/Component/LocalShadowLightComponent.h"

namespace sw
{
    LocalShadowLightComponent::LocalShadowLightComponent( GameObject& owner, uint32 lightType, const SRGBColor& defaultColor, float32 defaultIntensity )
        : ShadowCastingLightComponent( owner, lightType, defaultColor, defaultIntensity, false, LightShadowSettings{} )
    {
    }

    void LocalShadowLightComponent::setCookieTexturePath( string_view path )
    {
        _cookieTexturePath = path;
        onPropertyChanged( SW_PROPERTY_NAME( LocalShadowLightComponent, _cookieTexturePath ) );
    }
} // namespace sw
