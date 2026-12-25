#include "pch.h"

#include "Engine/Rendering/Visual/Component/PostProcessVolumeComponent.h"

#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

namespace sw
{
    void PostProcessVolumeComponent::setSettings( const PostProcessSettings& values, const PostProcessOverrides& overrides )
    {
        _values    = values;
        _overrides = overrides;
    }

    PostProcessSettings PostProcessVolumeComponent::resolveAt( const ComponentRegistry& registry, const float3& position, const PostProcessSettings& base )
    {
        PostProcessSettings values = base;
        BlendVolumeComponent::blendAt( registry.getAll<PostProcessVolumeComponent>(), position, [&values]( const PostProcessVolumeComponent& volume, float32 weight )
        { PostProcessSettings::blendOverrides( values, volume._values, volume._overrides, weight ); } );
        return values;
    }
} // namespace sw
