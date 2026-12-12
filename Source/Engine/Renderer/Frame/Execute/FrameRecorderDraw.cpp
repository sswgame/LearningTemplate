/**
 * @file FrameRecorderDraw.cpp
 * @brief 패스 안의 드로우 기록입니다 — 렌더 패스 열기(컬러 · MRT · 깊이), 그림자 타일 · 캐시 층, 바인딩 등록 · 커밋, GPU 배치 멀티 드로우 · 입자, 쿠키 아틀라스 · 층 굽기, 풀스크린.
 * @details `FrameRecorder` 의 한 부분이다 — 그래프 짓기 · 제출은 `FrameRecorder.cpp` 에 있다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/array.h"
#include "Core/Container/string.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/String/formatString.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Graphics/Debug/GPUBreadcrumbs.h"
#include "Engine/Graphics/Debug/GPUPixelInspectorSubsystem.h"
#include "Engine/Graphics/Debug/RenderDiagnostics.h"
#include "Engine/Graphics/Material/Material.h"
#include "Engine/Graphics/Material/MaterialInstance.h"
#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Graphics/Mesh/MeshCache.h"
#include "Engine/Graphics/Mesh/PrimitiveMeshBuilder.h"
#include "Engine/Graphics/RHI/Diagnostics/IBindlessIndexValidator.h"
#include "Engine/Graphics/RHI/IRHICommandList.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/RHIMeshVertexStreams.h"
#include "Engine/Graphics/RHI/RHIVertexAttributeFormat.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingLayout.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Graphics/Texture/Texture2D.h"
#include "Engine/Graphics/Texture/TextureCache.h"
#include "Engine/Graphics/Texture/TextureLayerBakeRequest.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Renderer/Capture/IFrameCapture.h"
#include "Engine/Renderer/Debug/RenderDebugRegistrySubsystem.h"
#include "Engine/Renderer/Extension/RenderExtensionRegistrySubsystem.h"
#include "Engine/Renderer/Frame/AttachmentNames.h"
#include "Engine/Renderer/Frame/Execute/FrameRecorder.h"
#include "Engine/Renderer/Frame/Execute/ViewGraphResource.h"
#include "Engine/Renderer/Frame/FrameRenderState.h"
#include "Engine/Renderer/Frame/FrameRendererUtil.h"
#include "Engine/Renderer/Frame/PostProcess/FrameAutoExposure.h"
#include "Engine/Renderer/Frame/PostProcess/FrameFog.h"
#include "Engine/Renderer/Frame/PostProcess/FrameUpscale.h"
#include "Engine/Renderer/Frame/PostProcess/PostGradeConstants.h"
#include "Engine/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Renderer/Frame/Resource/RenderPSOCache.h"
#include "Engine/Renderer/Frame/Resource/ShaderParameterBinder.h"
#include "Engine/Renderer/Frame/Screen/FrameDisplayEncode.h"
#include "Engine/Renderer/Lighting/LightCookieAtlas.h"
#include "Engine/Renderer/Lighting/ShadowFilter.h"
#include "Engine/Renderer/Pipeline/GBufferLayout.h"
#include "Engine/Renderer/Pipeline/RenderPassKindInfo.h"
#include "Engine/Renderer/Pipeline/RenderPipelineAsset.h"
#include "Engine/Renderer/Scene/GPUMeshBatchPSO.h"
#include "Engine/Visual/Component/MeshComponent.h"

#include "Foundation/Reflection/HasStaticType.h"

namespace sw
{
    bool FrameRecorder::beginColorPass( FramePassContext& context, const hashed_string& colorName, const hashed_string& depthName, const float4& clearColor,
                                        RHIRenderPassLoadOp colorLoad, RHIRenderPassLoadOp depthLoad )
    {
        const hashed_string       arrName[]  = { colorName };
        const float4              arrClear[] = { clearColor };
        const RHIRenderPassLoadOp arrLoad[]  = { colorLoad };
        return beginColorPassMrt( context, arrName, arrClear, arrLoad, 1, depthName, depthLoad );
    }

    bool FrameRecorder::beginColorPassMrt( FramePassContext& context, const hashed_string* pColorNames, const float4* pTargetClearColor, const RHIRenderPassLoadOp* pColorLoad,
                                           uint32 colorCount, const hashed_string& depthName, RHIRenderPassLoadOp depthLoad )
    {
        const bool bInvalidPassTargets = _pDevice == nullptr || context._pCmd == nullptr || pColorNames == nullptr || colorCount == 0;
        if ( bInvalidPassTargets )
            return false;
        // 앞 칸만 걸고 열면 뒤 출력이 빠진 그림이 된다. 패스를 통째로 건너뛴다(`RHIRenderPassBeginInfo::colors` 와 같은 규칙).
        if ( colorCount > kMaxColorAttachments )
        {
            SW_LOG_ERROR_ID( "FrameRecorder.ColorTargetOverflow", "The pass writing '%#' has %# color outputs, at most %# - skipping the pass", pColorNames[0].c_str(), colorCount, kMaxColorAttachments );
            return false;
        }

        const TransientAttachmentPool::Attachment depth       = depthName.empty() ? TransientAttachmentPool::Attachment{} : findTransientAttachment( depthName );
        const uint32                              targetCount = colorCount;
        RHIRenderPassColorTarget                  arrColor[kMaxColorAttachments]{};
        uint32                                    width       = activePool().getWidth();
        uint32                                    height      = activePool().getHeight();
        bool                                      bViewSized  = false;
        RenderResolutionSpace                     targetSpace = RenderResolutionSpace::Render;
        for ( uint32 colorTargetIndex = 0; colorTargetIndex < targetCount; ++colorTargetIndex )
        {
            const TransientAttachmentPool::Attachment target = findTransientAttachment( pColorNames[colorTargetIndex] );
            arrColor[colorTargetIndex]._texture              = target._texture;
            // 렌더 패스(뷰포트, 시저)는 타깃의 크기를 따른다. 나눗수가 있는 첨부는 프레임보다 작다. 한 패스의 타깃은 크기가 같다(검증).
            if ( colorTargetIndex == 0 && target._texture != nullptr )
            {
                width  = target._width;
                height = target._height;
            }
            // 핸들 0 은 무효다(RHI 가 패스를 열지 않는다). 어느 첨부가 없는지 여기서 이름으로 알리고 패스를 건너뛴다(패스 경로라 한 번만).
            // 잃은 장치에서 못 만든 첨부는 손실의 결과라 알리지 않는다. 한 번 표시도 쓰지 않아 다시 만든 장치의 결함은 그대로 알린다.
            if ( target._texture == nullptr )
            {
                if ( _pDevice->isDeviceLost() == false && _bMissingColorTargetLogged.exchange( 1, std::memory_order_relaxed ) == 0 )
                {
                    SW_LOG_ERROR_ID( "FrameRecorder.ColorTargetDoesNot", "Color target '%#' does not exist this frame - skipping the pass (a missing attachment has handle 0, which is invalid). "
                                                                         "Check _listOutput and _listAttachment of the pipeline.",
                                     pColorNames[colorTargetIndex].c_str() );
                }
                return false;
            }
            if ( colorTargetIndex == 0 )
            {
                bViewSized  = target._bViewSized != 0;
                targetSpace = target._space;
            }
            arrColor[colorTargetIndex]._loadOp  = pColorLoad != nullptr ? pColorLoad[colorTargetIndex] : RHIRenderPassLoadOp::Clear;
            arrColor[colorTargetIndex]._storeOp = resolveStoreOp( context, pColorNames[colorTargetIndex], target._ops._storeOp );
            if ( pTargetClearColor != nullptr )
                arrColor[colorTargetIndex]._clearColor = pTargetClearColor[colorTargetIndex];
        }
        context.beginRenderPass( RHIRenderPassBeginInfo::colors( arrColor, targetCount )
                                     .setDepth( depth._texture, depthLoad, resolveStoreOp( context, depthName, depth._ops._storeOp ), depth._ops._clearDepth, depth._ops._clearStencil )
                                     .setExtent( RHIPhysicalExtent{ width, height } ) );
        applyViewRectViewport( context, width, height, bViewSized, targetSpace );
        applyPassResolutionSpace( context, targetSpace );
        return true;
    }

    void FrameRecorder::applyViewRectViewport( FramePassContext& context, uint32 targetWidth, uint32 targetHeight, bool bViewSized, RenderResolutionSpace space ) const
    {
        // 렌더 패스는 타깃 전체를 뷰포트 · 가위로 연다. 뷰 크기 첨부는 사각형 안만 그린다(자동 렌더 배율 — 풀은 그대로). 사각형이 풀 전체면 바꾸지 않는다.
        // 사각형은 타깃의 해상도 공간 것이다(시간 업스케일 뒤 패스는 출력 공간 사각형).
        const uint32 width  = _pActiveView->scaleToRect( targetWidth, bViewSized, space, true );
        const uint32 height = _pActiveView->scaleToRect( targetHeight, bViewSized, space, false );
        if ( width == targetWidth && height == targetHeight )
            return;
        context._pCmd->setViewport( RHIViewport{ static_cast<float32>( width ), static_cast<float32>( height ) } );
        context._pCmd->setScissorRect( RHIScissorRect{ 0, 0, width, height } );
    }

    void FrameRecorder::applyPassResolutionSpace( FramePassContext& context, RenderResolutionSpace space ) const
    {
        // 패스 플래그는 뷰가 씨앗으로 채웠다(applyViewPassConstants) — 이 패스의 해상도 공간 비트만 바꾼다. 셰이더의 픽셀 거리(PassTexture::getPassRectSize)가 이 비트로 공간을 고른다.
        uint32       flags     = 0u;
        uint32       valueSize = 0u;
        const uint8* pFlags    = context._passValues.find( passConstantNames().get( PassConstant::Flags ), valueSize );
        if ( pFlags != nullptr && valueSize >= sizeof( flags ) )
            Memory::copy( &flags, pFlags, sizeof( flags ) );
        flags = space == RenderResolutionSpace::Output ? ( flags | shaderslot::kPassFlagOutputSpace ) : ( flags & ~shaderslot::kPassFlagOutputSpace );
        context._passValues.setUint( passConstantNames().get( PassConstant::Flags ), flags );
    }

    void FrameRecorder::beginDepthOnlyPass( FramePassContext& context, const hashed_string& depthName, RHIRenderPassLoadOp depthLoad )
    {
        if ( context._pCmd == nullptr )
            return;
        const TransientAttachmentPool::Attachment depth  = findTransientAttachment( depthName );
        const uint32                              width  = depth._texture != nullptr ? depth._width : activePool().getWidth();
        const uint32                              height = depth._texture != nullptr ? depth._height : activePool().getHeight();
        context.beginRenderPass(
            RHIRenderPassBeginInfo::depthOnly( depth._texture, depthLoad, resolveStoreOp( context, depthName, depth._ops._storeOp ), depth._ops._clearDepth, depth._ops._clearStencil )
                .setExtent( RHIPhysicalExtent{ width, height } ) );
        applyViewRectViewport( context, width, height, depth._texture == nullptr || depth._bViewSized != 0, depth._space );
        applyPassResolutionSpace( context, depth._space );
    }

    uint32 FrameRecorder::computeShadowTileCountPerView() const
    {
        return _state._frameShadow._layout.getCascadeCount() + static_cast<uint32>( _state._frameShadow._listLocalTile.size() );
    }

    bool FrameRecorder::prepareShadowCacheLayer( FramePassContext& context, const hashed_string& atlasName, bool bTransparentBatch )
    {
        ShadowCache& cache = _state._shadowCache;
        if ( cache.usesCacheLayer() == false || context._pCmd == nullptr )
            return false;
        // 복원 PSO 가 없으면(셋업이 알렸다) 캐시한 타일의 정적 메시가 빠진다 — 이 프레임은 캐시 없이 다 그린다.
        if ( _psoManager.getEnginePSO( RenderPassKind::ShadowCacheRestore ) == nullptr )
        {
            SW_LOG_ERROR_ONCE_ID( "FrameRecorder.ShadowCacheNoRestorePSO", "Shadow cache restore PSO is missing - cached point/spot shadows are drawn without the cache" );
            return false;
        }
        // 층은 기록 전에 만들었다(`prepareShadowCacheLayerResource`) — 여기서는 만들지 않는다. 아틀라스와 크기가 다르면(그 뒤에 바뀌었다) 이 프레임은 캐시 없이 다 그린다.
        const TransientAttachmentPool::Attachment atlas         = findTransientAttachment( atlasName );
        const TransientAttachmentPool::Attachment layer         = cache.getLayer();
        const bool                                bNoTexture    = atlas._texture == nullptr || layer._texture == nullptr;
        const bool                                bShapeDiffers = layer._width != atlas._width || layer._format != atlas._format;
        if ( bNoTexture || bShapeDiffers )
            return false;
        if ( cache.needsRebuild() )
        {
            // 캐시 층을 지우고 캐시하는 타일마다 정적 배치만 그린다(그림자 컬링 칸 — 모든 그림자 볼륨을 덮는다). 타일은 모든 뷰가 같아 프레임에 한 번이다.
            context.beginRenderPass( RHIRenderPassBeginInfo::depthOnly( layer._texture, RHIRenderPassLoadOp::Clear, RHIRenderPassStoreOp::Store, layer._ops._clearDepth, layer._ops._clearStencil )
                                         .setExtent( RHIPhysicalExtent{ layer._width, layer._height } ) );
            const RHIPipelineStateHandle  pso      = _psoManager.getPassPSO( *context._pPassDesc );
            const uint32                  viewCull = context._cullViewIndex;
            const uint32                  pending  = _pendingPSOBatchCount.load( std::memory_order_relaxed ) + _fallbackPSOBatchCount.load( std::memory_order_relaxed );
            const vector<ShadowTileDraw>& listTile = _state._frameShadow._listLocalTile;
            vector<ShadowTileRef>         listCachedTile;
            listCachedTile.reserve( listTile.size() );
            for ( uint32 tileIndex = 0; tileIndex < static_cast<uint32>( listTile.size() ); ++tileIndex )
            {
                if ( cache.getAction( tileIndex ) != ShadowCacheTileAction::DrawAll )
                    listCachedTile.push_back( ShadowTileRef{ &listTile[tileIndex], findLocalShadowCullSlot( tileIndex ), tileIndex } );
            }
            context._shadowCasterFilter = ShadowCasterFilter::StaticOnly;
            drawShadowTiles( context, pso, bTransparentBatch, vector_reference<const ShadowTileRef>( listCachedTile ) );
            context._shadowCasterFilter = ShadowCasterFilter::All;
            context._cullViewIndex      = viewCull;
            context._drawRoot._matrix   = _pActiveView->_shadow._lightViewProj;
            context.endRenderPass();
            cache.markRebuilt();
            // PSO 를 만드는 중인 배치는 이 층에서 빠졌거나 직전 변형으로 그려졌다(병렬 기록 중인 다른 패스의 몫이 섞일 수 있다 — 한 번 더 다시 그릴 뿐이다).
            if ( _pendingPSOBatchCount.load( std::memory_order_relaxed ) + _fallbackPSOBatchCount.load( std::memory_order_relaxed ) != pending )
                cache.markIncomplete();
            // 층은 이 패스가 깊이 쓰기로 선언했고 다시 그리는 프레임에만 등록했다(`registerViewResources`) — 복원이 읽도록 셰이더 읽기로 옮긴다.
            // 다시 그리지 않는 프레임은 지난번 다시 그린 뒤의 셰이더 읽기 그대로다(전이 없음).
            context._pGraphPass->transition( ViewGraphResource::shadowCacheLayer(), RenderGraphAccess::ShaderRead );
        }
        return true;
    }

    void FrameRecorder::beginShadowTile( FramePassContext& context, const ShadowTileDraw& tile )
    {
        const float32 cellSize = static_cast<float32>( tile._cell._size );
        context._pCmd->setViewport( RHIViewport{ static_cast<float32>( tile._cell._x ), static_cast<float32>( tile._cell._y ), cellSize, cellSize } );
        // 타일 행렬은 루트 상수로 싣는다(bindForDraw) — 명령에 값이 들어가 타일끼리 덮지 않고, PassCB 칸을 타일마다 새로 잡지 않는다.
        context._drawRoot._matrix = tile._viewProj;
    }

    bool FrameRecorder::canMergeShadowTiles( RHIPipelineStateHandle pso, vector_reference<const ShadowTileRef> listTile ) const
    {
        // 정점 셰이더는 인스턴스 슬롯 ÷ 슬롯당 칸 수로 타일을 고른다 — 슬롯마다 가시 구간이 따로인 GPU 개수 길에서만 맞다(`GPUScene::fillSlotArgs`).
        const GPUScene& scene      = _state._gpuScene;
        const bool      bScenePath = isDrawMergeEnabled() && _framePassRecorder.isGPUCullingActive() && scene.isIndirectCountGPUFilled() && _pDevice->supportsInstancedSceneDraw() &&
                                _state._listShadowTileView.empty() == false && _state._shadowTileViews._srv != kInvalidDescriptorIndex;
        if ( bScenePath == false )
            return false;
        // 표를 선언하지 않은 셰이더(단계 저장 버퍼 한도 8 인 형식 — CookContract stage_storage_buffer_limit)는 타일을 고르지 못한다. 백엔드 이름 대신 리플렉션으로 본다. 배치 변형은 모두 같은 binding.hlsli 를 읽어 패스 셰이더와 같다.
        const ShaderBindingLayout* pLayout = _psoManager.findLayout( pso );
        if ( pLayout == nullptr || pLayout->find( EngineStructuredBuffer::ShadowTiles ) == nullptr )
            return false;
        const uint32 viewCount = static_cast<uint32>( _state._listShadowTileView.size() );
        for ( const ShadowTileRef& tile : listTile )
        {
            if ( tile._tileView >= viewCount || scene.isCullSlotReady( tile._cullSlot ) == false )
                return false;
        }
        return true;
    }

    void FrameRecorder::drawShadowTiles( FramePassContext& context, RHIPipelineStateHandle pso, bool bTransparentBatch, vector_reference<const ShadowTileRef> listTile )
    {
        if ( listTile.empty() )
            return;
        if ( canMergeShadowTiles( pso, listTile ) )
        {
            context._resourceRegistry.registerBuffer( EngineStructuredBuffer::ShadowTiles, _state._shadowTileViews );
            context._passValues.setUint( passConstantNames().get( PassConstant::SwShadowTileCount ), static_cast<uint32>( _state._listShadowTileView.size() ) );
            // 가시 목록은 모든 슬롯이 나눠 쓰는 하나다 — 첫 타일의 슬롯으로 건다(`registerInstanceBuffer`). 타일마다의 인자 구간은 묶음이 고른다(`drawBatchGroup`).
            context._cullViewIndex = listTile[0]._cullSlot;
            drawGPUBatches( context, pso, bTransparentBatch, nullptr, listTile );
            return;
        }
        for ( const ShadowTileRef& tile : listTile )
        {
            beginShadowTile( context, *tile._pTile );
            context._cullViewIndex = tile._cullSlot;
            drawSceneMeshes( context, pso, bTransparentBatch );
        }
    }

    void FrameRecorder::drawCascadeShadowTiles( FramePassContext& context, bool bTransparentBatch )
    {
        // 그림자는 모든 타일을 덮는 상자로 거른 목록을 쓴다(언리얼의 뷰별 인스턴스 컬링에 해당한다). 끝나면 지금 뷰의 슬롯으로 돌아간다.
        const ViewShadowData&        shadow   = _pActiveView->_shadow;
        const RHIPipelineStateHandle pso      = _psoManager.getPassPSO( *context._pPassDesc );
        const uint32                 viewCull = context._cullViewIndex;
        context._cullViewIndex                = _pActiveView->_shadowCullSlot;

        // 캐스케이드 하나가 아틀라스 전체면 아틀라스가 생기기 전과 같다 — 뷰포트도 행렬도 바꾸지 않는다(점광 · 스폿은 다른 텍스처다).
        const bool bWholeAtlas = shadow._cascadeCount <= 1 && shadow._arrCascadeTile[0]._cell._size == _state._frameShadow._layout.getAtlasResolution();
        if ( bWholeAtlas )
        {
            drawSceneMeshes( context, pso, bTransparentBatch );
        }
        else
        {
            ShadowTileRef arrCascade[shaderslot::kShadowCascadeMax]{};
            const uint32  cascadeCount = MathUtil::min( shadow._cascadeCount, static_cast<uint32>( shaderslot::kShadowCascadeMax ) );
            for ( uint32 cascadeIndex = 0; cascadeIndex < cascadeCount; ++cascadeIndex )
            {
                // 주 시점의 캐스케이드 타일은 자기 컬링 슬롯의 목록을 그린다(그 캐스케이드 절두체로만 거른 것). 추가 뷰의 캐스케이드는 합친 칸이다.
                const bool bCascadeSlot  = _pActiveView == &_state.getMainView() && cascadeIndex < _state._cascadeCullCount;
                arrCascade[cascadeIndex] = ShadowTileRef{ &shadow._arrCascadeTile[cascadeIndex], bCascadeSlot ? _state._cascadeCullSlotBase + cascadeIndex : _pActiveView->_shadowCullSlot,
                                                          _pActiveView->_cascadeTileView + cascadeIndex };
            }
            drawShadowTiles( context, pso, bTransparentBatch, vector_reference<const ShadowTileRef>( arrCascade, cascadeCount ) );
            // 이 패스 컨텍스트는 패스마다 시드의 사본이지만, 기준 행렬로 되돌려 두면 뒤에 무엇이 붙어도 셰이딩과 같은 행렬을 본다.
            context._drawRoot._matrix = shadow._lightViewProj;
        }
        context._cullViewIndex = viewCull;
    }

    void FrameRecorder::drawLocalShadowTiles( FramePassContext& context, bool bTransparentBatch, bool bCacheLayer )
    {
        const RHIPipelineStateHandle  pso      = _psoManager.getPassPSO( *context._pPassDesc );
        const uint32                  viewCull = context._cullViewIndex;
        const vector<ShadowTileDraw>& listTile = _state._frameShadow._listLocalTile;
        // 캐시한 타일은 캐시 층의 깊이를 픽셀 깊이로 옮긴 뒤(ShadowCacheRestore — 층을 LocalShadowMap 역할 이름으로 건다) 움직이는 배치만 그린다.
        if ( bCacheLayer )
        {
            const TransientAttachmentPool::Attachment layer = _state._shadowCache.getLayer();
            context._resourceRegistry.registerTexture( attachmentNames()._localShadowMap, layer._texture, layer._srv );
        }
        // 캐시한 타일을 먼저 모두 복원한다 — 칸이 겹치지 않아 순서가 그림을 바꾸지 않고, 그 뒤 움직이는 배치 · 모든 배치를 타일 묶음 둘로 그린다.
        const RHIPipelineStateHandle restorePSO = _psoManager.getEnginePSO( RenderPassKind::ShadowCacheRestore );
        vector<ShadowTileRef>        listMovableTile;
        vector<ShadowTileRef>        listAllTile;
        listAllTile.reserve( listTile.size() );
        for ( uint32 tileIndex = 0; tileIndex < static_cast<uint32>( listTile.size() ); ++tileIndex )
        {
            // 점광 · 스폿 타일은 모든 뷰가 같으므로 어느 뷰든 그 타일의 슬롯이다(슬롯이 없으면 합친 칸).
            const ShadowTileRef tile{ &listTile[tileIndex], findLocalShadowCullSlot( tileIndex ), tileIndex };
            if ( bCacheLayer == false || _state._shadowCache.getAction( tileIndex ) == ShadowCacheTileAction::DrawAll )
            {
                listAllTile.push_back( tile );
                continue;
            }
            beginShadowTile( context, listTile[tileIndex] );
            drawFullscreen( context, restorePSO );
            listMovableTile.push_back( tile );
        }
        context._shadowCasterFilter = ShadowCasterFilter::MovableOnly;
        drawShadowTiles( context, pso, bTransparentBatch, vector_reference<const ShadowTileRef>( listMovableTile ) );
        context._shadowCasterFilter = ShadowCasterFilter::All;
        drawShadowTiles( context, pso, bTransparentBatch, vector_reference<const ShadowTileRef>( listAllTile ) );
        context._drawRoot._matrix = _pActiveView->_shadow._lightViewProj;
        context._cullViewIndex    = viewCull;
    }

    uint32 FrameRecorder::findLocalShadowCullSlot( uint32 localTileIndex ) const
    {
        if ( localTileIndex < _state._localShadowCullCount )
            return _state._localShadowCullSlotBase + localTileIndex;
        return _pActiveView->_shadowCullSlot;
    }

    void FrameRecorder::registerPassTexture( FramePassContext& context, const hashed_string& canonicalName, const hashed_string& attachmentName )
    {
        // 상태는 옮기지 않는다 — 선언한 입력은 레벨 콜백이 셰이더 읽기로 옮겼다(꺼진 효과가 가리키는 원본은 그 효과 패스의 입력 선언이 옮겼다). 패스 기록 면에는 텍스처 전이가 없다.
        const TransientAttachmentPool::Attachment attachment = findTransientAttachment( attachmentName );
        // 이 뷰에 없는 첨부(빠진 패스의 출력: 꺼진 SSAO · 데칼 없는 DBuffer · 타일 없는 점광 그림자 아틀라스)는 걸지 않는다. 셰이더는 그 역할의 기본값을 쓴다.
        if ( attachment._texture == nullptr )
            return;
        context._resourceRegistry.registerTexture( canonicalName, attachment._texture, attachment._srv );
        // 원본을 비켜 읽는 효과(블룸)는 그 원본의 텍셀 크기로 비켜야 한다. 반해상도 첨부면 프레임 텍셀의 두 배다. context 는 패스마다 시드의 사본이라 다음 패스로 새지 않는다.
        const optional<float4> texel = computeRoleTexel( canonicalName, attachment._width, attachment._height );
        if ( texel.has_value() )
            context._passValues.setFloat4( passConstantNames().get( PassConstant::SourceTexel ), *texel );
    }

    optional<float4> FrameRecorder::computeRoleTexel( const hashed_string& canonicalName, uint32 width, uint32 height )
    {
        const bool bNoPixels = width == 0 || height == 0;
        if ( bNoPixels || canonicalName != attachmentNames().getEngineTexture( EngineTextureRole::SourceColor ) )
            return nullopt;
        const float32 widthF  = static_cast<float32>( width );
        const float32 heightF = static_cast<float32>( height );
        return float4{ 1.0f / widthF, 1.0f / heightF, widthF, heightF };
    }

    void FrameRecorder::bindEngineTextures( FramePassContext& context )
    {
        if ( _pDevice == nullptr || context._pCmd == nullptr )
            return;

        // 주의: 여기서 updatePassConstants 를 부르지 않는다. 이 함수는 드로우 루프 안에서 불리므로 그러면
        // 드로우마다 라이트와 뷰 행렬을 다시 만들고(정규화, 외적, 4x4 곱 두 번) 카메라를 다시 찾고
        // hashed_string 을 여덟 개씩 intern 한다. 그 값들은 모두 프레임 상수라 execute/executePacket
        // 이 프레임 시드(_state._frameContext)에 한 번만 채우면 되고, 패스 컨텍스트는 그 시드를 복사해 간다.
        // 드로우마다 바뀌는 값은 상수 버퍼에 없다(루트 상수 · 인스턴스 버퍼).

        // DX11 과 GL 은 패스가 이름으로 건 엔진 텍스처를 역할마다 제 칸에 바인딩한다(bindless 에뮬레이션 — shaderslot::emulated 표).
        // DX12 와 VK 는 셰이더가 힙이나 배열을 직접 인덱싱한다. 리플렉션 바인더가 g_<Name>Index 를 채운다.
        if ( _pDevice->supportsNativeBindlessSampling() )
            return;

        // 역할 하나가 칸 하나라 고를 것이 없다 — 한 패스가 어떤 역할을 함께 읽어도 겹치지 않는다(예전에는 네 칸을 나눠 써 선언 밖에서 거는 쿠키 · 노출이 부딪혔다).
        // 이 함수는 드로우 루프 안에서 불린다. 이름은 `AttachmentNames` 가 한 번 intern 한 표에서 꺼낸다(드로우마다 intern 하지 않는다).
        const AttachmentNames& names = attachmentNames();
        for ( const EngineTextureRole role : EnumRange<EngineTextureRole>{} )
        {
            const RegisteredTexture* pRegistered = context._resourceRegistry.findTexture( names.getEngineTexture( role ) );
            if ( pRegistered != nullptr && pRegistered->_srv != kInvalidDescriptorIndex )
                (void)context._pCmd->bindTextureParameter( role, pRegistered->_srv ); // 에뮬 칸을 읽는 셰이더라 번호는 0 이다
        }
    }

    RHITextureHandle FrameRecorder::getScreenTarget() const
    {
        // 회전(Android)과 HDR 출력(데스크톱)은 함께 오지 않는다. HDR 은 SDR 만 내는 Android 에 없다(RHICapabilities::_displayOutputSupport).
        return _displayEncode.isActive() ? _displayEncode.getUITarget() : kRHIBackBufferTexture;
    }

    RHISurfaceRotation FrameRecorder::PresentTarget::getRotation() const
    {
        return RHISurfaceRotation{
            _transform, RHILogicalExtent{ _width, _height }
        };
    }

    FrameRecorder::PresentTarget FrameRecorder::resolveScreenTarget( const PresentTarget& target ) const
    {
        PresentTarget screen       = target;
        screen._texture            = getScreenTarget();
        screen._transform          = _pDevice->findTargetTransform( screen._texture );
        screen._format             = _pDevice->getUITargetFormat(); // 화면 대상(스왑체인 · HDR 의 UI RT)은 모두 UI 대상 포맷이다
        screen._bCapture           = SW_FALSE;
        screen._bCaptureToBack     = SW_FALSE;
        screen._bCaptureFromOutput = SW_FALSE;
        return screen;
    }

    bool FrameRecorder::shouldDrawCaptureOnScreen( const PresentTarget& target ) const
    {
        return target._bCaptureToBack == SW_TRUE && _pDevice->findTargetTransform( getScreenTarget() ) != RHISurfaceTransform::Identity;
    }

    FrameRecorder::PresentTarget FrameRecorder::resolvePresentTarget( const bool bSceneLayer ) const
    {
        // 렌더 텍스처와 호스트 타깃 뷰는 자기 출력 전체, 주 시점과 화면 사각형 뷰는 주 출력(백버퍼, 게임 뷰 RT)이다. 스크린샷 실행이면 백버퍼 대신 캡처
        // 텍스처에 그린다. 백버퍼는 핸들이 없어 읽을 수 없고, 후처리와 UI 가 끝난 최종 화면을 볼 방법이 그것뿐이다. 캡처는 주 출력만 받는다.
        const FrameViewTarget& activeView = *_pActiveView;
        RHITextureHandle       ownOutput{ 0 };
        const bool             bExtraViewOwnOutput = isRenderingExtraView() && activeView._outputKind == RenderViewOutputKind::RenderTexture && activeView._pOutputTexture != nullptr;
        if ( bExtraViewOwnOutput )
            ownOutput = activeView._pOutputTexture->getHandle();
        else if ( isRenderingExtraView() && activeView._outputKind == RenderViewOutputKind::ViewportTarget )
            ownOutput = activeView._viewportTarget;
        const bool bOwnOutput     = ownOutput != nullptr;
        const bool bCaptureActive = _pCapture != nullptr && _pCapture->isPresentActive(); // 개발 도구가 없는 구성은 캡처가 없다
        const bool bCapture       = bOwnOutput == false && ( _state._outputRenderTarget == nullptr ) && bCaptureActive;
        // 캡처를 백버퍼로 옮기는 것은 출력이 곧 백버퍼일 때만이다. 크기를 덮어쓴 출력(초상화 베이크)은 화면에 나가지 않는다(크기가 다르면 복사도 안 된다).
        const bool bCaptureToBack = bCapture && RHILogicalExtent{ _state._outputWidth, _state._outputHeight } == _pDevice->getBackBufferExtent();
        // 출력이 RT(에디터 게임 뷰)면 그 RT 에 그대로 그리고 끝에 캡처로 복사한다. 화면 사각형 뷰도 같은 RT 에 겹쳐 그리므로 뷰마다 복사하면
        // 마지막 복사가 화면과 같다.
        const bool bCaptureFromOutput = bOwnOutput == false && _state._outputRenderTarget != nullptr && bCaptureActive;

        PresentTarget target{};
        // 주 출력이 화면이면 화면 대상(`kRHIBackBufferTexture`, 스왑체인)이다. 미리 돌린 화면이면 그리는 쪽이 대상 회전(`_transform`)으로 돌려 쓴다.
        // HDR 출력이면 장면(Present)은 장면 출력 RT, 나머지(Canvas)는 UI RT 다 — 끝에 FrameDisplayEncode 가 합성 · 인코딩해 스왑체인으로 옮긴다.
        const RHITextureHandle sceneTarget = bSceneLayer ? _displayEncode.getSceneTarget() : RHITextureHandle{ 0 };
        const RHITextureHandle mainOutput  = _state._outputRenderTarget != nullptr ? _state._outputRenderTarget : sceneTarget != nullptr ? sceneTarget
                                                                                                                                         : getScreenTarget();
        target._texture                    = bOwnOutput ? ownOutput : bCapture ? _pCapture->getPresentTexture()
                                                                               : mainOutput;
        target._width                      = bOwnOutput ? activeView._outputWidth : _state._outputWidth;
        target._height                     = bOwnOutput ? activeView._outputHeight : _state._outputHeight;
        target._transform                  = _pDevice->findTargetTransform( target._texture );
        // 백버퍼는 디바이스가 채택한 포맷(Vulkan 은 서피스 협상 결과)이고, 텍스처는 그 텍스처가 기록한 포맷이다.
        target._format             = ( target._texture == kRHIBackBufferTexture ) ? _pDevice->getBackBufferFormat() : _pDevice->getTextureFormat( target._texture );
        target._bOwnOutput         = bOwnOutput ? SW_TRUE : SW_FALSE;
        target._bCapture           = bCapture ? SW_TRUE : SW_FALSE;
        target._bCaptureToBack     = bCaptureToBack ? SW_TRUE : SW_FALSE;
        target._bCaptureFromOutput = bCaptureFromOutput ? SW_TRUE : SW_FALSE;
        return target;
    }

    bool FrameRecorder::isLastSwapchainWriter( const RenderGraphPassDesc& passDesc ) const
    {
        return _pLastSwapchainWriter == nullptr || &passDesc == _pLastSwapchainWriter;
    }

    void FrameRecorder::registerRainOcclusion( FramePassContext& context ) const
    {
        const FrameRainOcclusion& rain = _state._rainOcclusion;
        if ( rain.isDrawn() )
            context._resourceRegistry.registerTexture( attachmentNames().getEngineTexture( EngineTextureRole::RainOcclusion ), rain.getDepth()._texture, rain.getDepth()._srv );
    }

    void FrameRecorder::drawRainOcclusion()
    {
        FrameRainOcclusion& rain = _state._rainOcclusion;
        // 그림자 패스 밖의 그리기다 — 방향광 그림자 패스(깊이 역할 ShadowMap)의 PSO 와 그 서술(머티리얼 거르기)로 그린다.
        const RenderGraphPassDesc*   pShadowPass = nullptr;
        const RHIPipelineStateHandle pso         = FrameRainOcclusion::findShadowPSO( _psoManager, _pipelineResource, pShadowPass );
        const bool                   bNoRainDraw = rain.isActive() == false || pso == nullptr;
        if ( bNoRainDraw || _pCmd == nullptr )
            return;
        SW_PROFILE_SCOPE( "RT.RainOcclusion" );
        // 그림자 타일과 같은 그리기다 — 그림자 PSO · 머티리얼 변형이 루트 상수 행렬(g_SwDrawMatrix)로 투영한다. 컬링만 맵의 슬롯이다.
        FramePassContext context = _state._frameContext;
        context._pCmd            = _pCmd;
        context._passType        = RenderPassKind::Shadow;
        context._pPassDesc       = pShadowPass;
        context._cullViewIndex   = rain.getCullSlot();
        context._resourceRegistry.reset();
        registerLightBuffer( context );
        registerSurfaceDeformLayer( context );
        context._drawRoot._matrix = rain.getViewProjection();

        const RHITextureSlot& depth = rain.getDepth();
        _pCmd->prepareTextureForRenderTarget( depth._texture );
        _pCmd->beginRenderPass( RHIRenderPassBeginInfo::depthOnly( depth._texture, RHIRenderPassLoadOp::Clear ).setExtent( RHIPhysicalExtent{ depth._width, depth._height } ) );
        drawSceneMeshes( context, pso, false );
        _pCmd->endRenderPass();
        _pCmd->prepareTextureForShaderRead( depth._texture );
        rain.markDrawn();
    }

    void FrameRecorder::registerSurfaceDeformLayer( FramePassContext& context ) const
    {
        if ( _state._surfaceDeform._texture.isReady() == false )
            return;
        const Texture2D* pDeform = _state._surfaceDeform._texture.getOperation()->getTexture();
        context._resourceRegistry.registerTexture( attachmentNames().getEngineTexture( EngineTextureRole::SurfaceDeform ), pDeform->getHandle(), pDeform->getSRV() );
    }

    void FrameRecorder::registerInstanceBuffer( FramePassContext& context )
    {
        if ( _state._gpuScene.getInstanceBuffer() == nullptr || _state._gpuScene.getInstanceSRV() == kInvalidDescriptorIndex )
            return;
        // 이름 "SwInstances" ↔ binding.hlsli 의 g_SwInstances / PassCB g_SwInstancesIndex (canonical 매칭).
        context._resourceRegistry.registerBuffer( EngineStructuredBuffer::Instances,
                                                  _state._gpuScene.getInstanceBuffer(), _state._gpuScene.getInstanceSRV() );
        context._passValues.setUint( passConstantNames().get( PassConstant::SwInstanceCount ), _state._gpuScene.getInstanceSlotCount() ); // 칸 순 버퍼 — 인스턴스 번호는 칸이다

        // 배치 표. 패스당 한 번 건다. 배치마다 다른 값(인스턴스 시작 · 모프 풀 시작 · 정점 풀 시작)이 모두 여기 있어
        // 드로우는 배치 번호만 실어 나른다. 그래서 같은 PSO 의 배치들을 멀티 드로우 하나로 낼 수 있다.
        if ( _state._gpuScene.getBatchInfoBuffer() != nullptr && _state._gpuScene.getBatchInfoSRV() != kInvalidDescriptorIndex )
        {
            context._resourceRegistry.registerBuffer( EngineStructuredBuffer::Batches, _state._gpuScene.getBatchInfoBuffer(), _state._gpuScene.getBatchInfoSRV() );
            context._passValues.setUint( passConstantNames().get( PassConstant::SwBatchCount ), _state._gpuScene.getIndirectCommandCount() );
        }

        // 모프 결과 풀. 패스당 한 번 건다. 배치는 시작 오프셋을 배치 표에 싣는다(드로우 사이에
        // 바인딩이 바뀌지 않는다는 이 엔진의 규약). 안 걸리면 셰이더가 g_SwMorphVerticesIndex 로 알아채고
        // 입력 스트림을 그대로 쓴다.
        const RHIStructuredBuffer& morphBuffer = _state._deform._meshMorphPool.getMorphBuffer();
        if ( morphBuffer._buffer != nullptr && morphBuffer._srv != kInvalidDescriptorIndex )
        {
            context._resourceRegistry.registerBuffer( EngineStructuredBuffer::MorphVertices, morphBuffer._buffer, morphBuffer._srv );
            context._passValues.setUint( passConstantNames().get( PassConstant::SwMorphVertexCount ), _state._deform._meshMorphPool.getResultVertexCapacity() );
        }
        // 스킨 칸 표는 패스당 한 번 건다. 스키닝을 디스패치할 수 없으면 걸지 않고, 칸이 있는 인스턴스는 그리지 않는다(레스트 포즈로 대신 그리지 않는다, 풀이 오류를 남겼다).
        // 진단(SkipDispatch)이면 스킨 결과가 없어 걸지 않는다 — 칸 있는 인스턴스는 그 진단에서 그려지지 않는다.
        const RHIStructuredBuffer& skinResultOffsetBuffer = _state._deform._meshMorphPool.getSkinResultOffsetBuffer();
        const bool                 bSkinResultOffsets     = _state._deform._bDeformDispatchSkipped == SW_FALSE && _state._deform._meshMorphPool.isSkinDispatchable() && skinResultOffsetBuffer._buffer != nullptr &&
                                        skinResultOffsetBuffer._srv != kInvalidDescriptorIndex;
        if ( bSkinResultOffsets )
        {
            context._resourceRegistry.registerBuffer( EngineStructuredBuffer::SkinResultOffsets, skinResultOffsetBuffer._buffer, skinResultOffsetBuffer._srv );
            context._passValues.setUint( passConstantNames().get( PassConstant::SwSkinResultOffsetCount ), _state._deform._meshMorphPool.getSkinResultOffsetCount() );
            // 스킨 결과는 두 벌이다. 이번 벌의 이동과 지난 프레임 결과가 든 벌의 이동(없으면 무효, 셰이더가 이번 위치를 지난 위치로 쓴다).
            context._passValues.setUint( passConstantNames().get( PassConstant::SwSkinResultShift ), _state._deform._meshMorphPool.getSkinCurrentShift() );
            context._passValues.setUint( passConstantNames().get( PassConstant::SwSkinPreviousShift ), _state._deform._meshMorphPool.getSkinPreviousShift() );
        }

        // 지난 월드 행렬 — 패스당 한 번. 화면 속도를 쓰는 패스의 정점 셰이더만 읽는다. 안 걸리면 셰이더가 이번 행렬을 쓴다(속도는 카메라 움직임뿐).
        const RHIStructuredBuffer& previousWorldBuffer = _state._gpuScene.getPreviousInstanceWorldBuffer();
        if ( previousWorldBuffer._buffer != nullptr && previousWorldBuffer._srv != kInvalidDescriptorIndex )
        {
            context._resourceRegistry.registerBuffer( EngineStructuredBuffer::PreviousInstanceWorlds, previousWorldBuffer._buffer, previousWorldBuffer._srv );
            context._passValues.setUint( passConstantNames().get( PassConstant::SwPreviousInstanceWorldCount ), _state._gpuScene.getPreviousInstanceWorldCount() );
        }

        // 정점 애니메이션(VAT) 표 — 패스당 한 번. 시계는 게임 스레드의 군중 시계(스냅샷)라 인스턴스 시각 오프셋과 더하면 CPU 의 클립 시각이다.
        const RHIStructuredBuffer& vertexAnimationBuffer = _state._deform._vertexAnimationPool.getBuffer();
        if ( vertexAnimationBuffer._buffer != nullptr && vertexAnimationBuffer._srv != kInvalidDescriptorIndex )
        {
            context._resourceRegistry.registerBuffer( EngineStructuredBuffer::VertexAnimation, vertexAnimationBuffer._buffer, vertexAnimationBuffer._srv );
            context._passValues.setUint( passConstantNames().get( PassConstant::SwVertexAnimationCount ), _state._deform._vertexAnimationPool.getWordCount() );
            context._passValues.setFloat( passConstantNames().get( PassConstant::SwVertexAnimationTime ), _state._gpuScene.getVertexAnimationTime() );
        }
        // 머티리얼 애니메이션 시계(툰 UV 애니메이션) — VAT 와 같은 장면 애니메이션 시계지만 VAT 표와 무관하게 늘 건다.
        context._passValues.setFloat( passConstantNames().get( PassConstant::SwMaterialTime ), _state._gpuScene.getVertexAnimationTime() );

        // 컬링이 실제로 목록을 만들었을 때만 건다. 안 걸리면 셰이더가 g_SwVisibleInstanceIDsIndex 로 알아채고
        // 배치 시작 + 서수를 쓴다(컬링 없음 경로). 반대로 목록만 걸고 컬링을 안 돌리면 **비어 있는
        // 목록**을 읽어 모두 0 번 인스턴스를 그린다. 그래서 둘은 반드시 같이 켜지고 같이 꺼진다.
        // 목록은 모든 슬롯이 나눠 쓰는 하나다. 슬롯의 구간은 간접 인자의 시작 인스턴스가 건너뛴다(`GPUScene::fillSlotArgs`), 칸 수는 모든 슬롯의 합이다.
        const RHIStructuredBuffer& cullVisible               = _state._gpuScene.getCullVisibleInstances();
        const bool                 bVisibleInstanceListReady = _framePassRecorder.isGPUCullingActive() != SW_FALSE && _state._gpuScene.isCullSlotReady( context._cullViewIndex ) &&
                                               cullVisible._srv != kInvalidDescriptorIndex;
        if ( bVisibleInstanceListReady )
        {
            context._resourceRegistry.registerBuffer( EngineStructuredBuffer::VisibleInstanceIDs, cullVisible._buffer, cullVisible._srv );
            context._passValues.setUint( passConstantNames().get( PassConstant::SwVisibleSlotCount ), _state._gpuScene.getCullLayout().getVisibleCount() );
            context._passValues.setUint( passConstantNames().get( PassConstant::SwVisiblePerSlot ), _state._gpuScene.getCullLayout()._visiblePerSlot );
            return;
        }
        // 컬링이 없는 길 — 인스턴스 버퍼가 칸 순이라 차례(배치 시작 + 서수)로는 읽을 수 없다. 차례 → 칸 목록(패스 · 레이어로 거르는 슬롯이 있으면 슬롯별 목록)을 같은 자리에 건다.
        // 컬링 목록과 같은 형식이라 한 셰이더가 두 길을 읽는다. 시작 인스턴스는 그 목록 안의 배치 구간이다(`GPUScene::computeStartInstance` · `collectCPUFilteredSlotLists`).
        const RHIStructuredBuffer& cpuFilteredList = _state._gpuScene.getCPUFilteredInstanceList();
        if ( cpuFilteredList._buffer != nullptr && cpuFilteredList._srv != kInvalidDescriptorIndex )
        {
            context._resourceRegistry.registerBuffer( EngineStructuredBuffer::VisibleInstanceIDs, cpuFilteredList._buffer, cpuFilteredList._srv );
            context._passValues.setUint( passConstantNames().get( PassConstant::SwVisibleSlotCount ), _state._gpuScene.getCPUFilteredInstanceListCount() );
        }
    }

    void FrameRecorder::registerPostProcessTextures( FramePassContext& context )
    {
        // 뷰의 후처리 텍스처는 셋업이 이번 프레임에 읽힌 것만 골라 두었다(`applyViewPassConstants`). 걸린 것이 없으면 셰이더는 그 효과를 끈 상수를 받았다.
        const FrameViewTarget& view = *_pActiveView;
        if ( view._pColorGradingLUT != nullptr )
            context._resourceRegistry.registerTexture( attachmentNames().getEngineTexture( EngineTextureRole::ColorGradingLUT ), view._pColorGradingLUT->getHandle(), view._pColorGradingLUT->getSRV() );
        if ( view._pColorGradingLUTBlend != nullptr )
            context._resourceRegistry.registerTexture( attachmentNames().getEngineTexture( EngineTextureRole::ColorGradingLUTBlend ), view._pColorGradingLUTBlend->getHandle(), view._pColorGradingLUTBlend->getSRV() );
        if ( view._pBloomDirtMask != nullptr )
            context._resourceRegistry.registerTexture( attachmentNames().getEngineTexture( EngineTextureRole::BloomDirtMask ), view._pBloomDirtMask->getHandle(), view._pBloomDirtMask->getSRV() );
    }

    void FrameRecorder::registerLightBuffer( FramePassContext& context )
    {
        // 2D 빛 쿠키 아틀라스 — 쿠키를 쓴 빛이 있는 프레임에만 역할 텍스처로 건다(셰이더는 g_LightCookieAtlasIndex 로 걸렸는지 본다).
        const Texture2D* pCookieAtlas = _state._cookieAtlas.hasCookies() ? _state._cookieAtlas.findAtlas() : nullptr;
        if ( pCookieAtlas != nullptr )
            context._resourceRegistry.registerTexture( attachmentNames().getEngineTexture( EngineTextureRole::LightCookieAtlas ), pCookieAtlas->getHandle(), pCookieAtlas->getSRV() );
        // 개수는 버퍼가 없어도 채운다. 셰이더는 0 이면 빛을 돌지 않는다(앰비언트만).
        context._passValues.setUint( passConstantNames().get( PassConstant::SwLightCount ), _state._lightBuffer.isBindable() ? _state._lightBuffer.getCount() : 0u );
        // 셰이더 읽기 도우미의 범위(빛 · 그림자 타일 · 그리드 · 프로브) — 버퍼의 원소 수다. 걸지 않은 버퍼는 0 이라 아무것도 읽지 않는다.
        context._passValues.setUint( passConstantNames().get( PassConstant::SwLightElementCount ), _state._lightBuffer.isBindable() ? _state._lightBuffer.getBuffer()._capacityElements : 0u );
        // 마스크 볼륨(라이트 버퍼 꼬리, mask_volume.hlsli) — 버퍼를 걸지 않으면 0 이라 읽지 않는다.
        context._passValues.setUint( passConstantNames().get( PassConstant::SwMaskVolumeFirst ), _state._lightBuffer.getMaskVolumeFirst() );
        context._passValues.setUint( passConstantNames().get( PassConstant::SwMaskVolumeCount ), _state._lightBuffer.isBindable() ? _state._lightBuffer.getMaskVolumeCount() : 0u );
        // 지금 그리는 뷰의 라이트 그리드(t12). 없으면(생산자 None, 투영이 깨진 뷰) 셰이더는 목록 전체를 돈다.
        // 그리드 첫 단어와 버퍼는 같이 켜지고 같이 꺼진다 — 첫 단어만 있고 버퍼가 없으면 셰이더가 빈 슬롯을 읽는다(LightGrid::hasGrid 가 둘 다 본다).
        const RHIStructuredBuffer* pGridBuffer = _state._lightBuffer.isBindable() ? _state._lightBuffer.findGridBuffer() : nullptr;
        const bool                 bGridReady  = pGridBuffer != nullptr && pGridBuffer->_buffer != nullptr && pGridBuffer->_srv != kInvalidDescriptorIndex;
        const uint32               gridBase    = bGridReady ? _state._lightBuffer.getGridBase( _pActiveView->_lightGridIndex ) : constant::invalid_index::kUint32;
        context._passValues.setUint( passConstantNames().get( PassConstant::SwLightGridBase ), gridBase );
        context._passValues.setUint( passConstantNames().get( PassConstant::SwLightGridWordCount ), bGridReady ? pGridBuffer->_capacityElements : 0u );
        // 라이트 프로브 SH9 · 반사 프로브 · 스카이 라이트(t13) — 올린 원소가 있는 프레임에만 있다. 셰이더는 g_SwLightProbesIndex 로 걸렸는지 본다.
        // 라이트 버퍼와 따로 건다: 스카이 라이트는 라이트가 하나도 없는 장면에도 있다.
        const RHIStructuredBuffer* pProbeBuffer = _state._lightBuffer.findProbeBuffer();
        if ( pProbeBuffer != nullptr )
            context._resourceRegistry.registerBuffer( EngineStructuredBuffer::LightProbes, *pProbeBuffer );
        context._passValues.setUint( passConstantNames().get( PassConstant::SwLightProbeElementCount ), pProbeBuffer != nullptr ? pProbeBuffer->_capacityElements : 0u );
        if ( _state._lightBuffer.isBindable() == false )
            return;
        const RHIStructuredBuffer& buffer = _state._lightBuffer.getBuffer();
        context._resourceRegistry.registerBuffer( EngineStructuredBuffer::Lights, buffer );
        if ( bGridReady )
            context._resourceRegistry.registerBuffer( EngineStructuredBuffer::LightGrid, *pGridBuffer );
    }

    void FrameRecorder::registerMaterialBuffer( FramePassContext& context, const GPUMeshBatchBinding& binding, RHIPipelineStateHandle pso )
    {
        // 배치의 셰이더 타입에 해당하는 머티리얼 데이터 버퍼. 이름 "SwMaterials" ↔ binding.hlsli 의 g_SwMaterials(t5).
        // 바인더가 리플렉션 슬롯에 걸고, 셰이더는 인스턴스의 materialIndex 로 원소를 읽는다(드로우별 CB 바인딩 없음).
        if ( binding._materialBuffer == nullptr || binding._materialSRV == kInvalidDescriptorIndex )
        {
            // 머티리얼 없는 배치. 빈 슬롯으로 그리지 않는다(Vulkan 은 partially-bound 슬롯을 실제로 읽으면 정의되지 않는다).
            // 폴백은 이 PSO 셰이더의 레이아웃(stride · 텍스처 인덱스 필드)으로 만든 것을 고른다. 공용 256 바이트를 걸면 DX11 이 드로우마다
            // "structure stride 256 vs 24" 를 낸다(SRV 의 구조 stride 는 셰이더 선언과 같아야 한다).
            const ShaderBindingLayout* pLayout = ( context._lastLayoutPSO == pso ) ? context._pLastLayout : _psoManager.findLayout( pso );
            const ShaderBindingSlot*   pSlot   = ( pLayout != nullptr ) ? pLayout->find( EngineStructuredBuffer::Materials ) : nullptr;
            if ( pSlot == nullptr || pSlot->_elementStride == 0 )
                return; // 셰이더가 머티리얼 버퍼를 선언하지 않았다. 걸 것도 없다.
            const RHIStructuredBuffer* pFallback            = _state._gpuScene.findMaterialFallback( pLayout );
            const bool                 bUseFallbackMaterial = pFallback != nullptr && pFallback->isValid() && pFallback->_srv != kInvalidDescriptorIndex;
            if ( bUseFallbackMaterial )
            {
                context._resourceRegistry.registerBuffer( EngineStructuredBuffer::Materials, pFallback->_buffer, pFallback->_srv );
                context._drawRoot._materialCount = 1u;
            }
            else if ( _bMaterialFallbackMissingLogged.exchange( 1, std::memory_order_relaxed ) == 0 )
            {
                // 여기서 조용히 나가면 t5 가 빈 채로 드로우가 나가고 Vulkan 은 디바이스를 잃는다.
                // 막는 것은 ensureMaterialPSOs 쪽이고, 그래도 새면 원인을 알 수 있게 남긴다.
                SW_LOG_ERROR_ID( "FrameRecorder.NoMaterialFallbackBuffer", "No material fallback buffer for stride %# - this draw goes out with g_SwMaterials empty.",
                                 pSlot->_elementStride );
            }
            return;
        }
        context._resourceRegistry.registerBuffer( EngineStructuredBuffer::Materials, binding._materialBuffer, binding._materialSRV );
        context._drawRoot._materialCount = binding._materialCount;
    }

    RHIBufferSRVIndex FrameRecorder::resolveSharedConstantBuffer( FramePassContext& context, const ShaderBindingLayout& layout, EngineConstantBuffer buffer,
                                                                  SharedConstantBufferTable& table, FramePassContext::SharedCbMemo& memo )
    {
        const ShaderEngineCbPlan& plan = layout.getEngineCbPlan( buffer );
        if ( plan.isEmpty() )
            return kInvalidDescriptorIndex;
        // 링의 구간 쓰기는 다섯 백엔드 모두 기록할 때 장치에 닿는다(DX11 도 즉시 컨텍스트) — 다른 리스트가 올린 칸을 함께 건다.
        const uint64 tableKey   = plan._layoutHash;
        const bool   bSameTable = memo._generation == table.getGeneration() && memo._tableKey == tableKey;
        if ( bSameTable && memo._index != kInvalidDescriptorIndex )
            return memo._index;
        const RHIBufferSRVIndex index = ShaderParameterBinder::resolveSharedConstantBuffer( *context._pCmd, buffer, plan, tableKey, context._resourceRegistry, context._passValues,
                                                                                            table, _state._passCbRing, context._passName );
        memo._generation              = table.getGeneration();
        memo._tableKey                = tableKey;
        memo._index                   = index;
        return index;
    }

    void FrameRecorder::rememberLayout( FramePassContext& context, RHIPipelineStateHandle pso, const ShaderBindingLayout* pLayout ) const
    {
        context._pLastLayout = pLayout;
        // 자기 루트 블록을 쓰는 셰이더(입자 · 캔버스 류)는 블록이 더 짧다 — 그 끝을 넘겨 쓰지 않는다(개발 구성의 RHI.RootConstantsMismatch). 모르면 0 이다.
        const uint32 requiredDwords         = MathUtil::divideAndRoundUp<uint32>( _pDevice->getPipelineShaderInfo( pso )._rootConstantBytes, 4u );
        context._lastLayoutRootDwords       = requiredDwords == 0 ? DrawRootConstants::kDwordCount : MathUtil::min( requiredDwords, DrawRootConstants::kDwordCount );
        context._bLastLayoutReadsRootSource = requiredDwords >= DrawRootConstants::kSourceDwordEnd ? SW_TRUE : SW_FALSE;
        context._lastLayoutPSO              = pso;
    }

    bool FrameRecorder::bindForDraw( FramePassContext& context, RHIPipelineStateHandle pso, RHIBufferSRVIndex materialCb,
                                     const RHITextureSRVIndex* pMaterialTextureSRV, uint32 surfaceQuarterTurns )
    {
        if ( _pDevice == nullptr || context._pCmd == nullptr )
            return false;
        SW_PROFILE_COUNT( "RT.Draw.bindForDraw", 1 ); // 그리기 묶음마다 한 번 — RT.Draw.indirectCalls 와 견주면 묶음 밖 그리기(데칼 · 후처리 · 입자) 몫이 보인다

        // 같은 PSO 로 연속 드로우하는 것이 흔한 패턴이라, 패스 로컬 1칸 캐시로
        // FramePSOManager::findLayout() 의 뮤텍스 + 해시맵 조회를 매 드로우 반복하지 않게 한다.
        if ( context._lastLayoutPSO != pso )
            rememberLayout( context, pso, _psoManager.findLayout( pso ) );
        const ShaderBindingLayout* pLayout = context._pLastLayout;
        if ( pLayout == nullptr || pLayout->isEmpty() )
            return true; // 걸 것이 없다(바인딩 없는 셰이더) — 그대로 그린다

        // 그리기마다 바뀌는 값은 루트/푸시 상수로 싣는다. 커맨드 리스트에 값이 그대로 들어가므로 드로우끼리 덮어쓸 수 없고 PassCB 는 패스당 하나면 된다.
        // 그림자 타일 원소 · 첫 슬롯은 비워 둔다. 타일을 묶어 그리는 묶음만 그 뒤에 덮는다(`drawBatchGroup`). 화면 회전 수는 미리 돌린 백버퍼에 쓰는 풀스크린 그리기만 0 이 아니다.
        // 원본(SourceColor) 번호도 루트로 싣는다(binding.hlsli g_SwDrawSource). 쿠키 칸 · 이어 그린 후처리처럼 원본만 바뀌는 그리기가 PassCB 칸을 새로 잡지 않는다.
        const hashed_string&     sourceName = attachmentNames().getEngineTexture( EngineTextureRole::SourceColor );
        const RegisteredTexture* pSource    = context._resourceRegistry.findTexture( sourceName );
        DrawRootConstants        root       = context._drawRoot;
        root._shadowTileEntry               = constant::invalid_index::kUint32;
        root._shadowTileFirstSlot           = 0u;
        root._surfaceQuarterTurns           = surfaceQuarterTurns;
        root._source                        = pSource != nullptr ? static_cast<uint32>( pSource->_srv ) : constant::invalid_index::kUint32;
        context._pCmd->setGraphicsRootConstants( context._lastLayoutRootDwords, &root, 0 );

        // 앞 드로우가 이미 올린 슬롯에 다른 값을 다시 쓰지 않는다 — GPU 가 나중에 읽는 DX12 · Vulkan 에서는 그 패스의 모든 드로우가 마지막 값을 본다
        // (데칼 여럿이 마지막 데칼의 상자로 그려졌다). 그리기마다 바뀌는 값은 모두 루트로 옮겼다. 여기서 새 슬롯을 받는 것은 한 패스 안에서 PassCB 배치가 다른
        // PSO 로 바꿔 그릴 때다(씬 배치 사이의 입자 · 지연 타일 종류 · 겹침 그리기). 그 칸을 패스마다 하나로 줄이려면 동적 오프셋이 필요하다.
        // 버전이 바뀌어도 바이트가 같으면 같은 슬롯이다. 바이트는 셰이더가 읽는 칸만 센다 — 루트에서 원본을 읽는 PSO 는 PassCB 의 원본 칸을 뺀다.
        // PSO 가 바뀌어 PassCB 배치가 달라지면 같은 값에서 다른 바이트가 나와 해시가 다르다(RHI.ConstantBufferRewrittenInFrame).
        const ShaderEngineCbPlan& passPlan        = pLayout->getEngineCbPlan( EngineConstantBuffer::Pass );
        const uint64              cbLayoutHash    = passPlan._layoutHash;
        const uint32              valuesVersion   = context._passValues.getVersion();
        const uint32              registryVersion = context._resourceRegistry.getVersion();
        const bool                bVersionsSame   = context._lastCbValuesVersion == valuesVersion && context._lastCbRegistryVersion == registryVersion && context._lastCbLayoutHash == cbLayoutHash;
        const uint64              cbBytesHash     = bVersionsSame ? context._lastCbBytesHash
                                                                  : ShaderParameterBinder::hashPassConstantBuffer( passPlan, context._resourceRegistry, context._passValues,
                                                                                                  context._bLastLayoutReadsRootSource != SW_FALSE ? &sourceName : nullptr );
        const bool                bBytesSame      = bVersionsSame || ( context._lastCbLayoutHash == cbLayoutHash && context._lastCbBytesHash == cbBytesHash );
        // 버퍼의 바이트가 이미 맞나(올리기를 건너뛴다)와, 슬롯 상태까지 그대로인가(리소스 재바인딩을 건너뛴다)는 따로다. 후자는 레지스트리가 그대로이고 PSO 도 같아야 한다 —
        // 슬롯 상태는 PSO 가 바뀌거나 패스를 여는 순간 비고(FramePassContext::_lastBindPSO), 에뮬 백엔드는 원본 같은 엔진 텍스처를 레지스트리대로 칸에 건다.
        // 올려야 하면 늘 새 슬롯을 받는다 — 슬롯은 받은 문맥이 한 번만 쓴다. 문맥은 값으로 복사되므로(프레임 시드 · 패스 진입) "아직 그리지 않은 슬롯" 을 문맥으로 가를 수 없고,
        // 구간 쓰기가 그 자리에 가는 DX11(`RHICapabilities::_bConstantPageWritesInPlace`)에서는 같은 슬롯을 다시 쓰면 앞서 기록한 그리기가 뒤 값을 본다.
        const bool bCbUpToDate = context._passCbIndex != kInvalidDescriptorIndex && context._lastCbIndex == context._passCbIndex && bBytesSame;
        if ( bCbUpToDate == false && passPlan.isEmpty() == false )
            acquirePassCb( context );
        const bool bBindUpToDate = bCbUpToDate && bVersionsSame && context._lastBindPSO == pso;

        // 에뮬 백엔드의 엔진 텍스처 칸도 PSO 를 걸면 빈다 — 이 드로우가 다시 걸어야 하는 것과 같은 조건이다(예전에는 PSO 앞에서 걸어, 슬롯을 비우는 백엔드면 사라질 자리였다).
        if ( bBindUpToDate == false )
            bindEngineTextures( context );

        // 뷰 · 프레임 상수 버퍼는 그 뷰 · 프레임의 첫 패스가 한 번 올린 슬롯을 함께 건다. 이 패스가 이미 찾았으면(세대 · 배치가 같다) 표를 다시 묻지 않는다.
        EngineConstantBufferSlots engineBuffers{};
        engineBuffers._passSlice  = context._passCb;
        engineBuffers._passIndex  = context._passCbIndex;
        engineBuffers._viewIndex  = resolveSharedConstantBuffer( context, *pLayout, EngineConstantBuffer::View, _state._passCbRing.getViewTable(), context._viewCbMemo );
        engineBuffers._frameIndex = resolveSharedConstantBuffer( context, *pLayout, EngineConstantBuffer::Frame, _state._passCbRing.getFrameTable(), context._frameCbMemo );
        // 셰이더가 읽는 뷰 · 프레임 버퍼를 못 걸면(배치가 칸보다 크다) 그리지 않는다 — 걸리지 않은 루트 CBV 를 읽으면 DX12 는 페이지 폴트다(바인더가 이유를 남겼다).
        const bool bViewCbMissing  = pLayout->getEngineCbPlan( EngineConstantBuffer::View ).isEmpty() == false && engineBuffers._viewIndex == kInvalidDescriptorIndex;
        const bool bFrameCbMissing = pLayout->getEngineCbPlan( EngineConstantBuffer::Frame ).isEmpty() == false && engineBuffers._frameIndex == kInvalidDescriptorIndex;
        if ( bViewCbMissing || bFrameCbMissing )
            return false;

        const BindlessIndexCheckSite  indexCheck{ _pDevice, context._passName };
        const BindlessIndexCheckSite* pIndexCheck = &indexCheck;
        ShaderParameterBinder::bindGraphics( *context._pCmd, *pLayout, context._resourceRegistry, context._passValues, engineBuffers, materialCb,
                                             _pDevice->supportsNativeBindlessSampling(), pMaterialTextureSRV, bCbUpToDate, bBindUpToDate, pIndexCheck );

        context._lastBindPSO           = pso;
        context._lastCbIndex           = context._passCbIndex;
        context._lastCbValuesVersion   = valuesVersion;
        context._lastCbRegistryVersion = registryVersion;
        context._lastCbLayoutHash      = cbLayoutHash;
        context._lastCbBytesHash       = cbBytesHash;

        // 셰이더 메시지 변형 패스(표의 kGPUMessageTarget — Present 의 fullscreen_blit)는 드로우마다 링을 u4 에 건다. 링이 없으면(-gv_gpuMessages 꺼짐) 아무것도 하지 않는다.
        if ( RenderPassKindInfo::find( context._passType ).isGPUMessageTarget() )
            _state._gpuMessages.bindGraphics( *context._pCmd );
        return true;
    }

    void FrameRecorder::drawSceneMeshes( FramePassContext& context, RHIPipelineStateHandle pso, bool bTransparentPass )
    {
        if ( _pDevice == nullptr || context._pCmd == nullptr )
            return;

        if ( _state._gpuScene.isUploaded() )
        {
            drawGPUBatches( context, pso, bTransparentPass, nullptr, {} );
            return;
        }

        // 그릴 메시가 하나도 없다.
        //
        // 주의: 씬을 다시 순회하는 폴백이나 배치마다 drawInstanced 를 부르는 두 번째 드로우 루프를 두지 않는다.
        // 네 백엔드가 모두 인다이렉트 드로우를 지원하고, 경로가 둘이면 새 기능(컬링 · 정렬 · 인스턴스 애니메이션)이
        // 한쪽에만 들어가 다른 쪽이 조용히 다른 그림을 낸다.
    }

    void FrameRecorder::drawTransparentQueue( FramePassContext& context, RHIPipelineStateHandle pso )
    {
        if ( _pDevice == nullptr || context._pCmd == nullptr )
            return;
        const vector<GPUTransparentParticleSlot>& listParticleSlot = findActiveParticleSlots();
        if ( _state._gpuScene.isUploaded() )
        {
            drawGPUBatches( context, pso, true, &listParticleSlot, {} );
            return;
        }
        // 메시가 없으면 입자만 이 뷰의 순서로 그린다.
        drawSceneMeshes( context, pso, true );
        (void)drawParticleSlots( context, vector_reference<const GPUTransparentParticleSlot>( listParticleSlot ) );
    }

    const vector<GPUTransparentParticleSlot>& FrameRecorder::findActiveParticleSlots() const
    {
        if ( isRenderingExtraView() && _pActiveView->_bHasParticleOrder == SW_TRUE )
            return _pActiveView->_listParticleSlot;
        return _state._gpuScene.getParticleSlots();
    }

    const GPUMeshBatchPSO& FrameRecorder::BatchDrawState::getBatchPSO( uint32 batchIndex ) const
    {
        return _pBatchPSO[_listVariant[batchIndex]];
    }

    uint32 FrameRecorder::countDrawGroup( const BatchDrawState& state, uint32 orderIndex, bool bDrawsParticles ) const
    {
        const uint32 batchCount = static_cast<uint32>( state._batches.size() );
        const uint32 batchIndex = ( state._pOrder != nullptr ) ? ( *state._pOrder )[orderIndex] : orderIndex;
        uint32       groupCount = 1;
        if ( state._bMerge == false )
            return groupCount;
        while ( orderIndex + groupCount < batchCount )
        {
            const uint32 nextBatchIndex = ( state._pOrder != nullptr ) ? ( *state._pOrder )[orderIndex + groupCount] : orderIndex + groupCount;
            // 다음 입자의 자리가 묶음 안에 들면 멀티 드로우 묶음을 그 자리에서 끊는다.
            const bool bParticleInside = bDrawsParticles && state._particleSlotCursor < state._listParticleSlot.size() &&
                                         state._listParticleSlot[state._particleSlotCursor]._drawPosition <= orderIndex + groupCount;
            const bool bGroupEnds = nextBatchIndex != batchIndex + groupCount || bParticleInside;
            // 다음 배치를 읽는 판정은 묶음이 이어질 때만 한다 — 차례 그대로 이어 부른다.
            const bool bNextExcluded = bGroupEnds || shouldDrawCasterBatch( state._casterFilter, state._batches[nextBatchIndex] ) == false ||
                                       shouldDrawHighlightBatch( state._highlightStyleFilter, state._batches[nextBatchIndex] ) == false;
            if ( bNextExcluded || isSameDrawGroup( state, batchIndex, nextBatchIndex ) == false )
                break;
            ++groupCount;
        }
        return groupCount;
    }

    void FrameRecorder::drawBatchRound( FramePassContext& context, BatchDrawState& inoutState, bool bDrawsParticles )
    {
        const uint32 batchCount = static_cast<uint32>( inoutState._batches.size() );
        uint32       orderIndex{ 0 };
        while ( orderIndex < batchCount )
        {
            if ( bDrawsParticles && drawParticleRun( context, inoutState._listParticleSlot, inoutState._particleSlotCursor, orderIndex ) )
            {
                inoutState._boundPSO          = nullptr;
                inoutState._boundVertexBuffer = nullptr;
            }
            const uint32               batchIndex       = ( inoutState._pOrder != nullptr ) ? ( *inoutState._pOrder )[orderIndex] : orderIndex;
            const GPUMeshBatch&        head             = inoutState._batches[batchIndex];
            const GPUMeshBatchBinding& headBinding      = inoutState._bindings[batchIndex];
            const bool                 bHeadNotDrawable = headBinding.hasGeometry() == false || head.hasDrawSlots() == false || shouldDrawBatchInPass( *inoutState._pMaterialFilter, head, headBinding ) == false ||
                                          shouldDrawCasterBatch( inoutState._casterFilter, head ) == false || shouldDrawHighlightBatch( inoutState._highlightStyleFilter, head ) == false;
            if ( bHeadNotDrawable )
            {
                ++orderIndex;
                continue;
            }
            const uint32 groupCount = countDrawGroup( inoutState, orderIndex, bDrawsParticles );
            // 이 패스의 뷰가 만든 인자를 쓴다. 그림자 패스가 메인 카메라 인자를 쓰면 화면 밖에서
            // 화면 안으로 그림자를 드리우는 물체가 사라진다.
            if ( drawBatchGroup( context, inoutState, batchIndex, groupCount ) )
                ++inoutState._drawCallCount;
            orderIndex += groupCount;
        }
    }

    void FrameRecorder::drawGPUBatches( FramePassContext& context, RHIPipelineStateHandle pso, bool bTransparentPass, const vector<GPUTransparentParticleSlot>* pParticleSlot,
                                        vector_reference<const ShadowTileRef> listShadowTile )
    {
        SW_PROFILE_SCOPE( "RT.Draw.gpuBatches" );

        // 패스 PSO 가 없으면(셋업이 만들지 못하고 알렸다) 앞서 묶인 파이프라인으로 대신 그리지 않는다.
        const bool bCannotDraw = _pDevice == nullptr || context._pCmd == nullptr || _state._gpuScene.isUploaded() == false || pso == nullptr;
        if ( bCannotDraw )
            return;
        // GPU 가 개수를 맡은 업로드인데 이번 프레임 컬링이 돌지 않았으면 인자는 지난 프레임의 가시 구간 것이고 거는 목록은 차례 목록이라 서로 맞지 않는다. 그리지 않는다.
        // 컬링하지 못할 조건은 업로드 앞에서 CPU 개수 길로 보내므로(`FramePassRecorder::canGenerateCommandsOnGPU` · `GPUScene::hasAllCullViewBuffers`) 여기 닿는 것은 파이프라인 선언 오류뿐이다.
        if ( _state._gpuScene.isIndirectCountGPUFilled() && _framePassRecorder.isGPUCullingActive() == false )
        {
            SW_LOG_ERROR_ONCE_ID( "FrameRecorder.SceneDrawWithoutCulling",
                                  "Pass '%#' draws scene batches with GPU-filled indirect counts, but GPU culling did not run this frame - the batches are not drawn", context._passName );
            return;
        }

        context.setPipeline( pso );

        const bool bInstanced = _pDevice->supportsInstancedSceneDraw() &&
                                _state._gpuScene.getInstanceSRV() != kInvalidDescriptorIndex;
        if ( bInstanced )
            registerInstanceBuffer( context );

        BatchDrawState state{};
        state._listShadowTile = listShadowTile;
        state._boundPSO       = pso;
        state._casterFilter   = context._shadowCasterFilter;
        state._batches        = bTransparentPass ? _state._gpuScene.getTransparentBatches() : _state._gpuScene.getOpaqueBatches();
        state._bindings       = bTransparentPass ? _state._gpuScene.getTransparentBatchBindings() : _state._gpuScene.getOpaqueBatchBindings();
        SW_ASSERT( state._bindings.size() == state._batches.size() );
        // 시간만 보면 무엇이 비싼지 알 수 없다. 배치가 몇 개로 묶였는지가 해석의 전제다.
        SW_PROFILE_COUNT( ProfileKey::kDrawGPUBatchCount.c_str(), state._batches.size() );

        // 간접 인자 슬롯은 업로드 순서대로 불투명 다음 투명으로 놓인다.
        state._batchOffset = bTransparentPass ? static_cast<uint32>( _state._gpuScene.getOpaqueBatches().size() ) : 0u;

        // 같은 PSO · 정점 버퍼 · 머티리얼(버퍼 · CB · 에뮬 텍스처 칸 · 원소 수)의 연속 배치는 drawIndexedIndirect 한 번(멀티 드로우)이다. 배치마다
        // 다른 값은 배치 표(g_SwBatches)와 인스턴스 슬롯 스트림(슬롯 1)이 준다. 간접 인자의 startInstance 가 배치 시작이라 입력
        // 어셈블러가 인스턴스마다 자기 전역 자리를 넘기고, 정점은 그 인스턴스의 meshBatchIndex 로 표를 읽는다. 드로우 ID 도 루트
        // 상수 주입도 없다(DX12 커맨드 시그니처에 루트 상수를 넣으면 ExecuteIndirect 가 두 배 느려진다. 실측이다). 멀티 드로우가 없는
        // 백엔드(DX11)는 하나씩 부른다. 드로우 루프의 비용은 호출 수라, 배치가 많은 씬에서는 RT 프레임의 큰 몫이 된다.
        state._bMerge = isDrawMergeEnabled() && _pDevice->getCapabilities()._bMultiDrawIndirect != SW_FALSE;
        // 패스가 머티리얼로 배치를 거르면(메시 외곽선 — 외곽선을 켠 머티리얼만) 그 밖의 배치는 그리지도 묶지도 않는다. 거르기는 패스 서술의 것이다(서술이 없는 그리기는 표의 기본값).
        state._passType        = context._passType;
        state._pMaterialFilter = context._pPassDesc != nullptr ? &context._pPassDesc->_resolvedMaterialFilter : &RenderPassKindInfo::find( context._passType ).getDefaultMaterialFilter();
        // 강조 패스는 자기 방식의 인스턴스가 있는 배치만 그린다(언리얼 CustomDepth 처럼 그 플래그의 프리미티브만). 나머지 배치의 간접 인자는 내지 않는다.
        state._highlightStyleFilter = RenderPassKindInfo::find( context._passType ).getHighlightStyleMask();

        state._argsBuffer = _state._gpuScene.getCullArgs()._buffer;
        state._argsBase   = _state._gpuScene.getCullLayout().getArgsBase( context._cullViewIndex );
        // 추가 뷰의 투명 패스는 그 뷰의 순서로 배치를 돈다(GPUViewTransparentOrder). 묶기는 그 순서에서 이웃이고 번호도 이어진 것만 — 간접 인자는 번호 순으로 놓여 있다.
        const bool bExtraView     = isRenderingExtraView();
        const bool bUsesViewOrder = bTransparentPass && bExtraView && _pActiveView->_listTransparentBatchOrder.size() == state._batches.size();
        if ( bUsesViewOrder )
            state._pOrder = &_pActiveView->_listTransparentBatchOrder;
        // 인스턴스 슬롯 스트림(슬롯 1). 씬 드로우는 모두 이 스트림에서 자기 자리를 읽는다 — PSO 를 걸 때마다 메시 스트림과 함께 다시 건다(drawBatchGroup).
        // 컬링 없는 백엔드의 추가 뷰는 꼬리를 그 뷰 순서로 다시 놓은 자기 스트림을 쓴다(GPU 정렬 백엔드는 늘 공용 스트림).
        state._slotStream = ( bExtraView && _pActiveView->_bUsesViewSlotStream == SW_TRUE ) ? _pActiveView->_instanceSlotStream._buffer : _state._gpuScene.getInstanceSlotStream();
        // 투명 큐의 입자는 배치 순서의 자기 자리(`GPUTransparentParticleSlot::_drawPosition`) 앞에 끼운다. 입자 그리기가 PSO 를 바꾸므로
        // 메시로 돌아올 때 PSO 와 정점 스트림을 다시 건다(drawBatchRound 가 걸린 PSO 를 잊고, `drawParticleRun` 이 에뮬 텍스처 슬롯을 다시 건다).
        if ( pParticleSlot != nullptr )
            state._listParticleSlot = vector_reference<const GPUTransparentParticleSlot>( *pParticleSlot );

        // 겹침 모드(ShadedWireframe)는 배치를 두 번 그린다 — Lit PSO 로 한 번, 그 모드의 PSO(선 · 깊이 바이어스)로 한 번. 입자는 첫 번째에만 끼운다.
        // 보기 모드는 지금 그리는 뷰의 설정이다(씬 뷰만 ShadedWireframe 이고 게임 뷰는 Lit 일 수 있다).
        const RenderViewMode viewMode       = _pActiveView->_settings._viewMode;
        const bool           bOverlayDraw   = RenderViewModeInfo::find( viewMode )._bOverlay && RenderPassKindInfo::find( state._passType ).shouldApplyViewMode();
        const RenderViewMode arrDrawMode[]  = { bOverlayDraw ? RenderViewMode::Lit : viewMode, viewMode };
        const uint32         drawRoundCount = bOverlayDraw ? 2u : 1u;
        for ( uint32 drawRound = 0; drawRound < drawRoundCount; ++drawRound )
        {
            if ( _psoManager.findBatchPSORow( pso, bTransparentPass, arrDrawMode[drawRound], state._pBatchPSO, state._listVariant ) == false )
            {
                SW_LOG_ERROR_ONCE_ID( "FrameRecorder.NoBatchPSORow", "Pass '%#' draws scene batches with a PSO that the frame PSO table does not have (view mode %#) - the batches are not drawn", context._passName,
                                      RenderViewModeInfo::find( arrDrawMode[drawRound] )._pName );
                continue;
            }
            SW_ASSERT( state._listVariant.size() == state._batches.size() );
            drawBatchRound( context, state, drawRound == 0 );
        }
        // 모든 배치보다 가까운 입자(자리 = 배치 수)를 마저 그린다.
        (void)drawParticleRun( context, state._listParticleSlot, state._particleSlotCursor, MathUtil::kMaxUInt32 );
        SW_PROFILE_COUNT( ProfileKey::kDrawIndirectCalls.c_str(), state._drawCallCount );
    }

    bool FrameRecorder::isSameDrawGroup( const BatchDrawState& state, uint32 headIndex, uint32 otherIndex ) const
    {
        const GPUMeshBatch&        other                  = state._batches[otherIndex];
        const GPUMeshBatchBinding& otherBinding           = state._bindings[otherIndex];
        const GPUMeshBatchBinding& headBinding            = state._bindings[headIndex];
        const bool                 bOtherBatchNotDrawable = otherBinding.hasGeometry() == false || other.hasDrawSlots() == false || shouldDrawBatchInPass( *state._pMaterialFilter, other, otherBinding ) == false;
        if ( bOtherBatchNotDrawable )
            return false;
        // 정점 · 인덱스 버퍼는 짝이다(풀의 둘, 아니면 메시의 둘) — 정점 버퍼가 같으면 인덱스 버퍼도 같다.
        const GPUMeshBatchPSO& headPSO  = state.getBatchPSO( headIndex );
        const GPUMeshBatchPSO& otherPSO = state.getBatchPSO( otherIndex );
        // 상태도 같아야 한다 — 직전 변형으로 그리는 묶음이 다 된 묶음에 섞이면 기다리는 수에서 빠진다.
        const bool bSamePSO = otherPSO._pso == headPSO._pso && otherPSO._state == headPSO._state && otherPSO._bBaseFallback == headPSO._bBaseFallback;
        if ( otherBinding._vertexBuffer != headBinding._vertexBuffer || bSamePSO == false )
            return false;
        // 머티리얼을 읽지 않는 셰이더(깊이 · 그림자의 불투명 변형)는 머티리얼이 병합 키가 아니다.
        if ( headPSO._pLayout != nullptr && headPSO._pLayout->usesMaterialData() == false )
            return true;
        // 머티리얼 CB 는 그 슬롯을 실제로 거는 셰이더에서만 병합 키다(`GPUMeshBatchBinding::canShareMaterialBinding`).
        const bool bMaterialCbIsKey = otherBinding._materialCb != headBinding._materialCb && headPSO._pLayout != nullptr && headPSO._pLayout->usesMaterialCb();
        return GPUMeshBatchBinding::canShareMaterialBinding( headBinding, otherBinding, bMaterialCbIsKey );
    }

    bool FrameRecorder::drawBatchGroup( FramePassContext& context, BatchDrawState& inoutState, uint32 headIndex, uint32 groupCount )
    {
        // 이 머티리얼의 퍼뮤테이션으로 그린다. 주의: 패스 PSO 하나로 모두 그리면 머티리얼이 선언한
        // 정적 스위치(유리의 MATERIAL_BLEND_TRANSLUCENT 같은)가 쿠킹되기만 하고 한 번도 걸리지 않는다.
        // 표는 기록 전에 다 풀렸다(`FramePSOManager::buildBatchPSOTable`). 여기서는 읽기만 한다.
        const GPUMeshBatch&          head          = inoutState._batches[headIndex];
        const GPUMeshBatchBinding&   headBinding   = inoutState._bindings[headIndex];
        const uint32                 argumentIndex = inoutState._batchOffset + headIndex;
        const GPUMeshBatchPSO&       headPSO       = inoutState.getBatchPSO( headIndex );
        const RHIPipelineStateHandle batchPSO      = headPSO._pso;
        // 변형을 만드는 중이면 이번 프레임은 빠지거나(PSO 0) 직전 변형으로 그려진다.
        if ( headPSO._state == RenderPSOCache::MaterialPSOState::Building && batchPSO == nullptr )
        {
            SW_PROFILE_COUNT( "RT.PSO.pendingBatches", 1 );
            _pendingPSOBatchCount.fetch_add( 1, std::memory_order_relaxed );
        }
        else if ( headPSO._state == RenderPSOCache::MaterialPSOState::Building )
        {
            _fallbackPSOBatchCount.fetch_add( 1, std::memory_order_relaxed );
            if ( headPSO._bBaseFallback != SW_FALSE )
                _baseFallbackPSOBatchCount.fetch_add( 1, std::memory_order_relaxed );
        }
        // 변형이 없는 묶음(0)은 그리지 않는다 — 앞 묶음의 PSO 로 그리면 틀린 그림이다. 실패는 만들 때 오류를 남겼다.
        if ( batchPSO == nullptr )
            return false;
        if ( context._lastLayoutPSO != batchPSO )
            rememberLayout( context, batchPSO, headPSO._pLayout ); // 바인더 · 머티리얼 폴백이 저장소(뮤텍스)를 묻지 않는다
        if ( batchPSO != inoutState._boundPSO )
        {
            context.setPipeline( batchPSO ); // 정점 슬롯을 비운다 — 스트림은 아래에서 다시 건다
            inoutState._boundPSO          = batchPSO;
            inoutState._boundVertexBuffer = nullptr;
            if ( inoutState._slotStream != nullptr )
                context._pCmd->setVertexBuffer( constant::render::kInstanceSlotStreamSlot, inoutState._slotStream, constant::render::kInstanceSlotStreamStride, 0 );
        }
        // 정점 · 인덱스 풀 하나라 PSO 가 그대로면 다시 걸지 않는다. 풀 밖 메시(예산 초과)만 자기 버퍼를 건다. 둘은 짝이라 정점 버퍼로만 바뀜을 본다.
        if ( headBinding._vertexBuffer != inoutState._boundVertexBuffer )
        {
            RHIMeshVertexStreams::bind( *context._pCmd, headBinding._vertexBuffer, headBinding._attributeOffset, head._mesh->getVertexFormat() );
            context._pCmd->setIndexBuffer( headBinding._indexBuffer, headBinding._indexStride, 0 );
            inoutState._boundVertexBuffer = headBinding._vertexBuffer;
        }

        // 루트 상수 = { 머티리얼 원소 수 }. 그룹 안에서 같다.
        registerMaterialBuffer( context, headBinding, batchPSO );
        // 네이티브 bindless 는 배치 텍스처 칸이 비어 있다(번호는 머티리얼 원소에 있고, 생존 검사는 GPUScene::upload 가 한다).
        const RHITextureSRVIndex* pEmulatedTextureSRV = _pDevice->supportsNativeBindlessSampling() ? nullptr : headBinding._emulatedMaterialTextures._arrSRV;
        if ( bindForDraw( context, batchPSO, headBinding._materialCb, pEmulatedTextureSRV ) == false )
            return false;
#if !defined( SW_SHIPPING )
        // 렌더링 런타임 디버그(주 시점만 — 렌더 타깃 창이 보는 풀): 프레임 디버거의 멈춤 지점 뒤 드로우는 내지 않고, 통계는 삼각형 상한(GPU 컬링 전)을 센다.
        RenderDebugRegistrySubsystem* const pDebug     = _state._pRenderDebug;
        const bool                          bRecording = pDebug != nullptr && pDebug->isRecording();
        if ( bRecording && isRenderingExtraView() == false )
        {
            uint64 triangleCount = 0;
            for ( uint32 groupIndex = 0; groupIndex < groupCount; ++groupIndex )
            {
                const GPUMeshBatch& batch = inoutState._batches[headIndex + groupIndex];
                triangleCount += static_cast<uint64>( batch._indexCount / 3u ) * batch._visibleCapacity;
            }
            if ( pDebug->recordDraw( context._passName, batchPSO.getPacked(), headPSO._pLayout, head._indexCount, groupCount, triangleCount ) == false )
                return false;
        }
#endif
        if ( inoutState._listShadowTile.empty() )
        {
            drawGroupArgs( context, inoutState._argsBuffer, inoutState._argsBase, argumentIndex, groupCount );
            return true;
        }
        // 묶어 그리는 그림자 타일 — 바인딩은 위에서 한 번이고, 타일마다 칸 뷰포트 · 타일 원소(루트 상수 1 · 2 칸, binding.hlsli g_SwShadowTileEntry) · 그 타일 슬롯의 인자만 바꾼다.
        const GPUCullLayout& layout = _state._gpuScene.getCullLayout();
        for ( const ShadowTileRef& tile : inoutState._listShadowTile )
        {
            const float32 cellSize = static_cast<float32>( tile._pTile->_cell._size );
            context._pCmd->setViewport( RHIViewport{ static_cast<float32>( tile._pTile->_cell._x ), static_cast<float32>( tile._pTile->_cell._y ), cellSize, cellSize } );
            const uint32 arrTileRootConstant[] = { tile._tileView, tile._cullSlot };
            context._pCmd->setGraphicsRootConstants( static_cast<uint32>( sizeof( arrTileRootConstant ) / sizeof( arrTileRootConstant[0] ) ), arrTileRootConstant, kShadowTileRootConstantOffset );
            drawGroupArgs( context, inoutState._argsBuffer, layout.getArgsBase( tile._cullSlot ), argumentIndex, groupCount );
        }
        inoutState._drawCallCount += static_cast<uint32>( inoutState._listShadowTile.size() ) - 1u; // 부르는 쪽이 묶음마다 하나를 센다
        return true;
    }

    void FrameRecorder::drawGroupArgs( FramePassContext& context, RHIBufferHandle argsBuffer, uint32 argsBase, uint32 firstArgument, uint32 groupCount ) const
    {
        constexpr uint32 kStride = static_cast<uint32>( sizeof( RHIDrawIndexedIndirectCommand ) );
        const GPUScene&  scene   = _state._gpuScene;
        // 묶음이 압축 구간으로 빈틈없이 나뉘면 구간마다 살아남은 인자만 개수 버퍼로 그린다 — 아니면(구간 밖 배치가 섞였거나 패스가 더 잘게 끊었다) 원래 인자를 그대로 그린다.
        if ( scene.hasCompactSegments() == false || GPUScene::isCompactSegmentSpan( scene.getCompactSegmentCounts(), firstArgument, groupCount ) == false )
        {
            context._pCmd->drawIndexedIndirect( argsBuffer, ( argsBase + firstArgument ) * kStride, groupCount, nullptr, 0 );
            return;
        }
        for ( uint32 head = firstArgument; head < firstArgument + groupCount; head += scene.getCompactSegmentCounts()[head] )
        {
            context._pCmd->drawIndexedIndirect( argsBuffer, ( argsBase + scene.getCompactArgsElement( head ) ) * kStride, scene.getCompactSegmentCounts()[head], argsBuffer,
                                                ( argsBase + scene.getCompactCountElement( head ) ) * kStride );
        }
    }

    bool FrameRecorder::drawParticleRun( FramePassContext& context, vector_reference<const GPUTransparentParticleSlot> listSlot, uint32& inOutCursor, uint32 position )
    {
        uint32 slotEnd = inOutCursor;
        while ( slotEnd < listSlot.size() && listSlot[slotEnd]._drawPosition <= position )
        {
            ++slotEnd;
        }
        if ( slotEnd == inOutCursor )
            return false;
        const vector_reference<const GPUTransparentParticleSlot> listRun = listSlot.subspan( inOutCursor, slotEnd - inOutCursor );
        inOutCursor                                                      = slotEnd;
        return drawParticleSlots( context, listRun );
    }

    bool FrameRecorder::drawParticleSlots( FramePassContext& context, vector_reference<const GPUTransparentParticleSlot> listSlot )
    {
        const vector<GPUParticleBatch>& listBatch   = _state._gpuScene.getParticleBatches();
        const RHIPipelineStateHandle    pso         = _state._particleRenderer.findPSO( _psoManager );
        const bool                      bCannotDraw = _pDevice == nullptr || context._pCmd == nullptr || listBatch.empty() || listSlot.empty() || pso == nullptr;
        if ( bCannotDraw )
            return false;
        // 정점은 셰이더가 SV_VertexID 로 만든다 — PSO 의 입력 레이아웃이 비어 정점 버퍼를 걸지 않는다.
        context.setPipeline( pso );
        // 엔진 상수 버퍼(ViewCB 의 g_ViewProj · g_InvViewProj)를 건다. 입자 버퍼 · 텍스처 · 루트 상수는 그 뒤에 입자 렌더러가 건다.
        if ( bindForDraw( context, pso, kInvalidDescriptorIndex ) == false )
            return false;
        (void)_state._particleRenderer.drawBatches( *context._pCmd, listBatch, listSlot, _state._gpuScene.getCullSlotVisibility( context._cullViewIndex ) );
        return true;
    }

    void FrameRecorder::drawLightCookieAtlas()
    {
        const vector<LightCookieAtlas::CellDraw>& listDraw       = _state._cookieAtlas.getPendingDraws();
        const Texture2D*                          pAtlas         = _state._cookieAtlas.findAtlas();
        const bool                                bNothingToDraw = listDraw.empty() || pAtlas == nullptr || _pDevice == nullptr || _pCmd == nullptr;
        if ( bNothingToDraw )
        {
            _state._cookieAtlas.clearPendingDraws();
            return;
        }

        // 칸에 옮겨 그리는 PSO(전체 화면 블릿 셰이더, 아틀라스 포맷)는 PSO 관리자가 저장소에 둔다 — 디바이스를 바꾸면 저장소가 비고 다시 만든다.
        const RHIPipelineStateHandle pso = _psoManager.getOrCreateGlobalPSO( LightCookieAtlas::makeCellPSODesc( engine::getSubsystem<EngineDefaultAssets>()._shaderFullscreenBlit.get(), pAtlas->getFormat() ), "2D light cookie atlas" );
        if ( pso == nullptr )
        {
            _state._cookieAtlas.clearPendingDraws();
            return;
        }

        // 상태 전이는 렌더 패스 밖에서 — 쿠키는 읽기, 아틀라스는 그리기.
        for ( const LightCookieAtlas::CellDraw& draw : listDraw )
        {
            _pCmd->prepareTextureForShaderRead( draw._pTexture->getHandle() );
        }
        _pCmd->prepareTextureForRenderTarget( pAtlas->getHandle() );

        // 다른 칸은 지난 프레임에 그린 그대로다
        _pCmd->beginRenderPass( RHIRenderPassBeginInfo::color( pAtlas->getHandle(), RHIRenderPassLoadOp::Load ).setExtent( RHIPhysicalExtent{ shaderslot::kLightCookieAtlasSize, shaderslot::kLightCookieAtlasSize } ) );

        // 칸마다 뷰포트를 그 칸으로 잡고 쿠키를 원본(SourceColor)으로 걸어 블릿한다. 원본 번호는 루트 상수라(g_SwDrawSource) PassCB 칸은 이 패스에 하나다.
        FramePassContext context = _state._frameContext;
        context._pCmd            = _pCmd;
        for ( const LightCookieAtlas::CellDraw& draw : listDraw )
        {
            uint32 cellX{ 0 };
            uint32 cellY{ 0 };
            uint32 cellSize{ 0 };
            LightCookieAtlas::computeCellRect( draw._cell, cellX, cellY, cellSize );
            _pCmd->setViewport( RHIViewport{ static_cast<float32>( cellX ), static_cast<float32>( cellY ), static_cast<float32>( cellSize ), static_cast<float32>( cellSize ) } );
            context._resourceRegistry.reset();
            context._resourceRegistry.registerTexture( attachmentNames().getEngineTexture( EngineTextureRole::SourceColor ), draw._pTexture->getHandle(), draw._pTexture->getSRV() );
            drawFullscreen( context, pso );
        }
        _pCmd->endRenderPass();
        _pCmd->prepareTextureForShaderRead( pAtlas->getHandle() );
        _state._cookieAtlas.clearPendingDraws();
    }

    void FrameRecorder::drawTextureLayerBakes()
    {
        const bool bNoRecorder = _pDevice == nullptr || _pCmd == nullptr;
        if ( bNoRecorder || engine::isEveryEngineSubsystemBound() == false )
            return;
        TextureCache&                   textures = engine::getSubsystem<AssetManager>().getAssetCache<TextureCache>();
        vector<TextureLayerBakeRequest> listRequest;
        textures.takeLayerBakes( listRequest );
        if ( listRequest.empty() )
            return;
        SW_PROFILE_SCOPE( "RT.LayerBake" );
        // 텍스처 칸을 루트 상수로 채운다 — 네이티브 bindless 는 전역 번호, 에뮬 백엔드는 머티리얼 칸에 걸고 그 서수(캔버스와 같은 길).
        const auto bindTexture = [this]( const Texture2D* pTexture, uint32 slot, uint32& outRoot )
        {
            outRoot = pTexture != nullptr ? Texture2D::bindMaterialTexture( *_pCmd, pTexture->getSRV(), slot, pTexture ) : constant::invalid_index::kUint32;
        };
        const auto findReady = [&textures]( const string& path ) -> const Texture2D*
        {
            const Texture2D* pTexture = path.empty() ? nullptr : textures.find( path );
            return pTexture != nullptr && pTexture->isRHIValid() ? pTexture : nullptr;
        };

        for ( TextureLayerBakeRequest& request : listRequest )
        {
            if ( textures.find( request._albedoTarget ) == nullptr )
                continue; // 고른 뒤에 요청한 쪽이 결과를 놓았다 — 그릴 곳이 없다
            // [0] 작업 타깃 · [1] 결과 타깃, 각 (알베도, 표면).
            const Texture2D* arrTarget[2][2] = {
                {findReady( request._albedoScratch ), findReady( request._surfaceScratch )},
                { findReady( request._albedoTarget ),  findReady( request._surfaceTarget )}
            };
            const Texture2D* pBase        = findReady( request._base );
            bool             bInputsReady = pBase != nullptr && arrTarget[1][0] != nullptr && arrTarget[1][1] != nullptr;
            bInputsReady                  = bInputsReady && ( request.getDrawCount() < 2u || ( arrTarget[0][0] != nullptr && arrTarget[0][1] != nullptr ) );
            for ( const TextureLayerBakeLayer& layer : request._listLayer )
            {
                bInputsReady = bInputsReady && findReady( layer._mask ) != nullptr && ( layer._smear.empty() || findReady( layer._smear ) != nullptr );
            }
            if ( bInputsReady == false )
            {
                textures.deferLayerBake( std::move( request ) ); // 읽는 중이거나 디바이스 교체로 다시 만드는 중 — 다음 프레임에 다시
                continue;
            }
            const RHIPipelineStateHandle pso = _psoManager.getOrCreateGlobalPSO( TextureLayerBakeRequest::makePSODesc( engine::getSubsystem<EngineDefaultAssets>()._shaderLayerBake.get(), arrTarget[1][0]->getFormat() ), "UV layer bake" );
            if ( pso == nullptr )
                continue; // 못 만든 까닭은 PSO 관리자가 남겼다

            const uint32     width          = arrTarget[1][0]->getWidth();
            const uint32     height         = arrTarget[1][0]->getHeight();
            const Texture2D* pSourceAlbedo  = pBase;
            const Texture2D* pSourceSurface = nullptr;
            for ( uint32 drawIndex = 0; drawIndex < request.getDrawCount(); ++drawIndex )
            {
                const uint32                 targetSet = request.writesResult( drawIndex ) ? 1u : 0u;
                const TextureLayerBakeLayer* pLayer    = request._listLayer.empty() ? nullptr : &request._listLayer[drawIndex];
                const Texture2D*             pMask     = pLayer != nullptr ? findReady( pLayer->_mask ) : nullptr;
                const Texture2D*             pSmear    = pLayer != nullptr ? findReady( pLayer->_smear ) : nullptr;
                // 상태 전이는 렌더 패스 밖에서 — 읽는 것은 읽기, 이번 타깃은 그리기.
                const Texture2D* const arrRead[TextureLayerBakeConstants::kTextureCount] = { pSourceAlbedo, pSourceSurface, pMask, pSmear };
                for ( const Texture2D* pRead : arrRead )
                {
                    if ( pRead != nullptr )
                        _pCmd->prepareTextureForShaderRead( pRead->getHandle() );
                }
                _pCmd->prepareTextureForRenderTarget( arrTarget[targetSet][0]->getHandle() );
                _pCmd->prepareTextureForRenderTarget( arrTarget[targetSet][1]->getHandle() );

                // 전체 화면이 모든 픽셀을 덮는다. 뷰포트 · 가위는 패스가 연 크기 그대로다.
                const RHIRenderPassColorTarget arrColor[2] = {
                    RHIRenderPassColorTarget{arrTarget[targetSet][0]->getHandle(), RHIRenderPassLoadOp::DontCare},
                    RHIRenderPassColorTarget{arrTarget[targetSet][1]->getHandle(), RHIRenderPassLoadOp::DontCare},
                };
                _pCmd->beginRenderPass( RHIRenderPassBeginInfo::colors( arrColor, 2 ).setExtent( RHIPhysicalExtent{ width, height } ) );
                _pCmd->setPipelineState( pso );
                // setPipelineState 가 슬롯 상태를 비운다 — 텍스처는 PSO 뒤에 건다.
                TextureLayerBakeConstants constants{};
                if ( pLayer != nullptr )
                    constants.packLayer( *pLayer );
                for ( uint32 slot = 0; slot < TextureLayerBakeConstants::kTextureCount; ++slot )
                {
                    bindTexture( arrRead[slot], slot, constants.atTexture( slot ) );
                }
                static_assert( sizeof( constants._arrDword ) == shaderslot::GPUStructSize::findBytes( "engine/shaders/layer_bake.hlsl", shaderslot::cbname::kRootConstants ),
                               "layer_bake.hlsl 의 루트 상수와 크기가 같아야 한다(shaderslot::kGPUStructSizes)" );
                _pCmd->setGraphicsRootConstants( TextureLayerBakeConstants::kRootDwordCount, constants._arrDword, 0 );
                _pCmd->draw( 3, 0 );
                _pCmd->endRenderPass();
                pSourceAlbedo  = arrTarget[targetSet][0];
                pSourceSurface = arrTarget[targetSet][1];
            }
            // 결과는 머티리얼이 읽는다 — 읽기 상태로 둔다.
            _pCmd->prepareTextureForShaderRead( arrTarget[1][0]->getHandle() );
            _pCmd->prepareTextureForShaderRead( arrTarget[1][1]->getHandle() );
            textures.recordLayerBaked( request._albedoTarget );
        }
    }

    void FrameRecorder::drawFullscreen( FramePassContext& context, RHIPipelineStateHandle pso, uint32 quarterTurns, const RHITextureSRVIndex* pMaterialTextureSRV, RHIBufferSRVIndex passBuffer )
    {
        // PSO 가 없으면 그리지 않는다 — 앞서 묶인 파이프라인이나 백엔드 기본 파이프라인으로 대신 그리지 않는다(없는 이유는 셋업이 알렸다).
        if ( context._pCmd == nullptr || pso == nullptr )
            return;
        context.setPipeline( pso );
        if ( bindForDraw( context, pso, kInvalidDescriptorIndex, pMaterialTextureSRV, quarterTurns ) == false )
            return;
        // 패스 버퍼는 PSO · 공통 바인딩 뒤에 건다. setPipelineState 가 슬롯 상태를 비운다.
        if ( passBuffer != kInvalidDescriptorIndex )
            context._pCmd->bindStructuredBuffer( passBuffer, shaderslot::kPassBuffer );
        context._pCmd->draw( 3, 0 );
    }
} // namespace sw
