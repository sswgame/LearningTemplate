#include "pch.h"

#include "Engine/Rendering/Graphics/View/RenderViewMode.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    bool RenderViewModeInfo::isValidMode( int32 value )
    {
        return 0 <= value && value < static_cast<int32>( RenderViewMode::Count );
    }

    const RenderViewModeInfo& RenderViewModeInfo::find( RenderViewMode viewMode )
    {
        return EnumNameCache::getEnumData<RenderViewModeInfo>( viewMode );
    }

    RenderViewMode RenderViewModeInfo::getPipelineMode( RenderViewMode viewMode )
    {
        const RenderViewModeInfo& info               = find( viewMode );
        const bool                bSamePipelineAsLit = info._pShaderDefine == nullptr && info._bWireframe == false && info._bAdditiveNoDepth == false && info._bOverlay == false;
        return bSamePipelineAsLit ? RenderViewMode::Lit : viewMode;
    }
} // namespace sw
