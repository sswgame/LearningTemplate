#include "pch.h"

#include "Dev/Tools/Client/Render/PassCapture.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Log/LogOnce.h"

#include "Dev/Tools/Client/Render/RenderTargetRegistrySubsystem.h"

#include "Engine/Rendering/Graphics/Core/RenderState.h"
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Frame/Resource/TransientAttachmentPool.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderGraphPassDesc.h"

namespace sw
{
    namespace
    {
        constexpr const utf8* kStencilShaderPath     = "engine/shaders/common/stencil_bit.hlsl";
        constexpr RHIFormat   kStencilCopyFormat     = RHIFormat::R8_UNORM;
        constexpr uint32      kFullScreenVertexCount = 3;
    } // namespace

    vector<PassCapture::Copy> PassCapture::collectSources( const RenderGraphPassDesc& pass, const TransientAttachmentPool& pool )
    {
        vector<Copy> listSource;
        const bool   bMemorylessDepth = pass._depthAttachment.empty() == false && pool.find( pass._depthAttachment )._bMemoryless != 0;
        if ( bMemorylessDepth && pass._bSuspendRenderPass != SW_FALSE )
        {
            // 다음 패스가 이어 그릴 깊이가 타일 메모리에만 있다. 여기서 렌더 패스를 닫으면 그 깊이가 사라져 화면이 깨진다.
            SW_LOG_WARNING_ONCE_ID( "PassCapture.TileMemoryPass", "패스 '%#' 는 타일 메모리의 깊이를 다음 패스와 이어 쓴다 - 직후 출력을 뜨지 않는다", pass._name.c_str() );
            return listSource;
        }
        for ( const RenderGraphPassDesc::ResolvedAttachment& output : pass._listResolvedColorOutput )
        {
            const TransientAttachmentPool::Attachment& attachment = pool.find( output._attachment );
            const bool                                 bNoContent = attachment._texture == nullptr || attachment.isShaderReadable() == false; // 멀티샘플은 풀어 쓰는 패스의 출력에서 본다
            if ( bNoContent || pool.isForwarded( output._attachment ) )
                continue;
            Copy& copy   = listSource.emplace_back();
            copy._name   = RenderTargetRegistrySubsystem::CaptureName{ output._attachment.view(), pass._name.view() }.makeText();
            copy._source = attachment._texture;
            copy._desc   = RHITextureDesc::makeColorTarget( attachment._width, attachment._height, attachment._format );
        }
        if ( pass._depthAttachment.empty() )
            return listSource;
        const TransientAttachmentPool::Attachment& depth    = pool.find( pass._depthAttachment );
        const bool                                 bStencil = depth._texture != nullptr && depth.isShaderReadable() && depth._format == constant::render::kDepthStencilFormat;
        if ( bStencil )
        {
            Copy& copy     = listSource.emplace_back();
            copy._name     = RenderTargetRegistrySubsystem::CaptureName{ RenderTargetRegistrySubsystem::CaptureName::kStencil, pass._name.view() }.makeText();
            copy._source   = depth._texture;
            copy._desc     = RHITextureDesc::makeColorTarget( depth._width, depth._height, kStencilCopyFormat );
            copy._bStencil = SW_TRUE;
        }
        return listSource;
    }

    bool PassCapture::hasSameShape( const vector<Copy>& listSource ) const
    {
        if ( listSource.size() != _listCopy.size() )
            return false;
        for ( size_t index = 0; index < listSource.size(); ++index )
        {
            if ( listSource[index]._name != _listCopy[index]._name || ( listSource[index]._desc == _listCopy[index]._desc ) == false )
                return false;
        }
        return true;
    }

    RHIPipelineStateDesc PassCapture::makeStencilPSODesc( uint32 bit )
    {
        RHIPipelineStateDesc desc  = RHIPipelineStateDesc::makeFullScreen( kStencilShaderPath, kStencilCopyFormat, 1 );
        desc._depthStencilFormat   = constant::render::kDepthStencilFormat;
        RenderState& state         = desc._renderState;
        state._bEnableDepthTest    = SW_TRUE; // 첨부를 붙이는 칸이다. 비교는 늘 통과한다
        state._depthCompare        = CompareOp::Always;
        state._bEnableStencil      = SW_TRUE;
        state._stencilRef          = static_cast<uint8>( 1u << bit );
        state._stencilReadMask     = state._stencilRef;
        state._stencilWriteMask    = 0;
        state._stencilFrontCompare = CompareOp::Equal;
        state._stencilBackCompare  = CompareOp::Equal;
        state.setAllBlendTargets( BlendTargetState::makePremultipliedAlpha() ); // 셰이더의 알파가 0 이라 더하기다
        return desc;
    }

    void PassCapture::prepare( IRHIDevice& device, FramePSOManager& psoManager, const RenderGraphPassDesc* pPass, const TransientAttachmentPool& pool, RenderTargetRegistrySubsystem& registry )
    {
        if ( pPass == nullptr )
        {
            release( &device, &registry );
            return;
        }
        vector<Copy> listSource = collectSources( *pPass, pool );
        if ( ContainerUtil::containsIf( listSource, []( const Copy& copy )
        { return copy._bStencil != SW_FALSE; } ) )
        {
            for ( uint32 bit = 0; bit < kStencilBitCount; ++bit )
            {
                _arrStencilPSO[bit] = psoManager.requestGlobalPSO( makeStencilPSODesc( bit ), "pass capture stencil" )._pso;
            }
        }
        if ( hasSameShape( listSource ) )
        {
            for ( size_t index = 0; index < listSource.size(); ++index )
            {
                _listCopy[index]._source = listSource[index]._source; // 같은 크기로 다시 만든 첨부는 핸들만 다르다
            }
            return;
        }

        vector<RenderTargetInfo> listCapture;
        for ( Copy& copy : listSource )
        {
            if ( copy._target.ensure( device, copy._desc, "PassCapture" ) == RHITextureEnsureResult::Failed )
            {
                SW_LOG_ERROR_ONCE_ID( "PassCapture.TextureFailed", "패스 사본 '%#'(%#x%#)을 만들지 못했다 - 이 출력은 보이지 않는다", copy._name.c_str(), copy._desc._width, copy._desc._height );
                continue;
            }
            RenderTargetInfo& info = listCapture.emplace_back();
            info._name             = copy._name;
            info._texture          = copy._target._texture;
            info._width            = copy._desc._width;
            info._height           = copy._desc._height;
            info._format           = copy._desc._format;
            info._listProducer.emplace_back( pPass->_name.view() );
        }
        // 새 목록을 먼저 싣고 옛 사본을 놓는다. 거꾸로 하면 UI 가 놓은 핸들을 집어 간다.
        registry.publishCaptures( std::move( listCapture ) );
        for ( Copy& copy : _listCopy )
        {
            copy._target.release( &device );
        }
        _listCopy = std::move( listSource );
    }

    void PassCapture::record( IRHICommandList& cmd ) const
    {
        for ( const Copy& copy : _listCopy )
        {
            if ( copy._target.isValid() == false )
                continue;
            if ( copy._bStencil != SW_FALSE )
            {
                recordStencil( cmd, copy );
                continue;
            }
            cmd.blitTexture( copy._source, copy._target._texture );
            cmd.transitionTextureToRenderTarget( copy._source ); // 그래프는 이 패스가 쓴 상태로 알고 다음 전이를 고른다
            cmd.transitionTextureToShaderRead( copy._target._texture );
        }
    }

    void PassCapture::recordStencil( IRHICommandList& cmd, const Copy& copy ) const
    {
        cmd.beginRenderPass( RHIRenderPassBeginInfo::color( copy._target._texture, RHIRenderPassLoadOp::Clear, float4{ 0.0f, 0.0f, 0.0f, 0.0f } ).setDepth( copy._source, RHIRenderPassLoadOp::Load ) );
        for ( uint32 bit = 0; bit < kStencilBitCount; ++bit )
        {
            if ( _arrStencilPSO[bit] == nullptr )
                continue; // 만드는 중이다. 다음 프레임에 채운다
            const float32 bitValue = static_cast<float32>( 1u << bit ) / static_cast<float32>( std::numeric_limits<uint8>::max() );
            static_assert( sizeof( bitValue ) == 4, "stencil_bit.hlsl 의 루트 상수 블록(kArrGPUStructSize)과 크기가 같아야 한다" );
            cmd.setPipelineState( _arrStencilPSO[bit] );
            cmd.setGraphicsRootConstants( 1, &bitValue, 0 );
            cmd.draw( kFullScreenVertexCount, 0 );
        }
        cmd.endRenderPass();
        cmd.transitionTextureToShaderRead( copy._target._texture );
    }

    void PassCapture::release( IRHIDevice* pDevice, RenderTargetRegistrySubsystem* pRegistry )
    {
        if ( _listCopy.empty() )
            return;
        if ( pRegistry != nullptr )
            pRegistry->publishCaptures( {} );
        for ( Copy& copy : _listCopy )
        {
            copy._target.release( pDevice );
        }
        _listCopy.clear();
    }
} // namespace sw
