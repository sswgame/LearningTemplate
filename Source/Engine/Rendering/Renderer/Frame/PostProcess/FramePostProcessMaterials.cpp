#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/PostProcess/FramePostProcessMaterials.h"

#include "Core/Container/vector.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/Material/MaterialRenderProxy.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Renderer/Extension/IRenderExtension.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewTarget.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    FramePostProcessMaterials::FramePostProcessMaterials( IRHIDevice* const& pDevice, const RenderPipelineAsset& pipeline, FramePSOManager& psoManager )
        : _pDevice{ pDevice }
        , _pipeline{ pipeline }
        , _psoManager{ psoManager }
        , _mapElementBuffer{}
        , _frame{ 1 }
        , _listScratchWarmDesc{}
    {
    }

    FramePostProcessMaterials::~FramePostProcessMaterials()
    {
        release();
    }

    const RHIStructuredBuffer* FramePostProcessMaterials::ensureElementBuffer( const RHIUploadPhase& phase, const hashed_string& materialPath, const shared_ptr<const MaterialRenderSnapshot>& data )
    {
        // 원소 stride 는 셰이더 리플렉션의 구조 버퍼 원소 크기다(GPUScene 머티리얼 그룹과 같은 규칙 — 다르면 DX11 이 SRV stride 를 거절한다).
        const uint32   stride  = data->_elementStride != 0 ? data->_elementStride : static_cast<uint32>( data->_bytes.size() );
        ElementBuffer& element = _mapElementBuffer[materialPath];
        element._lastUsedFrame = _frame;
        const bool bFits       = element._buffer.isValid() && element._buffer._elementSize == stride;
        if ( bFits == false && element._buffer.ensureCapacity( _pDevice, stride, 1u, kRHIStructuredReadUsage, true, false, nullptr ) == false )
        {
            SW_LOG_ERROR_ONCE_ID( "FramePostProcessMaterials.CouldNotCreateElement", "Could not create the element buffer of post process material '%#' (stride %#) - it is not drawn", materialPath.c_str(), stride );
            return nullptr;
        }
        if ( bFits == false || element._uploaded != data )
        {
            // 못 올렸으면 올린 사본을 잊는다. 다음 프레임이 다시 낸다.
            if ( element._buffer.upload( phase, data->_bytes.data(), MathUtil::min( stride, static_cast<uint32>( data->_bytes.size() ) ) ) == RHISubmitResult::Accepted )
                element._uploaded = data;
            else
                element._uploaded.reset();
        }
        return &element._buffer;
    }

    void FramePostProcessMaterials::prepareView( const RHIUploadPhase& phase, FrameViewTarget& view )
    {
        view._listPostProcessMaterialPass.clear();
        if ( _pDevice == nullptr )
            return;
        if ( view._settings._listPostProcessMaterial.empty() )
        {
            view._postProcessChainBeforeTonemap.release( _pDevice );
            view._postProcessChainAfterTonemap.release( _pDevice );
            return;
        }
        const auto makePSODesc = []( const PostProcessMaterialDraw& draw, RHIFormat outputFormat )
        {
            ExtensionProgramDesc program;
            program._shaderPath = draw._shaderPath;
            program._bBlend     = true; // 프리멀티플라이 — 셰이더가 (색 × 무게, 무게)를 낸다
            return program.makePSODesc( outputFormat, false );
        };
        // 이 뷰가 쓰는 블렌더블의 앞단(컴파일 · 리플렉션 · 레이아웃)을 한 번에 데운다 — PSO 마다 렌더 스레드가 셰이더 로드 스레드를 기다리지 않는다. PSO 는 아래에서 같은 서술로 차례로 만든다.
        vector<RHIPipelineStateDesc>& listDesc = _listScratchWarmDesc;
        listDesc.clear();
        for ( const PostProcessMaterialDraw& draw : view._settings._listPostProcessMaterial )
        {
            const RenderPassAttachment* pOutput = findOutputAttachment( draw._location );
            if ( pOutput != nullptr && draw._shaderPath.empty() == false )
                listDesc.push_back( makePSODesc( draw, pOutput->_format ) );
        }
        _psoManager.warmGraphicsShaders( listDesc );
        size_t descIndex = 0; // 서술은 위 조건(출력 있음 · 셰이더 경로 있음)을 채운 그리기마다 차례로 하나다
        for ( const PostProcessMaterialDraw& draw : view._settings._listPostProcessMaterial )
        {
            // 그 자리를 맡는 패스의 출력 형식이 PSO 의 타깃 형식이다(자리마다 패스는 하나 — 검증 3-8). 패스가 없는 자리(포워드 계열의 톤맵 뒤 · 대신)는 그릴 수 없다.
            const RenderPassAttachment* pOutput = findOutputAttachment( draw._location );
            if ( pOutput == nullptr )
            {
                SW_LOG_ERROR_ONCE_ID( "FramePostProcessMaterials.NoPassAtLocation", "후처리 머티리얼 '%#' 의 자리 %# 에 맞는 패스가 이 파이프라인에 없어 그리지 않는다(후처리 머티리얼을 지원하는 파이프라인은 BeforeTonemap 을 그린다)",
                                      draw._materialPath.c_str(), getEnumName( draw._location ) );
                continue;
            }
            const RHIPipelineStateHandle             pso      = draw._shaderPath.empty() ? RHIPipelineStateHandle{ 0 } : _psoManager.getOrCreateGlobalPSO( listDesc[descIndex++], "post process material" );
            const RHIStructuredBuffer*               pElement = ensureElementBuffer( phase, draw._materialPath, draw._binding._data );
            FrameViewTarget::PostProcessMaterialPass drawPass;
            drawPass._pso         = pso;
            drawPass._buffer      = pElement != nullptr ? pElement->_buffer : nullptr;
            drawPass._srv         = pElement != nullptr ? pElement->_srv : kInvalidDescriptorIndex;
            drawPass._pTextureSRV = draw._binding._data->_arrTextureSRV;
            drawPass._weight      = draw._weight;
            drawPass._location    = draw._location;
            view._listPostProcessMaterialPass.push_back( drawPass );
        }
        // 같은 자리의 둘째 머티리얼부터 앞 결과를 이어 읽는다(언리얼 블렌더블의 PostProcessInput0) — 출력에 그리며 같은 출력을 읽을 수 없어 뷰의 사본으로 옮겨 읽는다.
        prepareChain( view, PostProcessBlendableLocation::BeforeTonemap, view._postProcessChainBeforeTonemap );
        prepareChain( view, PostProcessBlendableLocation::AfterTonemap, view._postProcessChainAfterTonemap );
    }

    bool FramePostProcessMaterials::isChainedDraw( const vector<FrameViewTarget::PostProcessMaterialPass>& listDraw, size_t drawIndex )
    {
        const PostProcessBlendableLocation location = listDraw[drawIndex]._location;
        if ( location == PostProcessBlendableLocation::ReplacingTonemap || listDraw[drawIndex]._pso == nullptr )
            return false;
        for ( size_t index = 0; index < drawIndex; ++index )
        {
            if ( listDraw[index]._location == location && listDraw[index]._pso != nullptr )
                return true;
        }
        return false;
    }

    void FramePostProcessMaterials::prepareChain( FrameViewTarget& view, PostProcessBlendableLocation location, RHITextureSlot& chain )
    {
        vector<FrameViewTarget::PostProcessMaterialPass>& listDraw = view._listPostProcessMaterialPass;
        bool                                              bChained = false;
        for ( size_t index = 0; index < listDraw.size(); ++index )
        {
            bChained = bChained || ( listDraw[index]._location == location && isChainedDraw( listDraw, index ) );
        }
        if ( bChained == false )
        {
            chain.release( _pDevice );
            return;
        }
        // 사본은 그 자리 패스의 출력 형식 · 뷰 풀 크기다(블릿은 형식 · 크기가 같아야 한다).
        // 크기는 그 출력의 해상도 공간 크기다(톤맵 앞 · 뒤 후처리는 시간 업스케일 뒤의 출력 공간).
        const RenderPassAttachment* pOutput = findOutputAttachment( location );
        if ( pOutput == nullptr )
            return;
        // 블릿 대상이라 렌더 타깃이다
        const RHITextureDesc desc = RHITextureDesc::makeColorTarget( view._transientPool.getExtent( pOutput->_resolutionSpace, true ),
                                                                     view._transientPool.getExtent( pOutput->_resolutionSpace, false ), pOutput->_format );
        if ( chain.ensure( *_pDevice, desc, "PostProcessChain" ) == RHITextureEnsureResult::Failed )
        {
            SW_LOG_ERROR_ONCE_ID( "FramePostProcessMaterials.FailedCreateChain", "Failed to create the post process chain copy (%#x%#) - later materials at the same location read the original", desc._width,
                                  desc._height );
            return; // 그 자리는 모두 원본을 읽는다
        }
        for ( size_t index = 0; index < listDraw.size(); ++index )
        {
            if ( listDraw[index]._location == location && isChainedDraw( listDraw, index ) )
                listDraw[index]._pChainSource = &chain;
        }
    }

    const RenderPassAttachment* FramePostProcessMaterials::findOutputAttachment( PostProcessBlendableLocation location ) const
    {
        // 자리마다 패스 하나라 종류 칸 조회 한 번이다(뷰 · 그리기마다 패스 목록을 훑지 않는다).
        const RenderGraphPassDesc* pPass = _pipeline.findPostProcessMaterialPass( location );
        if ( pPass == nullptr || pPass->_listResolvedColorOutput.empty() )
            return nullptr;
        const optional<uint32>& declaredIndex = pPass->_listResolvedColorOutput[0]._declaredIndex; // 로드 때 정한 선언 번호라 이름을 찾지 않는다
        return declaredIndex.has_value() ? &_pipeline.getDesc()._listAttachment[*declaredIndex] : nullptr;
    }

    void FramePostProcessMaterials::pruneUnused()
    {
        // 이번 프레임에 어느 뷰도 그리지 않은 머티리얼의 버퍼는 놓는다(볼륨을 나가면 버퍼도 사라진다).
        for ( auto it = _mapElementBuffer.begin(); it != _mapElementBuffer.end(); )
        {
            if ( it->second._lastUsedFrame == _frame )
            {
                ++it;
                continue;
            }
            it->second._buffer.release( _pDevice );
            it = _mapElementBuffer.erase( it );
        }
        ++_frame;
    }

    void FramePostProcessMaterials::release()
    {
        for ( [[maybe_unused]] auto& [path, element] : _mapElementBuffer )
        {
            element._buffer.release( _pDevice );
        }
        _mapElementBuffer.clear();
    }
} // namespace sw
