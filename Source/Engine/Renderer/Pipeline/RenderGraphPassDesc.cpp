#include "pch.h"

#include "Engine/Renderer/Pipeline/RenderGraphPassDesc.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/Color.h"

#include "Engine/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Graphics/RHI/RHIRenderPassInfo.h"
#include "Engine/Graphics/Shader/Reflection/ShaderReflectionData.h"

namespace sw
{
    RHIAttachmentOps RenderPassAttachment::getOps() const
    {
        return RHIAttachmentOps{ _bClearColorSRGB != 0 ? Color::decodeSRGB( _clearColor ) : _clearColor, _clearDepth, _clearStencil, _loadOp, _storeOp };
    }

    uint32 RenderGraphPassDesc::collectColorOutputFormats( const vector<RenderPassAttachment>& listAttachment, RHIFormat* pOutFormat, uint32 capacity, uint32 fallbackCount ) const
    {
        if ( _listOutput.empty() )
            return fallbackCount;

        uint32 colorCount{ 0 };
        for ( const hashed_string& outName : _listOutput )
        {
            if ( colorCount >= capacity )
                break;
            if ( outName == getSwapchainOutputName() )
            {
                if ( pOutFormat != nullptr )
                    pOutFormat[colorCount] = RHIFormat::Unknown;
                ++colorCount;
                continue;
            }
            for ( const RenderPassAttachment& attachment : listAttachment )
            {
                if ( attachment._name != outName )
                    continue;
                if ( RHIFormatInfo::isDepth( attachment._format ) == false )
                {
                    if ( pOutFormat != nullptr )
                        pOutFormat[colorCount] = attachment._format;
                    ++colorCount;
                }
                break;
            }
        }
        return colorCount;
    }

    bool RenderGraphPassDesc::validateNamedPassCBParams( const vector<ShaderVariableInfo>& listPassCbMember ) const
    {
        // C++ 가 채우는 칸 — 차례는 `FrameRecorder::executeFullscreenPass` 와 같지만 이름으로 넣으니 차례는 보지 않는다.
        vector<hashed_string> listFilled;
        for ( const ResolvedAttachment& input : _listResolvedInput )
        {
            listFilled.push_back( input._indexConstant );
        }
        if ( _listResolvedColorOutput.empty() == false && _listResolvedColorOutput[0]._historyResource.empty() == false )
            listFilled.push_back( _listResolvedColorOutput[0]._indexConstant );
        for ( const RenderPassValue& value : _listValue )
        {
            listFilled.push_back( value._resolvedConstant );
        }

        const ShaderVariableInfo* pMarker = nullptr;
        for ( const ShaderVariableInfo& member : listPassCbMember )
        {
            if ( member._name == shaderslot::kPassUserParamsBegin )
                pMarker = &member;
        }
        const auto isUserParam = [pMarker]( const ShaderVariableInfo& member )
        { return pMarker != nullptr && member._offset > pMarker->_offset; };

        bool bMatch = true;
        for ( const hashed_string& name : listFilled )
        {
            bool bDeclared = false;
            for ( const ShaderVariableInfo& member : listPassCbMember )
            {
                bDeclared = bDeclared || ( isUserParam( member ) && hashed_string( member._name.c_str() ) == name );
            }
            if ( bDeclared )
                continue;
            SW_LOG_ERROR_ID( "RenderGraphPassDesc.NamedPassCBParamUndeclared",
                             "Fullscreen pass '%#' fills '%#' but its shader declares no such field after %# (SW_PASS_CB_USER_PARAMS) - the value is dropped", _name, name.c_str(),
                             shaderslot::kPassUserParamsBegin );
            bMatch = false;
        }
        for ( const ShaderVariableInfo& member : listPassCbMember )
        {
            if ( isUserParam( member ) == false || VectorUtil::contains( listFilled, hashed_string( member._name.c_str() ) ) )
                continue;
            SW_LOG_ERROR_ID( "RenderGraphPassDesc.NamedPassCBParamUnfilled",
                             "Fullscreen pass '%#' does not fill shader field '%#' (SW_PASS_CB_USER_PARAMS) - it always reads 0; add the input, history or value to the pass", _name, member._name.c_str() );
            bMatch = false;
        }
        return bMatch;
    }
} // namespace sw
