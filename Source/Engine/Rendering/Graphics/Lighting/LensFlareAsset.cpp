#include "pch.h"

#include "Engine/Rendering/Graphics/Lighting/LensFlareAsset.h"

#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    void LensFlareAsset::validate( ValidationContext& context ) const
    {
        if ( _listElement.empty() )
        {
            context.addError( "LensFlareAsset.NoElements", "the lens flare has no elements - lights using it draw no flare" );
            return;
        }
        for ( const LensFlareElement& element : _listElement )
        {
            const bool bImage = element._shape == LensFlareShape::Image;
            if ( bImage != element._texture.isSet() )
            {
                context.addError( "LensFlareAsset.TextureMismatch", bImage ? "an Image element has no _texture" : "a procedural element has a _texture (only Image elements read one)" );
                return;
            }
        }
    }
} // namespace sw

namespace sw
{
    SW_SHARED_ASSET_CACHE( LensFlareAsset, LensFlareAsset, LensFlareAsset::kAssetType.withLoader( AssetTypeLoader::of<LensFlareAsset>( MemoryTag::RenderCPU ) ) );
} // namespace sw
