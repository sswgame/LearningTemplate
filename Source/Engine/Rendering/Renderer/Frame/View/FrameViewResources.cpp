/**
 * @file FrameViewResources.cpp
 * @brief 뷰 하나의 GPU 자원 수명(트랜지언트 첨부 · 히스토리 · 가림 타일)과 프레임마다의 패스 고르기입니다.
 */
#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/View/FrameViewResources.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/DevCallTable.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHIUploadPhase.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Diagnostics/IRenderFrameSink.h"
#include "Engine/Rendering/Renderer/Extension/FrameExtensionPasses.h"
#include "Engine/Rendering/Renderer/Frame/AttachmentNames.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFrameSettings.h"
#include "Engine/Rendering/Renderer/Frame/PostProcess/FrameAutoExposure.h"
#include "Engine/Rendering/Renderer/Frame/PostProcess/FrameUpscale.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewTarget.h"
#include "Engine/Rendering/Renderer/Frame/View/HZBLayout.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderConvergenceSample.h"
#include "Engine/Rendering/Renderer/Frame/View/TemporalJitterSequence.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraphAliasPlan.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraphMemoryPlan.h"
#include "Engine/Rendering/Renderer/Lighting/ShadowFilter.h"
#include "Engine/Rendering/Renderer/Pipeline/GBufferLayout.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassInputSignature.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"
#include "Engine/Rendering/Renderer/Scene/GPUScene.h"
#include "Engine/Rendering/Renderer/Scene/GPUTransparentSorter.h"
#include "Engine/System/Config/EngineConfig.h"

namespace sw
{
    void FrameViewTarget::resetState()
    {
        static_cast<FrameViewState&>( *this ) = FrameViewState{};
    }

    const TransientAttachmentPool::Attachment& FrameViewTarget::findSceneDepth() const
    {
        return _transientPool.find( AttachmentNames::getBuiltin()._sceneDepth );
    }

    uint32 FrameViewTarget::computeTemporalJitterPhaseCount() const
    {
        const uint32 outputWidth = _transientPool.getOutputWidth();
        return TemporalJitterSequence::computePhaseCount( outputWidth > 0 ? static_cast<float32>( _transientPool.getWidth() ) / static_cast<float32>( outputWidth ) : 1.0f );
    }

    namespace
    {
        struct FrameViewResourcesInternal
        {
            /** @brief 선언한 첨부 @p index 의 칸을 올립니다. 칸은 선언한 첨부 자리마다 하나다(선언 밖 이름은 번호가 없어 적지 않는다). */
            static void setFlag( const optional<uint32> index, vector<uint8>& outListFlag )
            {
                if ( index.has_value() )
                    outListFlag[*index] = SW_TRUE;
            }

            /** @brief 첨부 하나가 이번 프레임에 "읽힌다" 로 적혀 있으면 true 입니다. */
            static bool isNeeded( const RenderGraphPassDesc::ResolvedAttachment& attachment, const vector<uint8>& listNeeded )
            {
                return attachment._declaredIndex.has_value() && listNeeded[*attachment._declaredIndex] == SW_TRUE;
            }

            /** @brief 도는 패스가 읽는 첨부를 "읽힌다" 로 적습니다. @p bIncludeOutputs 면 쓰는 첨부도 적는다(늘 도는 패스는 앞 판을 불러 이어 그릴 수 있다). 선언 번호는 로드가 패스마다 채웠다. */
            static void markReads( const RenderGraphPassDesc& pass, bool bIncludeOutputs, vector<uint8>& outListNeeded, bool bSkipSceneCopyInputs = false )
            {
                for ( const RenderGraphPassDesc::ResolvedAttachment& input : pass._listResolvedInput )
                {
                    if ( bSkipSceneCopyInputs && isSceneCopyInput( input ) )
                        continue;
                    setFlag( input._declaredIndex, outListNeeded );
                }
                setFlag( pass._resolvedDepthIndex, outListNeeded );
                if ( bIncludeOutputs == false )
                    return;
                for ( const uint32 outputIndex : pass._listResolvedOutputIndex )
                {
                    outListNeeded[outputIndex] = SW_TRUE;
                }
            }

            /** @brief 도는 패스가 쓰는 첨부(모든 출력과 깊이 첨부 — 깊이는 읽기만 해도 렌더 패스에 걸린다)를 쓴 칸에 올립니다. */
            static void addWrites( const RenderGraphPassDesc& pass, vector<uint8>& outListWritten )
            {
                for ( const uint32 outputIndex : pass._listResolvedOutputIndex )
                {
                    outListWritten[outputIndex] = SW_TRUE;
                }
                setFlag( pass._resolvedDepthIndex, outListWritten );
            }

            /** @brief 선언한 첨부 @p attachmentIndex 가 남은 출력을 다시 읽는 패스(`RenderPassTypeInfo::getCacheInputs`)의 출력이면 true 입니다. 첨부를 만들 때만 묻는다. */
            static bool isCachedPassOutput( const RenderPipelineDesc& pipelineDesc, uint32 attachmentIndex )
            {
                return ContainerUtil::containsIf( pipelineDesc._listPass, [attachmentIndex]( const RenderGraphPassDesc& pass )
                { return RenderPassTypeInfo::find( pass._type ).getCacheInputs() != RenderPassCacheInputs::None && VectorUtil::contains( pass._listResolvedOutputIndex, attachmentIndex ); } );
            }

            /** @brief 패스의 원본(SourceColor 입력)입니다. 없으면 nullptr 입니다(꺼지면 원본을 가리키는 타입은 로드가 막는다). */
            static const RenderGraphPassDesc::ResolvedAttachment* findSource( const RenderGraphPassDesc& pass )
            {
                for ( const RenderGraphPassDesc::ResolvedAttachment& input : pass._listResolvedInput )
                {
                    if ( input._role == EngineTextureRole::SourceColor )
                        return &input;
                }
                return nullptr;
            }

            /** @brief 굴절 머티리얼(물 · 유리 — scene_refraction.hlsli)만 읽는 입력(장면 색 · 깊이 사본)이면 true 입니다. 굴절 배치가 없으면 반투명 패스는 필요로 하지 않는다(입자는 읽지 않는다). */
            static bool isSceneCopyInput( const RenderGraphPassDesc::ResolvedAttachment& input )
            {
                const EngineTextureRole role = input._role;
                return role == EngineTextureRole::SceneColorCopy || role == EngineTextureRole::SceneDepthCopy;
            }

            /**
             * @brief 패스가 이번 뷰에서 할 일이 있으면 true 입니다 — 판정은 이 하나다(언리얼 `ShouldRender<기능>` · `Is<효과>Enabled(View)` 처럼 긍정형).
             * @details 꺼진 효과(`shouldSkipWithoutPostProcess` —후처리를 끈 뷰 · 품질 · DOF · 모션 블러 · 접촉 그림자 · 후처리 머티리얼)와 그릴 것이 없는 덧그리는 패스
             *          (SSR · 왜곡 · 하늘 · 안개 · 렌즈 플레어 · 강조 · 정렬 반투명 · 메시 외곽선 · 추가 뷰의 뒤 단계 가림)가 false 다.
             *          결과를 어떻게 쓰는지는 패스 성격이 정한다 — 고를 수 있는 효과는 출력이 원본을 가리키거나(`BypassesToSource`) 없고, 덧그리는 패스는 출력이 그대로다. 둘 다 실행 입구가 기록하지 않는다.
             *          예전에는 같은 뜻을 `isEffectOff`(꺼짐)와 `shouldRenderPass`(그림)가 반대 극성으로 따로 말했다.
             * @param bMotionStill 기록을 버리는 프레임(컷. 언리얼도 컷에서 모션 블러를 끈다)이거나, 이번 뷰-투영이 지난번 것과 같고 물체도 움직이지 않아 화면 속도가 모두 0 이다.
             */
            static bool isPassEnabledInView( const RenderGraphPassDesc& pass, const RenderViewSettings& settings, const RenderFrameSettings& frameSettings, const FrameViewResources::ViewPassSceneState& sceneState,
                                             bool bMotionStill )
            {
                const RenderPassTypeInfo& info     = RenderPassTypeInfo::find( pass._type );
                const bool                bPostOff = settings.usesPostProcess() == false || pass._minPostQuality > frameSettings._postQuality;
                if ( info.shouldSkipWithoutPostProcess() && bPostOff )
                    return false;
                const bool bViewPass = info.isViewPass(); // 뷰 그래프에는 뷰 패스 종류만 온다(로드 검증 `RenderPipelineAsset::validate`)
                SW_ASSERT( bViewPass );
                if ( bViewPass == false )
                    return false;
                // 끄는 칸이 없는 종류는 아래 판정을 돌지 않는다. 새로 끄는 길을 아래에 더하면 이 질의에도 더해야 그 길이 돈다(같은 질의를 파이프라인 로드가 "늘 도는 패스" 로 읽는다).
                if ( info.isEnabledInEveryView() )
                    return true;
                const RenderViewModeInfo& viewModeInfo = RenderViewModeInfo::find( settings._viewMode );
                const bool                bShowsScene  = viewModeInfo.usesSceneEffects(); // 값 보기 · 와이어프레임이 아니라 장면 색을 그리는 뷰다
                // 강조 방식을 적은 종류(`_listHighlightStyle`)는 장면을 그리는 뷰에 그 방식의 인스턴스가 있을 때만 돈다 — 방식 목록이 조건이라 줄에 조건 칸을 따로 적지 않는다.
                const uint8 highlightStyles     = info.getHighlightStyleMask();
                const bool  bHighlightInstances = bShowsScene && ( sceneState._highlightStyleMask & highlightStyles ) != 0;
                if ( highlightStyles != 0 && bHighlightInstances == false )
                    return false;
                // 하늘 패스와 같은 판정이다(값 보기는 하늘을 그리지 않는다).
                const bool bShowsClouds = bShowsScene && sceneState._bVolumetricClouds == SW_TRUE;
                // 조건은 패스 종류 표의 칸이다(`RenderPassTypeInfo::getViewCondition`) — 종류를 더해도 여기를 고치지 않는다. `default` 가 없어 조건을 더하면 -Werror=switch 가 여기서 멈춘다.
                switch ( info.getViewCondition() )
                {
                    case RenderPassViewCondition::Always:
                        return true;
                    case RenderPassViewCondition::ShadowTiles:
                        // 점광 · 스폿 아틀라스 패스는 타일이 없으면 지우지도 않는다. 그 프레임엔 그림자 칸을 받은 빛(params.x)이 없어 조명이 아틀라스를 읽지 않으니 내용은 상관없다.
                        return pass._resolvedDepthRole != EngineTextureRole::LocalShadowMap || sceneState._bLocalShadows == SW_TRUE;
                    case RenderPassViewCondition::ShadowMomentFilter:
                        return ShadowFilter::usesMomentMap( static_cast<ShadowFilterMode>( frameSettings._shadowFilter ) );
                    case RenderPassViewCondition::FilledSurfaces:
                        // 와이어프레임(겹침 아님)은 선만 그린다. 면 깊이를 먼저 쓰면 뒤 선이 가려지고 앞 선이 면 깊이와 다투어 끊긴다(프리패스 없는 파이프라인과 같은 그림으로).
                        return viewModeInfo._bWireframe == false || viewModeInfo._bOverlay;
                    case RenderPassViewCondition::ContactShadows:
                        // 접촉 그림자를 켠 빛이 없는 프레임은 마스크가 모두 1 이다.
                        return sceneState._bContactShadows == SW_TRUE;
                    case RenderPassViewCondition::TemporalAntiAliasing:
                        // 꺼지면 출력이 원본을 가리키고 지터도 멈춘다(FrameGraphExecutor::applyViewProjection).
                        return frameSettings._antiAliasing == AntiAliasingMethod::TAA;
                    case RenderPassViewCondition::DepthOfField:
                        // 설정 층이 끔 · 핀홀(조리개 0) · 직교는 꺼짐
                        return frameSettings._bDepthOfField != SW_FALSE && settings._depthOfField.hasDepthOfField() && settings._projectionScaleY > 0.0f;
                    case RenderPassViewCondition::MotionBlur:
                        return frameSettings._bMotionBlur != SW_FALSE && bMotionStill == false;
                    case RenderPassViewCondition::DistortionBatches:
                        return bShowsScene && sceneState._bDistortionBatches == SW_TRUE;
                    case RenderPassViewCondition::OrderIndependentBatches:
                        // 보기 모드와 무관하다 — 정렬 반투명이 뺀 배치라 값 보기에서도 여기서 그린다.
                        return sceneState._bOrderIndependentBatches == SW_TRUE;
                    case RenderPassViewCondition::ScreenSpaceReflection:
                        return settings.usesPostProcess() && settings._postProcess._screenSpaceReflectionIntensity > 0.0f;
                    case RenderPassViewCondition::Decals:
                        // 값 보기는 데칼을 덮지 않는다. 꺼지면 출력이 없어 베이스 패스가 DBuffer 를 걸지 않는다.
                        return bShowsScene && sceneState._bDecals == SW_TRUE;
                    case RenderPassViewCondition::PostProcessMaterials:
                        // 이 자리에 읽기를 마친 블렌더블이 없으면 꺼지고 출력이 원본을 가리킨다.
                        return settings.shouldDrawPostProcessMaterial( pass._blendableLocation );
                    case RenderPassViewCondition::VolumetricClouds:
                        return bShowsClouds;
                    case RenderPassViewCondition::CloudShadows:
                        return bShowsClouds && frameSettings._bCloudShadows != SW_FALSE;
                    case RenderPassViewCondition::CloudFarBake:
                        return bShowsClouds && frameSettings._bCloudFarBake != SW_FALSE;
                    case RenderPassViewCondition::SkyAtmosphere:
                        // 대기 모드가 아니면 읽는 쪽(하늘 · 안개)이 LUT 를 보지 않는다.
                        return bShowsScene && sceneState._bSkyAtmosphere == SW_TRUE;
                    case RenderPassViewCondition::VolumetricFog:
                        // 안개 패스와 같은 판정이다(값 보기는 안개를 그리지 않는다).
                        return bShowsScene && sceneState._bVolumetricFog == SW_TRUE;
                    case RenderPassViewCondition::Sky:
                        return bShowsScene && sceneState._bSky == SW_TRUE;
                    case RenderPassViewCondition::Fog:
                        // 안개가 없어도 대기 모드면 패스가 읽는 공중 원근 LUT 를 덮는다 — 여기서 켜져야 그 LUT 패스가 읽는 쪽을 얻어 돈다.
                        return bShowsScene && ( sceneState._bFog == SW_TRUE || ( sceneState._bSkyAtmosphere == SW_TRUE && pass.findInputByRole( EngineTextureRole::SkyAerialPerspective ) != nullptr ) );
                    case RenderPassViewCondition::LensFlares:
                        return bShowsScene && sceneState._bMainView == SW_TRUE && sceneState._bLensFlares == SW_TRUE;
                    case RenderPassViewCondition::MainView:
                        return sceneState._bMainView == SW_TRUE;
                    case RenderPassViewCondition::TransparentQueue:
                        // 보기 모드와 무관하다(값 보기도 반투명을 그린다). 첫 쓰기인 패스는 그릴 것이 없어도 원형이 원본을 복사하고 깊이를 지운다 — 빼면 뒤 패스가 지우지 않은 첨부를 읽는다.
                        return sceneState._bTransparentQueue == SW_TRUE || pass._bDrawsOverEarlierPass == SW_FALSE;
                    case RenderPassViewCondition::OutlineBatches:
                        return bShowsScene && ( sceneState._bOutlineBatches == SW_TRUE || pass._bDrawsOverEarlierPass == SW_FALSE );
                    case RenderPassViewCondition::Bloom:
                        return settings.usesBloom();
                }
                return false;
            }
        };
    } // namespace

    FrameViewResources::FrameViewResources( IRHIDevice* const& pDevice, const RenderPipelineAsset& pipeline, const RenderFrameSettings& frameSettings, FrameAutoExposure& autoExposure,
                                            FrameUpscale& upscale )
        : _pDevice{ pDevice }
        , _pipeline{ pipeline }
        , _frameSettings{ frameSettings }
        , _autoExposure{ autoExposure }
        , _upscale{ upscale }
        , _viewCapture{ pDevice, pipeline }
        , _sharedTransientPool{}
        , _listScratchNeededAttachment{}
        , _listScratchNeededIfVisible{}
        , _listScratchWrittenAttachment{}
        , _listScratchTailSlot{}
    {
    }

    bool FrameViewResources::updateViewTransients( FrameViewTarget& view, uint32 width, uint32 height, uint32 aliasGeneration, bool bMainView )
    {
        TransientAttachmentPool& pool             = view._transientPool;
        const uint32             shadowResolution = _frameSettings._shadowMapResolution; // 게임 스레드가 뜬 사본(텍스처를 만들 수 있는 범위로 잘랐다) — 그림자 행렬의 텍셀 스냅과 같은 값
        // 받은 크기는 출력 공간(TAA 뒤)이다. 시간 업스케일이 켜지면 장면(렌더 공간)은 배율만큼 작게 그리고 TAA 가 키운다(언리얼 1 차 화면 배율).
        const float32 renderScale    = getTemporalUpscaleRenderScale();
        const uint32  renderWidth    = TransientAttachmentPool::computeRenderExtent( width, renderScale );
        const uint32  renderHeight   = TransientAttachmentPool::computeRenderExtent( height, renderScale );
        const bool    bPoolUnchanged = renderWidth == pool.getWidth() && renderHeight == pool.getHeight() && width == pool.getOutputWidth() && height == pool.getOutputHeight() &&
                                       view._shadowMapResolution == shadowResolution && view._transientAliasGeneration == aliasGeneration &&
                                       view._skyCloudResolutionDivisor == _skyCloudResolutionDivisor;
        if ( bPoolUnchanged )
            return false;

        releaseViewTransients( view );
        const bool bOwnTextures = bMainView || view._captureSerial != 0; // 찍는 뷰의 그림은 다음 프레임에 되읽는다 — 다른 뷰가 덮지 않게 자기 텍스처를 쓴다
        pool.setSharedPool( bOwnTextures ? nullptr : &_sharedTransientPool );
        pool.setSize( renderWidth, renderHeight, width, height );
        view._shadowMapResolution       = shadowResolution;
        view._transientAliasGeneration  = aliasGeneration;
        view._skyCloudResolutionDivisor = _skyCloudResolutionDivisor;
        // 첨부는 여기서 만들지 않는다 — 크기만 정하고, 도는 패스가 쓰는 첨부를 고르기가 처음 쓰일 때 만든다(`applyViewPassSelection` → `makeAttachments`, 언리얼 RDG 트랜지언트 할당기와 같다).
        _autoExposure.ensureAutoExposureHistory( view );
        // 새 풀의 장면 깊이에는 아직 아무것도 없다 — 이 뷰를 한 번 그릴 때까지 깊이 충돌은 보지 않는다. 시간 누적 기록(TAA · 지난 뷰-투영 · 노출)도 새것이라 첫 프레임은 버린다.
        view._depthHistory._bLastFrameDepthValid = SW_FALSE;
        view._bHasHistory                        = SW_FALSE;
        return true;
    }

    float32 FrameViewResources::getTemporalUpscaleRenderScale() const
    {
        // 출력 공간 첨부가 없는 파이프라인(2D)은 두 공간이 늘 같다.
        // 키우는 패스는 TAA 다. TAA 패스가 없는 파이프라인(모바일 — 첨부 묶음의 출력 공간 첨부는 쓰는 패스가 없다)과 TAA 를 끈 프레임은 1 이다.
        // 꺼지면 렌더 공간 원본이 출력 공간 첨부 자리로 그대로 이어진다. 출력 공간 첨부 유무는 파이프라인이 한 번 센 값이다(뷰 · 프레임마다 첨부 목록을 훑지 않는다).
        if ( _pipeline.hasOutputSpaceAttachment() == false || _frameSettings.resolveAntiAliasing( _pipeline.findTemporalJitterPass() != nullptr ) != AntiAliasingMethod::TAA )
            return 1.0f;
        // 폴백 없음 — 설정에 값이 없거나(0) 범위 밖이면 멈춘다(PROPERTY 범위와 같은 값).
        const float32 renderScale = engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render._temporalUpscaleRenderScale;
        if ( renderScale < RenderSettings::kMinTemporalUpscaleRenderScale || renderScale > 1.0f )
            FatalFormat::reportFatalError( "EngineConfig _render._temporalUpscaleRenderScale %# is missing or out of range (%#..1)", renderScale, RenderSettings::kMinTemporalUpscaleRenderScale );
        return renderScale;
    }

    void FrameViewResources::placeTransients( TransientAttachmentPool& pool, const RenderGraphAliasPlan& aliasPlan )
    {
        // 능력이 있는 백엔드(DX12)만 — 없으면 같은 서술끼리만 나눈다(아래 allocateAlias, 능력 표가 정한 길).
        const bool bNoPlacedTextures = _pDevice == nullptr || _pDevice->getCapabilities()._bPlacedTextures == SW_FALSE;
        if ( bNoPlacedTextures || aliasPlan._listPlaceable.size() < 2 )
            return;
        IRHIDevice&                         device = *_pDevice;
        vector<RenderGraphMemoryPlan::Item> listItem;
        vector<const RenderPassAttachment*> listAttachment;
        for ( const RenderGraphAliasPlan::Candidate& candidate : aliasPlan._listPlaceable )
        {
            // 이번 프레임에 쓰지 않는 첨부(빠진 패스의 출력)는 나중에 그 패스가 처음 돌 때 자기 텍스처로 만든다 — 힙 계획에 넣지 않는다.
            if ( _listScratchWrittenAttachment[candidate._attachmentIndex] == SW_FALSE )
                continue;
            const RenderPassAttachment* pAttachment = &_pipeline.getDesc()._listAttachment[candidate._attachmentIndex];
            if ( RHIFormatInfo::isDepth( pAttachment->_format ) )
                continue;
            const RHITextureDesc desc = TransientAttachmentPool::makeTextureDesc(
                pAttachment->_format, false, pAttachment->getOps(), TransientAttachmentPool::computeScaledExtent( pool.getExtent( pAttachment->_resolutionSpace, true ), pAttachment->_resolutionDivisor ),
                TransientAttachmentPool::computeScaledExtent( pool.getExtent( pAttachment->_resolutionSpace, false ), pAttachment->_resolutionDivisor ), false );
            const RHITextureAllocationInfo info = device.getTextureAllocationInfo( desc );
            if ( info._sizeBytes == 0 )
                continue;
            listItem.push_back( RenderGraphMemoryPlan::Item{ candidate._name, info._sizeBytes, info._alignment, candidate._firstLevel, candidate._lastLevel } );
            listAttachment.push_back( pAttachment );
        }
        const RenderGraphMemoryPlan plan = RenderGraphMemoryPlan::make( listItem );
        // 겹친 바이트가 없으면(모두 수명이 겹친다) 힙이 메모리를 아끼지 않는다 — 커밋 텍스처 그대로 둔다.
        if ( plan._heapBytes == 0 || plan._heapBytes >= plan._sumBytes )
            return;
        for ( size_t index = 0; index < listItem.size(); ++index )
        {
            const RenderPassAttachment& attachment = *listAttachment[index];
            (void)pool.allocatePlaced( _pDevice, listItem[index]._name, attachment._format, attachment.getOps(), attachment._resolutionSpace, attachment._resolutionDivisor, plan._heapBytes,
                                       plan._listOffset[index] );
        }
        SW_PROFILE_COUNT( "RT.Frame.transientHeapBytes", plan._heapBytes );
    }

    void FrameViewResources::ensureDepthHistory( FrameViewTarget& view )
    {
        if ( _pDevice == nullptr || view._depthHistory._copy.isValid() )
            return;
        const TransientAttachmentPool::Attachment& depth = view.findSceneDepth();
        if ( depth._texture == nullptr )
            return; // 장면 깊이가 없는 파이프라인(2D) — 옮길 깊이가 없다

        // 복사 PSO 와 같은 포맷 한 곳
        RHITextureDesc historyDesc      = RHITextureDesc::makeColorTarget( depth._width, depth._height, RenderPassTypeInfo::find( "DepthHistory" ).getColorFormats()[0] );
        historyDesc._bIsUnorderedAccess = SW_TRUE;
        if ( view._depthHistory._copy.ensure( *_pDevice, historyDesc, "DepthHistory" ) == RHITextureEnsureResult::Failed )
            SW_LOG_ERROR_ONCE_ID( "FrameViewResources.FailedCreateDepthHistory", "Failed to create the depth history (%#x%#, R32 float RT + UAV) - GPU particles do not collide with the scene depth", depth._width, depth._height );
    }

    void FrameViewResources::updateOutputHistory( const TransientAttachmentPool& pool, const hashed_string& outputName, const utf8* pDebugName, FrameViewHistory& history )
    {
        if ( history.isWritten() == false )
        {
            // 오래 쉬어 출력을 놓은 뷰는 기록도 놓는다. 다시 도는 첫 프레임은 기록을 버리므로(`FrameViewHistoryIdleRule::Discard`) 내용은 잃어도 된다.
            if ( history.isValid() && pool.contains( outputName ) == false )
                history.release( _pDevice );
            return;
        }
        if ( _pDevice == nullptr || history.isValid() )
            return;
        // 기록은 출력의 복사본이다 — 크기(시간 업스케일의 TAA 는 출력 공간) · 형식이 같아야 한다(CopyResource).
        const TransientAttachmentPool::Attachment& output      = pool.find( outputName );
        const RHITextureDesc                       historyDesc = RHITextureDesc::makeColorTarget( output._width, output._height, output._format );
        if ( output._texture == nullptr || history.ensure( *_pDevice, historyDesc, pDebugName ) == false )
        {
            SW_LOG_ERROR_ONCE_ID( "FrameViewResources.FailedCreateOutputHistory", "Failed to create '%#' (%#x%#, copy of '%#') - that pass does not accumulate on this view", pDebugName, output._width, output._height,
                                  outputName.c_str() );
        }
    }

    void FrameViewResources::syncAttachmentHistories( FrameViewTarget& view )
    {
        // 파이프라인의 기록 첨부 차례와 같게 둔다 — 파이프라인을 바꾸면 어긋난 칸부터 놓고 다시 더한다(텍스처는 쓰는 프레임에 `updateOutputHistory` 가 만든다).
        vector<FrameAttachmentHistory>& listHistory = view._listAttachmentHistory;
        size_t                          matched     = 0;
        for ( const RenderGraphPassDesc& pass : _pipeline.getDesc()._listPass )
        {
            for ( const RenderGraphPassDesc::ResolvedAttachment& output : pass._listResolvedColorOutput )
            {
                if ( output._historyResource.empty() )
                    continue;
                const bool bSame = matched < listHistory.size() && listHistory[matched]._attachment == output._attachment && listHistory[matched]._resource == output._historyResource;
                if ( bSame == false )
                {
                    for ( size_t index = matched; index < listHistory.size(); ++index )
                    {
                        listHistory[index]._history.release( _pDevice );
                    }
                    listHistory.resize( matched );
                    FrameAttachmentHistory& added = listHistory.emplace_back();
                    added._attachment             = output._attachment;
                    added._resource               = output._historyResource;
                }
                listHistory[matched]._blend = output._historyBlend;
                ++matched;
            }
        }
        for ( size_t index = matched; index < listHistory.size(); ++index )
        {
            listHistory[index]._history.release( _pDevice );
        }
        listHistory.resize( matched );
    }

    void FrameViewResources::ensureHZB( FrameViewTarget& view )
    {
        const bool bNotNeeded = _pDevice == nullptr || view._depthHistory._copy.isValid() == false || view._depthHistory.hasHZB();
        if ( bNotNeeded )
            return;
        const TransientAttachmentPool::Attachment& depth = view.findSceneDepth();
        // 만들지 못한 크기는 다시 묻지 않는다. 첨부가 새로 생길 때마다 이 함수가 불려 같은 할당 실패와 오류가 되풀이된다.
        const RHILogicalExtent depthExtent{ depth._width, depth._height };
        if ( depth._texture == nullptr || view._depthHistory._hzbCreate.canAttempt( depthExtent ) == false )
            return;
        // 피라미드는 풀(텍스처) 크기의 배치로 만든다 — 자동 렌더 배율의 사각형은 그보다 작아 늘 들어간다(`HZBOcclusion::record` 가 확인한다).
        const HZBLayout layout               = HZBLayout::make( depth._width, depth._height );
        view._depthHistory._occlusionColumns = MathUtil::divideAndRoundUp( depth._width, HZBLayout::kOcclusionTileSize );
        view._depthHistory._occlusionRows    = MathUtil::divideAndRoundUp( depth._height, HZBLayout::kOcclusionTileSize );
        const bool bCreated                  = view._depthHistory._hzb.ensureCapacity( _pDevice, static_cast<uint32>( 2 * sizeof( float32 ) ), layout._texelCount, kRHIStructuredReadWriteUsage, true, true, nullptr ) &&
                                               view._depthHistory._occlusionTiles.ensureCapacity( _pDevice, static_cast<uint32>( 2 * sizeof( float32 ) ), view._depthHistory._occlusionColumns * view._depthHistory._occlusionRows, kRHIStructuredReadWriteUsage, true, true, nullptr );
        if ( bCreated == false )
        {
            SW_LOG_ERROR_ONCE_ID( "FrameViewResources.FailedCreateHZB",
                                  "Failed to create the HZB (%# texels for %#x%#) and occlusion tiles - this view culls without occlusion and draws no screen space reflection", layout._texelCount,
                                  depth._width, depth._height );
            view._depthHistory.releaseHZB( _pDevice );
            view._depthHistory._hzbCreate.record( RHISubmitResult::Rejected, depthExtent );
        }
    }

    void FrameViewResources::updateDeferredTileCapacity( FrameViewTarget& view )
    {
        // 분류 컴퓨트가 G버퍼를 읽고 간접 인자를 쓴다(간접 인자 능력 — 컬링과 같다). 타일로 그리는 조명 패스가 없는 파이프라인(포워드)은 쓸 곳이 없다.
        const bool bUsable = _pDevice != nullptr && _pDevice->getCapabilities()._bGPUCulling != SW_FALSE && _pipeline.findDeferredTilePass() != nullptr;
        if ( bUsable == false || view._deferredTileCapacity > 0 )
            return;
        static const hashed_string                 s_albedoName{ GBufferLayout::kAlbedoName };
        const TransientAttachmentPool::Attachment& albedo = view._transientPool.find( s_albedoName );
        if ( albedo._texture == nullptr )
            return;
        view._deferredTileCapacity = MathUtil::divideAndRoundUp( albedo._width, kDeferredTileSize ) * MathUtil::divideAndRoundUp( albedo._height, kDeferredTileSize );
    }

    void FrameViewResources::releaseViewTransients( FrameViewTarget& view )
    {
        if ( view._captureSerial != 0 )
            _viewCapture.release();
        _autoExposure.releaseAutoExposureHistory( view );
        _upscale.releaseUpscaleIntermediate( view );
        view._postProcess._chainBeforeTonemap.release( _pDevice );
        view._postProcess._chainAfterTonemap.release( _pDevice );
        view._skyCache._listPassValid.clear(); // 남은 출력도 풀과 함께 놓인다
        // 깊이 히스토리(사본 · HZB · 가림 타일)는 풀 크기를, 디퍼드 조명 타일 수는 G버퍼 크기를 따른다. 장치가 없으면 핸들만 잊는다.
        view._depthHistory.release( _pDevice );
        view._deferredTileCapacity = 0;

        // 기록은 출력의 복사본이라 크기가 정확히 같아야 한다(CopyResource 제약). 트랜지언트가
        // 새 크기로 다시 잡히면 이것도 같이 버려야 updateOutputHistory 가 새 크기로 다시 만든다.
        for ( FrameAttachmentHistory& attachmentHistory : view._listAttachmentHistory )
        {
            attachmentHistory._history.release( _pDevice );
        }
        view._transientPool.release( _pDevice );
    }

    void FrameViewResources::applyRecordPassSelection( FrameViewTarget& view, const RenderPipelineAsset& pipeline, bool bLateOcclusionRegistered, bool bDrawsMainOutputCanvas )
    {
        const auto drop = [&view, &pipeline]( const RenderGraphPassDesc* pPass )
        {
            if ( pPass == nullptr )
                return;
            const size_t passIndex = static_cast<size_t>( pPass - pipeline.getDesc()._listPass.data() );
            if ( passIndex < view._listPassDisabled.size() )
                view._listPassDisabled[passIndex] = SW_TRUE;
        };
        if ( bLateOcclusionRegistered == false )
            drop( pipeline.findUniquePass( "LateOcclusion" ) );
        if ( bDrawsMainOutputCanvas == false )
            drop( pipeline.findUniquePass( "Canvas" ) );
    }

    bool FrameViewResources::makeAttachments( FrameViewTarget& view, const RenderGraphAliasPlan& aliasPlan, uint32 maxNewAttachmentCount )
    {
        using Internal                = FrameViewResourcesInternal;
        TransientAttachmentPool& pool = view._transientPool;
        // 새 풀의 첫 묶음만 힙에 겹쳐 놓는다 — 힙 하나의 자리는 한 번에 정해진다. 뒤에 처음 도는 패스의 출력은 자기 텍스처다.
        const bool bNewPool = pool.isEmpty();
        if ( bNewPool )
            placeTransients( pool, aliasPlan );
        const RenderPipelineDesc& pipelineDesc = _pipeline.getDesc();
        bool                      bAllocated   = bNewPool && pool.isEmpty() == false;
        uint32                    newCount     = bAllocated ? 1u : 0u;
        // 앨리어싱 계획의 별칭은 주인의 텍스처를 함께 쓴다(레벨 수명이 겹치지 않고 서술이 같다) — 주인을 먼저 만든다. 주인이 이번 프레임에 없으면 자기 텍스처로 만든다.
        for ( const bool bAliasTurn : { false, true } )
        {
            // 쓴 칸은 선언한 첨부 자리마다 하나다 — 선언 밖 이름(Swapchain)은 첨부가 아니다. 선언하지 않은 입출력은 파이프라인 로드가 거절한다(코드가 이름으로 포맷 · 클리어 색을 짐작해 첨부를 더 만드는 길이 없다).
            for ( size_t attachmentIndex = 0; attachmentIndex < pipelineDesc._listAttachment.size(); ++attachmentIndex )
            {
                const RenderPassAttachment& attachment = pipelineDesc._listAttachment[attachmentIndex];
                const hashed_string&        name       = attachment._name;
                if ( _listScratchWrittenAttachment[attachmentIndex] == SW_FALSE || pool.contains( name ) )
                    continue;
                const hashed_string aliasOwner = aliasPlan.findOwner( name );
                if ( aliasOwner.empty() == bAliasTurn )
                    continue;
                if ( bAliasTurn && pool.allocateAlias( name, aliasOwner, attachment.getOps() ) )
                {
                    bAllocated = true;
                    continue;
                }
                if ( newCount >= maxNewAttachmentCount )
                    continue; // 다음 부름이 만든다. 주인이 아직 없는 별칭도 여기서 기다린다(자기 텍스처로 만들지 않는다)
                const bool              bDepth = RHIFormatInfo::isDepth( attachment._format );
                const EngineTextureRole role   = attachment._resolvedRole;
                // 그림자 맵(방향광 · 점광 스폿 아틀라스 둘)은 화면이 아니라 빛의 볼륨을 담는다 — 프레임 크기 대신 정사각 고정 크기로 만든다. 이름이 아니라 역할로 가린다(이름을 바꾼 그림자 첨부도 같다).
                const bool bShadowAtlas = attachment.isShadowAtlas();
                // 볼륨 구름 첨부의 나눗수는 품질 값이다(SkyCloudSettings::_resolutionDivisor — 풀을 만들 때 고정). 하늘 적용이 정하기 전에는 이 첨부를 쓰는 패스가 돌지 않는다.
                const bool   bSkyClouds = role == EngineTextureRole::SkyClouds;
                const uint32 divisor    = bSkyClouds ? view._skyCloudResolutionDivisor : attachment._resolutionDivisor;
                SW_ASSERT( divisor > 0 );
                const bool bCompute = RenderGraphPassDesc::isUnorderedAccessAttachment( _pipeline.getDesc()._listPass, attachment._name, _pDevice->supportsNativeBindlessSampling() );
                // 프레임을 넘어 읽는 첨부는 다른 뷰와 나누지 않는다 — 장면 깊이(다음 프레임의 깊이 기록)와 남은 출력을 다시 읽는 패스의 출력(대기 LUT — 나누면 뒤 뷰가 덮어 뷰마다 매 프레임 다시 굽는다).
                const bool bKeptAcrossFrames = name == AttachmentNames::getBuiltin()._sceneDepth || Internal::isCachedPassOutput( pipelineDesc, static_cast<uint32>( attachmentIndex ) );
                const bool bShareable        = bKeptAcrossFrames == false;
                // 한 렌더 패스 묶음 안에서만 사는 첨부는 타일 GPU 에서 메모리 없는 텍스처다(별칭 계획은 이 첨부를 넣지 않았다, `FrameGraphExecutor::rebuildTransientAliasPlan`).
                const bool bCaptured   = view._captureSerial != 0; // 되읽을 그림이라 메모리에 남아야 한다
                const bool bMemoryless = attachment.isMemoryless( _pDevice->getCapabilities()._bLazilyAllocatedMemory != SW_FALSE ) && bShadowAtlas == false && bSkyClouds == false &&
                                         attachment.isFixedSize() == false && bCompute == false && bCaptured == false;
                bool       bMade       = false;
                if ( bMemoryless )
                    bMade = pool.allocateMemoryless( _pDevice, name, attachment._format, bDepth, attachment.getOps(), attachment._resolutionSpace, divisor );
                else if ( bShadowAtlas )
                    bMade = pool.allocateSized( _pDevice, name, attachment._format, bDepth, attachment.getOps(), view._shadowMapResolution, view._shadowMapResolution, false, true );
                else if ( attachment.isFixedSize() ) // XML 이 정한 픽셀 크기(로드가 둘 다 적었는지 봤다) — 렌더 배율이 바꾸지 않는다
                    bMade = pool.allocateSized( _pDevice, name, attachment._format, bDepth, attachment.getOps(), attachment._width, attachment._height, bCompute, bShareable );
                else
                    bMade = pool.allocate( _pDevice, name, attachment._format, bDepth, attachment.getOps(), attachment._resolutionSpace, divisor, bCompute, bShareable );
                bAllocated = bMade || bAllocated;
                newCount += bMade ? 1u : 0u;
            }
        }
        if ( bAllocated )
        {
            // 첨부의 크기를 따르는 자원 — 그 첨부가 처음 생긴 프레임에 함께 만든다(이미 있으면 그대로다).
            ensureDepthHistory( view );
            ensureHZB( view );
            updateDeferredTileCapacity( view );
        }
        return bAllocated;
    }

    bool FrameViewResources::ageAttachments( TransientAttachmentPool& pool )
    {
        // 선언한 첨부마다 프레임에 한 번 나아간다 — 쓰는 패스가 여럿인 첨부도 한 번이다. 풀에 없는 첨부는 건너뛴다.
        bool                                bReleased      = false;
        const vector<RenderPassAttachment>& listAttachment = _pipeline.getDesc()._listAttachment;
        for ( size_t index = 0; index < listAttachment.size(); ++index )
        {
            const bool bWritten = _listScratchWrittenAttachment[index] == SW_TRUE;
            bReleased           = pool.releaseIfIdle( _pDevice, listAttachment[index]._name, bWritten ) || bReleased;
        }
        return bReleased;
    }

    FrameViewResources::PassSelectionResult FrameViewResources::applyViewPassSelection( FrameViewTarget& view, const float4x4& viewProj, const ViewPassSceneState& sceneState,
                                                                                        const RenderGraphAliasPlan& aliasPlan, vector_reference<const ExtensionFramePass> listExtensionPass, uint32 maxNewAttachmentCount )
    {
        using Internal           = FrameViewResourcesInternal;
        const bool bObjectMotion = sceneState._bObjectMotion == SW_TRUE;
        // 모션 블러의 속도는 카메라(지난 뷰-투영과의 차이)와 물체(화면 속도)다. 컷이거나 둘 다 서 있으면 모든 픽셀이 원본이다(motion_blur.hlsl).
        const bool                         bCameraStill = Memory::compare( &view._previousViewProj, &viewProj, sizeof( float4x4 ) ) == 0;
        const bool                         bMotionStill = view._bHistoryReset == SW_TRUE || ( bCameraStill && bObjectMotion == false );
        const vector<RenderGraphPassDesc>& listPass     = _pipeline.getDesc()._listPass;
        const RenderPipelineDesc&          pipelineDesc = _pipeline.getDesc();
        TransientAttachmentPool&           pool         = view._transientPool;
        // 선언한 첨부 자리마다 "이번 프레임에 읽힌다" 하나 — 크기가 같으면 할당하지 않는다(프레임마다 · 뷰마다 부른다).
        vector<uint8>& listNeeded = _listScratchNeededAttachment;
        listNeeded.assign( pipelineDesc._listAttachment.size(), SW_FALSE );
        view._listPassDisabled.assign( listPass.size(), SW_FALSE );
        _listScratchWrittenAttachment.assign( pipelineDesc._listAttachment.size(), SW_FALSE );
        bool bForwardSet = false;
        // 기록을 쓰는지는 이 고르기 하나가 정한다 — 기록 첨부(`_history`)를 쓰는 패스가 돌면 그 기록이 쌓인다(패스 종류를 보지 않는다). 다음 프레임의 `beginViewHistory` 가 읽는다.
        syncAttachmentHistories( view );
        const auto markOutputHistories = [&view]( const RenderGraphPassDesc& pass )
        {
            for ( const RenderGraphPassDesc::ResolvedAttachment& output : pass._listResolvedColorOutput )
            {
                FrameViewHistory* pHistory = output._historyResource.empty() ? nullptr : view.findAttachmentHistory( output._attachment );
                if ( pHistory != nullptr )
                    pHistory->markWritten();
            }
        };
        // 모듈 확장 패스는 늘 돈다 — 읽는 첨부의 쓰는 쪽이 빠지지 않고, 쓰는 첨부 · 깊이 첨부가 있다. 선언에 없는 이름(모듈 임시 텍스처)은 `FrameExtensionPasses::allocateTextures` 가 만든다.
        for ( const ExtensionFramePass& extension : listExtensionPass )
        {
            // 선언 첨부 번호는 선언 검사가 한 번 채웠다(`ExtensionPassAttachmentIndex`) — 이름으로 선언 목록을 훑지 않는다.
            SW_ASSERT( extension._pAttachmentIndex != nullptr );
            const ExtensionPassAttachmentIndex& attachmentIndex = *extension._pAttachmentIndex;
            for ( const optional<uint32> readIndex : attachmentIndex._listRead )
            {
                Internal::setFlag( readIndex, listNeeded );
            }
            for ( const optional<uint32> writeIndex : attachmentIndex._listWrite )
            {
                Internal::setFlag( writeIndex, listNeeded );
                Internal::setFlag( writeIndex, _listScratchWrittenAttachment );
            }
            Internal::setFlag( attachmentIndex._depth, listNeeded );
            Internal::setFlag( attachmentIndex._depth, _listScratchWrittenAttachment );
        }
        // 패스를 빼는 규칙(꺼진 효과 · 숨은 배치 종류 · 출력을 읽는 쪽 없음)은 이 고르기 하나에서 돈다(언리얼 RDG pass culling 자리). 숨은 종류가 없을 때의 "읽힌다" 를
        // 그림자 표(`listNeededIfVisible`)로 함께 세어, 빠진 패스가 숨은 종류 때문인지(`_visibilitySkippedCount`) 읽는 쪽이 없어서인지(`_unreadCulledCount`) 가른다.
        vector<uint8>& listNeededIfVisible = _listScratchNeededIfVisible;
        listNeededIfVisible                = listNeeded;
        PassSelectionResult result{};
        const auto          isHiddenType = [&sceneState]( RenderPassVisibility type )
        { return type != RenderPassVisibility::None && ( sceneState._hiddenBatchMask & EnumUtil::bit<uint32>( type ) ) != 0; };
        const bool bRefractionHidden = isHiddenType( RenderPassVisibility::Refraction );
        // 남은 출력을 다시 읽는 패스(대기 LUT) — 읽는 값이 지난번과 같으면 패스는 기록하지 않고(빠진 패스 목록) 첨부는 도는 패스처럼 쥐어 읽는 쪽이 남은 내용을 건다.
        // 칸은 패스마다 읽고 바로 내린다. 아래에서 돌거나 다시 읽힌 패스만 올린다.
        // 추가 뷰도 같다 — 이 패스들의 출력은 다른 뷰와 나누지 않는다(`makeAttachments`).
        const RenderPassCacheInputs unchangedInputs = view._skyCache.findUnchangedInputs( sceneState._skyLUTInputs, viewProj );
        view._skyCache.markCloudFarChange( sceneState._cloudFarInputs );
        vector<uint8>& listCacheValid = view._skyCache._listPassValid;
        if ( listCacheValid.size() != listPass.size() )
            listCacheValid.assign( listPass.size(), SW_FALSE );
        // 뒤에서부터 본다 — 패스가 돌지는 뒤의 패스가 그 출력을 읽는지로 정해진다(읽는 쪽은 늘 쓰는 쪽보다 뒤에 선언한다).
        for ( size_t passIndex = listPass.size(); passIndex-- > 0; )
        {
            const RenderGraphPassDesc&  pass        = listPass[passIndex];
            const RenderPassTypeInfo&   info        = RenderPassTypeInfo::find( pass._type );
            const RenderPassCacheInputs cacheInputs = info.getCacheInputs();
            bool                        bEffectOff  = Internal::isPassEnabledInView( pass, view._settings, _frameSettings, sceneState, bMotionStill ) == false;
            SW_DEV_CALL( _renderFrame, onPassSelected( info, bEffectOff ) );
            const bool bTypeHidden    = bEffectOff == false && isHiddenType( info.getRequiredVisibleBatches() );
            const bool bTransparent   = info.usesTransparentBatch();
            const bool bSkipCopies    = bTransparent && sceneState._bRefractionBatches == SW_FALSE;
            const bool bSameInputs    = cacheInputs == RenderPassCacheInputs::CloudLayer ? view._skyCache._cloudFarPendingSlices == 0 : cacheInputs <= unchangedInputs;
            const bool bHadOutput     = listCacheValid[passIndex] == SW_TRUE;
            const bool bCacheValid    = listCacheValid[passIndex] == SW_TRUE && cacheInputs != RenderPassCacheInputs::None && bSameInputs;
            listCacheValid[passIndex] = SW_FALSE;
            const auto isOutputNeeded = [&]( const vector<uint8>& listFlag )
            {
                return ContainerUtil::containsIf( pass._listResolvedColorOutput, [&]( const RenderGraphPassDesc::ResolvedAttachment& output )
                { return Internal::isNeeded( output, listFlag ); } );
            };
            const bool bOff = bEffectOff || bTypeHidden;
            if ( pass._bSelectable == SW_FALSE )
            {
                // 읽는 쪽을 위해서만 도는 종류(`CullWhenUnconsumed`)는 출력을 나눠 써 고를 수 없어도 읽는 쪽이 없으면 뺀다 — 블룸 피라미드는 다운 · 업이
                // 같은 밉에 써서, 합성이 빠진 뷰(품질 low 의 디퍼드)에서도 단계가 돌았다.
                const bool bProducer = bOff == false && info.shouldCullWhenUnconsumed();
                const bool bUnread   = bProducer && pass._bConsumed == SW_TRUE && isOutputNeeded( listNeeded ) == false;
                // 비활성인 덧그리는 패스는 출력이 그대로라 입력을 필요로 하지 않는다 — 그것만 읽는 사본이 아래에서 빠진다.
                if ( bOff || bUnread )
                {
                    view._listPassDisabled[passIndex] = SW_TRUE;
                    result._unreadCulledCount += bUnread ? 1u : 0u;
                    if ( bTypeHidden )
                    {
                        ++result._visibilitySkippedCount;
                        Internal::markReads( pass, true, listNeededIfVisible, bSkipCopies );
                    }
                    continue;
                }
                markOutputHistories( pass );
                Internal::markReads( pass, true, listNeeded, bSkipCopies || ( bTransparent && bRefractionHidden ) );
                Internal::markReads( pass, true, listNeededIfVisible, bSkipCopies );
                Internal::addWrites( pass, _listScratchWrittenAttachment );
                continue;
            }
            const bool                                           bOutputNeeded          = isOutputNeeded( listNeeded );
            const bool                                           bOutputNeededIfVisible = isOutputNeeded( listNeededIfVisible );
            const bool                                           bConsumed              = pass._bConsumed == SW_TRUE;
            const RenderGraphPassDesc::ResolvedAttachment* const pSource                = Internal::findSource( pass );
            const bool                                           bForwards              = bOff && info.shouldBypassToSource() && pSource != nullptr;
            // 숨은 종류가 없었다면 돌았을 패스다 — 그때의 읽기를 그림자 표에 적는다.
            const bool bRunsIfVisible = bEffectOff == false && ( bOutputNeededIfVisible || bConsumed == false );
            if ( bRunsIfVisible )
                Internal::markReads( pass, false, listNeededIfVisible );
            if ( bForwards )
            {
                // 꺼진 효과의 출력은 원본을 가리킨다 — 출력을 읽는 쪽이 원본을 읽는다.
                bForwardSet                       = pool.forward( pass._listResolvedColorOutput[0]._attachment, pSource->_attachment ) || bForwardSet;
                view._listPassDisabled[passIndex] = SW_TRUE;
                if ( bOutputNeeded )
                    Internal::setFlag( pSource->_declaredIndex, listNeeded );
                if ( bOutputNeededIfVisible )
                    Internal::setFlag( pSource->_declaredIndex, listNeededIfVisible );
                result._visibilitySkippedCount += bTypeHidden ? 1u : 0u;
                continue;
            }
            const bool bOutputUnused = bOutputNeeded == false && bConsumed;
            if ( bOff || bOutputUnused )
            {
                // 꺼진 원본 없는 효과(SSAO)와 읽는 패스가 모두 빠진 패스(읽는 쪽이 모두 비활성인 사본 포함)는 출력이 없다 — 읽는 쪽은 그 역할을 바인딩하지 않는다.
                view._listPassDisabled[passIndex] = SW_TRUE;
                for ( const RenderGraphPassDesc::ResolvedAttachment& output : pass._listResolvedColorOutput )
                {
                    bForwardSet = pool.markAbsent( output._attachment ) || bForwardSet;
                }
                if ( bRunsIfVisible )
                    ++result._visibilitySkippedCount;
                else if ( bEffectOff == false )
                    ++result._unreadCulledCount;
                continue;
            }
            if ( cacheInputs != RenderPassCacheInputs::None )
            {
                listCacheValid[passIndex] = SW_TRUE;
                if ( cacheInputs == RenderPassCacheInputs::CloudLayer )
                    view._skyCache.selectCloudFarSlice( bHadOutput );
                if ( bCacheValid )
                    view._listPassDisabled[passIndex] = SW_TRUE;
                else if ( cacheInputs == RenderPassCacheInputs::CloudLayer )
                    ++result._cloudFarBakedCount;
                else
                    ++result._skyLUTBakedCount;
            }
            markOutputHistories( pass );
            for ( const RenderGraphPassDesc::ResolvedAttachment& output : pass._listResolvedColorOutput )
            {
                bForwardSet = pool.stopForward( output._attachment ) || bForwardSet;
            }
            Internal::markReads( pass, false, listNeeded );
            Internal::addWrites( pass, _listScratchWrittenAttachment );
        }
        // 구웠거나 남은 내용을 읽은 패스만 이번 값으로 맞다. 빠진 패스의 첨부는 곧 놓일 수 있어 칸이 내린 채다(다시 켜지는 프레임에 굽는다).
        view._skyCache.rememberInputs( sceneState._skyLUTInputs, viewProj, sceneState._cloudFarInputs );
        // 반응 마스크는 이번 프레임에 쓰는 패스가 있을 때만 있다 — 반투명이 빠진 프레임에 남은 첨부를 TAA 가 읽으면 지난 마스크가 남는다.
        for ( size_t attachmentIndex = 0; attachmentIndex < pipelineDesc._listAttachment.size(); ++attachmentIndex )
        {
            const RenderPassAttachment& attachment = pipelineDesc._listAttachment[attachmentIndex];
            if ( attachment._resolvedRole != EngineTextureRole::Reactive )
                continue;
            const bool bWritten = _listScratchWrittenAttachment[attachmentIndex] == SW_TRUE;
            bForwardSet         = ( bWritten ? pool.stopForward( attachment._name ) : pool.markAbsent( attachment._name ) ) || bForwardSet;
        }
        // 첨부는 도는 패스가 쓸 때만 있다 — 패스의 종류 · 실행 방식을 가리지 않는다. 아무 패스도 쓰지 않은 첨부는 읽는 쪽이 걸지 않는다(`FrameGraphExecutor::registerPassTexture`).
        // 빠진 패스의 출력은 이어서 오래(`TransientAttachmentPool::kIdleFramesBeforeRelease`) 빠져 있으면 놓는다. 놓은 GPU 자원은 백엔드 해제 큐가 앞 프레임들이 끝난 뒤에 지운다.
        const bool bAllocated = makeAttachments( view, aliasPlan, maxNewAttachmentCount );
        if ( bAllocated && maxNewAttachmentCount != UINT32_MAX )
        {
            result._bTargetsChanged = SW_TRUE; // 남은 첨부가 있을 수 있다 — 출력을 따르는 기록은 첨부가 다 선 부름이 만든다
            return result;
        }
        const bool bReleased = ageAttachments( pool );
        // 시간 누적 기록 — 도는 뷰만 있고, 오래 쉬어 출력을 놓은 뷰는 기록도 놓는다. 표본 번호(`g_TemporalSample`)는 렌더러의 지터 위상이다(`FrameGraphExecutor::bindOutputHistory`).
        // 셋업에서 만든다 — 패스 콜백(병렬 기록)이 만들고 bindless 에 등록하면 다른 스레드가 같은 레지스트리를 읽는 도중에 레지스트리가 resize 된다.
        for ( FrameAttachmentHistory& attachmentHistory : view._listAttachmentHistory )
        {
            updateOutputHistory( pool, attachmentHistory._attachment, attachmentHistory._resource.c_str(), attachmentHistory._history );
            // 기록 수렴 조건(`RenderHistoryConvergence`)의 진척이다. 텍스처가 없어 못 읽는 기록도 이번 표본만 남으므로 1 부터 다시 센다
            if ( attachmentHistory._history.isWritten() )
                attachmentHistory._accumulatedFrames = attachmentHistory._history.isReadable() ? attachmentHistory._accumulatedFrames + 1u : 1u;
        }
        // 사진 앞 정착(조건 `RenderTemporalAccumulation`): 시간 누적이 쌓인 정지 프레임 수. TAA 를 이번 프레임에 돌리는지는 위 고르기가 정했다(기록 첨부의 `markWritten`) —
        // TAA 가 없는 뷰는 TAA 기록 버림을 보지 않는다(그것만 보면 Forward 뷰의 정지 프레임이 늘 0 이었다).
        // 볼륨 구름의 기록도 같은 규칙이다(Forward 뷰는 TAA 없이 구름만 쌓는다).
        const bool bHistoryReset      = view._bHistoryReset == SW_TRUE;
        bool       bAccumulationReset = false;
        for ( const FrameAttachmentHistory& attachmentHistory : view._listAttachmentHistory )
        {
            bAccumulationReset = bAccumulationReset || RenderConvergenceSample::isAccumulationReset( bHistoryReset, attachmentHistory._history.isWritten(), attachmentHistory._history.isReset() );
        }
        view._stillFrameCount       = RenderConvergenceSample::advanceStillFrames( view._stillFrameCount, bAccumulationReset, bCameraStill, bObjectMotion );
        view._cameraStillFrameCount = RenderConvergenceSample::advanceStillFrames( view._cameraStillFrameCount, bAccumulationReset, bCameraStill, false );
        // 화면에 나가는 첨부 표시(`_bPresented`)가 가리키는 곳을 따라가므로 가리키는 곳이 바뀌어도 렌더러가 목록을 다시 싣는다. 놓은 타깃도 목록에서 뺀다(죽은 핸들을 남기지 않는다).
        result._bTargetsRebound = bForwardSet ? SW_TRUE : SW_FALSE;
        result._bTargetsChanged = ( bAllocated || bReleased ) ? SW_TRUE : SW_FALSE;
        return result;
    }

    bool FrameViewResources::prepareNextAttachment( FrameViewTarget& view, const float4x4& viewProj, const ViewPassSceneState& sceneState, const RenderGraphAliasPlan& aliasPlan )
    {
        SW_ASSERT( view._bHasHistory == SW_FALSE );
        const PassSelectionResult result = applyViewPassSelection( view, viewProj, sceneState, aliasPlan, {}, 1u );
        view._skyCache._listPassValid.clear(); // 고르기는 하늘 LUT 를 이번에 구웠다고 적는다. 그리지 않았으니 지운다 — 남기면 첫 그림이 빈 LUT 를 읽는다
        return result._bTargetsChanged == SW_FALSE;
    }

    bool FrameViewResources::advanceFirstDraw( FrameViewTarget& view, const float4x4& viewProj, const ViewPassSceneState& sceneState, const RenderGraphAliasPlan& aliasPlan )
    {
        const bool bAtOnce = view.canWaitForAttachments() == false || DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame();
        return bAtOnce || prepareNextAttachment( view, viewProj, sceneState, aliasPlan );
    }

    bool FrameViewResources::ensureViewCullBuffers( FrameViewTarget& view )
    {
        // 컬링 · 정렬 상수버퍼는 뷰마다 자기 것이다(나눠 쓰면 뒤 업로드가 앞 디스패치를 덮어쓴다). 그림자 패스의 컬링도 뷰마다 자기 슬롯 · 상수버퍼다
        // (정렬은 그림자에 필요 없다 — 깊이만 쓴다).
        const bool bCullCb       = view._cullInput._cullCb.isValid() || view._cullInput._cullCb.create( _pDevice, sizeof( shadermath::GPUCullParams ) );
        const bool bSortCb       = view._cullInput._sortCb.isValid() || view._cullInput._sortCb.create( _pDevice, sizeof( shadermath::GPUSortParams ) );
        const bool bShadowCullCb = view._shadowCullInput._cullCb.isValid() || view._shadowCullInput._cullCb.create( _pDevice, sizeof( shadermath::GPUCullParams ) );
        const bool bAllBuffers   = bCullCb && bSortCb && bShadowCullCb;
        if ( bAllBuffers )
            return true;
        SW_LOG_ERROR_ONCE_ID( "FrameViewResources.FailedCreateCullSort", "Failed to create the cull / sort constant buffers of view %# - it is not culled on the GPU (an extra view is not drawn)", view._viewID );
        return false;
    }

    void FrameViewResources::releaseViewDrawInputs( FrameViewTarget& view )
    {
        view._cullInput._cullCb.release( _pDevice );
        view._cullInput._sortCb.release( _pDevice );
        view._shadowCullInput._cullCb.release( _pDevice );
        view._transparentOrder.release( _pDevice );
    }

    void FrameViewResources::releaseView( FrameViewTarget& view )
    {
        releaseViewTransients( view );
        releaseViewDrawInputs( view );
        view._output.releaseTexture();
    }

    void FrameViewResources::applyViewTransparentOrder( const RHIUploadPhase& phase, const GPUScene& gpuScene, FrameViewTarget& view )
    {
        FrameViewTransparentOrder& viewOrder = view._transparentOrder;
        viewOrder.clear();
        const GPUViewTransparentOrder* pOrder = gpuScene.findViewTransparentOrder( view._viewID );
        // 배치 순서와 입자 자리는 한 쌍이다 — 입자 자리(`_drawPosition`)는 그 순서 안의 번호라, 뷰의 순서에 주 시점의 자리를 섞으면 입자가 엉뚱한 배치 사이에 끼인다.
        // 그래서 둘 다 이 뷰의 것을 쓰거나 둘 다 주 시점의 것을 쓴다. 빌더는 입자마다 자리를 싣는다(`computeViewTransparentOrders`) — 수가 다르면 계약 위반이다.
        const bool bParticleSlotsComplete = pOrder != nullptr && pOrder->_listParticleSlot.size() == gpuScene.getParticleBatches().size();
        SW_ASSERT( pOrder == nullptr || bParticleSlotsComplete );
        const bool bUsable = bParticleSlotsComplete && pOrder->_pListRank != nullptr &&
                             pOrder->_listBatchOrder.size() == gpuScene.getTransparentBatches().size() &&
                             pOrder->_tailBase + pOrder->_pListRank->size() == gpuScene.getInstanceOrderCount();
        // 메시 투명이 없으면 입자 자리만 이 뷰의 것이다(배치 순서가 비어 짝이 될 것이 없다).
        const bool bParticleOrderOnly  = bParticleSlotsComplete && pOrder->_listBatchOrder.empty() && gpuScene.getTransparentBatches().empty();
        const bool bParticleSlotsMatch = bUsable || bParticleOrderOnly;
        if ( bParticleSlotsMatch )
        {
            viewOrder._listParticleSlot  = pOrder->_listParticleSlot;
            viewOrder._bHasParticleOrder = SW_TRUE;
        }
        if ( bUsable == false )
            return;
        viewOrder._listBatchOrder = pOrder->_listBatchOrder;
        viewOrder._tailBase       = pOrder->_tailBase;
        const uint32 tailCount    = static_cast<uint32>( pOrder->_pListRank->size() );
        if ( gpuScene.isIndirectCountGPUFilled() )
        {
            // GPU 정렬이 순번으로 되돌린다(instance_sort.hlsl). 표는 뷰마다 자기 것 — 나눠 쓰면 뒤 업로드가 앞 디스패치를 덮는다(정렬 CB 와 같은 함정).
            if ( viewOrder._rank.ensureCapacity( _pDevice, sizeof( uint32 ), tailCount, RHIBufferUsage::ShaderResource, true, false, nullptr ) == false )
                return;
            // 못 올렸으면 이번 프레임은 순번 표 없이 그린다(다음 프레임이 다시 낸다).
            if ( viewOrder._rank.upload( phase, pOrder->_pListRank->data(), tailCount * static_cast<uint32>( sizeof( uint32 ) ) ) == RHISubmitResult::Accepted )
                viewOrder._bHasRank = SW_TRUE;
            return;
        }
        // 컬링이 없는 백엔드는 인스턴스 슬롯 스트림이 곧 그리는 순서다. 앞(불투명)은 항등, 꼬리는 배치 안을 뷰 순서로 다시 놓는다 — 컬링이 돌면 GPU 정렬이 하는 일이라
        // 여기(컬링 없음)에서만 CPU 로 한다(`GPUTransparentSorter::computeViewTailSlots`).
        // 내용이 지난 프레임과 같으면 버퍼를 그대로 쓴다(뷰 카메라 · 투명 물체가 서 있으면 순서가 같다).
        GPUTransparentSorter::computeViewTailSlots( vector_reference<const uint32>( *pOrder->_pListRank ), pOrder->_tailBase, gpuScene.getTransparentBatches(), _listScratchTailSlot );
        const uint32 instanceCount = pOrder->_tailBase + tailCount;
        const bool   bSameContent  = viewOrder._instanceSlotStream.isValid() && viewOrder._listInstanceSlot.size() == instanceCount &&
                                     Memory::compare( viewOrder._listInstanceSlot.data() + pOrder->_tailBase, _listScratchTailSlot.data(), tailCount * sizeof( uint32 ) ) == 0;
        if ( bSameContent == false )
        {
            // 수가 같으면 버퍼를 그대로 두고 내용만 덮는다 — 카메라가 도는 동안 뷰마다 · 프레임마다 버퍼를 새로 만들지 않는다.
            const bool bSameSize = viewOrder._instanceSlotStream.isValid() && viewOrder._listInstanceSlot.size() == instanceCount;
            viewOrder._listInstanceSlot.resize( instanceCount );
            for ( uint32 slot = 0; slot < pOrder->_tailBase; ++slot )
            {
                viewOrder._listInstanceSlot[slot] = slot;
            }
            Memory::copy( viewOrder._listInstanceSlot.data() + pOrder->_tailBase, _listScratchTailSlot.data(), tailCount * sizeof( uint32 ) );
            // 덮어쓰기는 프레임 스트림의 순서가 앞 프레임의 읽기 뒤에 두고, 다시 만들 때의 옛 버퍼 반환은 디바이스가 미룬다(releaseHandle).
            const uint32 sizeBytes = instanceCount * static_cast<uint32>( sizeof( uint32 ) );
            const bool   bWritten  = bSameSize ? _pDevice->updateBufferRange( viewOrder._instanceSlotStream._buffer, viewOrder._listInstanceSlot.data(), sizeBytes, 0 ) == RHISubmitResult::Accepted
                                               : viewOrder._instanceSlotStream.createVertex( *_pDevice, viewOrder._listInstanceSlot.data(), sizeBytes );
            if ( bWritten == false )
            {
                viewOrder._listInstanceSlot.clear(); // 다음 프레임에 다시 만든다
                return;
            }
        }
        viewOrder._bUsesInstanceSlotStream = SW_TRUE;
    }
} // namespace sw
