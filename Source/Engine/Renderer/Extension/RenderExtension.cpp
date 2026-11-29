#include "pch.h"

#include "Core/Math/Color.h"

#include "Engine/Graphics/RHI/RHIConstants.h"
#include "Engine/Graphics/RHI/RHIPipelineStateDesc.h"
#include "Engine/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Renderer/Extension/IRenderExtension.h"

namespace sw
{
    ExtensionConstant ExtensionConstant::fromSRGB( hashed_string name, const float4& srgb )
    {
        return ExtensionConstant{ std::move( name ), Color::decodeSRGB( srgb ) };
    }

    RHIPipelineStateDesc ExtensionProgramDesc::makePSODesc( RHIFormat colorFormat, bool bDepthTest ) const
    {
        RHIPipelineStateDesc desc{};
        desc._vertexShaderPath   = _shaderPath;
        desc._pixelShaderPath    = _shaderPath;
        desc._vertexEntryPoint   = string( ShaderStageInfo::resolveEntryPoint( string_view{}, ShaderStage::Vertex ) );
        desc._pixelEntryPoint    = string( ShaderStageInfo::resolveEntryPoint( string_view{}, ShaderStage::Pixel ) );
        desc._numRenderTargets   = 1;
        desc._arrRTVFormat[0]    = colorFormat;
        desc._depthStencilFormat = bDepthTest ? constant::render::kDepthStencilFormat : RHIFormat::Unknown;
        RenderState& state       = desc._renderState;
        state._bEnableDepthTest  = bDepthTest ? SW_TRUE : SW_FALSE;
        state._bEnableDepthWrite = ( bDepthTest && _bDepthWrite ) ? SW_TRUE : SW_FALSE;
        state._cullMode          = _bCullBack ? CullMode::Back : CullMode::None;
        if ( _bBlend )
            state.setAllBlendTargets( BlendTargetState::makePremultipliedAlpha() );
        return desc;
    }
} // namespace sw
