#include "pch.h"

#include "Core/Base/EnumUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/Duration.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Renderer/Extension/FrameExtensionPasses.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFrameSettings.h"
#include "Engine/Rendering/Renderer/Frame/PostProcess/FrameAutoExposure.h"
#include "Engine/Rendering/Renderer/Frame/PostProcess/FrameUpscale.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Frame/Resource/SharedTransientTexturePool.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewCapture.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewResources.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewTarget.h"
#include "Engine/Rendering/Renderer/Frame/View/HZBLayout.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraphAliasPlan.h"
#include "Engine/Rendering/Renderer/Interface/InstanceHighlight.h"
#include "Engine/Rendering/Renderer/Lighting/ShadowFilter.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPipelineAsset.h"
#include "Engine/Rendering/Renderer/Scene/GPUScene.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Rendering/Graphics/RHI/FakeRHIDevice.h"

SW_TEST_FILE_BEGIN( TestFrameViewResources )

// 자동 렌더 배율의 단계 — 풀은 그대로 두고 그리는 사각형만 줄인다(할당 0), 지난 사각형 배율이 남아 히스토리를 지난 배율로 읽는다. 디바이스 없이 돈다.

using namespace sw;

namespace
{
    constexpr float32 kTolerance = 1.0e-5f;

    constexpr const utf8* kDeferredPipeline = "engine/pipelines/deferred/deferred_pipeline.xml";

    /** @brief 가짜 디바이스로 뷰 하나의 패스 고르기를 돌립니다(기본은 디퍼드 파이프라인, 64x64). */
    struct ViewSelectionFixture
    {
        test::FakeRHIDevice  _device;
        IRHIDevice*          _pDevice{ &_device };
        RenderPipelineAsset  _pipeline;
        GPUScene             _gpuScene;
        RenderFrameSettings  _settings{};
        FramePSOManager      _psoManager{ _pDevice, _pipeline, _gpuScene, _settings };
        FrameAutoExposure    _autoExposure{ _pDevice, _pipeline, _psoManager };
        FrameUpscale         _upscale{ _pDevice, _pipeline, _settings, _psoManager };
        FrameViewResources   _viewResources{ _pDevice, _pipeline, _settings, _autoExposure, _upscale };
        RenderGraphAliasPlan _aliasPlan{};
        FrameViewTarget      _view;

        ~ViewSelectionFixture() { _viewResources.releaseViewTransients( _view ); }

        [[nodiscard]] bool load( const utf8* pPipelinePath = kDeferredPipeline )
        {
            _device._nextTexture = 1;
            if ( _pipeline.load( AssetID{ string_view( pPipelinePath ) }, SerializeFormat::XML ) == false )
                return false;
            _view._transientPool.setSize( 64, 64, 64, 64 );
            _view._shadowMapResolution       = _settings._shadowMapResolution;
            _view._skyCloudResolutionDivisor = 1; // 실제로는 하늘 적용이 정한다(`setSkyCloudResolutionDivisor`)
            return true;
        }

        bool select( const FrameViewResources::ViewPassSceneState& sceneState, vector_reference<const ExtensionFramePass> listExtensionPass = {} )
        {
            return _viewResources.applyViewPassSelection( _view, float4x4::Identity, sceneState, _aliasPlan, listExtensionPass )._bTargetsChanged == SW_TRUE;
        }

        /** @brief 이번 프레임에 구운 대기 LUT 패스 수입니다. */
        uint32 selectSkyLUTBakeCount( const FrameViewResources::ViewPassSceneState& sceneState )
        {
            return _viewResources.applyViewPassSelection( _view, float4x4::Identity, sceneState, _aliasPlan, {} )._skyLUTBakedCount;
        }

        /** @brief 이번 프레임에 구운 먼 구름 맵 패스 수입니다. */
        uint32 selectCloudFarBakeCount( const FrameViewResources::ViewPassSceneState& sceneState, const float4x4& viewProj )
        {
            return _viewResources.applyViewPassSelection( _view, viewProj, sceneState, _aliasPlan, {} )._cloudFarBakedCount;
        }

        bool has( const utf8* pName ) const { return _view._transientPool.contains( hashed_string( pName ) ); }

        /** @brief 이름이 @p pPassName 인 패스의 번호(`FrameViewTarget::_listPassDisabled` 자리)입니다. 그런 패스가 없으면 패스 수입니다. */
        size_t findPassIndex( const utf8* pPassName ) const
        {
            const vector<RenderGraphPassDesc>& listPass = _pipeline.getDesc()._listPass;
            const hashed_string                name{ pPassName };
            size_t                             passIndex = 0;
            while ( passIndex < listPass.size() && listPass[passIndex]._name != name )
            {
                ++passIndex;
            }
            return passIndex;
        }

        /** @brief 마지막 고르기가 패스 @p pPassName 을 뷰 계획에서 뺐으면 true 입니다. 그런 패스가 없으면 false 입니다(`isRunning` 도 false 라 철자가 틀린 기대는 한쪽이 진다). */
        bool isDropped( const utf8* pPassName ) const
        {
            const size_t passIndex = findPassIndex( pPassName );
            return passIndex < _view._listPassDisabled.size() && _view._listPassDisabled[passIndex] == SW_TRUE;
        }

        /** @brief 마지막 고르기가 패스 @p pPassName 을 뷰 계획에 남겼으면 true 입니다. */
        bool isRunning( const utf8* pPassName ) const
        {
            const size_t passIndex = findPassIndex( pPassName );
            return passIndex < _view._listPassDisabled.size() && _view._listPassDisabled[passIndex] == SW_FALSE;
        }
    };
} // namespace

/** @brief [FrameViewResourcesTest] 배율 단계는 풀 크기를 바꾸지 않고(다시 만들지 않는다) 사각형만 줄인다. 반해상도 첨부는 비율로, 크기를 따로 준 첨부(그림자 맵)는 그대로다. */
SW_TEST_CASE( FrameViewResourcesTest, AutoScaleStepAllocatesNothing )
{
    FrameViewTarget view;
    view._transientPool.setSize( 1280, 720, 1280, 720 );
    view.updateViewRect( 1.0f );
    SW_EXPECT_EQUAL( view._rect._width, 1280u );
    SW_EXPECT_EQUAL( view._rect._height, 720u );
    SW_EXPECT_EQUAL( view.scaleToRect( 1280, true, RenderResolutionSpace::Render, true ), 1280u ); // 사각형 = 풀이면 뷰포트를 바꾸지 않는다

    view.updateViewRect( 0.7f );
    SW_EXPECT_EQUAL( view._transientPool.getWidth(), 1280u );
    SW_EXPECT_EQUAL( view._transientPool.getHeight(), 720u );
    SW_EXPECT_TRUE( view._transientPool.isEmpty() ); // 단계가 첨부를 만들지 않았다
    SW_EXPECT_EQUAL( view._rect._width, 896u );
    SW_EXPECT_EQUAL( view._rect._height, 504u );
    SW_EXPECT_EQUAL( view.scaleToRect( 1280, true, RenderResolutionSpace::Render, true ), 896u );
    SW_EXPECT_EQUAL( view.scaleToRect( 640, true, RenderResolutionSpace::Render, true ), 448u );    // 반해상도
    SW_EXPECT_EQUAL( view.scaleToRect( 2048, false, RenderResolutionSpace::Render, true ), 2048u ); // 그림자 맵
    view.updateViewRect( 0.0f );
    SW_EXPECT_EQUAL( view._rect._width, MathUtil::roundToInt<uint32>( 1280.0f * FrameViewTarget::kMinRectScale ) ); // 하한
}

/** @brief [FrameViewResourcesTest] 단계가 바뀐 프레임에도 히스토리를 버리지 않는다 — 지난 사각형 배율이 셰이더 상수의 zw 로 간다(TAA 는 지난 배율로 읽는다). */
SW_TEST_CASE( FrameViewResourcesTest, HistorySurvivesAutoScaleStep )
{
    FrameViewTarget view;
    view._transientPool.setSize( 1000, 500, 1000, 500 );
    view.updateViewRect( 1.0f );
    view.beginViewHistory();
    view.beginViewHistory();
    SW_EXPECT_TRUE( view._bHistoryReset == SW_FALSE );

    view.updateViewRect( 0.8f ); // 단계 — 풀도 기록 플래그도 그대로다
    view.beginViewHistory();
    SW_EXPECT_TRUE( view._bHistoryReset == SW_FALSE );
    SW_EXPECT_NEAR( 1.0f, view._previousRectScale._x, kTolerance );
    SW_EXPECT_NEAR( 1.0f, view._previousRectScale._y, kTolerance );
    const ViewRectConstants constants = ViewRectConstants::make( view._rect._width, view._rect._height, 1000, 500, view._previousRectScale );
    SW_EXPECT_NEAR( 0.8f, constants._scale._x, kTolerance );
    SW_EXPECT_NEAR( 1.0f, constants._scale._z, kTolerance );

    view.updateViewRect( 0.8f ); // 다음 프레임 — 지난 배율도 0.8
    SW_EXPECT_NEAR( 0.8f, view._previousRectScale._x, kTolerance );
}

/** @brief [FrameViewResourcesTest] 깊이 히스토리를 읽는 쪽(가림 타일 · 컬링 가림 판정 · GPU 입자 깊이 충돌)이 받는 크기는 지난 프레임 사각형이다 — 단계 프레임에도 가림 · 충돌을 끄지 않는다. */
SW_TEST_CASE( FrameViewResourcesTest, DepthHistoryReadsPreviousRect )
{
    FrameViewTarget view;
    view._transientPool.setSize( 1280, 720, 1280, 720 );
    view.updateViewRect( 1.0f );
    view.updateViewRect( 0.5f ); // 단계 프레임 — 히스토리는 배율 1 로 그린 지난 프레임이다
    SW_EXPECT_EQUAL( view.scaleToPreviousRect( 1280, true ), 1280u );
    SW_EXPECT_EQUAL( view.scaleToPreviousRect( 720, false ), 720u );
    view.updateViewRect( 0.5f ); // 다음 프레임 — 히스토리는 반 크기 사각형에 그렸다
    SW_EXPECT_EQUAL( view.scaleToPreviousRect( 1280, true ), 640u );
    SW_EXPECT_EQUAL( view.scaleToPreviousRect( 720, false ), 360u );
    SW_EXPECT_EQUAL( view.scaleToPreviousRect( 1, true ), 1u ); // 0 이 되지 않는다
}

/** @brief [FrameViewResourcesTest] 깊이 히스토리 크기는 지난 프레임에 실제로 그린 사각형 픽셀 그대로다 — 배율로 다시 셈한 값과 반올림이 갈리는 홀수 크기에서도 같다. */
SW_TEST_CASE( FrameViewResourcesTest, PreviousRectIsRecordedNotRecomputed )
{
    FrameViewTarget view;
    view._transientPool.setSize( 999, 555, 999, 555 );
    view.updateViewRect( 0.37f );
    const RHILogicalExtent drawn = view._rect;
    view.updateViewRect( 0.9f );
    SW_EXPECT_EQUAL( view._previousRect._width, drawn._width );
    SW_EXPECT_EQUAL( view._previousRect._height, drawn._height );
    SW_EXPECT_EQUAL( view.scaleToPreviousRect( 999, true ), drawn._width );
    SW_EXPECT_EQUAL( view.scaleToPreviousRect( 555, false ), drawn._height );
}

/**
 * @brief [FrameViewResourcesTest] 첨부는 도는 패스가 쓸 때만 생긴다 — 전용 실행 패스의 출력(DBuffer)과 깊이 첨부(점광 그림자 아틀라스)도 그 패스가 처음 도는 프레임에 만들고, 오래 쉬면 놓는다
 * @details 변이: 처음 쓸 때 만들기를 일반 풀스크린 패스의 출력에만 걸면 데칼 없는 장면에도 DBuffer 셋과 2048 정사각 아틀라스가 생긴다.
 */
SW_TEST_CASE( FrameViewResourcesTest, AttachmentsExistOnlyWhenWritten )
{
    ViewSelectionFixture fixture;
    SW_REQUIRE_TRUE( fixture.load() );
    FrameViewResources::ViewPassSceneState sceneState{};
    SW_EXPECT_TRUE( fixture.select( sceneState ) );
    SW_EXPECT_TRUE( fixture.has( "GBufferAlbedo" ) );
    SW_EXPECT_TRUE( fixture.has( "SceneDepth" ) );
    SW_EXPECT_TRUE( fixture.has( "ShadowMap" ) );
    SW_EXPECT_FALSE( fixture.has( "DBufferA" ) );
    SW_EXPECT_FALSE( fixture.has( "LocalShadowMap" ) );
    SW_EXPECT_TRUE( fixture._view._depthHistory._copy.isValid() ); // 장면 깊이가 생긴 프레임에 따라 생긴다
    SW_EXPECT_FALSE( fixture.select( sceneState ) );               // 같은 상태의 다음 프레임은 만들지 않는다

    sceneState._bDecals       = SW_TRUE;
    sceneState._bLocalShadows = SW_TRUE;
    SW_EXPECT_TRUE( fixture.select( sceneState ) );
    SW_EXPECT_TRUE( fixture.has( "DBufferA" ) && fixture.has( "DBufferB" ) && fixture.has( "DBufferC" ) );
    const TransientAttachmentPool::Attachment atlas = fixture._view._transientPool.find( hashed_string( "LocalShadowMap" ) );
    SW_EXPECT_EQUAL( atlas._width, fixture._settings._shadowMapResolution ); // 화면 크기가 아니다

    sceneState._bDecals       = SW_FALSE;
    sceneState._bLocalShadows = SW_FALSE;
    for ( uint32 frameIndex = 1; frameIndex < TransientAttachmentPool::kIdleFramesBeforeRelease; ++frameIndex )
    {
        (void)fixture.select( sceneState );
    }
    SW_EXPECT_TRUE( fixture.has( "DBufferA" ) );
    SW_EXPECT_TRUE( fixture.select( sceneState ) );
    SW_EXPECT_FALSE( fixture.has( "DBufferA" ) );
    SW_EXPECT_FALSE( fixture.has( "LocalShadowMap" ) );
    SW_EXPECT_TRUE( fixture.has( "GBufferAlbedo" ) );
}

/**
 * @brief [FrameViewResourcesTest] 아직 그리지 않은 뷰는 첨부를 부름마다 하나씩 미리 만들고, 다 만든 뒤의 첫 그리기는 새로 만들 첨부가 없다. 하늘 LUT 는 구웠다고 적지 않는다.
 * @details 변이: `makeAttachments` 가 상한을 보지 않으면 첫 부름이 첨부를 모두 만들어 한 부름에 하나라는 단언이, `prepareNextAttachment` 가 하늘 표를 지우지 않으면 첫 그리기의 LUT 수 단언이 진다.
 */
SW_TEST_CASE( FrameViewResourcesTest, UndrawnViewPreparesOneAttachmentPerCall )
{
    ViewSelectionFixture prepared;
    SW_REQUIRE_TRUE( prepared.load() );
    FrameViewResources::ViewPassSceneState sceneState{};
    sceneState._bSky           = SW_TRUE;
    sceneState._bSkyAtmosphere = SW_TRUE;

    const auto countAttachments = []( const ViewSelectionFixture& fixture )
    { return fixture._view._transientPool.getAll().size(); };
    size_t attachmentCount = 0;
    bool   bReady          = false;
    for ( uint32 callIndex = 0; callIndex < 256u && bReady == false; ++callIndex )
    {
        bReady = prepared._viewResources.prepareNextAttachment( prepared._view, float4x4::Identity, sceneState, prepared._aliasPlan );
        SW_EXPECT_EQUAL( countAttachments( prepared ), attachmentCount + ( bReady ? 0u : 1u ) );
        attachmentCount = countAttachments( prepared );
    }
    SW_EXPECT_TRUE( bReady );

    // 한 번에 만드는 뷰와 같은 첨부를 갖췄고, 첫 그리기가 더 만들지 않는다.
    ViewSelectionFixture direct;
    SW_REQUIRE_TRUE( direct.load() );
    const uint32 directBakeCount = direct.selectSkyLUTBakeCount( sceneState );
    SW_EXPECT_TRUE( directBakeCount > 0u );
    SW_EXPECT_EQUAL( attachmentCount, countAttachments( direct ) );
    SW_EXPECT_EQUAL( prepared.selectSkyLUTBakeCount( sceneState ), directBakeCount );
    SW_EXPECT_EQUAL( countAttachments( prepared ), attachmentCount );
}

/**
 * @brief [FrameViewResourcesTest] 새 렌더 텍스처 뷰(CCTV)는 첨부를 프레임마다 하나씩 만들며 첫 그리기를 미룬다. 화면 사각형 · 찍는 뷰 · 이미 그린 뷰는 미루지 않는다
 * @details 변이: `canWaitForAttachments` 가 출력 종류 · 찍는 번호 · 기록을 보지 않으면 뒤 셋이, `advanceFirstDraw` 가 늘 true 면 첫 부름의 단언이 진다.
 */
SW_TEST_CASE( FrameViewResourcesTest, NewRenderTextureViewWaitsForItsAttachments )
{
    ViewSelectionFixture fixture;
    SW_REQUIRE_TRUE( fixture.load() );
    const FrameViewResources::ViewPassSceneState sceneState{};
    FrameViewTarget&                             view = fixture._view;

    const auto advance = [&]
    { return fixture._viewResources.advanceFirstDraw( view, float4x4::Identity, sceneState, fixture._aliasPlan ); };
    view._output._type = RenderViewOutputType::ScreenRect;
    SW_EXPECT_TRUE( advance() );
    view._output._type  = RenderViewOutputType::RenderTexture;
    view._captureSerial = 1u;
    SW_EXPECT_TRUE( advance() );
    view._captureSerial = 0u;
    SW_EXPECT_TRUE( view._transientPool.isEmpty() ); // 미루지 않는 뷰의 첨부는 그리는 길이 만든다

    SW_EXPECT_FALSE( advance() );
    SW_EXPECT_EQUAL( view._transientPool.getAll().size(), size_t{ 1 } );
    bool bReady = false;
    for ( uint32 frameIndex = 0; frameIndex < 256u && bReady == false; ++frameIndex )
    {
        bReady = advance();
    }
    SW_EXPECT_TRUE( bReady );
    SW_EXPECT_FALSE( fixture.select( sceneState ) ); // 첫 그리기가 새로 만들 첨부가 없다

    view.beginViewHistory();
    SW_EXPECT_FALSE( view.canWaitForAttachments() );
}

/**
 * @brief [FrameViewResourcesTest] 블룸을 끈 뷰 · 후처리를 끈 뷰에는 피라미드 · 합성 패스와 그 타깃이 없다. 합성이 품질로 빠진 디퍼드도 피라미드를 만들지 않고, 톤맵 체인이 블룸을 읽는 포워드는 품질과 무관하게 만든다.
 * @details 변이: 표 XML 의 BloomDownsample · BloomUpsample 줄에서 `_viewCondition` 을 지우면 포워드 블룸 끔의 단언이, `CullWhenUnconsumed` 를 지우면 품질 0 디퍼드의 단언이 진다.
 */
SW_TEST_CASE( FrameViewResourcesTest, BloomOffViewBuildsNoBloomPasses )
{
    constexpr const utf8* kForwardPipeline = "engine/pipelines/forward/forward_pipeline.xml";

    struct Case
    {
        const utf8* _pName;
        const utf8* _pPipelinePath;
        uint8       _bBloom;
        uint8       _bPostProcess;
        int32       _postQuality;
        bool        _bBuilt;
    };
    constexpr Case kCase[] = {
        {      "deferred", kDeferredPipeline,  SW_TRUE,  SW_TRUE, 2,  true},
        {     "bloom off", kDeferredPipeline, SW_FALSE,  SW_TRUE, 2, false},
        {      "post off", kDeferredPipeline,  SW_TRUE, SW_FALSE, 2, false},
        {   "low quality", kDeferredPipeline,  SW_TRUE,  SW_TRUE, 0, false},
        {   "forward low",  kForwardPipeline,  SW_TRUE,  SW_TRUE, 0,  true},
        {"forward bloom off",  kForwardPipeline, SW_FALSE,  SW_TRUE, 2, false},
    };
    // 한 경우마다 함수 하나 — 픽스처 여섯을 한 스택 틀에 쌓지 않는다.
    const auto expectCase = []( const Case& input )
    {
        ViewSelectionFixture fixture;
        SW_REQUIRE_TRUE( fixture.load( input._pPipelinePath ) );
        fixture._view._settings._bBloom       = input._bBloom;
        fixture._view._settings._bPostProcess = input._bPostProcess;
        fixture._settings._postQuality        = input._postQuality;
        (void)fixture.select( FrameViewResources::ViewPassSceneState{} );
        for ( const utf8* pPassName : { "BloomDownsample", "BloomDown2", "BloomDown3", "BloomDown4", "BloomDown5", "BloomDown6",
                                        "BloomUp5", "BloomUp4", "BloomUp3", "BloomUp2", "BloomUp1" } )
        {
            SW_EXPECT_TRUE_MSG( input._bBuilt ? fixture.isRunning( pPassName ) : fixture.isDropped( pPassName ), input._pName );
        }
        SW_EXPECT_TRUE_MSG( fixture.has( "BloomBright" ) == input._bBuilt, input._pName );
        SW_EXPECT_TRUE_MSG( fixture.has( "BloomMip6" ) == input._bBuilt, input._pName );
        // 합성 패스는 디퍼드에만 있다(포워드는 톤맵 체인이 합성한다).
        SW_EXPECT_TRUE_MSG( fixture.isRunning( "PostBloom" ) == ( input._bBuilt && input._pPipelinePath == kDeferredPipeline ), input._pName );
    };
    for ( const Case& input : kCase )
    {
        expectCase( input );
    }
}

/**
 * @brief [FrameViewResourcesTest] 그림자 모멘트 맵은 지수 · 분산 필터일 때만 있고, 크기는 화면이 아니라 그림자 맵의 한 변이다
 * @details 변이: `isPassEnabledInView` 가 ShadowMoment 를 늘 켜면 기본 필터(PCF)에서도 RG32F 2048 정사각 둘이 생긴다.
 */
SW_TEST_CASE( FrameViewResourcesTest, ShadowMomentsExistOnlyForMomentFilters )
{
    ViewSelectionFixture fixture;
    SW_REQUIRE_TRUE( fixture.load() );
    const FrameViewResources::ViewPassSceneState sceneState{};
    SW_EXPECT_TRUE( fixture.select( sceneState ) );
    SW_EXPECT_FALSE( fixture.has( "ShadowMoment" ) );
    fixture._settings._shadowFilter = static_cast<int32>( ShadowFilterMode::Pcss );
    SW_EXPECT_FALSE( fixture.select( sceneState ) );

    fixture._settings._shadowFilter = static_cast<int32>( ShadowFilterMode::Variance );
    SW_EXPECT_TRUE( fixture.select( sceneState ) );
    SW_EXPECT_TRUE( fixture.has( "ShadowMap" ) && fixture.has( "ShadowMomentHorizontal" ) );
    const TransientAttachmentPool::Attachment moment = fixture._view._transientPool.find( hashed_string( "ShadowMoment" ) );
    SW_EXPECT_EQUAL( moment._width, fixture._settings._shadowMapResolution );
    SW_EXPECT_EQUAL( moment._height, fixture._settings._shadowMapResolution );
}

/**
 * @brief [FrameViewResourcesTest] 메시 외곽선은 장면을 그리는 뷰에서만 돈다 — 선만 보이는 와이어프레임과 표면 값 보기에서는 고르기가 빼고, 겹침 와이어프레임에서는 돈다
 * @details 판정은 종류의 줄(`_viewCondition="OutlineBatches"`)이고 일반 지오메트리 원형은 보기 모드를 다시 보지 않는다 — 고르기가 빼지 않으면 값 보기 위에 외곽선 껍질이 그려진다.
 *          변이: 표의 MeshOutline 줄에서 `_viewCondition` 을 빼면 둘째 · 셋째 기대가, `isPassEnabledInView` 의 OutlineBatches 가 겹침 모드를 빼면 넷째 기대가 진다.
 */
SW_TEST_CASE( FrameViewResourcesTest, MeshOutlineRunsOnlyInSceneEffectViews )
{
    ViewSelectionFixture fixture;
    SW_REQUIRE_TRUE( fixture.load() );
    const RenderGraphPassDesc* const pOutline = fixture._pipeline.findUniquePass( "MeshOutline" );
    SW_REQUIRE_NOT_NULL( pOutline );
    const size_t                           outlineIndex = static_cast<size_t>( pOutline - fixture._pipeline.getDesc()._listPass.data() );
    FrameViewResources::ViewPassSceneState sceneState{};
    sceneState._bOutlineBatches = SW_TRUE;
    (void)fixture.select( sceneState );
    SW_EXPECT_TRUE( fixture._view._listPassDisabled[outlineIndex] == SW_FALSE );
    fixture._view._settings._viewMode = RenderViewMode::Wireframe;
    (void)fixture.select( sceneState );
    SW_EXPECT_TRUE( fixture._view._listPassDisabled[outlineIndex] == SW_TRUE );
    fixture._view._settings._viewMode = RenderViewMode::Normals;
    (void)fixture.select( sceneState );
    SW_EXPECT_TRUE( fixture._view._listPassDisabled[outlineIndex] == SW_TRUE );
    fixture._view._settings._viewMode = RenderViewMode::ShadedWireframe;
    (void)fixture.select( sceneState );
    SW_EXPECT_TRUE( fixture._view._listPassDisabled[outlineIndex] == SW_FALSE );
}

/**
 * @brief [FrameViewResourcesTest] 그릴 것이 없는 덧그리기 패스는 뷰 계획에서 빠지고, 그릴 것이 생기면 돈다 — 하늘 · 안개 · 렌즈 플레어 · 강조 넷 · 정렬 반투명 · 메시 외곽선 · 뒤 단계 가림
 * @details 빈 패스도 표지 · 문맥 복사 · 바인딩 준비를 치른다(렌더 텍스처 뷰 하나에 29 패스 542 us, 2026-12-28). 첨부를 처음 쓰는 불투명 패스(G버퍼)는 그릴 것과 상관없이 돈다.
 *          변이: 표의 줄에서 `_viewCondition` 을 빼면 그 패스의 첫 기대가, 씬 상태 칸을 채우지 않으면(늘 SW_FALSE) 둘째 기대가 진다 — 그 기능이 조용히 안 그려지는 쪽이다.
 */
SW_TEST_CASE( FrameViewResourcesTest, EmptyOverdrawPassesLeaveTheViewPlan )
{
    static constexpr const utf8* kArrOverdrawPass[] = { "Sky", "Fog", "LensFlare", "Transparent", "MeshOutline",
                                                        "HighlightOutline", "HighlightOccludedMask", "HighlightOccluded", "HighlightSense", "LateOcclusion" };
    ViewSelectionFixture         fixture;
    SW_REQUIRE_TRUE( fixture.load() );
    FrameViewResources::ViewPassSceneState sceneState{};
    (void)fixture.select( sceneState );
    for ( const utf8* pPassName : kArrOverdrawPass )
    {
        SW_EXPECT_TRUE_MSG( fixture.isDropped( pPassName ), pPassName );
    }
    SW_EXPECT_TRUE( fixture.isRunning( "GBuffer" ) );
    // 반투명이 빠지면 반응 마스크도 없다 — TAA 가 지난 프레임의 마스크를 읽지 않는다.
    SW_EXPECT_TRUE( fixture._view._transientPool.isForwarded( hashed_string( "SceneReactive" ) ) );

    sceneState._bSky               = SW_TRUE;
    sceneState._bFog               = SW_TRUE;
    sceneState._bLensFlares        = SW_TRUE;
    sceneState._bTransparentQueue  = SW_TRUE;
    sceneState._bOutlineBatches    = SW_TRUE;
    sceneState._bMainView          = SW_TRUE;
    sceneState._highlightStyleMask = 0xFF;
    (void)fixture.select( sceneState );
    for ( const utf8* pPassName : kArrOverdrawPass )
    {
        SW_EXPECT_TRUE_MSG( fixture.isRunning( pPassName ), pPassName );
    }
    SW_EXPECT_FALSE( fixture._view._transientPool.isForwarded( hashed_string( "SceneReactive" ) ) );
}

/**
 * @brief [FrameViewResourcesTest] 빠지는 조건은 패스마다 제 칸만 본다 — 추가 뷰는 주 시점만 도는 둘을, 강조는 제 방식이 없는 패스를, 값 보기는 장면 효과를 빼고 반투명은 남긴다
 * @details 변이: 강조 판정이 방식 비트를 가리지 않으면 Sense 인스턴스만 있는 씬에서 외곽선 · 실루엣 패스가 함께 돌고, 안개 조건이 대기 모드를 보지 않으면 안개 없는 대기 씬의 공중 원근이 사라진다.
 */
SW_TEST_CASE( FrameViewResourcesTest, EmptyPassConditionsReadTheirOwnState )
{
    ViewSelectionFixture fixture;
    SW_REQUIRE_TRUE( fixture.load() );
    FrameViewResources::ViewPassSceneState sceneState{};
    sceneState._bSky               = SW_TRUE;
    sceneState._bLensFlares        = SW_TRUE;
    sceneState._bTransparentQueue  = SW_TRUE;
    sceneState._highlightStyleMask = static_cast<uint8>( EnumUtil::bit<uint32>( InstanceHighlightStyle::Sense ) );
    (void)fixture.select( sceneState ); // 추가 뷰(`_bMainView` 가 내려 있다)
    SW_EXPECT_TRUE( fixture.isDropped( "LateOcclusion" ) && fixture.isDropped( "LensFlare" ) );
    SW_EXPECT_TRUE( fixture.isRunning( "Sky" ) && fixture.isRunning( "Transparent" ) );
    SW_EXPECT_TRUE( fixture.isRunning( "HighlightSense" ) );
    SW_EXPECT_TRUE( fixture.isDropped( "HighlightOutline" ) && fixture.isDropped( "HighlightOccludedMask" ) && fixture.isDropped( "HighlightOccluded" ) );
    SW_EXPECT_TRUE( fixture.isDropped( "Fog" ) );

    // 안개가 없어도 대기 모드면 안개 패스가 공중 원근 LUT 를 덮는다.
    sceneState._bSkyAtmosphere = SW_TRUE;
    (void)fixture.select( sceneState );
    SW_EXPECT_TRUE( fixture.isRunning( "Fog" ) );

    // 값 보기는 장면 효과(하늘 · 안개 · 플레어 · 강조)를 그리지 않는다. 반투명과 주 시점의 뒤 단계 가림은 보기 모드와 무관하다.
    sceneState._bMainView             = SW_TRUE;
    fixture._view._settings._viewMode = RenderViewMode::Normals;
    (void)fixture.select( sceneState );
    SW_EXPECT_TRUE( fixture.isDropped( "Sky" ) && fixture.isDropped( "Fog" ) && fixture.isDropped( "LensFlare" ) && fixture.isDropped( "HighlightSense" ) );
    SW_EXPECT_TRUE( fixture.isRunning( "Transparent" ) && fixture.isRunning( "LateOcclusion" ) );
}

/**
 * @brief [FrameViewResourcesTest] 기록할 때에만 아는 빈 패스 둘 — 뒤 단계 자원을 등록하지 않은 뷰의 가림 패스와 주 출력에 마지막으로 그리지 않는 뷰의 Canvas 는 뷰 계획에서 빠진다
 * @details 변이: `applyRecordPassSelection` 이 인자를 보지 않으면 첫 기대(둘 다 남는다)나 뒤 기대가 진다.
 */
SW_TEST_CASE( FrameViewResourcesTest, RecordTimeSelectionDropsIdleLateOcclusionAndCanvas )
{
    ViewSelectionFixture fixture;
    SW_REQUIRE_TRUE( fixture.load() );
    FrameViewResources::ViewPassSceneState sceneState{};
    sceneState._bMainView = SW_TRUE;

    (void)fixture.select( sceneState );
    FrameViewResources::applyRecordPassSelection( fixture._view, fixture._pipeline, true, true );
    SW_EXPECT_TRUE( fixture.isRunning( "LateOcclusion" ) && fixture.isRunning( "Canvas" ) );

    FrameViewResources::applyRecordPassSelection( fixture._view, fixture._pipeline, false, true );
    SW_EXPECT_TRUE( fixture.isDropped( "LateOcclusion" ) && fixture.isRunning( "Canvas" ) );

    (void)fixture.select( sceneState ); // 다음 프레임의 고르기가 다시 켠다
    FrameViewResources::applyRecordPassSelection( fixture._view, fixture._pipeline, true, false );
    SW_EXPECT_TRUE( fixture.isRunning( "LateOcclusion" ) && fixture.isDropped( "Canvas" ) );
}

/**
 * @brief [FrameViewResourcesTest] 첨부의 첫 쓰기인 반투명 패스는 그릴 것이 없어도 남는다 — 멀티샘플 포워드의 반투명은 푼 장면 색과 프리패스 깊이 위에 그린다
 * @details 그 둘을 쓰는 앞 패스(리졸브 · 깊이 프리패스)는 뷰에 따라 빠진다. 반투명 원형이 원본을 잇고 깊이를 지우므로, 빼면 뒤 패스(안개 · 피사계 심도)가 지우지 않은 깊이를 읽는다.
 *          변이: `TransparentQueue` 판정에서 `_bDrawsOverEarlierPass` 를 빼면 진다. 디퍼드의 반투명은 G버퍼가 쓴 첨부 위라 빠진다(위 `EmptyOverdrawPassesLeaveTheViewPlan`).
 */
SW_TEST_CASE( FrameViewResourcesTest, EmptyTransparentKeepsItsFirstWrite )
{
    ViewSelectionFixture fixture;
    SW_REQUIRE_TRUE( fixture.load( "engine/pipelines/forward/forward_multisample_pipeline.xml" ) );
    (void)fixture.select( FrameViewResources::ViewPassSceneState{} );
    SW_EXPECT_TRUE( fixture.isRunning( "Transparent" ) );
    SW_EXPECT_TRUE( fixture.isDropped( "Sky" ) ); // 열기 전에 돌아가는 원형의 패스는 첫 쓰기와 상관없이 빠진다
}

/**
 * @brief [FrameViewCaptureTest] 그린 그림을 다음 갱신에 되읽어 번호와 함께 올린다. 읽는 동안과 올린 번호는 다시 그리지 않고, 스테이징이 찼으면 그림을 둔 채 다시 내고, 되읽기가 실패하면 다시 그린다
 * @details 변이: 실패에서 `setDrawnSerial( 0 )` 을 빼면 게임이 그 번호를 끝없이 기다린다.
 */
SW_TEST_CASE( FrameViewCaptureTest, DrawnImageIsReadBackAndPublishedOnce )
{
    ViewSelectionFixture fixture;
    SW_REQUIRE_TRUE( fixture.load() );
    SW_REQUIRE_TRUE( fixture.select( FrameViewResources::ViewPassSceneState{} ) );
    SW_EXPECT_LOG( "FrameViewCapture.ReadbackFailed" );
    test::FakeRHIDevice& device  = fixture._device;
    FrameViewCapture&    capture = fixture._viewResources.getViewCapture();
    device._textureInfo._format  = RHIFormat::R16G16B16A16_FLOAT;
    device._transferState        = AsyncLoadState::Pending;

    SW_EXPECT_TRUE( capture.update( fixture._view, 1u ) );
    SW_EXPECT_EQUAL( device._textureReadbackCount, 0u ); // 그린 것이 없다
    capture.markDrawn( 1u );
    device._textureReadbackResult = RHISubmitResult::Busy;
    SW_EXPECT_FALSE( capture.update( fixture._view, 1u ) );
    device._textureReadbackResult = RHISubmitResult::Accepted;
    SW_EXPECT_FALSE( capture.update( fixture._view, 1u ) );
    SW_EXPECT_EQUAL( device._textureReadbackCount, 2u );
    SW_EXPECT_FALSE( capture.update( fixture._view, 1u ) ); // 읽는 중이다
    SW_EXPECT_EQUAL( device._textureReadbackCount, 2u );

    FrameViewCaptureResult result;
    SW_EXPECT_FALSE( capture.getMailbox()->take( 1u, result ) );
    device._transferState = AsyncLoadState::Ready;
    SW_EXPECT_FALSE( capture.update( fixture._view, 1u ) ); // 올린 번호는 다시 그리지 않는다
    SW_REQUIRE_TRUE( capture.getMailbox()->take( 1u, result ) );
    SW_EXPECT_EQUAL( result._width, 64u );
    SW_EXPECT_EQUAL( result._height, 64u );
    SW_EXPECT_TRUE( result._rowBytes >= 64u * 8u );

    SW_EXPECT_TRUE( capture.update( fixture._view, 2u ) );
    capture.markDrawn( 2u );
    SW_EXPECT_EQUAL( capture.getMailbox()->getDrawnSerial(), uint64{ 2 } );
    SW_EXPECT_FALSE( capture.update( fixture._view, 2u ) );
    device._transferState = AsyncLoadState::Failed;
    SW_EXPECT_TRUE( capture.update( fixture._view, 2u ) );
    SW_EXPECT_EQUAL( capture.getMailbox()->getDrawnSerial(), uint64{ 0 } );
}

/**
 * @brief [FrameViewCaptureTest] 되읽기가 이어서 실패하면 오류를 한 번 남기고 그만 그린다. 첨부를 놓으면 다시 본다
 * @details 변이: 실패 수를 세지 않으면 고장 난 장치에서 같은 면을 끝없이 다시 그린다 — 반복 뒤의 단언이 진다.
 */
SW_TEST_CASE( FrameViewCaptureTest, RepeatedReadbackFailureStopsUntilRelease )
{
    ViewSelectionFixture fixture;
    SW_REQUIRE_TRUE( fixture.load() );
    SW_REQUIRE_TRUE( fixture.select( FrameViewResources::ViewPassSceneState{} ) );
    SW_EXPECT_LOG( "FrameViewCapture.ReadbackFailed" );
    test::FakeRHIDevice& device   = fixture._device;
    FrameViewCapture&    capture  = fixture._viewResources.getViewCapture();
    device._textureInfo._format   = RHIFormat::R16G16B16A16_FLOAT;
    device._textureReadbackResult = RHISubmitResult::Accepted;
    device._transferState         = AsyncLoadState::Failed;
    uint32 drawCount{ 0 };
    for ( uint32 frameIndex = 0; frameIndex < 100; ++frameIndex )
    {
        if ( capture.update( fixture._view, 1u ) == false )
            continue;
        capture.markDrawn( 1u );
        ++drawCount;
    }
    SW_EXPECT_TRUE( 1u < drawCount && drawCount < 10u );
    capture.release();
    SW_EXPECT_TRUE( capture.update( fixture._view, 1u ) );
}

/**
 * @brief [FrameViewCaptureTest] 덜 그려져 버린 그림은 되읽지 않고 같은 번호를 다시 그린다. 이미 되읽는 중인 그림은 버리지 않는다
 * @details 변이: 버리기가 그린 번호를 지우지 않으면 물체가 빠진 면이 반사에 들어간다 — 되읽기 수 단언이 진다.
 */
SW_TEST_CASE( FrameViewCaptureTest, DiscardedImageIsDrawnAgain )
{
    ViewSelectionFixture fixture;
    SW_REQUIRE_TRUE( fixture.load() );
    SW_REQUIRE_TRUE( fixture.select( FrameViewResources::ViewPassSceneState{} ) );
    test::FakeRHIDevice& device   = fixture._device;
    FrameViewCapture&    capture  = fixture._viewResources.getViewCapture();
    device._textureInfo._format   = RHIFormat::R16G16B16A16_FLOAT;
    device._textureReadbackResult = RHISubmitResult::Accepted;
    device._transferState         = AsyncLoadState::Pending;
    capture.markDrawn( 1u );
    capture.discardDrawn();
    SW_EXPECT_EQUAL( capture.getMailbox()->getDrawnSerial(), uint64{ 0 } );
    SW_EXPECT_TRUE( capture.update( fixture._view, 1u ) );
    SW_EXPECT_EQUAL( device._textureReadbackCount, 0u );

    capture.markDrawn( 1u );
    SW_EXPECT_FALSE( capture.update( fixture._view, 1u ) );
    capture.discardDrawn();
    SW_EXPECT_EQUAL( capture.getMailbox()->getDrawnSerial(), uint64{ 1 } );
    SW_EXPECT_EQUAL( device._textureReadbackCount, 1u );
}

/** @brief [FrameViewCaptureTest] 되읽을 수 없는 원본이면 오류를 한 번 남기고 그만 그린다. 첨부를 놓으면(파이프라인 교체) 다시 본다 */
SW_TEST_CASE( FrameViewCaptureTest, UnreadableSourceStopsUntilRelease )
{
    ViewSelectionFixture fixture;
    SW_REQUIRE_TRUE( fixture.load() );
    SW_REQUIRE_TRUE( fixture.select( FrameViewResources::ViewPassSceneState{} ) );
    SW_EXPECT_LOG( "FrameViewCapture.SourceUnreadable" );
    fixture._device._textureInfo._format = RHIFormat::R16G16B16A16_FLOAT;
    FrameViewCapture& capture            = fixture._viewResources.getViewCapture();
    capture.markDrawn( 1u ); // 가짜 디바이스는 되읽기를 거절한다
    SW_EXPECT_FALSE( capture.update( fixture._view, 1u ) );
    SW_EXPECT_FALSE( capture.update( fixture._view, 1u ) );
    SW_EXPECT_EQUAL( fixture._device._textureReadbackCount, 1u );
    capture.release();
    SW_EXPECT_TRUE( capture.update( fixture._view, 1u ) );
}

/** @brief [FrameViewResourcesTest] 후처리 머티리얼이 없는 뷰는 톤맵 뒤 자리를 기록하지 않아 그 출력 이름이 톤맵 출력이다 — Tonemap 이 주 출력에 바로 그리는 전제(`FrameGraphExecutor::canDrawTonemapToOutput`). */
SW_TEST_CASE( FrameViewResourcesTest, PresentReadsTonemapOutputWithoutPostMaterials )
{
    ViewSelectionFixture fixture;
    SW_REQUIRE_TRUE( fixture.load() );
    SW_EXPECT_TRUE( fixture.select( FrameViewResources::ViewPassSceneState{} ) );
    SW_EXPECT_TRUE( fixture._view._transientPool.resolveName( hashed_string( "PostMaterialLDRColor" ) ) == hashed_string( "TonemapColor" ) );
}

/**
 * @brief [FrameViewResourcesTest] HZB 를 못 만든 깊이 크기로는 다시 만들지 않는다. 다른 첨부(DBuffer)가 새로 생긴 프레임에도 같은 할당 실패를 되풀이하지 않는다
 * @details 변이: 실패한 크기를 기억하지 않으면 데칼을 켠 프레임에 HZB 만들기를 한 번 더 시도해 거절 수가 2 가 된다.
 */
SW_TEST_CASE( FrameViewResourcesTest, FailedHZBIsNotRetriedAtTheSameSize )
{
    ViewSelectionFixture fixture;
    SW_REQUIRE_TRUE( fixture.load() );
    SW_EXPECT_LOG( "RHIStructuredBuffer.FailedCreateStructuredBuffer" );
    SW_EXPECT_LOG( "FrameViewResources.FailedCreateHZB" );
    fixture._device._failStructuredElementCount = HZBLayout::make( 64, 64 )._texelCount;
    FrameViewResources::ViewPassSceneState sceneState{};
    SW_EXPECT_TRUE( fixture.select( sceneState ) );
    SW_EXPECT_EQUAL( 1u, fixture._device._failedStructuredCreateCount );
    SW_EXPECT_FALSE( fixture._view._depthHistory._hzb.isValid() );

    sceneState._bDecals = SW_TRUE;
    SW_EXPECT_TRUE( fixture.select( sceneState ) ); // DBuffer 가 새로 생겨 크기를 따르는 자원을 다시 본다
    SW_EXPECT_EQUAL( 1u, fixture._device._failedStructuredCreateCount );
}

/**
 * @brief [FrameViewResourcesTest] 대기 LUT 는 읽는 값이 바뀐 것만 굽는다 — 같은 값의 다음 프레임은 0 개, 해만 바뀌면 전달률 · 다중 산란을 빼고, 대기 값이 바뀌면 모두 굽는다. 건너뛴 LUT 의 첨부는 남는다.
 * @details 변이: 비교 키를 빼면 둘째 프레임도 모두 굽고, 해 방향을 전달률 키에 넣으면 해만 바뀐 프레임이 넷을 굽는다.
 */
SW_TEST_CASE( FrameViewResourcesTest, SkyLUTsBakeOnlyWhenInputsChange )
{
    ViewSelectionFixture fixture;
    SW_REQUIRE_TRUE( fixture.load() );
    FrameViewResources::ViewPassSceneState sceneState{};
    sceneState._bSky                           = SW_TRUE; // 읽는 하늘 패스가 돌아야 LUT 가 구워진다
    sceneState._bSkyAtmosphere                 = SW_TRUE;
    sceneState._skyLUTInputs._arrAtmosphere[0] = float4{ 0.0058f, 0.0135f, 0.0331f, 1.0f };
    sceneState._skyLUTInputs._toLight          = float4{ 0.0f, -1.0f, 0.0f, 0.0f };
    const uint32 firstBaked                    = fixture.selectSkyLUTBakeCount( sceneState );
    SW_REQUIRE_TRUE( firstBaked >= 3u ); // 전달률 · 다중 산란 · 하늘 보기(공중 원근은 읽는 안개가 돌 때)
    SW_EXPECT_EQUAL( fixture.selectSkyLUTBakeCount( sceneState ), 0u );
    SW_EXPECT_TRUE( fixture.has( "SkyTransmittanceLUT" ) && fixture.has( "SkyViewLUT" ) );

    sceneState._skyLUTInputs._toLight = float4{ 0.6f, -0.8f, 0.0f, 0.0f };
    SW_EXPECT_EQUAL( fixture.selectSkyLUTBakeCount( sceneState ), firstBaked - 2u );
    sceneState._skyLUTInputs._arrAtmosphere[2] = float4{ 6360.0f, 100.0f, 0.2f, 0.01f };
    SW_EXPECT_EQUAL( fixture.selectSkyLUTBakeCount( sceneState ), firstBaked );

    sceneState._bSkyAtmosphere = SW_FALSE; // 빠진 프레임 뒤에는 첨부가 놓였을 수 있어 다시 굽는다
    SW_EXPECT_EQUAL( fixture.selectSkyLUTBakeCount( sceneState ), 0u );
    sceneState._bSkyAtmosphere = SW_TRUE;
    SW_EXPECT_EQUAL( fixture.selectSkyLUTBakeCount( sceneState ), firstBaked );
}

/**
 * @brief [FrameViewResourcesTest] 첨부 텍스처를 나눠 쓰는 추가 뷰들도 대기 LUT 를 뷰마다 한 번만 굽는다 — LUT 는 자기 텍스처라 다른 뷰가 덮지 않고, 다시 읽지 않는 첨부(G버퍼)는 그대로 나눈다
 * @details 변이: `makeAttachments` 가 캐시하는 패스의 출력도 나누게 하면 두 뷰의 LUT 텍스처가 같아져 진다. 나눠 쓰는 풀이면 늘 굽게 하면 둘째 프레임의 굽는 수가 0 이 아니어서 진다.
 */
SW_TEST_CASE( FrameViewResourcesTest, SharedPoolViewsKeepTheirSkyLUTs )
{
    SharedTransientTexturePool sharedPool;
    ViewSelectionFixture       fixture;
    SW_REQUIRE_TRUE( fixture.load() );
    FrameViewTarget otherView;
    otherView._transientPool.setSize( 64, 64, 64, 64 );
    otherView._shadowMapResolution       = fixture._view._shadowMapResolution;
    otherView._skyCloudResolutionDivisor = fixture._view._skyCloudResolutionDivisor;
    fixture._view._transientPool.setSharedPool( &sharedPool );
    otherView._transientPool.setSharedPool( &sharedPool );

    FrameViewResources::ViewPassSceneState sceneState{};
    sceneState._bSky                           = SW_TRUE;
    sceneState._bSkyAtmosphere                 = SW_TRUE;
    sceneState._skyLUTInputs._arrAtmosphere[0] = float4{ 0.0058f, 0.0135f, 0.0331f, 1.0f };
    sceneState._skyLUTInputs._toLight          = float4{ 0.0f, -1.0f, 0.0f, 0.0f };
    const float4x4 otherViewProj               = float4x4::makeRotationY( 1.0f );
    const auto     selectOther                 = [&]
    { return fixture._viewResources.applyViewPassSelection( otherView, otherViewProj, sceneState, fixture._aliasPlan, {} )._skyLUTBakedCount; };

    SW_EXPECT_TRUE( fixture.selectSkyLUTBakeCount( sceneState ) >= 3u );
    SW_EXPECT_TRUE( selectOther() >= 3u );
    SW_EXPECT_EQUAL( fixture.selectSkyLUTBakeCount( sceneState ), 0u ); // 사이에 다른 뷰가 구웠어도 이 뷰의 것은 남아 있다
    SW_EXPECT_EQUAL( selectOther(), 0u );

    const auto isSameTexture = [&]( const utf8* pName )
    {
        const hashed_string name{ pName };
        return fixture._view._transientPool.find( name )._texture == otherView._transientPool.find( name )._texture;
    };
    SW_EXPECT_FALSE( isSameTexture( "SkyTransmittanceLUT" ) );
    SW_EXPECT_FALSE( isSameTexture( "SkyViewLUT" ) );
    SW_EXPECT_TRUE( isSameTexture( "GBufferAlbedo" ) );
    fixture._viewResources.releaseViewTransients( otherView );
}

/**
 * @brief [FrameViewResourcesTest] 먼 구름 맵은 구름 값이 바뀐 프레임만 굽는다 — 시선이 바뀌어도 다시 굽지 않고, 끄면 맵이 빠지고 다시 켜면 굽는다
 * @details 변이: 맵을 뷰-투영까지 읽는 차례(`AtmosphereLightView`) 뒤에 두면 카메라를 돌린 프레임이 다시 굽는다.
 */
SW_TEST_CASE( FrameViewResourcesTest, CloudFarMapBakesOnlyWhenCloudInputsChange )
{
    ViewSelectionFixture fixture;
    SW_REQUIRE_TRUE( fixture.load() );
    fixture._settings._bCloudFarBake = SW_TRUE;
    FrameViewResources::ViewPassSceneState sceneState{};
    sceneState._bSky                  = SW_TRUE; // 구름을 얹는 하늘 패스가 돌아야 볼륨 구름과 그 먼 구름 맵이 읽힌다
    sceneState._bVolumetricClouds     = SW_TRUE;
    sceneState._cloudFarInputs._shape = float4{ 0.5f, 2.0f, 0.4f, 0.9f };
    SW_EXPECT_EQUAL( fixture.selectCloudFarBakeCount( sceneState, float4x4::Identity ), 1u );
    SW_EXPECT_EQUAL( fixture.selectCloudFarBakeCount( sceneState, float4x4::Identity ), 0u );
    SW_EXPECT_EQUAL( fixture.selectCloudFarBakeCount( sceneState, float4x4::makeRotationY( 1.0f ) ), 0u );
    SW_EXPECT_TRUE( fixture.has( "CloudFarMap" ) );

    SW_EXPECT_EQUAL( fixture._view._skyCache._cloudFarDrawSlice, CloudFarInputs::kColumnSliceCount ); // 맵이 없던 프레임은 통째로

    // 값이 바뀌면 열 묶음을 한 프레임에 하나씩, 한 바퀴만 굽는다
    sceneState._cloudFarInputs._shape._x = 0.7f;
    for ( uint32 slice = 0; slice < CloudFarInputs::kColumnSliceCount; ++slice )
    {
        SW_EXPECT_EQUAL( fixture.selectCloudFarBakeCount( sceneState, float4x4::Identity ), 1u );
        SW_EXPECT_EQUAL( fixture._view._skyCache._cloudFarDrawSlice, slice );
    }
    SW_EXPECT_EQUAL( fixture.selectCloudFarBakeCount( sceneState, float4x4::Identity ), 0u );

    fixture._settings._bCloudFarBake = SW_FALSE;
    SW_EXPECT_EQUAL( fixture.selectCloudFarBakeCount( sceneState, float4x4::Identity ), 0u );
    fixture._settings._bCloudFarBake = SW_TRUE;
    SW_EXPECT_EQUAL( fixture.selectCloudFarBakeCount( sceneState, float4x4::Identity ), 1u ); // 빠진 프레임 뒤에는 첨부가 놓였을 수 있다
}

/** @brief [FrameViewResourcesTest] 먼 구름 맵의 키는 기록 비율을 읽지 않고, 바람은 맵 텍셀 폭을 넘게 흘러야 바뀐다. */
SW_TEST_CASE( FrameViewResourcesTest, CloudFarKeyQuantizesWindAndIgnoresHistoryWeight )
{
    FrameSkyState sky{};
    sky._cloudShape  = float4{ 0.5f, 2.0f, 0.4f, 0.9f };
    sky._cloudWind   = float4{ 1.0f, 0.0f, 0.01f, 0.15f }; // 10 m/s
    sky._cloudVolume = float4{ 1.5f, 18.0f, 0.9f, 48.0f };
    const float4         lightColor{ 1.0f, 1.0f, 1.0f, 0.0f };
    const float4         light{ 0.0f, -1.0f, 0.0f, 3.0f };
    const CloudFarInputs first = CloudFarInputs::make( sky, lightColor, light, Duration{}, 1024u );
    sky._cloudVolume._z        = 0.1f;
    const CloudFarInputs soon  = CloudFarInputs::make( sky, lightColor, light, Duration::fromSeconds( 1 ), 1024u ); // 10 m — 텍셀 폭(약 37 m) 안
    SW_EXPECT_EQUAL( Memory::compare( &first, &soon, sizeof( CloudFarInputs ) ), 0 );
    const CloudFarInputs later = CloudFarInputs::make( sky, lightColor, light, Duration::fromSeconds( 10 ), 1024u ); // 100 m
    SW_EXPECT_TRUE( Memory::compare( &first, &later, sizeof( CloudFarInputs ) ) != 0 );
}

/** @brief [FrameViewResourcesTest] 모듈 확장 패스가 선언한 첨부도 같은 규칙이다 — 쓰는 첨부는 만들고, 읽는 첨부의 쓰는 패스(읽는 쪽이 없어 빠지던 장면 깊이 사본)는 돈다. */
SW_TEST_CASE( FrameViewResourcesTest, ExtensionDeclarationsKeepAttachments )
{
    ViewSelectionFixture fixture;
    SW_REQUIRE_TRUE( fixture.load() );
    const FrameViewResources::ViewPassSceneState sceneState{};
    SW_EXPECT_TRUE( fixture.select( sceneState ) );
    SW_EXPECT_FALSE( fixture.has( "SceneDepthCopy" ) );

    ExtensionPassParams readerParams{};
    readerParams._listRead.push_back( ExtensionPassParams::Read{ hashed_string( "SceneDepthCopy" ), EngineTextureRole::SceneDepthCopy } );
    readerParams._listWrite.push_back( hashed_string( "DBufferA" ) );
    const ExtensionPassAttachmentIndex readerIndex = ExtensionPassAttachmentIndex::make( readerParams, fixture._pipeline.getDesc() );
    ExtensionFramePass                 reader{};
    reader._pParams          = &readerParams;
    reader._pAttachmentIndex = &readerIndex;
    const vector<ExtensionFramePass> listExtensionPass{ reader };
    SW_EXPECT_TRUE( fixture.select( sceneState, listExtensionPass ) );
    SW_EXPECT_TRUE( fixture.has( "SceneDepthCopy" ) );
    SW_EXPECT_TRUE( fixture.has( "DBufferA" ) );
    SW_EXPECT_FALSE( fixture.has( "DBufferB" ) );
}

SW_TEST_FILE_END()
