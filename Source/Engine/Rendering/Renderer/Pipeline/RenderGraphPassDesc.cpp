#include "pch.h"

#include "Engine/Rendering/Renderer/Pipeline/RenderGraphPassDesc.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/Color.h"

#include "Engine/Rendering/Graphics/Core/ShaderSourceAsset.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIRenderPassInfo.h"
#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionData.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"

namespace sw
{
    namespace
    {
        /** @brief 능력 하나가 잇는 칸 셋 — 능력 비트, 장치 칸(`RHICapabilities`), 그 능력을 요구하는 패스 진입점 칸. 새 능력은 여기 한 줄이다. */
        struct RenderPassCapabilityRow
        {
            RenderPassCapability _capability;
            uint8 RHICapabilities::* _pDeviceFlag;
            string RenderGraphPassDesc::* _pEntryPoint;
        };

        // 네이티브 bindless 를 요구하는 패스는 없다. 컴퓨트 구현(`_implementation="Compute"`)은 에뮬 백엔드에서 같은 패스의 픽셀 구현이 돌고,
        // 이름 바인딩 패스(풀스크린 · 컴퓨트)는 에뮬에서 머티리얼 칸 띠를 빌린다(`executeFullscreenPass`(NamedFullscreenPassExecutor.cpp)).
        const RenderPassCapabilityRow kArrCapabilityRow[] = {
            {     RenderPassCapability::GeometryStage,      &RHICapabilities::_bGeometryStage, &RenderGraphPassDesc::_geometryEntryPoint},
            {RenderPassCapability::TessellationStages, &RHICapabilities::_bTessellationStages,     &RenderGraphPassDesc::_hullEntryPoint},
        };
    } // namespace

    RHIAttachmentOps RenderPassAttachment::getOps() const
    {
        return RHIAttachmentOps{ _bClearColorSRGB != 0 ? Color::decodeSRGB( _clearColor ) : _clearColor, _clearDepth, _clearStencil, _loadOp, _storeOp, static_cast<uint8>( _sampleCount ) };
    }

    bool RenderPassAttachment::isDepth() const
    {
        return RHIFormatInfo::isDepth( _format );
    }

    RenderGraphPassDesc::RenderGraphPassDesc()
        : _bTemporalJitter{ SW_FALSE }
        , _bSuspendRenderPass{ SW_FALSE }
        , _bSelectable{ SW_FALSE }
        , _bConsumed{ SW_FALSE }
        , _bDrawsOverEarlierPass{ SW_FALSE }
        , _reservedPassFlags{ 0 }
    {
    }

    bool RenderGraphPassDesc::canDiscardAttachment( const hashed_string& name ) const
    {
        return name.empty() == false && VectorUtil::contains( _listDiscardedAttachment, name );
    }

    bool RenderGraphPassDesc::usesAttachmentAsTarget( const hashed_string& name ) const
    {
        return name.empty() == false && ( VectorUtil::contains( _listOutput, name ) || _depthAttachment == name );
    }

    void RenderGraphPassDesc::collectOpenedAttachments( vector<hashed_string>& outListAttachment ) const
    {
        outListAttachment.clear();
        for ( const hashed_string& output : _listOutput )
        {
            if ( output != _depthAttachment )
                outListAttachment.push_back( output );
        }
        if ( _depthAttachment.empty() == false )
            outListAttachment.push_back( _depthAttachment );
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
            // 스왑체인은 대상마다 형식이 달라 Unknown 으로 둔다. 선언하지 않은 이름 · 깊이 첨부는 컬러 칸이 아니다.
            const bool                        bSwapchain  = outName == RenderGraphPassDesc::getSwapchainOutputName();
            const RenderPassAttachment* const pAttachment = bSwapchain ? nullptr : VectorUtil::findBy<&RenderPassAttachment::_name>( listAttachment, outName );
            const bool                        bColor      = pAttachment != nullptr && pAttachment->isDepth() == false;
            if ( bSwapchain == false && bColor == false )
                continue;
            if ( pOutFormat != nullptr )
                pOutFormat[colorCount] = bSwapchain ? RHIFormat::Unknown : pAttachment->_format;
            ++colorCount;
        }
        return colorCount;
    }

    const RenderGraphPassDesc::ResolvedAttachment* RenderGraphPassDesc::findInputByRole( EngineTextureRole role ) const
    {
        return VectorUtil::findBy<&ResolvedAttachment::_role>( _listResolvedInput, role );
    }

    bool RenderGraphPassDesc::validateNamedPassCBParams( const vector<ShaderVariableInfo>& listPassCbMember ) const
    {
        // C++ 가 채우는 칸 — 차례는 `executeFullscreenPass`(NamedFullscreenPassExecutor.cpp) 와 같지만 이름으로 넣으니 차례는 보지 않는다.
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

        // 멤버 이름은 한 번만 intern 한다(이름 표 잠금을 채운 칸 수 x 멤버 수만큼 치르지 않는다). 사용자 칸이 아닌 멤버는 빈 이름으로 둔다.
        vector<hashed_string> listUserName( listPassCbMember.size() );
        for ( size_t memberIndex = 0; memberIndex < listPassCbMember.size(); ++memberIndex )
        {
            if ( isUserParam( listPassCbMember[memberIndex] ) )
                listUserName[memberIndex] = hashed_string( listPassCbMember[memberIndex]._name.c_str() );
        }
        bool bMatch = true;
        for ( const hashed_string& name : listFilled )
        {
            if ( name.empty() == false && VectorUtil::contains( listUserName, name ) )
                continue;
            SW_LOG_ERROR_ID( "RenderGraphPassDesc.NamedPassCBParamUndeclared",
                             "Fullscreen pass '%#' fills '%#' but its shader declares no such field after %# (SW_PASS_CB_USER_PARAMS) - the value is dropped", _name, name.c_str(),
                             shaderslot::kPassUserParamsBegin );
            bMatch = false;
        }
        for ( size_t memberIndex = 0; memberIndex < listPassCbMember.size(); ++memberIndex )
        {
            const ShaderVariableInfo& member = listPassCbMember[memberIndex];
            if ( isUserParam( member ) == false || VectorUtil::contains( listFilled, listUserName[memberIndex] ) )
                continue;
            SW_LOG_ERROR_ID( "RenderGraphPassDesc.NamedPassCBParamUnfilled",
                             "Fullscreen pass '%#' does not fill shader field '%#' (SW_PASS_CB_USER_PARAMS) - it always reads 0; add the input, history or value to the pass", _name, member._name.c_str() );
            bMatch = false;
        }
        return bMatch;
    }

    RenderPassShaderSelection RenderGraphPassDesc::selectComputeShader( const EngineDefaultAssets& engineDefaultAssets ) const
    {
        RenderPassShaderSelection selection = RenderPassTypeInfo::selectShader( _type, this, engineDefaultAssets );
        const string              computeDefine{ kPassComputeImplementationDefine };
        VectorUtil::addUnique( selection._listDefine, computeDefine );
        return selection;
    }

    RenderPassShaderSelection RenderGraphPassDesc::selectDeferredTileShader( uint32 tileClass, const EngineDefaultAssets& engineDefaultAssets ) const
    {
        constexpr uint32 kDecimalDigitCount = 10;
        static_assert( kDeferredTileClassCount <= kDecimalDigitCount, "타일 종류 define 은 한 자리 숫자로 적는다" );
        RenderPassShaderSelection selection = RenderPassTypeInfo::selectShader( _type, this, engineDefaultAssets );
        string                    classDefine{ "SW_DEFERRED_TILE_CLASS=" };
        classDefine.push_back( static_cast<char>( '0' + tileClass ) );
        selection._listDefine.push_back( std::move( classDefine ) );
        return selection;
    }

    bool RenderGraphPassDesc::usesTonemap() const
    {
        // 표에 없는 종류 이름은 검증이 로드 오류로 알린다 — 조회 표를 짓는 쪽(`RenderPipelineAsset::rebuildPassSlots`)이 그 앞에서 부르므로 여기서 멈추지 않는다.
        const RenderPassTypeInfo* const pType = RenderPassTypeInfo::tryGet( _type );
        if ( pType == nullptr || pType->isPostChain() == false )
            return false;
        // 톤맵 자리는 부호화만 하라고 적지 않으면 톤맵하고, 주 출력에 그리는 체인(Present)은 톤맵을 적었을 때만 한다.
        return pType->isTonemapStage() ? hasPermutationDefine( kPostDisplayEncodeDefine ) == false : hasPermutationDefine( kPostTonemapDefine );
    }

    bool RenderGraphPassDesc::supportsScreenBufferView() const
    {
        const RenderPassTypeInfo* const pType          = RenderPassTypeInfo::tryGet( _type );
        const bool                      bPostChainType = pType != nullptr && pType->isPostChain();
        return usesTonemap() || ( bPostChainType && hasPermutationDefine( kPostDisplayEncodeDefine ) );
    }

    bool RenderGraphPassDesc::hasPermutationDefine( string_view define ) const
    {
        // "이름" 또는 "이름=값" — 이름 부분만 비교한다(post_chain.hlsl 은 `defined()` 로 본다).
        return MaterialPermutation::hasDefineName( _listPermutation, define );
    }

    bool RenderGraphPassDesc::usesComputeImplementation( bool bNativeBindless ) const
    {
        return bNativeBindless && _implementation == RenderPassExecutionMode::Compute && RenderPassTypeInfo::find( _type ).hasComputeImplementation();
    }

    bool RenderGraphPassDesc::hasOptionalStage() const
    {
        const bool bTessellates = _hullEntryPoint.empty() == false || _domainEntryPoint.empty() == false;
        return bTessellates || _geometryEntryPoint.empty() == false;
    }

    bool RenderGraphPassDesc::usesUAVOutputs( bool bNativeBindless ) const
    {
        return RenderPassTypeInfo::find( _type ).isComputePass() || usesComputeImplementation( bNativeBindless );
    }

    bool RenderGraphPassDesc::usesEngineResource( RenderPassEngineResource resource ) const
    {
        if ( RenderPassTypeInfo::find( _type ).usesEngineResource( resource ) == false )
            return false;
        if ( resource == RenderPassEngineResource::ShadowCacheLayer )
            return _resolvedDepthRole == EngineTextureRole::LocalShadowMap;
        if ( resource == RenderPassEngineResource::PostProcessChainBeforeTonemap )
            return _blendableLocation == PostProcessBlendableLocation::BeforeTonemap;
        if ( resource == RenderPassEngineResource::PostProcessChainAfterTonemap )
            return _blendableLocation == PostProcessBlendableLocation::AfterTonemap;
        return true;
    }

    bool RenderGraphPassDesc::usesUAVInputs() const
    {
        return RenderPassTypeInfo::find( _type ).isPipelineComputePass() && _inputBinding == RenderPassInputBinding::Role;
    }

    RenderPassCapability RenderGraphPassDesc::computeRequiredCapabilities() const
    {
        uint32 bits = 0;
        for ( const RenderPassCapabilityRow& row : kArrCapabilityRow )
        {
            if ( ( this->*row._pEntryPoint ).empty() == false )
                bits |= static_cast<uint32>( row._capability );
        }
        return static_cast<RenderPassCapability>( bits );
    }

    RenderPassCapability RenderGraphPassDesc::computeSupportedCapabilities( const RHICapabilities& caps )
    {
        uint32 bits = 0;
        for ( const RenderPassCapabilityRow& row : kArrCapabilityRow )
        {
            if ( caps.*row._pDeviceFlag != SW_FALSE )
                bits |= static_cast<uint32>( row._capability );
        }
        return static_cast<RenderPassCapability>( bits );
    }

    bool RenderGraphPassDesc::isUnorderedAccessAttachment( const vector<RenderGraphPassDesc>& listPass, const hashed_string& attachmentName, bool bNativeBindless )
    {
        return ContainerUtil::containsIf( listPass, [&attachmentName, bNativeBindless]( const RenderGraphPassDesc& pass )
        {
            const bool bWritesUAV = pass.usesUAVOutputs( bNativeBindless ) && VectorUtil::contains( pass._listOutput, attachmentName );
            const bool bReadsUAV  = pass.usesUAVInputs() && VectorUtil::contains( pass._listInput, attachmentName );
            return bWritesUAV || bReadsUAV;
        } );
    }
} // namespace sw
