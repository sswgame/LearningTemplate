#include "pch.h"

#include "Engine/Rendering/Renderer/Extension/IRenderExtension.h"

#include "Core/Log/Logger.h"
#include "Core/Math/Color.h"

#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/Rendering/Renderer/Extension/FrameExtensionPasses.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameGraphExecutor.h"
#include "Engine/Rendering/Renderer/Frame/FramePassContext.h"

namespace sw
{
    bool ExtensionDrawCollector::add( const ExtensionDrawElement& element )
    {
        if ( element._mesh.empty() )
        {
            SW_LOG_ERROR_ID( "ExtensionRenderPass.ExtensionDrawElementNo", "Extension draw element has no mesh id - the element is rejected" );
            return false;
        }
        if ( element._instanceCount == 0 || element._instanceCount > ExtensionDrawElement::kMaxInstanceCount )
        {
            SW_LOG_ERROR_ID( "ExtensionRenderPass.ExtensionDrawElementInstance", "Extension draw element '%#' has instance count %# (valid 1..%#) - the element is rejected", element._mesh.c_str(), element._instanceCount,
                             ExtensionDrawElement::kMaxInstanceCount );
            return false;
        }
        _listElement.push_back( element );
        return true;
    }

    bool ExtensionPassContext::drawFullscreen( vector_reference<const ExtensionConstant> listConstant )
    {
        return _pExecutor->drawModuleFullscreen( *_pPassContext, *_pPass, listConstant );
    }

    bool ExtensionPassContext::drawProxyElements( vector_reference<const ExtensionConstant> listConstant )
    {
        return _pExecutor->drawExtensionElements( *_pPassContext, *_pPass, listConstant );
    }

    ExtensionConstant ExtensionConstant::fromSRGB( const hashed_string& name, const float4& srgb )
    {
        return ExtensionConstant{ name, Color::decodeSRGB( srgb ) };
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
