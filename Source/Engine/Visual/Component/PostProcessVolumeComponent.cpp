#include "pch.h"

#include "Engine/Visual/Component/PostProcessVolumeComponent.h"

#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"

namespace sw
{
    PostProcessVolumeComponent::PostProcessVolumeComponent()
        : _values{}
        , _overrides{}
    {
    }

    void PostProcessVolumeComponent::setSettings( const PostProcessValues& values, const PostProcessOverrides& overrides )
    {
        _values    = values;
        _overrides = overrides;
    }

    PostProcessValues PostProcessVolumeComponent::resolveAt( const ComponentRegistry& registry, const float3& position, const PostProcessValues& base )
    {
        PostProcessValues values = base;
        BlendVolumeComponent::blendAt( registry.getAll<PostProcessVolumeComponent>(), position, [&values]( const PostProcessVolumeComponent& volume, float32 weight )
        { PostProcessValues::blendOverrides( values, volume._values, volume._overrides, weight ); } );
        return values;
    }
} // namespace sw
