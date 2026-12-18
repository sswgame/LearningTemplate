/**
 * @file FrameViewResources.cpp
 * @brief 뷰 하나의 GPU 자원 수명(트랜지언트 첨부 · 히스토리 · 가림 타일)과 프레임마다의 패스 고르기입니다.
 */
#include "pch.h"

#include "Engine/Renderer/Frame/View/FrameViewResources.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Config/EngineConfig.h"
#include "Engine/Graphics/RHI/IRHICommandList.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Graphics/RHI/RHITextureDesc.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Renderer/Extension/FrameExtensionHost.h"
#include "Engine/Renderer/Frame/AttachmentNames.h"
#include "Engine/Renderer/Frame/FrameRendererUtil.h"
#include "Engine/Renderer/Frame/Packet/RenderFrameSettings.h"
#include "Engine/Renderer/Frame/PostProcess/FrameAutoExposure.h"
#include "Engine/Renderer/Frame/PostProcess/FrameUpscale.h"
#include "Engine/Renderer/Frame/View/FrameViewTarget.h"
#include "Engine/Renderer/Frame/View/HZBLayout.h"
#include "Engine/Renderer/Frame/View/RenderConvergenceSample.h"
#include "Engine/Renderer/Graph/RenderGraphAliasPlan.h"
#include "Engine/Renderer/Graph/RenderGraphMemoryPlan.h"
#include "Engine/Renderer/Pipeline/RenderPassInputSignature.h"
#include "Engine/Renderer/Pipeline/RenderPassKindInfo.h"
#include "Engine/Renderer/Pipeline/RenderPipelineAsset.h"

namespace sw
{
    // 줄 밖에 둔다: 새 값과 맞바꾸면 직렬 명령 목록(`unique_ptr<IRHICommandList>`)의 소멸자가 돌아, 헤더만 읽는 TU 에서는 형식이 완전하지 않다.
    void FrameViewTarget::resetState()
    {
        static_cast<FrameViewState&>( *this ) = FrameViewState{};
    }

    TransientAttachmentPool::Attachment FrameViewTarget::findSceneDepth() const
    {
        return _transientPool.find( attachmentNames()._sceneDepth );
    }

    void FrameViewTarget::clearTransparentOrder()
    {
        _listTransparentBatchOrder.clear();
        _listParticleSlot.clear();
        _bHasParticleOrder   = SW_FALSE;
        _bHasTransparentRank = SW_FALSE;
        _bUsesViewSlotStream = SW_FALSE;
    }
} // namespace sw

namespace sw
{
    namespace
    {
        struct FrameViewResourcesInternal
        {
            /** @brief @p name 을 쓰는(출력으로 선언한) 패스 수입니다. */
            static uint32 countWriters( const vector<RenderGraphPassDesc>& listPass, const hashed_string& name )
            {
                uint32 count = 0;
                for ( const RenderGraphPassDesc& pass : listPass )
                {
                    count += VectorUtil::contains( pass._listOutput, name ) ? 1u : 0u;
                }
                return count;
            }

            /**
             * @brief 이 뷰에서 빠질 수 있는 패스면 true 입니다 — 컬러 출력을 모두 혼자 쓰고, 출력 밖에 남는 일이 없다.
             * @details 출력을 혼자 써야 그 이름을 원본에 잇거나 비워도 다른 쓰기와 섞이지 않는다(꺼질 수 있는 효과는 로드 검증 3-6 · 3-7 이 그것을 요구한다).
             *          출력 밖에 남는 일은 표의 칸(`kHasSideEffects` — 바깥 UAV · 되읽기)과 주 출력 쓰기 · 깊이 쓰기 · 기록 첨부 쓰기다(다음 프레임 · 뒤 패스가 읽는다).
             *          일반 풀스크린 · 원본 잇기 · 읽는 쪽 없으면 빠지는 종류는 기록 첨부를 써도 고른다(TAA · 볼륨 구름 — 쓰는지는 `markOutputHistories` 가 정한다).
             */
            static bool isSelectable( const vector<RenderGraphPassDesc>& listPass, const RenderGraphPassDesc& pass )
            {
                const RenderPassKindInfo& info        = RenderPassKindInfo::find( pass._type );
                const bool                bEffectType = info.isGenericFullscreen() || info.shouldBypassToSource() ||
                                         info.shouldCullWhenUnconsumed();
                const bool bWritesHistory = VectorUtil::containsIf( pass._listResolvedColorOutput, []( const RenderGraphPassDesc::ResolvedAttachment& output )
                { return output._historyResource.empty() == false; } );
                const bool bSideEffects   = info.hasSideEffects() || info.isOutputPass() ||
                                          info.writesDepth() || bWritesHistory;
                const bool bKeptForSideEffects = bEffectType == false && bSideEffects;
                if ( bKeptForSideEffects || pass._listResolvedColorOutput.empty() )
                    return false;
                return VectorUtil::allOf( pass._listResolvedColorOutput, [&listPass]( const RenderGraphPassDesc::ResolvedAttachment& output )
                { return countWriters( listPass, output._attachment ) == 1; } );
            }

            /** @brief 파이프라인에 이 패스의 컬러 출력을 읽는 다른 패스가 있으면 true 입니다. 없으면(디버그 · 스크린샷용 출력) 읽는 쪽이 없다고 빼지 않는다. */
            static bool isConsumed( const vector<RenderGraphPassDesc>& listPass, const RenderGraphPassDesc& pass )
            {
                for ( const RenderGraphPassDesc::ResolvedAttachment& output : pass._listResolvedColorOutput )
                {
                    for ( const RenderGraphPassDesc& other : listPass )
                    {
                        const bool bReads = VectorUtil::containsIf( other._listResolvedInput, [&output]( const RenderGraphPassDesc::ResolvedAttachment& input )
                        { return input._attachment == output._attachment; } );
                        if ( &other != &pass && bReads )
                            return true;
                    }
                }
                return false;
            }

            /** @brief 파이프라인이 선언한 첨부 가운데 @p name 의 자리입니다. 선언되지 않은 이름(Swapchain)이면 비어 있습니다. */
            static optional<size_t> findAttachmentIndex( const vector<RenderPassAttachment>& listAttachment, const hashed_string& name )
            {
                for ( size_t index = 0; index < listAttachment.size(); ++index )
                {
                    if ( listAttachment[index]._name == name )
                        return index;
                }
                return nullopt;
            }

            /** @brief @p name 을 이번 프레임에 "읽힌다" 로 적습니다. 플래그는 선언한 첨부 자리마다 하나다(선언 밖 이름은 적지 않는다). */
            static void markNeeded( const vector<RenderPassAttachment>& listAttachment, const hashed_string& name, vector<uint8>& outListNeeded )
            {
                const optional<size_t> index = findAttachmentIndex( listAttachment, name );
                if ( index.has_value() && *index < outListNeeded.size() )
                    outListNeeded[*index] = SW_TRUE;
            }

            /** @brief @p name 이 이번 프레임에 "읽힌다" 로 적혀 있으면 true 입니다. */
            static bool isNeeded( const vector<RenderPassAttachment>& listAttachment, const hashed_string& name, const vector<uint8>& listNeeded )
            {
                const optional<size_t> index = findAttachmentIndex( listAttachment, name );
                return index.has_value() && *index < listNeeded.size() && listNeeded[*index] == SW_TRUE;
            }

            /** @brief 도는 패스가 읽는 첨부를 "읽힌다" 로 적습니다. @p bIncludeOutputs 면 쓰는 첨부도 적는다(늘 도는 패스는 앞 판을 불러 이어 그릴 수 있다). */
            static void markReads( const vector<RenderPassAttachment>& listAttachment, const RenderGraphPassDesc& pass, bool bIncludeOutputs, vector<uint8>& outListNeeded,
                                   bool bSkipSceneCopyInputs = false )
            {
                for ( const RenderGraphPassDesc::ResolvedAttachment& input : pass._listResolvedInput )
                {
                    if ( bSkipSceneCopyInputs && isSceneCopyInput( input ) )
                        continue;
                    markNeeded( listAttachment, input._attachment, outListNeeded );
                }
                if ( pass._depthAttachment.empty() == false )
                    markNeeded( listAttachment, pass._depthAttachment, outListNeeded );
                if ( bIncludeOutputs == false )
                    return;
                for ( const hashed_string& output : pass._listOutput )
                {
                    markNeeded( listAttachment, output, outListNeeded );
                }
            }

            /** @brief @p name 을 이번 프레임에 도는 패스가 쓰는 첨부 목록에 한 번 넣습니다. */
            static void addWritten( const hashed_string& name, vector<hashed_string>& outListWritten )
            {
                if ( name.empty() == false && VectorUtil::contains( outListWritten, name ) == false )
                    outListWritten.push_back( name );
            }

            /** @brief 도는 패스가 쓰는 첨부(모든 출력과 깊이 첨부 — 깊이는 읽기만 해도 렌더 패스에 걸린다)를 넣습니다. */
            static void addWrites( const RenderGraphPassDesc& pass, vector<hashed_string>& outListWritten )
            {
                for ( const hashed_string& output : pass._listOutput )
                {
                    addWritten( output, outListWritten );
                }
                addWritten( pass._depthAttachment, outListWritten );
            }

            /** @brief 패스의 원본(SourceColor 입력)입니다. 없으면 nullptr 입니다(꺼지면 원본을 가리키는 타입은 로드가 막는다). */
            static const hashed_string* findSource( const RenderGraphPassDesc& pass )
            {
                for ( const RenderGraphPassDesc::ResolvedAttachment& input : pass._listResolvedInput )
                {
                    if ( input._role == EngineTextureRole::SourceColor )
                        return &input._attachment;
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
             * @details 꺼진 효과(`kSkipsWithoutPostProcess` — 후처리를 끈 뷰 · 품질 · DOF · 모션 블러 · 접촉 그림자 · 후처리 머티리얼)와 그릴 것이 없는 덧그리는 패스(SSR · 왜곡)가 false 다.
             *          결과를 어떻게 쓰는지는 패스 성격이 정한다 — 고를 수 있는 효과는 출력이 원본을 가리키거나(`kBypassesToSource`) 없고, 덧그리는 패스는 출력이 그대로다. 둘 다 실행 입구가 기록하지 않는다.
             *          예전에는 같은 뜻을 `isEffectOff`(꺼짐)와 `shouldRenderPass`(그림)가 반대 극성으로 따로 말했다.
             * @param bMotionStill 기록을 버리는 프레임(컷. 언리얼도 컷에서 모션 블러를 끈다)이거나, 이번 뷰-투영이 지난번 것과 같고 물체도 움직이지 않아 화면 속도가 모두 0 이다.
             */
            static bool isPassEnabledInView( const RenderGraphPassDesc& pass, const RenderViewSettings& settings, const RenderFrameSettings& frameSettings, const FrameViewResources::ViewPassSceneState& sceneState,
                                             bool bMotionStill )
            {
                const RenderPassKindInfo& info     = RenderPassKindInfo::find( pass._type );
                const bool                bPostOff = settings.usesPostProcess() == false || pass._minPostQuality > frameSettings._postQuality;
                if ( info.shouldSkipWithoutPostProcess() && bPostOff )
                    return false;
                const RenderViewModeInfo& viewModeInfo = RenderViewModeInfo::find( settings._viewMode );
                const bool                bShowsScene  = viewModeInfo.usesSceneEffects();
                const PassViewRule        rule         = findPassViewRule( pass._type );
                SW_ASSERT( rule != nullptr ); // 뷰 그래프에는 뷰 패스 종류만 온다(로드 검증 `RenderPipelineAsset::validate`)
                return rule( PassViewRuleInput{ pass, settings, frameSettings, sceneState, viewModeInfo, bMotionStill, bShowsScene } );
            }

            /** @brief 뷰 켜짐 규칙 하나가 읽는 값입니다. `isPassEnabledInView` 가 패스마다 한 번 채운다. */
            struct PassViewRuleInput
            {
                const RenderGraphPassDesc&                    _pass;
                const RenderViewSettings&                     _settings;
                const RenderFrameSettings&                    _frameSettings;
                const FrameViewResources::ViewPassSceneState& _sceneState;
                const RenderViewModeInfo&                     _viewModeInfo;
                bool                                          _bMotionStill;
                bool                                          _bShowsScene; ///< 값 보기 · 와이어프레임이 아니라 장면 색을 그리는 뷰다
            };
            /** @brief 패스 종류 하나의 뷰 켜짐 규칙입니다(종류 → 규칙 표의 칸). */
            using PassViewRule = bool ( * )( const PassViewRuleInput& );

            static bool isAlwaysEnabled( const PassViewRuleInput& ) { return true; }
            static bool isDepthOfFieldEnabled( const PassViewRuleInput& in )
            {
                // 설정 층이 끔 · 핀홀(조리개 0) · 직교는 꺼짐
                return in._frameSettings._bDepthOfField != SW_FALSE && in._settings._depthOfField.hasDepthOfField() && in._settings._projectionScaleY > 0.0f;
            }
            static bool isMotionBlurEnabled( const PassViewRuleInput& in ) { return in._frameSettings._bMotionBlur != SW_FALSE && in._bMotionStill == false; }
            /** @brief 꺼지면 출력이 원본을 가리키고 지터도 멈춘다(FrameRecorder::applyViewProjection). */
            static bool isTAAEnabled( const PassViewRuleInput& in ) { return in._frameSettings._antiAliasing == AntiAliasingMethod::TAA; }
            /** @brief 접촉 그림자를 켠 빛이 없는 프레임은 마스크가 모두 1 이다. */
            static bool isContactShadowEnabled( const PassViewRuleInput& in ) { return in._sceneState._bContactShadows == SW_TRUE; }
            /**
             * @brief 점광 · 스폿 아틀라스 패스는 타일이 없으면 지우지도 않는다. 그 프레임엔 그림자 칸을 받은 빛(params.x)이 없어 조명이 아틀라스를 읽지 않으니 내용은 상관없다.
             */
            static bool isShadowEnabled( const PassViewRuleInput& in )
            {
                return in._pass._resolvedDepthRole != EngineTextureRole::LocalShadowMap || in._sceneState._bLocalShadows == SW_TRUE;
            }
            /** @brief 이 자리에 읽기를 마친 블렌더블이 없으면 꺼지고 출력이 원본을 가리킨다. */
            static bool isPostProcessMaterialEnabled( const PassViewRuleInput& in ) { return in._settings.shouldDrawPostProcessMaterial( in._pass._blendableLocation ); }
            static bool isScreenSpaceReflectionEnabled( const PassViewRuleInput& in )
            {
                return in._settings.usesPostProcess() && in._settings._postProcess._screenSpaceReflectionIntensity > 0.0f;
            }
            static bool isDistortionEnabled( const PassViewRuleInput& in ) { return in._bShowsScene && in._sceneState._bDistortionBatches == SW_TRUE; }
            /** @brief 와이어프레임(겹침 아님)은 선만 그린다. 면 깊이를 먼저 쓰면 뒤 선이 가려지고 앞 선이 면 깊이와 다투어 끊긴다(프리패스 없는 파이프라인과 같은 그림으로). */
            static bool isDepthPrepassEnabled( const PassViewRuleInput& in ) { return in._viewModeInfo._bWireframe == false || in._viewModeInfo._bOverlay; }
            /** @brief 하늘 패스와 같은 판정이다(값 보기는 하늘을 그리지 않는다). */
            static bool isVolumetricCloudsEnabled( const PassViewRuleInput& in ) { return in._bShowsScene && in._sceneState._bVolumetricClouds == SW_TRUE; }
            /** @brief 대기 모드가 아니면 읽는 쪽(하늘 · 안개)이 LUT 를 보지 않는다. */
            static bool isSkyAtmosphereEnabled( const PassViewRuleInput& in ) { return in._bShowsScene && in._sceneState._bSkyAtmosphere == SW_TRUE; }
            static bool isCloudShadowEnabled( const PassViewRuleInput& in ) { return isVolumetricCloudsEnabled( in ) && in._frameSettings._bCloudShadows != SW_FALSE; }
            /** @brief 안개 패스와 같은 판정이다(값 보기는 안개를 그리지 않는다). */
            static bool isVolumetricFogEnabled( const PassViewRuleInput& in ) { return in._bShowsScene && in._sceneState._bVolumetricFog == SW_TRUE; }
            /** @brief 값 보기는 데칼을 덮지 않는다. 꺼지면 출력이 없어 베이스 패스가 DBuffer 를 걸지 않는다. */
            static bool isDecalEnabled( const PassViewRuleInput& in ) { return in._bShowsScene && in._sceneState._bDecals == SW_TRUE; }

            /** @brief 종류 → 뷰 켜짐 규칙 표입니다. 뷰 패스 종류만 칸이 있다. */
            struct PassViewRuleTable
            {
                PassViewRule _arrRule[kRenderPassKindCount]{};
                bool         _bValid{ true }; ///< 뷰 패스 종류마다 규칙이 한 줄씩 있고 다른 종류는 칸이 비었다
            };

            /**
             * @brief 표를 짓습니다. 뷰 패스 종류를 더하면 여기에 줄을 더해야 컴파일된다(`findPassViewRule` 의 static_assert).
             * @details 늘 켜진 종류도 줄을 둔다. 규칙을 정하지 않은 종류가 기본값으로 늘 켜진 채 지나가지 않게 하려는 것이다.
             */
            static constexpr PassViewRuleTable makePassViewRules()
            {
                struct Row
                {
                    RenderPassKind _type;
                    PassViewRule   _rule;
                };
                // clang-format off
                const Row arrRow[] = {
                    { RenderPassKind::Shadow,                &isShadowEnabled },
                    { RenderPassKind::DepthPrepass,          &isDepthPrepassEnabled },
                    { RenderPassKind::ForwardOpaque,         &isAlwaysEnabled },
                    { RenderPassKind::GBuffer,               &isAlwaysEnabled },
                    { RenderPassKind::Lighting,              &isAlwaysEnabled },
                    { RenderPassKind::Transparent,           &isAlwaysEnabled },
                    { RenderPassKind::SSAO,                  &isAlwaysEnabled },
                    { RenderPassKind::ContactShadow,         &isContactShadowEnabled },
                    { RenderPassKind::Bloom,                 &isAlwaysEnabled },
                    { RenderPassKind::BloomDownsample,       &isAlwaysEnabled },
                    { RenderPassKind::BloomUpsample,         &isAlwaysEnabled },
                    { RenderPassKind::Outline,               &isAlwaysEnabled },
                    { RenderPassKind::TAA,                   &isTAAEnabled },
                    { RenderPassKind::Tonemap,               &isAlwaysEnabled },
                    { RenderPassKind::Present,               &isAlwaysEnabled },
                    { RenderPassKind::MeshOutline,           &isAlwaysEnabled },
                    { RenderPassKind::Sky,                   &isAlwaysEnabled },
                    { RenderPassKind::Canvas,                &isAlwaysEnabled },
                    { RenderPassKind::ForwardOnlyOpaque,     &isAlwaysEnabled },
                    { RenderPassKind::DepthOfField,          &isDepthOfFieldEnabled },
                    { RenderPassKind::HighlightOutline,      &isAlwaysEnabled },
                    { RenderPassKind::HighlightSense,        &isAlwaysEnabled },
                    { RenderPassKind::HighlightOccludedMask, &isAlwaysEnabled },
                    { RenderPassKind::HighlightOccluded,     &isAlwaysEnabled },
                    { RenderPassKind::Fog,                   &isAlwaysEnabled },
                    { RenderPassKind::SceneColorCopy,        &isAlwaysEnabled },
                    { RenderPassKind::SceneDepthCopy,        &isAlwaysEnabled },
                    { RenderPassKind::Distortion,            &isDistortionEnabled },
                    { RenderPassKind::DistortionApply,       &isDistortionEnabled },
                    { RenderPassKind::ScreenSpaceReflection, &isScreenSpaceReflectionEnabled },
                    { RenderPassKind::MotionBlur,            &isMotionBlurEnabled },
                    { RenderPassKind::MotionBlurTileMax,     &isMotionBlurEnabled },
                    { RenderPassKind::MotionBlurNeighborMax, &isMotionBlurEnabled },
                    { RenderPassKind::ScreenSpaceGI,         &isAlwaysEnabled },
                    { RenderPassKind::LensFlare,             &isAlwaysEnabled },
                    { RenderPassKind::Decal,                 &isDecalEnabled },
                    { RenderPassKind::PostProcessMaterial,   &isPostProcessMaterialEnabled },
                    { RenderPassKind::VolumetricClouds,      &isVolumetricCloudsEnabled },
                    { RenderPassKind::SkyTransmittanceLUT,   &isSkyAtmosphereEnabled },
                    { RenderPassKind::SkyMultiScatteringLUT, &isSkyAtmosphereEnabled },
                    { RenderPassKind::SkyViewLUT,            &isSkyAtmosphereEnabled },
                    { RenderPassKind::SkyAerialPerspective,  &isSkyAtmosphereEnabled },
                    { RenderPassKind::CloudShadow,           &isCloudShadowEnabled },
                    { RenderPassKind::VolumetricFog,         &isVolumetricFogEnabled },
                    { RenderPassKind::VolumetricFogIntegrate,&isVolumetricFogEnabled },
                    { RenderPassKind::LateOcclusion,         &isAlwaysEnabled },
                    { RenderPassKind::Compute,               &isAlwaysEnabled },
                    { RenderPassKind::Fullscreen,            &isAlwaysEnabled },
                };
                // clang-format on
                PassViewRuleTable table{};
                for ( const Row& row : arrRow )
                {
                    PassViewRule& cell = table._arrRule[static_cast<uint32>( row._type )];
                    table._bValid      = table._bValid && cell == nullptr && row._rule != nullptr;
                    cell               = row._rule;
                }
                for ( uint32 index = 0; index < kRenderPassKindCount; ++index )
                {
                    const bool bViewPass = RenderPassKindInfo::find( static_cast<RenderPassKind>( index ) ).isViewPass();
                    table._bValid        = table._bValid && ( table._arrRule[index] != nullptr ) == bViewPass;
                }
                return table;
            }

            /** @brief 종류 @p type 의 뷰 켜짐 규칙입니다(배열 칸 하나). 뷰 패스 종류가 아니면 nullptr 입니다. */
            static PassViewRule findPassViewRule( RenderPassKind type )
            {
                static constexpr PassViewRuleTable kTable = makePassViewRules();
                static_assert( kTable._bValid, "뷰 패스 종류마다 켜짐 규칙이 한 줄씩 있어야 하고 다른 종류는 줄이 없어야 한다(makePassViewRules)" );
                return kTable._arrRule[static_cast<uint32>( RenderPassKindInfo::find( type ).getType() )];
            }

            /**
             * @brief 지난번 구운 값과 같은 프레임 값의 가장 넓은 묶음입니다(`RenderPassCacheInputs` 차례). 이 값 이하를 읽는 패스는 남은 출력을 그대로 읽어도 된다.
             * @details 나눠 쓰는 풀(추가 뷰)은 다른 뷰가 같은 텍스처에 구우므로 늘 None 이다. 값은 비트 그대로 견준다(0.0 과 -0.0 이 다르면 한 번 더 구울 뿐이다).
             */
            static RenderPassCacheInputs findUnchangedCacheInputs( const FrameViewTarget& view, const SkyLUTInputs& inputs, const float4x4& viewProj )
            {
                if ( view._transientPool.hasLeases() )
                    return RenderPassCacheInputs::None;
                if ( Memory::compare( view._skyLUTInputs._arrAtmosphere, inputs._arrAtmosphere, sizeof( inputs._arrAtmosphere ) ) != 0 )
                    return RenderPassCacheInputs::None;
                if ( Memory::compare( &view._skyLUTInputs._toLight, &inputs._toLight, sizeof( float4 ) ) != 0 )
                    return RenderPassCacheInputs::Atmosphere;
                if ( Memory::compare( &view._skyLUTViewProj, &viewProj, sizeof( float4x4 ) ) != 0 )
                    return RenderPassCacheInputs::AtmosphereLight;
                return RenderPassCacheInputs::AtmosphereLightView;
            }
        };
    } // namespace

    bool FrameViewResources::hasPassViewRule( RenderPassKind type )
    {
        return FrameViewResourcesInternal::findPassViewRule( type ) != nullptr;
    }

    FrameViewResources::FrameViewResources( IRHIDevice* const& pDevice, const RenderPipelineAsset& pipeline, const RenderFrameSettings& frameSettings, FrameAutoExposure& autoExposure,
                                            FrameUpscale& upscale )
        : _pDevice{ pDevice }
        , _pipeline{ pipeline }
        , _frameSettings{ frameSettings }
        , _autoExposure{ autoExposure }
        , _upscale{ upscale }
        , _transientLeases{}
        , _listScratchNeededAttachment{}
        , _listScratchNeededIfVisible{}
        , _listScratchWrittenAttachment{}
        , _listScratchAgedAttachment{}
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
        pool.setLeases( bMainView ? nullptr : &_transientLeases );
        pool.setSize( renderWidth, renderHeight, width, height );
        view._shadowMapResolution       = shadowResolution;
        view._transientAliasGeneration  = aliasGeneration;
        view._skyCloudResolutionDivisor = _skyCloudResolutionDivisor;
        // 첨부는 여기서 만들지 않는다 — 크기만 정하고, 도는 패스가 쓰는 첨부를 고르기가 처음 쓰일 때 만든다(`applyViewPassSelection` → `makeAttachments`, 언리얼 RDG 트랜지언트 할당기와 같다).
        _autoExposure.ensureAutoExposureHistory( view );
        // 새 풀의 장면 깊이에는 아직 아무것도 없다 — 이 뷰를 한 번 그릴 때까지 깊이 충돌은 보지 않는다. 시간 누적 기록(TAA · 지난 뷰-투영 · 노출)도 새것이라 첫 프레임은 버린다.
        view._bLastFrameDepthValid = SW_FALSE;
        view._bHasHistory          = SW_FALSE;
        return true;
    }

    float32 FrameViewResources::getTemporalUpscaleRenderScale() const
    {
        // 출력 공간 첨부가 없는 파이프라인(2D)은 두 공간이 늘 같다.
        bool bHasOutputSpace = false;
        for ( const RenderPassAttachment& attachment : _pipeline.getDesc()._listAttachment )
        {
            bHasOutputSpace = bHasOutputSpace || attachment._resolutionSpace == RenderResolutionSpace::Output;
        }
        // 키우는 패스는 TAA 다. TAA 패스가 없는 파이프라인(모바일 — 첨부 묶음의 출력 공간 첨부는 쓰는 패스가 없다)과 TAA 를 끈 프레임은 1 이다.
        // 꺼지면 렌더 공간 원본이 출력 공간 첨부 자리로 그대로 이어진다.
        if ( bHasOutputSpace == false || _frameSettings.resolveAntiAliasing( _pipeline.findTemporalJitterPass() != nullptr ) != AntiAliasingMethod::TAA )
            return 1.0f;
        // 폴백 없음 — 설정에 값이 없거나(0) 범위 밖이면 멈춘다(PROPERTY 범위와 같은 값).
        const float32 renderScale = engine::getSubsystem<EngineConfig>()._render._temporalUpscaleRenderScale;
        if ( renderScale < RenderSettings::kMinTemporalUpscaleRenderScale || renderScale > 1.0f )
            reportFatalError( "EngineConfig _render._temporalUpscaleRenderScale %# is missing or out of range (%#..1)", renderScale, RenderSettings::kMinTemporalUpscaleRenderScale );
        return renderScale;
    }

    void FrameViewResources::placeTransients( TransientAttachmentPool& pool, const RenderGraphAliasPlan& aliasPlan )
    {
        // 능력이 있는 백엔드(DX12)만 — 없으면 같은 서술끼리만 나눈다(아래 allocateAlias, 능력 표가 정한 길).
        const bool bNoPlacedTextures = _pDevice == nullptr || _pDevice->getCapabilities()._bPlacedTextures == SW_FALSE;
        if ( bNoPlacedTextures || aliasPlan._listPlaceable.size() < 2 )
            return;
        IRHIDevice&                         device = *_pDevice;
        vector<RenderGraphMemoryItem>       listItem;
        vector<const RenderPassAttachment*> listAttachment;
        for ( const RenderGraphAliasCandidate& candidate : aliasPlan._listPlaceable )
        {
            // 이번 프레임에 쓰지 않는 첨부(빠진 패스의 출력)는 나중에 그 패스가 처음 돌 때 자기 텍스처로 만든다 — 힙 계획에 넣지 않는다.
            if ( VectorUtil::contains( _listScratchWrittenAttachment, candidate._name ) == false )
                continue;
            const RenderPassAttachment* pAttachment = nullptr;
            for ( const RenderPassAttachment& attachment : _pipeline.getDesc()._listAttachment )
            {
                if ( attachment._name == candidate._name )
                    pAttachment = &attachment;
            }
            if ( pAttachment == nullptr || RHIFormatInfo::isDepth( pAttachment->_format ) )
                continue;
            const RHITextureDesc desc = TransientAttachmentPool::makeTextureDesc(
                pAttachment->_format, false, pAttachment->getOps(), TransientAttachmentPool::computeScaledExtent( pool.getExtent( pAttachment->_resolutionSpace, true ), pAttachment->_resolutionDivisor ),
                TransientAttachmentPool::computeScaledExtent( pool.getExtent( pAttachment->_resolutionSpace, false ), pAttachment->_resolutionDivisor ), false );
            const RHITextureAllocationInfo info = device.getTextureAllocationInfo( desc );
            if ( info._sizeBytes == 0 )
                continue;
            listItem.push_back( RenderGraphMemoryItem{ candidate._name, info._sizeBytes, info._alignment, candidate._firstLevel, candidate._lastLevel } );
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
        if ( _pDevice == nullptr || view._depthHistory.isValid() )
            return;
        const TransientAttachmentPool::Attachment depth = view.findSceneDepth();
        if ( depth._texture == nullptr )
            return; // 장면 깊이가 없는 파이프라인(2D) — 옮길 깊이가 없다

        RHITextureDesc historyDesc{};
        historyDesc._width              = depth._width;
        historyDesc._height             = depth._height;
        historyDesc._format             = RenderPassKindInfo::find( RenderPassKind::DepthHistory ).getColorFormats()[0]; // 복사 PSO 와 같은 포맷 한 곳
        historyDesc._bIsRenderTarget    = SW_TRUE;
        historyDesc._bIsShaderResource  = SW_TRUE;
        historyDesc._bIsUnorderedAccess = SW_TRUE;
        if ( view._depthHistory.ensure( *_pDevice, historyDesc, "DepthHistory" ) == RHITextureEnsureResult::Failed )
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
        const TransientAttachmentPool::Attachment output = pool.find( outputName );
        RHITextureDesc                            historyDesc{};
        historyDesc._width             = output._width;
        historyDesc._height            = output._height;
        historyDesc._format            = output._format;
        historyDesc._bIsRenderTarget   = SW_TRUE;
        historyDesc._bIsShaderResource = SW_TRUE;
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
        for ( const RenderGraphPassDesc& pass : _pipeline.getGraphPass() )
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
        const bool bNotNeeded = _pDevice == nullptr || view._depthHistory.isValid() == false || ( view._hzb.isValid() && view._occlusionTiles.isValid() );
        if ( bNotNeeded )
            return;
        const TransientAttachmentPool::Attachment depth = view.findSceneDepth();
        // 만들지 못한 크기는 다시 묻지 않는다. 첨부가 새로 생길 때마다 이 함수가 불려 같은 할당 실패와 오류가 되풀이된다.
        const RenderViewRect depthExtent{ depth._width, depth._height };
        if ( depth._texture == nullptr || view._hzbCreate.canAttempt( depthExtent ) == false )
            return;
        // 피라미드는 풀(텍스처) 크기의 배치로 만든다 — 자동 렌더 배율의 사각형은 그보다 작아 늘 들어간다(`HZBOcclusion::record` 가 확인한다).
        constexpr RHIBufferUsage kUsage = RHIBufferUsage::Structured | RHIBufferUsage::ShaderResource | RHIBufferUsage::UnorderedAccess;
        const HZBLayout          layout = HZBLayout::make( depth._width, depth._height );
        view._occlusionColumns          = MathUtil::divideAndRoundUp( depth._width, FrameRendererUtil::kOcclusionTileSize );
        view._occlusionRows             = MathUtil::divideAndRoundUp( depth._height, FrameRendererUtil::kOcclusionTileSize );
        const bool bCreated             = view._hzb.ensureCapacity( _pDevice, static_cast<uint32>( 2 * sizeof( float32 ) ), layout._texelCount, kUsage, true, true, nullptr ) &&
                              view._occlusionTiles.ensureCapacity( _pDevice, sizeof( float32 ), view._occlusionColumns * view._occlusionRows, kUsage, true, true, nullptr );
        if ( bCreated == false )
        {
            SW_LOG_ERROR_ONCE_ID( "FrameViewResources.FailedCreateHZB",
                                  "Failed to create the HZB (%# texels for %#x%#) and occlusion tiles - this view culls without occlusion and draws no screen space reflection", layout._texelCount,
                                  depth._width, depth._height );
            view._hzb.release( _pDevice );
            view._occlusionTiles.release( _pDevice );
            view._hzbCreate.record( RHISubmitResult::Rejected, depthExtent );
        }
    }

    void FrameViewResources::updateDeferredTileCapacity( FrameViewTarget& view )
    {
        // 분류 컴퓨트가 G버퍼를 읽고 간접 인자를 쓴다(간접 인자 능력 — 컬링과 같다). 조명 패스가 없는 파이프라인(포워드)은 쓸 곳이 없다.
        const bool bUsable = _pDevice != nullptr && _pDevice->getCapabilities()._bGPUCulling != SW_FALSE &&
                             VectorUtil::containsIf( _pipeline.getGraphPass(), []( const RenderGraphPassDesc& pass )
        { return pass._type == RenderPassKind::Lighting; } );
        if ( bUsable == false || view._deferredTileCapacity > 0 )
            return;
        const TransientAttachmentPool::Attachment albedo = view._transientPool.find( attachmentNames()._gbufferAlbedo );
        if ( albedo._texture == nullptr )
            return;
        view._deferredTileCapacity = MathUtil::divideAndRoundUp( albedo._width, kDeferredTileSize ) * MathUtil::divideAndRoundUp( albedo._height, kDeferredTileSize );
    }

    void FrameViewResources::releaseViewTransients( FrameViewTarget& view )
    {
        _autoExposure.releaseAutoExposureHistory( view );
        _upscale.releaseUpscaleIntermediate( view );
        view._postProcessChainBeforeTonemap.release( _pDevice );
        view._postProcessChainAfterTonemap.release( _pDevice );
        view._bOcclusionTilesThisFrame = SW_FALSE;
        view._bHZBValid                = SW_FALSE;
        view._listPassCacheValid.clear(); // 남은 출력도 풀과 함께 놓인다
        if ( _pDevice == nullptr )
        {
            view._hzb            = RHIStructuredBuffer{};
            view._occlusionTiles = RHIStructuredBuffer{};
            view._hzbCreate.reset();
            view._deferredTileCapacity = 0;
            view._transientPool.clear();
            for ( FrameAttachmentHistory& attachmentHistory : view._listAttachmentHistory )
            {
                attachmentHistory._history.release( nullptr );
            }
            view._depthHistory.release( nullptr );
            view._bLastFrameDepthValid = SW_FALSE;
            return;
        }

        // HZB · 가림 타일은 깊이 히스토리 크기를, 디퍼드 조명 타일 수는 G버퍼 크기를 따른다.
        view._hzb.release( _pDevice );
        view._occlusionTiles.release( _pDevice );
        view._deferredTileCapacity = 0;
        // 깊이 히스토리도 풀 크기를 따른다.
        view._depthHistory.release( _pDevice );
        view._bLastFrameDepthValid = SW_FALSE;

        // 기록은 출력의 복사본이라 크기가 정확히 같아야 한다(CopyResource 제약). 트랜지언트가
        // 새 크기로 다시 잡히면 이것도 같이 버려야 updateOutputHistory 가 새 크기로 다시 만든다.
        for ( FrameAttachmentHistory& attachmentHistory : view._listAttachmentHistory )
        {
            attachmentHistory._history.release( _pDevice );
        }
        view._transientPool.release( _pDevice );
    }

    bool FrameViewResources::makeAttachments( FrameViewTarget& view, const RenderGraphAliasPlan& aliasPlan )
    {
        TransientAttachmentPool& pool = view._transientPool;
        // 새 풀의 첫 묶음만 힙에 겹쳐 놓는다 — 힙 하나의 자리는 한 번에 정해진다. 뒤에 처음 도는 패스의 출력은 자기 텍스처다.
        const bool bNewPool = pool.isEmpty();
        if ( bNewPool )
            placeTransients( pool, aliasPlan );
        const vector<RenderPassAttachment>& listAttachment = _pipeline.getDesc()._listAttachment;
        bool                                bAllocated     = bNewPool && pool.isEmpty() == false;
        // 앨리어싱 계획의 별칭은 주인의 텍스처를 함께 쓴다(레벨 수명이 겹치지 않고 서술이 같다) — 주인을 먼저 만든다. 주인이 이번 프레임에 없으면 자기 텍스처로 만든다.
        for ( const bool bAliasTurn : { false, true } )
        {
            for ( const hashed_string& name : _listScratchWrittenAttachment )
            {
                const hashed_string    aliasOwner = aliasPlan.findOwner( name );
                const optional<size_t> index      = FrameViewResourcesInternal::findAttachmentIndex( listAttachment, name );
                // 선언 밖 이름(Swapchain)은 첨부가 아니다. 선언하지 않은 입출력은 파이프라인 로드가 거절한다 — 코드가 이름으로 포맷 · 클리어 색을 짐작해 첨부를 더 만드는 길이 없다.
                const bool bNotThisTurn = index.has_value() == false || aliasOwner.empty() == bAliasTurn || pool.contains( name );
                if ( bNotThisTurn )
                    continue;
                const RenderPassAttachment& attachment = listAttachment[*index];
                if ( bAliasTurn && pool.allocateAlias( name, aliasOwner, attachment.getOps() ) )
                {
                    bAllocated = true;
                    continue;
                }
                const bool              bDepth = RHIFormatInfo::isDepth( attachment._format );
                const EngineTextureRole role   = attachment._resolvedRole;
                // 그림자 맵(방향광 · 점광 스폿 아틀라스 둘)은 화면이 아니라 빛의 볼륨을 담는다 — 프레임 크기 대신 정사각 고정 크기로 만든다. 이름이 아니라 역할로 가린다(이름을 바꾼 그림자 첨부도 같다).
                const bool bShadowAtlas = role == EngineTextureRole::ShadowMap || role == EngineTextureRole::LocalShadowMap;
                // 볼륨 구름 첨부의 나눗수는 품질 값이다(SkyCloudSettings::_resolutionDivisor — 풀을 만들 때 고정). 하늘 적용이 정하기 전에는 이 첨부를 쓰는 패스가 돌지 않는다.
                const bool   bSkyClouds = role == EngineTextureRole::SkyClouds;
                const uint32 divisor    = bSkyClouds ? view._skyCloudResolutionDivisor : attachment._resolutionDivisor;
                SW_ASSERT( divisor > 0 );
                const bool bCompute = RenderGraphPassDesc::isUnorderedAccessAttachment( _pipeline.getGraphPass(), attachment._name, _pDevice->supportsNativeBindlessSampling() );
                const bool bLeased  = name != attachmentNames()._sceneDepth; // 장면 깊이는 다음 프레임의 깊이 기록이 읽는다
                // 한 렌더 패스 묶음 안에서만 사는 첨부는 타일 GPU 에서 메모리 없는 텍스처다(별칭 계획은 이 첨부를 넣지 않았다, `FrameRecorder::rebuildTransientAliasPlan`).
                const bool bMemoryless = attachment.isMemoryless( _pDevice->getCapabilities()._bLazilyAllocatedMemory != SW_FALSE ) && bShadowAtlas == false && bSkyClouds == false &&
                                         attachment.isFixedSize() == false && bCompute == false;
                bool bMade = false;
                if ( bMemoryless )
                    bMade = pool.allocateMemoryless( _pDevice, name, attachment._format, bDepth, attachment.getOps(), attachment._resolutionSpace, divisor );
                else if ( bShadowAtlas )
                    bMade = pool.allocateSized( _pDevice, name, attachment._format, bDepth, attachment.getOps(), view._shadowMapResolution, view._shadowMapResolution, false, true );
                else if ( attachment.isFixedSize() ) // XML 이 정한 픽셀 크기(로드가 둘 다 적었는지 봤다) — 렌더 배율이 바꾸지 않는다
                    bMade = pool.allocateSized( _pDevice, name, attachment._format, bDepth, attachment.getOps(), attachment._width, attachment._height, bCompute, bLeased );
                else
                    bMade = pool.allocate( _pDevice, name, attachment._format, bDepth, attachment.getOps(), attachment._resolutionSpace, divisor, bCompute, bLeased );
                bAllocated = bMade || bAllocated;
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
        bool bReleased = false;
        for ( const hashed_string& name : _listScratchWrittenAttachment )
        {
            (void)pool.releaseIfIdle( _pDevice, name, true );
        }
        // 이름마다 프레임에 한 번만 나아가게 한다 — 쓰는 패스가 여럿인 첨부도 한 번이다.
        _listScratchAgedAttachment.clear();
        auto ageIdle = [&]( const hashed_string& name )
        {
            const bool bWritten = name.empty() || VectorUtil::contains( _listScratchWrittenAttachment, name );
            if ( bWritten || VectorUtil::contains( _listScratchAgedAttachment, name ) )
                return;
            _listScratchAgedAttachment.push_back( name );
            bReleased = pool.releaseIfIdle( _pDevice, name, false ) || bReleased;
        };
        for ( const RenderGraphPassDesc& pass : _pipeline.getGraphPass() )
        {
            for ( const hashed_string& output : pass._listOutput )
            {
                ageIdle( output );
            }
            ageIdle( pass._depthAttachment );
        }
        return bReleased;
    }

    FrameViewResources::PassSelectionResult FrameViewResources::applyViewPassSelection( FrameViewTarget& view, const float4x4& viewProj, const ViewPassSceneState& sceneState,
                                                                                        const RenderGraphAliasPlan& aliasPlan, vector_reference<const ExtensionFramePass> listExtensionPass )
    {
        using Internal           = FrameViewResourcesInternal;
        const bool bObjectMotion = sceneState._bObjectMotion == SW_TRUE;
        // 모션 블러의 속도는 카메라(지난 뷰-투영과의 차이)와 물체(화면 속도)다. 컷이거나 둘 다 서 있으면 모든 픽셀이 원본이다(motion_blur.hlsl).
        const bool                          bCameraStill   = Memory::compare( &view._previousViewProj, &viewProj, sizeof( float4x4 ) ) == 0;
        const bool                          bMotionStill   = view._bHistoryReset == SW_TRUE || ( bCameraStill && bObjectMotion == false );
        const vector<RenderGraphPassDesc>&  listPass       = _pipeline.getGraphPass();
        const vector<RenderPassAttachment>& listAttachment = _pipeline.getDesc()._listAttachment;
        TransientAttachmentPool&            pool           = view._transientPool;
        // 선언한 첨부 자리마다 "이번 프레임에 읽힌다" 하나 — 크기가 같으면 할당하지 않는다(프레임마다 · 뷰마다 부른다).
        vector<uint8>& listNeeded = _listScratchNeededAttachment;
        listNeeded.assign( listAttachment.size(), SW_FALSE );
        view._listPassDisabled.assign( listPass.size(), SW_FALSE );
        _listScratchWrittenAttachment.clear();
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
        // 모듈 확장 패스는 늘 돈다 — 읽는 첨부의 쓰는 쪽이 빠지지 않고, 쓰는 첨부 · 깊이 첨부가 있다. 선언에 없는 이름(모듈 임시 텍스처)은 `FrameExtensionHost::allocateTextures` 가 만든다.
        for ( const ExtensionFramePass& extension : listExtensionPass )
        {
            for ( const ExtensionPassRead& read : extension._params._listRead )
            {
                Internal::markNeeded( listAttachment, read._attachment, listNeeded );
            }
            for ( const hashed_string& write : extension._params._listWrite )
            {
                Internal::markNeeded( listAttachment, write, listNeeded );
                Internal::addWritten( write, _listScratchWrittenAttachment );
            }
            if ( extension._depthTarget.empty() == false )
                Internal::markNeeded( listAttachment, extension._depthTarget, listNeeded );
            Internal::addWritten( extension._depthTarget, _listScratchWrittenAttachment );
        }
        // 패스를 빼는 규칙(꺼진 효과 · 숨은 배치 종류 · 출력을 읽는 쪽 없음)은 이 고르기 하나에서 돈다(언리얼 RDG pass culling 자리). 숨은 종류가 없을 때의 "읽힌다" 를
        // 그림자 표(`listNeededIfVisible`)로 함께 세어, 빠진 패스가 숨은 종류 때문인지(`_visibilitySkippedCount`) 읽는 쪽이 없어서인지(`_unreadCulledCount`) 가른다.
        vector<uint8>& listNeededIfVisible = _listScratchNeededIfVisible;
        listNeededIfVisible                = listNeeded;
        PassSelectionResult result{};
        const auto          isHiddenKind = [&sceneState]( RenderPassVisibility kind )
        { return kind != RenderPassVisibility::None && ( sceneState._hiddenBatchMask & EnumUtil::bit<uint32>( kind ) ) != 0; };
        const bool bRefractionHidden = isHiddenKind( RenderPassVisibility::Refraction );
        // 남은 출력을 다시 읽는 패스(대기 LUT) — 읽는 값이 지난번과 같으면 패스는 기록하지 않고(빠진 패스 목록) 첨부는 도는 패스처럼 쥐어 읽는 쪽이 남은 내용을 건다.
        // 칸은 패스마다 읽고 바로 내린다. 아래에서 돌거나 다시 읽힌 패스만 올린다.
        const RenderPassCacheInputs unchangedInputs = Internal::findUnchangedCacheInputs( view, sceneState._skyLUTInputs, viewProj );
        vector<uint8>&              listCacheValid  = view._listPassCacheValid;
        if ( listCacheValid.size() != listPass.size() )
            listCacheValid.assign( listPass.size(), SW_FALSE );
        // 뒤에서부터 본다 — 패스가 돌지는 뒤의 패스가 그 출력을 읽는지로 정해진다(읽는 쪽은 늘 쓰는 쪽보다 뒤에 선언한다).
        for ( size_t passIndex = listPass.size(); passIndex-- > 0; )
        {
            const RenderGraphPassDesc&  pass         = listPass[passIndex];
            const RenderPassKindInfo&   info         = RenderPassKindInfo::find( pass._type );
            const bool                  bEffectOff   = Internal::isPassEnabledInView( pass, view._settings, _frameSettings, sceneState, bMotionStill ) == false;
            const bool                  bKindHidden  = bEffectOff == false && isHiddenKind( info.getRequiredVisibleBatches() );
            const bool                  bTransparent = info.usesTransparentBatch();
            const bool                  bSkipCopies  = bTransparent && sceneState._bRefractionBatches == SW_FALSE;
            const RenderPassCacheInputs cacheInputs  = info.getCacheInputs();
            const bool                  bCacheValid  = listCacheValid[passIndex] == SW_TRUE && cacheInputs != RenderPassCacheInputs::None && cacheInputs <= unchangedInputs;
            listCacheValid[passIndex]                = SW_FALSE;
            if ( Internal::isSelectable( listPass, pass ) == false )
            {
                // 비활성인 덧그리는 패스는 출력이 그대로라 입력을 필요로 하지 않는다 — 그것만 읽는 사본이 아래에서 빠진다.
                if ( bEffectOff || bKindHidden )
                {
                    view._listPassDisabled[passIndex] = SW_TRUE;
                    if ( bKindHidden )
                    {
                        ++result._visibilitySkippedCount;
                        Internal::markReads( listAttachment, pass, true, listNeededIfVisible, bSkipCopies );
                    }
                    continue;
                }
                markOutputHistories( pass );
                Internal::markReads( listAttachment, pass, true, listNeeded, bSkipCopies || ( bTransparent && bRefractionHidden ) );
                Internal::markReads( listAttachment, pass, true, listNeededIfVisible, bSkipCopies );
                Internal::addWrites( pass, _listScratchWrittenAttachment );
                continue;
            }
            const bool bOff           = bEffectOff || bKindHidden;
            const auto isOutputNeeded = [&]( const vector<uint8>& listFlag )
            {
                return VectorUtil::containsIf( pass._listResolvedColorOutput, [&]( const RenderGraphPassDesc::ResolvedAttachment& output )
                { return Internal::isNeeded( listAttachment, output._attachment, listFlag ); } );
            };
            const bool           bOutputNeeded          = isOutputNeeded( listNeeded );
            const bool           bOutputNeededIfVisible = isOutputNeeded( listNeededIfVisible );
            const bool           bConsumed              = Internal::isConsumed( listPass, pass );
            const hashed_string* pSource                = Internal::findSource( pass );
            const bool           bForwards              = bOff && info.shouldBypassToSource() && pSource != nullptr;
            // 숨은 종류가 없었다면 돌았을 패스다 — 그때의 읽기를 그림자 표에 적는다.
            const bool bRunsIfVisible = bEffectOff == false && ( bOutputNeededIfVisible || bConsumed == false );
            if ( bRunsIfVisible )
                Internal::markReads( listAttachment, pass, false, listNeededIfVisible );
            if ( bForwards )
            {
                // 꺼진 효과의 출력은 원본을 가리킨다 — 출력을 읽는 쪽이 원본을 읽는다.
                bForwardSet                       = pool.forward( pass._listResolvedColorOutput[0]._attachment, *pSource ) || bForwardSet;
                view._listPassDisabled[passIndex] = SW_TRUE;
                if ( bOutputNeeded )
                    Internal::markNeeded( listAttachment, *pSource, listNeeded );
                if ( bOutputNeededIfVisible )
                    Internal::markNeeded( listAttachment, *pSource, listNeededIfVisible );
                result._visibilitySkippedCount += bKindHidden ? 1u : 0u;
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
                if ( bCacheValid )
                    view._listPassDisabled[passIndex] = SW_TRUE;
                else
                    ++result._skyLUTBakedCount;
            }
            markOutputHistories( pass );
            for ( const RenderGraphPassDesc::ResolvedAttachment& output : pass._listResolvedColorOutput )
            {
                bForwardSet = pool.stopForward( output._attachment ) || bForwardSet;
            }
            Internal::markReads( listAttachment, pass, false, listNeeded );
            Internal::addWrites( pass, _listScratchWrittenAttachment );
        }
        // 구웠거나 남은 내용을 읽은 패스만 이번 값으로 맞다. 빠진 패스의 첨부는 곧 놓일 수 있어 칸이 내린 채다(다시 켜지는 프레임에 굽는다).
        if ( pool.hasLeases() )
            listCacheValid.assign( listPass.size(), SW_FALSE );
        view._skyLUTInputs   = sceneState._skyLUTInputs;
        view._skyLUTViewProj = viewProj;
        // 첨부는 도는 패스가 쓸 때만 있다 — 패스의 종류 · 실행 방식을 가리지 않는다. 아무 패스도 쓰지 않은 첨부는 읽는 쪽이 걸지 않는다(`FrameRecorder::registerPassTexture`).
        // 빠진 패스의 출력은 이어서 오래(`TransientAttachmentPool::kIdleFramesBeforeRelease`) 빠져 있으면 놓는다. 놓은 GPU 자원은 백엔드 해제 큐가 앞 프레임들이 끝난 뒤에 지운다.
        const bool bAllocated = makeAttachments( view, aliasPlan );
        const bool bReleased  = ageAttachments( pool );
        // 시간 누적 기록 — 도는 뷰만 있고, 오래 쉬어 출력을 놓은 뷰는 기록도 놓는다. 표본 번호(`g_TemporalSample`)는 렌더러의 지터 위상이다(`FrameRecorder::bindOutputHistory`).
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
} // namespace sw
