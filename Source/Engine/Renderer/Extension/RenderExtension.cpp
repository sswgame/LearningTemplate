#include "pch.h"

#include "Core/Math/Color.h"

#include "Engine/Graphics/RHI/RHIConstants.h"
#include "Engine/Graphics/RHI/RHIPipelineStateDesc.h"
#include "Engine/Renderer/Extension/IRenderExtension.h"

namespace sw
{
    ExtensionConstant ExtensionConstant::fromSRGB( hashed_string name, const float4& srgb )
    {
        return ExtensionConstant{ std::move( name ), Color::decodeSRGB( srgb ) };
    }

    RHIPipelineStateDesc ExtensionProgramDesc::makePSODesc( RHIFormat colorFormat, bool bDepthTest ) const
    {
        RHIPipelineStateDesc desc = RHIPipelineStateDesc::makeFullScreen( _shaderPath, colorFormat, 1 );
        if ( bDepthTest )
            desc._depthStencilFormat = constant::render::kDepthStencilFormat;
        RenderState& state       = desc._renderState;
        state._bEnableDepthTest  = bDepthTest ? SW_TRUE : SW_FALSE;
        state._bEnableDepthWrite = ( bDepthTest && _bDepthWrite ) ? SW_TRUE : SW_FALSE;
        state._cullMode          = _bCullBack ? CullMode::Back : CullMode::None;
        if ( _bBlend )
            state.setAllBlendTargets( BlendTargetState::makePremultipliedAlpha() );
        return desc;
    }
} // namespace sw
