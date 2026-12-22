#include "pch.h"

#include "Engine/Rendering/Visual/Component/LocalShadowLightComponent.h"

namespace sw
{
    LocalShadowLightComponent::LocalShadowLightComponent( uint32 lightType, const SRGBColor& defaultColor, float32 defaultIntensity )
        : ShadowCastingLightComponent( lightType, defaultColor, defaultIntensity, false, LightShadowSettings{} )
    {
    }

    void LocalShadowLightComponent::setCookieTexturePath( string_view path )
    {
        _cookieTexturePath = path;
        onPropertyChanged( hashed_string( "_cookieTexturePath" ) );
    }
} // namespace sw
