#include "pch.h"

#include "Engine/Rendering/Graphics/Material/MaterialTextureLoad.h"

#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"

namespace sw
{
    bool MaterialTextureLoad::request( TextureCache& textures, string_view assetPath )
    {
        if ( string_view( _path ) == assetPath )
            return false;
        reset();
        _path = assetPath;
        if ( assetPath.empty() == false )
            _load = textures.request( assetPath, TaskExecutionThread::Worker, TextureStreamingGroup::Streamable );
        return true;
    }

    void MaterialTextureLoad::reset()
    {
        _load.reset();
        _path.clear();
    }

    optional<string> MaterialTextureLoad::takeFailure()
    {
        if ( _load.hasFailed() == false )
            return nullopt;
        optional<string> failure{ _load.getError() };
        _load.reset();
        return failure;
    }

    bool MaterialTextureLoad::isAwaitingColorSpace() const
    {
        return Texture2D::isAwaitingColorSpace( _path, findTexture() );
    }

    const Texture2D* MaterialTextureLoad::findTexture() const
    {
        return _load.isValid() && _load.hasFailed() == false ? _load.getOperation()->getTexture() : nullptr;
    }

    RHITextureSRVIndex MaterialTextureLoad::getStableSRV() const
    {
        return _load.isValid() ? _load.getOperation()->getStableSRV() : kInvalidDescriptorIndex;
    }
} // namespace sw
