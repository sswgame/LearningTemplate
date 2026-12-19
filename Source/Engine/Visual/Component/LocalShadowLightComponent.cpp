#include "pch.h"

#include "Engine/Visual/Component/LocalShadowLightComponent.h"

namespace sw
{
    LocalShadowLightComponent::LocalShadowLightComponent( uint32 lightType, const SRGBColor& defaultColor, float32 defaultIntensity )
        : LightComponent( lightType, defaultColor, defaultIntensity )
        , _bCastShadow{ SW_FALSE }
        , _reservedLocalShadowLight{ 0 }
    {
    }

    void LocalShadowLightComponent::setShadowSettings( const LightShadowSettings& settings )
    {
        _shadowSettings = settings.makeClamped();
        onPropertyChanged( hashed_string( "_shadowSettings" ) );
    }

    void LocalShadowLightComponent::setCookieTexturePath( string_view path )
    {
        _cookieTexturePath = path;
        onPropertyChanged( hashed_string( "_cookieTexturePath" ) );
    }

    void LocalShadowLightComponent::setCastShadow( bool bCastShadow )
    {
        _bCastShadow = bCastShadow ? SW_TRUE : SW_FALSE;
        onPropertyChanged( hashed_string( "_bCastShadow" ) );
    }
} // namespace sw
