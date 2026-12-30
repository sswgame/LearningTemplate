#include "pch.h"

#include "Engine/Rendering/Visual/Component/PostProcessVolumeComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

namespace sw
{
    bool PostProcessVolumeComponent::isOverridden( const PropertyName& valueName ) const
    {
        return VectorUtil::contains( _listOverride, valueName.get() );
    }

    void PostProcessVolumeComponent::setSettings( const PostProcessSettings& values, const vector<PropertyName>& listOverride )
    {
        _values = values;
        _listOverride.clear();
        for ( const PropertyName& valueName : listOverride )
        {
            _listOverride.push_back( valueName.get() );
        }
    }

    PostProcessSettings PostProcessVolumeComponent::resolveAt( const ComponentRegistry& registry, const float3& position, const PostProcessSettings& base )
    {
        PostProcessSettings values = base;
        BlendVolumeComponent::blendAt( registry.getAll<PostProcessVolumeComponent>(), position, [&values]( const PostProcessVolumeComponent& volume, float32 weight )
        {
            const bool bScaled = volume._gainScale != float3{ 1.0f, 1.0f, 1.0f } || volume._saturationScale != 1.0f;
            if ( bScaled == false )
            {
                PostProcessSettings::blendOverrides( values, volume._values, volume._listOverride, weight );
                return;
            }
            PostProcessSettings scaled = volume._values;
            scaled._colorGain._x *= volume._gainScale._x;
            scaled._colorGain._y *= volume._gainScale._y;
            scaled._colorGain._z *= volume._gainScale._z;
            scaled._saturation *= volume._saturationScale;
            PostProcessSettings::blendOverrides( values, scaled, volume._listOverride, weight );
        } );
        return values;
    }

    void PostProcessVolumeComponent::setGradeScale( const float3& gain, float32 saturation )
    {
        _gainScale       = gain;
        _saturationScale = saturation;
    }
} // namespace sw
