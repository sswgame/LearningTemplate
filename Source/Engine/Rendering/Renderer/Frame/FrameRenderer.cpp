#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/Frustum.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/String/StringBuilder.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/2D/Render2DSettings.h"
#include "Engine/Rendering/Graphics/Diagnostics/RenderTargetRegistrySubsystem.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandContext.h"
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/Rendering/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHIUploadPhase.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Rendering/Graphics/Texture/Texture2D.h"
#include "Engine/Rendering/Graphics/Texture/TextureCache.h"
#include "Engine/Rendering/Graphics/Texture/TextureLayerBakeRequest.h"
#include "Engine/Rendering/Graphics/View/FrameSkipSubsystem.h"
#include "Engine/Rendering/Renderer/Diagnostics/RenderDebugRegistrySubsystem.h"
#include "Engine/Rendering/Renderer/Extension/RenderExtensionRegistrySubsystem.h"
#include "Engine/Rendering/Renderer/Frame/AttachmentNames.h"
#include "Engine/Rendering/Renderer/Frame/FrameRendererUtil.h"
#include "Engine/Rendering/Renderer/Frame/Packet/RenderFramePacket.h"
#include "Engine/Rendering/Renderer/Frame/Timeline/GPUTimestampSlotLayout.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewTarget.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderConvergenceSample.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderViewCollector.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassInputSignature.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"
#include "Engine/Rendering/Renderer/Scene/GPUTransparentSorter.h"
#include "Engine/Rendering/Renderer/VFX/VFXGPUSimulation.h"
#include "Engine/Rendering/Visual/Component/DirectionalLightComponent.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/System/Config/Pack/PackEngineSettings.h"
#include "Engine/World/Environment/Fog/FogSettings.h"
#include "Engine/World/Environment/Sky/SkyGradient.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Scene/Scene.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    FrameRenderer::FrameRenderer()
        : _pDevice{ nullptr }
        , _state{}
        , _pipelineResource{}
        , _psoManager{ _pDevice, _pipelineResource, _state._gpuScene, _state._settings }
        , _autoExposure{ _pDevice, _pipelineResource, _psoManager }
        , _upscale{ _pDevice, _pipelineResource, _state._settings, _psoManager }
        , _fog{}
        , _postProcessMaterials{ _pDevice, _pipelineResource, _psoManager }
        , _extensionHost{ _pDevice, _pipelineResource, _psoManager }
        , _viewResources{ _pDevice, _pipelineResource, _state._settings, _autoExposure, _upscale }
        , _pipeline{}
        , _listPassPSOChange{}
        , _pReadyPassPSOs{ nullptr }
        , _lastPendingPSOBatchCount{ 0 }
        , _lastBuildingPSOBatchCount{ 0 }
        , _lastFailedBatchCount{ 0 }
        , _bOffscreenRenderer{ SW_FALSE }
        , _pCapture{ IFrameCapture::create( _pDevice, _state.getMainView()._transientPool, _pipelineResource ) }
        , _displayEncode{ _pDevice, _psoManager }
        , _passExecutor{ _pDevice, _pipelineResource, _state, _psoManager, _autoExposure, _upscale, _fog, _extensionHost, _pCapture.get(), _displayEncode }
        , _host{}
        , _statusMessage{}
        , _publishedDisplaySceneTarget{ 0 }
        , _status{ FrameRendererStatus::Uninitialized }
        , _bCallbacksBound{ SW_FALSE }
        , _bPassResourcesReady{ SW_FALSE }
        , _viewMode{ RenderViewMode::Lit }
        , _sceneViewMode{ RenderViewMode::Lit }
        , _supportedViewModeMask{ ~0u }
        , _watchValues{}
    {
    }

    FrameRenderer::~FrameRenderer()
    {
        shutdown();
    }

    RenderPipelineRequest RenderPipelineRequest::load( string_view path )
    {
        // 공유 캐시가 경로마다 한 벌을 나눈다 — 받은 판을 그대로 쥔다(다시 읽힌 판은 `FrameRendererSubsystem` 이 다시 골라 넘긴다). 읽지 못하면 빈 판이고 이유는 로그에 있다.
        RenderPipelineRequest request{};
        request._path  = string( path );
        request._asset = SharedAssetCache<RenderPipelineAsset>::load( path ).snapshot();
        return request;
    }

    RenderPipelineRequest RenderPipelineRequest::choose( const Choice& choice )
    {
        if ( choice._commandLinePath.empty() == false )
            return load( choice._commandLinePath );

        const bool          bDeferred = choice._bDeferred && choice._deferredPath.empty() == false;
        vector<string_view> listPath  = bDeferred ? vector<string_view>{ choice._deferredPath } : vector<string_view>{};
        if ( bDeferred == false )
        {
            // 기본 파일을 먼저 본다. 계열 안에 있는지는 엔진 설정 읽기가 이미 봤다(`RenderSettings::validate`).
            if ( choice._defaultPath.empty() == false )
                listPath.push_back( choice._defaultPath );
            for ( const string_view path : choice._listFamilyPath )
            {
                if ( path != choice._defaultPath )
                    listPath.push_back( path );
            }
        }
        for ( const string_view path : listPath )
        {
            RenderPipelineRequest request = load( path );
            if ( request._asset == nullptr )
                return request; // 계열 파일을 읽지 못한 것은 그 오류다 — 다음 변형으로 넘어가면 기본 파일의 고장을 가린다
            bool bSupportsAll = true;
            for ( const RenderPipelineFeature feature : choice._listRequiredFeature )
            {
                bSupportsAll = bSupportsAll && request._asset->supportsFeature( feature );
            }
            if ( bSupportsAll )
                return request;
        }

        StringBuilder<constant::buffer::kMax512> familyBuilder;
        for ( const string_view path : listPath )
        {
            familyBuilder.appendFormat( familyBuilder.view().empty() ? "%#" : ", %#", path );
        }
        StringBuilder<constant::buffer::kMax256> featureBuilder;
        for ( const RenderPipelineFeature feature : choice._listRequiredFeature )
        {
            featureBuilder.appendFormat( featureBuilder.view().empty() ? "%#" : ", %#", EnumNameCache::getEnumName( feature ) );
        }
        SW_LOG_ERROR_ID( "FrameRenderer.NoPipelineSupportsFeatures", "No render pipeline in the family [%#] provides the features the game requires [%#] - add a variant to _listRenderPipeline or drop the requirement",
                         familyBuilder.view(), featureBuilder.view() );
        RenderPipelineRequest failed{};
        failed._path = listPath.empty() ? string{} : string( listPath.front() );
        return failed;
    }

    bool FrameRenderer::initialize( IRHIDevice* pDevice, TaskSubsystem* pTaskManager, const RenderFrameSettings& settings, const RenderPipelineRequest& pipeline,
                                    const OcclusionCullingSettings& occlusionConfig )
    {
        _pDevice = pDevice;
        // 받은 판은 실패해도 든다 — 화면 밖 렌더러 표가 서지 못한 렌더러를 이 판으로 찾아 다시 짓지 않는다(`OffscreenSceneRenderers::getOrCreate`).
        _pipeline = pipeline;
        // 첫 패킷 전에 파이프라인을 묶는 일(트랜지언트 나눔 · 비동기 큐 계획)이 읽을 설정 — 게임 스레드가 뜬 사본이다(화면 밖 렌더러는 주 렌더러의 사본).
        _state._settings        = settings;
        _state._occlusionConfig = occlusionConfig;
        if ( pDevice == nullptr )
        {
            _status        = FrameRendererStatus::Failed;
            _statusMessage = "null IRHIDevice";
            SW_LOG_ERROR_ID( "FrameRenderer.Initialize", "initialize: %#", _statusMessage );
            return false;
        }

        if ( pTaskManager != nullptr )
            linkSubsystemSlots( pTaskManager );
        else if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() )
            linkSubsystemSlots( &engine::EngineScopeUtil::getSubsystem<TaskSubsystem>() );
        // 패스별 GPU 시간을 보고할 프로파일러다 — 호스트가 건 렌더러 하나만 계측한다(타임스탬프 슬롯 · `GPU.<패스>` 구간이 하나다).
        _state._gpuPassTimeline.linkProfiler( _host._pProfiler );

        if ( FramePassRecorder::isMeshMorphDiagValid( _state._settings._meshMorphDebugMode ) == false )
        {
            _status        = FrameRendererStatus::Failed;
            _statusMessage = "the frame settings have no valid mesh morph diagnostic mode";
            SW_LOG_ERROR_ID( "FrameRenderer.Initialize", "initialize: %#", _statusMessage );
            return false;
        }

        // 컬링이 없는 백엔드(DX11 — 간접 인자를 구조 버퍼로 쓸 수 없다)는 인스턴스마다의 절두체 · 가림 판정 없이 CPU 개수로 그린다. 같은 장면의 GPU 시간이 다른 백엔드와 갈리는 까닭을 기동 로그에 남긴다.
        if ( _bOffscreenRenderer == SW_FALSE && pDevice->getCapabilities()._bGPUCulling == SW_FALSE )
            SW_LOG_INFO_ID( "FrameRenderer.NoGPUCulling", "This graphics backend (%#) has no GPU culling - instances are drawn with CPU counts, without frustum or occlusion culling", pDevice->getBackendType() );

        // 2D 정렬 레이어 표는 엔진 필수 데이터다. 서브시스템 Render2DSettings 가 기동 때 읽고(못 읽으면 기동이 멈춘다) 렌더러 서브시스템이 그 뒤에 선다 -
        // 주 렌더러와 미리보기 렌더러는 서비스 표의 같은 표를 읽는다. 주 출력의 보기 모드(`-gv_viewMode`)는 게임 스레드의 `FrameRendererSubsystem` 이 정한다.
        return selectPipeline( pipeline );
    }

    bool FrameRenderer::selectPipeline( const RenderPipelineRequest& pipeline )
    {
        if ( _status == FrameRendererStatus::Ready && pipeline.isSameAs( _pipeline ) )
            return true; // 고른 판이 같다(디퍼드를 켰지만 명령줄 파이프라인이 이긴다 등). 같은 경로를 다시 읽은 판은 다시 짓는다

        if ( rebuildPipeline( pipeline ) == false )
        {
            _status = FrameRendererStatus::Failed;
            SW_LOG_ERROR_ID( "FrameRenderer.NotReady", "Not ready — %#", _statusMessage );
            return false;
        }

        _status = FrameRendererStatus::Ready;
        _statusMessage.clear();
        SW_LOG_INFO_ID( "FrameRenderer.ReadyPipeline", "Ready with pipeline '%#'", _pipeline._path );
        return true;
    }

    void FrameRenderer::linkSubsystemSlots( TaskSubsystem* pTaskManager )
    {
        _state._pTaskManager = pTaskManager;
    }

    void FrameRenderer::shutdown()
    {
        const bool bAlreadyShutDown = _status == FrameRendererStatus::Uninitialized && _pDevice == nullptr && _pipeline._path.empty();
        if ( bAlreadyShutDown )
            return;

        // 갈아 끼우려던 것은 버린다. 맨 앞의 앞단은 워커가 디바이스 · 레이아웃 캐시를 읽으며 짓는 중일 수 있어 기다린다.
        if ( _listPassPSOChange.empty() == false && _listPassPSOChange.front()._pBatch != nullptr )
            _psoManager.waitPassPSOs( *_listPassPSOChange.front()._pBatch );
        _listPassPSOChange.clear();

        // 스냅샷이 가진 머티리얼과 인스턴스의 소유권을 디바이스가 살아 있을 때 해제한다. 스냅샷은 소유권을 함께
        // 싣고 있으므로(GPUScene.h) 여기서 비우지 않으면 렌더러가 소멸할 때까지 그것들이 살아 있어, 디바이스가 먼저
        // 사라진 뒤 소멸자가 사라진 디바이스에 GPU 자원을 반환하려 한다(해제 후 사용).
        _state._graph.releaseDeviceResources();
        _state._frameGraph.releaseDeviceResources();
        if ( _pDevice != nullptr )
            _state._gpuScene.releaseGPU( _pDevice );
        _state._gpuScene.clear();

        // 추가 뷰는 통째로 해제한다(빌린 렌더 텍스처, 컬링 상수 버퍼, 리스트). 주 시점의 리스트도 이 디바이스의 것이다.
        releaseExtraViews();
        _state.getMainView()._commandList.reset();
        releaseTransientResources();
        releasePassResources();
        _psoManager.release(); // 빌더 스레드가 디바이스를 쓴다 — 놓기 전에 합류한다
        _state._graph.clear();
        _state._frameGraph.clear();
        // 패스 실행의 그래프 실행 상태(이름별 리소스 상태)와 프레임 리스트도 이 디바이스의 것이다.
        _passExecutor.clearDevice();
        _pDevice = nullptr;
        // 다음 디바이스(백엔드 교체)는 새 GPU 컨텍스트를 연다. 같은 주소에 새 디바이스가 생겨도 옛 시계 기준을 쓰지 않도록 버린다.
        _state._gpuPassTimeline.clearDevice();
        _state._gpuFrameClock.clearDevice();
        _state._pTaskManager = nullptr;
        _status              = FrameRendererStatus::Uninitialized;
        _statusMessage.clear();
        _bCallbacksBound = SW_FALSE;
        _pipeline        = RenderPipelineRequest{};
        SW_LOG_INFO_ID( "FrameRenderer.ShutDown", "Shut down." );
    }

    bool FrameRenderer::rebuildPipeline( const RenderPipelineRequest& pipeline )
    {
        _pipeline        = pipeline;
        _bCallbacksBound = SW_FALSE;
        _state._graph.clear();
        _state._frameGraph.clear();
        // 새 파이프라인의 첨부 이름은 옛 계획과 짝이 맞지 않는다 — 비우고 세대를 올려 뷰 풀이 다시 만든다(묶을 때 새 계획이 선다).
        _state._transientAliasPlan = RenderGraphAliasPlan{};
        ++_state._transientAliasGeneration;
        releaseTransientResources();

        if ( _pipeline._asset == nullptr )
        {
            StringBuilder<constant::buffer::kMax256> message;
            message.appendFormat( "failed to load pipeline XML: %#", _pipeline._path );
            _statusMessage = message.view();
            return false;
        }
        // 협력 객체들이 참조로 읽는 자기 사본이다 — 읽은 파이프라인은 화면 밖 렌더러와 함께 쓴다.
        _pipelineResource.replaceDesc( _pipeline._asset->getDesc() );
        static_assert( static_cast<uint32>( RenderViewMode::Count ) <= static_cast<uint32>( std::numeric_limits<uint32>::digits ), "the supported view mode mask is one uint32" );
        uint32 supportedViewModeMask = 0u;
        for ( uint32 modeIndex = 0; modeIndex < kEnumCount<RenderViewMode>; ++modeIndex )
        {
            if ( _pipelineResource.supportsViewMode( static_cast<RenderViewMode>( modeIndex ) ) )
                supportedViewModeMask |= 1u << modeIndex;
        }
        _supportedViewModeMask.store( supportedViewModeMask, std::memory_order_relaxed );

        // 장치에 없는 능력을 밝힌 파이프라인은 고르지 않는다. 패스 하나를 빼고 그리면 그 효과가 이 백엔드에서만 사라진다(로드가 밝힌 능력과 패스의 요구가 같은지 봤다).
        if ( _pDevice != nullptr )
        {
            const RHICapabilities      deviceCaps  = _pDevice->getCapabilities();
            const RenderPassCapability unsupported = _pipelineResource.findUnsupportedCapabilities( deviceCaps );
            if ( unsupported != RenderPassCapability::None )
            {
                StringBuilder<constant::buffer::kMax512> message;
                message.appendFormat( "pipeline '%#' needs device capabilities this %# device lacks (RenderPassCapability bits %#: 2 GeometryStage, 4 TessellationStages) - pick another pipeline on this backend", _pipeline._path,
                                      _pDevice->getBackendType(), static_cast<uint32>( unsupported ) );
                _statusMessage = message.view();
                SW_LOG_ERROR_ID( "FrameRenderer.PipelineNeedsCapability", "%#", _statusMessage );
                return false;
            }
        }

        const vector<RenderGraphPassDesc>& listPass = _pipelineResource.getDesc()._listPass;
        if ( listPass.empty() )
        {
            StringBuilder<constant::buffer::kMax256> message;
            message.appendFormat( "no graph passes in pipeline: %#", _pipeline._path );
            _statusMessage = message.view();
            SW_LOG_ERROR_ID( "FrameRenderer.PipelineLoadFailed", "%#", _statusMessage );
            return false;
        }

#if SW_PROFILE_COMPILED
        // 타임스탬프 슬롯은 앞쪽 패스에만 있다. 넘는 패스는 GPU 시간(과 GPU.Frame 의 끝)이 빠지므로 로드할 때 알린다.
        const uint32 untimedPassCount = GPUTimestampSlotLayout::countUntimedPass( listPass.size() );
        if ( untimedPassCount > 0 )
        {
            SW_LOG_WARNING_ID( "FrameRenderer.PipelinePassesGPUTimestamps", "Pipeline '%#' has %# passes; GPU timestamps cover the first %#, so %# pass(es) from '%#' on are not timed "
                                                                            "(constant::render::kMaxGPUTimestampSlot)",
                               _pipelineResource.getDesc()._name, listPass.size(), GPUTimestampSlotLayout::kTimedPassCapacity, untimedPassCount,
                               listPass[GPUTimestampSlotLayout::kTimedPassCapacity]._name );
        }
#endif

        // 백버퍼 클리어 색은 파이프라인 칸 하나다 — 첨부 이름으로 찾으면 그 이름이 없는 파이프라인(디퍼드)은 앞 파이프라인의 색을 그대로 들었다.
        _state._clearColor = _pipelineResource.getDesc()._backBufferClearColor;

        // 파이프라인 패스 설정(셰이더, 진입점, 블렌드, 퍼뮤테이션)으로 PSO 를 다시 만든다.
        releasePassResources();
        createPassResources();
        // 그래프를 묶어 앨리어싱 계획을 먼저 짓는다 — 풀은 그 세대로 맞춘다.
        _bCallbacksBound = _passExecutor.registerPassCallbacks() ? SW_TRUE : SW_FALSE;
        updateOutputSize( 0, 0 );
        if ( _pDevice != nullptr )
        {
            // 셋업도 그래프 앞이다. 후처리 머티리얼의 원소 버퍼를 여기서 올린다.
            const RHIUploadPhase phase{ *_pDevice, RHIUploadPhaseKey{} };
            ensureTransientResources( phase );
        }

        SW_LOG_INFO_ID( "FrameRenderer.BuiltGraphPassesCallbacks", "Built graph '%#' (%# passes, callbacks bound once)",
                        _pipelineResource.getDesc()._name, listPass.size() );
        return true;
    }

    bool FrameRenderer::executePacket( IRHIDevice* pDevice, RenderFramePacket& packet )
    {
        const bool bNotExecutable = isReady() == false || pDevice == nullptr || packet._bValid == SW_FALSE;
        if ( bNotExecutable )
            return false;
        // 이 프레임의 렌더 설정 사본 — 아래의 셋업 · 기록(기록 워커 포함)은 모두 이 값을 본다(게임 스레드가 변수를 바꿔도 이 프레임은 그대로다).
        _state._settings = packet._settings;
        // 자동 렌더 배율이 GPU 프레임 시간을 원하는지 — 시계는 다음 `readBack` 에서 계측 스위치를 맞춘다.
        _state._gpuFrameClock.setWanted( packet._bWantsGPUFrameTime != SW_FALSE );

        // 주 시점이 없는 패킷은 그리지 않는다 — 기본 카메라로 대신 그리면 카메라가 없다는 결함이 화면으로 가려진다. 활성 씬이 없는 프레임은
        // 그릴 3D 내용도 없어 조용히 넘기고, 3D 내용을 실은 채 시점이 빠진 패킷(만든 쪽의 결함)만 한 번 알린다. 씬에 카메라가 없는 것은 게임 스레드가 알린다.
        if ( packet._bHasViewProj == SW_FALSE )
        {
            const bool bCarries3DContent = packet._gpuScene.getInstances().empty() == false || packet._listView.empty() == false;
            if ( bCarries3DContent )
                SW_LOG_ERROR_ONCE_ID( "FrameRenderer.RenderPacketCarriesScene", "Render packet carries scene content but no main view (RenderFramePacket::setMainView) - the frame is not drawn" );
            // 상태(텍스처 업로드 · GPU 장면)는 받고 다음에 그리는 프레임이 시간 누적을 버리게 한다 — 카메라가 없던 사이를 건너 지난 그림 · 지난 깊이를 잇지 않는다.
            executePacketWithoutDrawing( pDevice, packet );
            return false;
        }

        // 셰이더 메시지 · NaN 감시 요구(진단 정책)는 실행 중에 바뀐다(시나리오 <Launch> · 콘솔). 링 · 카운터와 그 PSO 는 함께 서야 하므로 PSO 의 앞단이 선 뒤 한 번에 갈아 끼운다.
        updatePassEnvironment();

        // 그리는 프레임마다 렌더러 시계를 한 번 민다. 결정적 실행은 고정 프레임 시간으로 나아간다(LOD 전환 · 인스턴스 회전 · 모프가 같은 값을 본다).
        _state._frameClock.advance( DeterministicRunUtil::getRunPolicy().getFixedFrameDelta().toSecondsFloat32() );
        _state._temporalJitter.advanceFrame();
        _pDevice = pDevice;
        // 지난 프레임까지 빌더가 끝낸 PSO 를 합친다. 합치면 셰이더 핫 리로드가 맡아 둔 옛 PSO 를 놓으므로, 이 프레임이 PSO 핸들을 받기(쿠키 · 확장 · 후처리)보다 먼저다.
        _psoManager.pollMaterialPSOBuilds();
        _state._outputRenderTarget             = packet._outputRenderTarget;
        _state._extractedAttachment            = _host._pRenderTargets != nullptr ? _host._pRenderTargets->beginFrame() : packet._extractedAttachment; // 주 렌더러는 렌더 타깃 창이 보는 첨부, 화면 밖 렌더러는 찍는 첨부
        _state.getMainView()._settings         = packet._mainView;
        _state.getMainView()._bRenderThisFrame = SW_TRUE; // 주 시점은 늘 그린다 — 뷰를 도는 코드가 추가 뷰와 같은 판정을 본다
        // _state._gpuScene 은 FrameRenderer 가 프레임 사이에 계속 소유한다(GPU 버퍼, 핸들, 머티리얼 데이터 버퍼를 보존한다).
        // 패킷에서는 CPU 스냅샷(인스턴스와 배치 목록)만 옮겨 온다. 주의: 통째로 move 하면 직전 프레임에 업로드한
        // GPU 버퍼와 디스크립터를 releaseGPU() 없이 잃어버려 매 프레임 새로 만드는 누수가 된다.
        {
            SW_PROFILE_SCOPE( "RT.Packet.applySnapshot" );
            _state._gpuScene.applyCPUSnapshot( packet._gpuScene );
        }
        // 캔버스(화면 2D)도 패킷으로만 온다(렌더 스레드는 위젯을 볼 수 없다). 맞바꾸기라 지난 프레임의 저장소가 패킷으로 돌아간다.
        setCanvasFrame( packet._canvas );

        // 주 광원은 씬이 아니라 패킷으로 온다. 렌더 스레드는 씬을 볼 수 없다.
        if ( packet._bHasLight != SW_FALSE )
        {
            _state._frameLight._dirIntensity = packet._lightDirIntensity;
            _state._frameLight._colorAmbient = packet._lightColorAmbient;
        }
        else
        {
            _state._frameLight = FrameRenderState::LightState{};
        }
        // 하늘도 패킷으로만 온다.
        applyFrameSky( packet._bHasSky != SW_FALSE, packet._sky, packet._skyLight );
        _fog.applyFrameFog( packet._bHasFog != SW_FALSE, packet._fog );
        // 표면 변형 층도 패킷으로만 온다(텍스처 핸들 + 창). 맞바꾸기라 지난 프레임의 핸들이 패킷으로 돌아가 다음 리셋이 놓는다.
        std::swap( _state._surfaceDeform, packet._surfaceDeform );
        _state._previousEnvironmentTime = MaterialGlobals::selectPreviousEnvironmentTime( _state._materialGlobals, packet._materialGlobals );
        _state._materialGlobals         = packet._materialGlobals;
        // 그림자 배치도 패킷으로만 온다. 맞바꾸기라 지난 프레임의 저장소가 패킷으로 돌아간다.
        std::swap( _state._frameShadow, packet._shadow );
        applyFrameShadow();
        prepareVirtualShadow( packet ); // 페이지 원소를 타일 원소 뒤에 붙이므로 라이트 버퍼를 채우기 앞이다
        // 씬의 모든 라이트다. 방향광과 점광이 한 버퍼에 섞여 올라가고 포워드와 디퍼드가 같이 읽는다. 점광 · 스폿 그림자 타일은 그 뒤에 붙는다.
        // 비어 있으면 셰이더는 앰비언트만 더한다 — 라이트 컴포넌트가 없는 씬은 어둡다(키 라이트로 대신 비추지 않는다).
        {
            SW_PROFILE_SCOPE( "RT.Packet.lights" );
            _state._cookieAtlas.ensurePSO( _psoManager, packet._listLightCookie.empty() == false );
            _state._cookieAtlas.assignCells( pDevice, packet._listLightCookie, packet._listLight );
            std::swap( _state._listFrameRealtimeProbe, packet._listRealtimeProbe ); // 맞바꾸기 — 복사는 프레임마다 프로브 요청의 shared_ptr 참조 수를 올리고 내린다
            std::swap( _state._listFrameLensFlare, packet._listLensFlare );
            std::swap( _state._listFrameDecal, packet._listDecal ); // 맞바꾸기 — 지난 프레임의 저장소가 패킷으로 돌아간다
            std::swap( _state._listFrameLocalFogVolume, packet._listLocalFogVolume );
            std::swap( _state._listFrameSmokeHole, packet._listSmokeHole );
            std::swap( _state._listFrameStrandHair, packet._listStrandHair );
            std::swap( _state._listFrameWaterWake, packet._listWaterWake );
            _state._lightBuffer.populate( packet._listLight, _state._frameShadow._listTileElement, packet._listMaskVolume, packet._pLightProbe, _state._listFrameRealtimeProbe.empty() == false );
        }
        // 물 잔물결 층의 이번 걸음(창 · 원천)은 엔진 상수 시드(`updateEngineConstants`)보다 먼저 정한다 — 물 셰이더가 이번 프레임의 창을 읽는다.
        {
            const float4& environment      = _state._materialGlobals._arrValue[MaterialGlobal::Environment];
            const bool    bRippleSupported = _state._settings._bWaterRipple != SW_FALSE && pDevice->getCapabilities()._bCompute != SW_FALSE;
            _state._waterRipple.beginFrame( _state._listFrameWaterWake, packet._environmentIdentity, float3{ environment._x, environment._y, environment._z }, environment._w, bRippleSupported );
        }

        {
            SW_PROFILE_SCOPE( "RT.Packet.passResources" );
            updateOutputPSOs();
            updateOutputSize( packet._viewportWidth, packet._viewportHeight );
        }
        // 모듈 구간 — 확장 훅부터 기록 · 제출까지 모듈 코드가 도는 동안 레지스트리의 렌더 잠금을 쥔다(등록 해제의 flush 가 이 잠금을 기다린다).
        // 미리보기 씬 렌더러는 모듈 확장을 받지 않는다(확장은 주 렌더러의 파이프라인에 붙는다). 구간이 끝나면 모듈이 넣은 콜백을 모두 놓는다(소멸 코드가 모듈 안에 있다).
        // 확장이 읽고 쓰는 첨부도 패스 고르기가 보므로(`applyViewPassSelection`) 고르기보다 먼저 모은다.
        RenderExtensionRegistrySubsystem* const pExtensionRegistry = _host._pExtensions;
        if ( pExtensionRegistry == nullptr )
            return drawPacket( pDevice, packet );
        RenderExtensionRegistrySubsystem::ScopedExtensionRender moduleScope( *pExtensionRegistry );
        // 선언이 그래프에 묶인 것과 다르면 `drawPacket` 이 모듈 노드를 새로 넣어 다시 묶는다.
        if ( _extensionHost.collectFrame( *pExtensionRegistry, _state._outputWidth, _state._outputHeight ) )
            _bCallbacksBound = SW_FALSE;
        const bool bDrew = drawPacket( pDevice, packet );
        _extensionHost.releaseFrame();
        return bDrew;
    }

    bool FrameRenderer::drawPacket( IRHIDevice* pDevice, RenderFramePacket& packet )
    {
        // 패스 고르기가 보는 것을 먼저 갖춘다 — 묶은 그래프의 앨리어싱 계획(확장 선언이 바뀌면 첨부의 수명이 바뀐다) → 풀 크기 → 씬 상태 → 고르기(주 시점 · 추가 뷰).
        if ( _bCallbacksBound == SW_FALSE )
            _bCallbacksBound = _passExecutor.registerPassCallbacks() ? SW_TRUE : SW_FALSE;
#if !defined( SW_SHIPPING )
        RenderDebugRegistrySubsystem* const pRenderDebug = _state._pRenderDebug;
#endif
        {
            // 그래프 앞의 준비 단계다. 업로드 토큰은 이 구간에서만 살고 그래프 기록(`submitFrame`) 전에 닫힌다.
            const RHIUploadPhase phase{ *pDevice, RHIUploadPhaseKey{} };
            {
                SW_PROFILE_SCOPE( "RT.Packet.transientResources" );
                ensureTransientResources( phase );
                resetEngineCbRing();
            }
            prepareRainOcclusion( packet );
            FrameViewResources::ViewPassSceneState sceneState{};
            {
                SW_PROFILE_SCOPE( "RT.Packet.sceneState" );
                sceneState = prepareViewPassSceneState( phase, packet );
                // 시드는 씬 경로와 같은 updateEngineConstants 로 채운다. 따로 채우면 라이트, 블룸, 아웃라인 색 상수가
                // 빠지기 쉽다. 뷰-투영은 패킷의 주 시점이다(역행렬과 절두체도 함께 갱신된다).
                updateEngineConstants( phase, _state._frameContext, packet._viewProj, sceneState );
                _state.getMainView()._cullInput._position = packet._cameraPosition;
            }
            {
                SW_PROFILE_SCOPE( "RT.Packet.extraViews" );
                // 추가 뷰의 풀, 텍스처, 컬링 슬롯을 업로드 전에 맞춘다(기록 중에는 만들 수 없다).
                prepareExtraViews( phase, packet._listView, sceneState );
                // 모듈 임시 텍스처도 이번 프레임에 그리는 뷰마다 기록 전에 만든다.
                for ( const unique_ptr<FrameViewTarget>& pView : _state._listView )
                {
                    if ( pView->_bRenderThisFrame == SW_TRUE )
                        _extensionHost.allocateTextures( *pView );
                }
            }
            // 값 업로드와 바인딩은 드로우 직전에 ShaderParameterBinder 가 한다. 여기서는 시드만 채운다.
            _passExecutor.resetViewRecordState();

#if !defined( SW_SHIPPING )
            // 렌더링 런타임 디버그: 프레임 디버거 · 통계는 주 시점 씬 드로우를 센다(`FrameRecorder::drawBatchGroup` 의 허용), 그래프 사본은 요청한 프레임에 컴파일 결과를 옮긴다.
            if ( pRenderDebug != nullptr )
            {
                pRenderDebug->beginFrame( _state._graph.getExecutionOrder() );
                if ( pRenderDebug->getGraphCaptureRequest().take() )
                    pRenderDebug->publishGraphs( { RenderGraphSnapshot::capture( _state._graph, "view" ), RenderGraphSnapshot::capture( _state._frameGraph, "frame" ) } );
            }
#endif
            SW_PROFILE_SCOPE( "RT.Packet.frameUploads" );
            prepareFrameUploads( phase );
        }
        const bool bDrew = submitFrame( pDevice, "executePacket" );
#if !defined( SW_SHIPPING )
        if ( pRenderDebug != nullptr )
            pRenderDebug->endFrame();
#endif
        // 건너뛴 프레임 뒤의 따라잡기 — GPU 입자가 다 따라잡았으면 이 패킷이 실은 건너뛴 번호까지 끝났다고 적는다(캡처 준비가 본다).
        if ( _host._pSimulationOnly != nullptr )
            _host._pSimulationOnly->reportDrawnFrame( packet._simulationOnlySerial, _state._particleRenderer.getGPUSimulation().getPendingStepCount() );
        return bDrew;
    }

    void FrameRenderer::acceptCanvasAtlasUploads( RenderFramePacketDeltas& inoutDeltas )
    {
        _state._canvasRenderer.acceptAtlasUploads( inoutDeltas._listAtlasUpload, inoutDeltas._pAtlasSource );
    }

    void FrameRenderer::executePacketWithoutDrawing( IRHIDevice* pDevice, RenderFramePacket& packet )
    {
        // 그리지 않고 진행하는 프레임(`FrameSkipSubsystem`) — 다음 패킷이 이어 쓸 상태만 받는다. 기록 · 제출하지 않는다.
        // 받는 것: GPU 장면의 CPU 사본과 고친 구간 업로드(빠뜨리면 다음에 그릴 때 인스턴스가 옛 값이다).
        // 받지 않는 것: 라이트 · 그림자 · 안개 · 캔버스 · 데칼 · 추가 뷰 · 입자 — 다음 패킷이 통째로 다시 싣는 값이다. GPU 입자는 누적 단계 요청이라 다음에 그릴 때 따라잡는다.
        const bool bNoDevice = isReady() == false || pDevice == nullptr;
        if ( bNoDevice || packet._bValid == SW_FALSE )
            return;
        SW_PROFILE_SCOPE( "RT.SimulationOnly" );
        _state._settings = packet._settings;
        _pDevice         = pDevice;
        _state._gpuScene.applyCPUSnapshot( packet._gpuScene );
        {
            const RHIUploadPhase phase{ *pDevice, RHIUploadPhaseKey{} };
            uploadGPUScene( phase );
        }
        // 시간 누적(TAA · 모션 블러 · 노출 적응 · 가림)과 깊이 히스토리는 그리지 않은 프레임을 건너 이을 수 없다 — 다음에 그리는 프레임이 버린다.
        for ( unique_ptr<FrameViewTarget>& pView : _state._listView )
        {
            pView->markFrameSkipped();
            pView->_bLastFrameDepthValid = SW_FALSE;
        }
    }

    void FrameRenderer::uploadGPUScene( const RHIUploadPhase& phase )
    {
        // 컬링 컴퓨트가 개수를 만들지 업로드 전에 알려야 한다. 간접 인자의 초기값이 달라지기 때문이다.
        // 실제로 그렇게 되었는지는 upload 뒤에 isIndirectCountGPUFilled() 가 알려 준다.
        _state._gpuScene.setIndirectCountsFilledByGPU( _passExecutor.getFramePassRecorder().usesGPUGeneratedCommands() );
        // 모프 풀 오프셋은 배치 테이블에 실려 업로드 시점에 완성되어 있어야 한다.
        _passExecutor.getFramePassRecorder().prepareMeshMorphPool( phase );
        _state._gpuScene.setVertexPoolEnabled( _state._settings._bVertexPool != SW_FALSE );
        _state._gpuScene.setMeshletCulling( _state._settings._bMeshletCulling != SW_FALSE );
        _state._gpuScene.upload( phase, engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render._meshPoolMaxVertices );
    }

    void FrameRenderer::updateTextureUploads( IRHIDevice* pDevice, uint32 viewHeightPixels )
    {
        // 게임 스레드가 맡긴 텍스처 구간(지형 스플랫 칠하기)을 기록 전에 올린다. 전송은 이번 프레임이 기록한 것보다 먼저 실행되므로(전송 계약 3) 아무것도 기록하기 전에 한 번 부른다.
        // 렌더러마다 부르면 미리보기가 주 화면을 기록한 뒤에 전송을 내고(주 화면이 전이를 기록한 텍스처의 앞 상태가 어긋나고 백엔드마다 보는 내용이 다르다), 프레임당 상한 · 프레임 수를 여러 번 센다.
        // 그리지 않는 프레임도 같은 길이다 — 결정적 실행은 상한 없이 끝내므로 그리는 프레임이 따라잡을 몫이 남지 않는다.
        if ( engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false )
            return;
        // 결정적 실행(`DeterministicRunPolicy::shouldFinishAssetJobsEachFrame`)은 업로드 끝남을 이 자리에서 기다린다. 프레임당 개수 상한은 `FrameCountLimit` 이 스스로 푼다.
        // 새 머티리얼의 초기화는 여기서 하지 않는다 — 머티리얼은 게임 스레드 객체다(`EngineRenderer::submitFrame`). 상수 버퍼는 `GPUScene::upload` 의 프록시가 만든다.
        SW_PROFILE_SCOPE( "RT.TextureRegionUpdates" );
        TextureCache& textures = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<TextureCache>();
        {
            SW_PROFILE_SCOPE( "RT.Texture.regionFlush" );
            textures.getLayerBakes().selectReady( textures ); // 이번 프레임에 끝나는 로드보다 앞 — 그 텍스처는 다음 프레임부터 셰이더에 보인다
            (void)textures.flushRegionUpdates( pDevice );
        }
        // 워커가 읽어 둔 비동기 텍스처를 올린다 — 디바이스를 쓰는 스레드는 여기다(DX11 즉시 컨텍스트 · GL). 프레임당 상한이 있다.
        // 결정적 실행이면 상한 없이 모두 올리고 업로드 끝남까지 이 자리에서 기다린다.
        // 프레임당 상한 · 스트리밍 풀 예산은 `EngineConfig::_render`(Config/Engine/EngineConfig.json)가 정본이다.
        const TextureStreamingSettings& streamingConfig = engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render._textureStreaming;
        {
            SW_PROFILE_SCOPE( "RT.Texture.completeLoads" );
            if ( DeterministicRunUtil::getRunPolicy().shouldFinishAssetJobsEachFrame() )
                (void)textures.flushPendingLoads( pDevice );
            else
                (void)textures.completePendingLoads( pDevice, FrameCountLimit::fromCount( streamingConfig._uploadsPerFrame ) );
        }
        // 아래쪽 밉만 올린 텍스처의 위쪽 밉을 프레임 예산 안에서 업로드한다(밉 스트리밍). 옛 자원은 게임 스레드가 해제한다(`Engine`).
        // 결정적 실행도 풀 예산은 지킨다(예산은 장면 내용으로만 정해져 결정적이다) — 풀리는 것은 프레임당 제출 수뿐이다.
        const TextureCache::StreamingBudget streamingBudget{ static_cast<uint64>( streamingConfig._poolMegabytes ) * constant::memory::kBytesPerMegabyte,
                                                             static_cast<uint64>( streamingConfig._maxMegabytesInFlight ) * constant::memory::kBytesPerMegabyte, viewHeightPixels, streamingConfig };
        SW_PROFILE_SCOPE( "RT.Texture.streaming" ); // 안쪽 `RT.TextureStreaming` 과의 차이가 올리는 중인 밉의 끝남 확인이다
        (void)textures.updateStreaming( pDevice, streamingBudget, FrameCountLimit::fromCount( streamingConfig._upgradesPerFrame ) );
    }

    void FrameRenderer::prepareFrameDecals( const RHIUploadPhase& phase, const RenderFramePacket& packet )
    {
        _state._listFrameDecalDraw.clear();
        if ( _state._listFrameDecal.empty() )
            return;
        if ( _pipelineResource.hasPass( "Decal" ) == false )
        {
            SW_LOG_WARNING_ONCE_ID( "FrameRenderer.DecalsWithoutDecalPass", "The scene has %# decals but pipeline '%#' has no Decal pass - DBuffer decals need a depth prepass (deferred or forward prepass pipeline) and are not drawn",
                                    static_cast<uint32>( _state._listFrameDecal.size() ), _pipeline._path );
            return;
        }
        if ( _pDevice == nullptr )
            return;
        _state._listDecalUploadScratch.clear();
        // 이번 프레임에 그리는 뷰(주 시점 · 그리는 추가 뷰)의 절두체. 컬링을 멈춘 진단 실행(`_bFreezeCulling`)은 거르지 않는다 — 멈춘 절두체로 패스를 고르는 쪽과 목록이 어긋나지 않게.
        vector<Frustum>& listViewFrustum = _state._listDecalViewScratch;
        const bool       bCullToViews    = _state._settings._bFreezeCulling == SW_FALSE;
        if ( bCullToViews )
            RenderViewRequest::collectDrawnFrustums( packet._viewProj, packet._listView, listViewFrustum );
        for ( const DecalDrawData& decal : _state._listFrameDecal )
        {
            // 텍스처를 적었는데 아직 읽는 중이면 이 프레임은 그 데칼을 빼고 그린다(흰색 · 평평한 노멀로 대신 그리지 않는다).
            const Texture2D* pAlbedo        = decal._albedoTexture.isSet() ? _state._pathTextures.requestReady( decal._albedoTexture, "decal albedo" ) : nullptr;
            const Texture2D* pNormal        = decal._normalTexture.isSet() ? _state._pathTextures.requestReady( decal._normalTexture, "decal normal" ) : nullptr;
            const bool       bAlbedoPending = decal._albedoTexture.isSet() && pAlbedo == nullptr;
            const bool       bNormalPending = decal._normalTexture.isSet() && pNormal == nullptr;
            if ( bAlbedoPending || bNormalPending )
                continue;
            FrameRenderState::FrameDecalDraw draw;
            draw._element._world = decal._world;
            if ( bCullToViews && draw._element.overlapsAny( listViewFrustum ) == false )
                continue; // 어느 뷰에도 닿지 않는다 — 덮을 픽셀이 없다(텍스처는 위에서 청해 쥐고 있다)
            draw._element._worldToLocal = decal._worldToLocal;
            draw._element._color        = decal._color;
            draw._element._surface      = decal._surface;
            draw._element._channels     = decal._channels;
            draw._renderLayerMask       = decal._renderLayerMask;
            if ( pAlbedo != nullptr )
            {
                draw._arrTextureSRV[0]       = pAlbedo->getSRV();
                draw._element._albedoTexture = Texture2D::getMaterialTextureIndex( *_pDevice, pAlbedo->getSRV(), 0, pAlbedo );
            }
            if ( pNormal != nullptr )
            {
                draw._arrTextureSRV[1]       = pNormal->getSRV();
                draw._element._normalTexture = Texture2D::getMaterialTextureIndex( *_pDevice, pNormal->getSRV(), 1, pNormal );
            }
            _state._listFrameDecalDraw.push_back( draw );
            _state._listDecalUploadScratch.push_back( draw._element );
        }
        // 데칼 원소는 객체 빈도 데이터라 패스 상수(그리기마다 슬롯)가 아니라 구조 버퍼 하나로 프레임에 한 번 올린다 — Decal 패스는 인스턴스 그리기로 읽는다(유니티 URP 데칼 인스턴싱과 같은 꼴).
        const uint32 decalCount = static_cast<uint32>( _state._listFrameDecalDraw.size() );
        if ( decalCount == 0 )
            return;
        if ( _state._decalBuffer.ensureCapacity( _pDevice, static_cast<uint32>( sizeof( FrameRenderState::GPUDecal ) ), decalCount, kRHIStructuredReadUsage, true, false, nullptr ) == false )
        {
            // ensureCapacity 가 크기와 usage 를 오류로 남겼다 — 원소 없이 그리지 않는다(Decal 패스가 버퍼가 없으면 데칼을 건너뛴다).
            _state._listFrameDecalDraw.clear();
            return;
        }
        // 못 올렸으면 이번 프레임은 데칼 없이 그린다(낡은 원소를 그리지 않는다). 다음 프레임이 다시 낸다.
        if ( _state._decalBuffer.upload( phase, _state._listDecalUploadScratch.data(), decalCount * static_cast<uint32>( sizeof( FrameRenderState::GPUDecal ) ) ) != RHISubmitResult::Accepted )
            _state._listFrameDecalDraw.clear();
    }

    void FrameRenderer::uploadLocalFogVolumes( const RHIUploadPhase& phase, const float4x4& mainViewProj, bool bVolumetricFog )
    {
        // 상자 꼭짓점 여덟을 주 시점에 투영한 화면 사각형으로 거른다 — froxel 은 자기 칸이 사각형 밖이면 상자를 보지 않는다(라이트 그리드 대신 쓰는 간단한 화면 거르기).
        _state._listLocalFogVolumeUploadScratch.clear();
        _fog.setLocalVolumeCount( 0 );
        _fog.setSmokeHoleCount( 0 );
        if ( bVolumetricFog == false || _pDevice == nullptr )
            return;
        const uint32 maxCount = engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render._volumetricFog._maxLocalVolumeCount;
        for ( const LocalFogVolumeDrawData& volume : _state._listFrameLocalFogVolume )
        {
            if ( volume._density <= 0.0f )
                continue;
            float2 rectMin{ 1.0f, 1.0f };
            float2 rectMax{ 0.0f, 0.0f };
            bool   bBehind = false;
            for ( uint32 corner = 0; corner < 8u; ++corner )
            {
                const float4 local{ ( corner & 1u ) != 0 ? 0.5f : -0.5f, ( corner & 2u ) != 0 ? 0.5f : -0.5f, ( corner & 4u ) != 0 ? 0.5f : -0.5f, 1.0f };
                const float4 clip = float4::transform( float4::transform( local, volume._world ), mainViewProj );
                if ( clip._w <= MathUtil::kEpsilon )
                {
                    bBehind = true; // 카메라 면을 넘은 상자 — 화면 전체로 둔다
                    break;
                }
                const float2 uv{ clip._x / clip._w * 0.5f + 0.5f, clip._y / clip._w * -0.5f + 0.5f };
                rectMin = float2{ MathUtil::min( rectMin._x, uv._x ), MathUtil::min( rectMin._y, uv._y ) };
                rectMax = float2{ MathUtil::max( rectMax._x, uv._x ), MathUtil::max( rectMax._y, uv._y ) };
            }
            if ( bBehind )
            {
                rectMin = float2{ 0.0f, 0.0f };
                rectMax = float2{ 1.0f, 1.0f };
            }
            const bool bOffScreen = rectMax._x < 0.0f || rectMax._y < 0.0f || rectMin._x > 1.0f || rectMin._y > 1.0f;
            if ( bOffScreen )
                continue; // 화면 밖
            if ( _state._listLocalFogVolumeUploadScratch.size() >= maxCount )
            {
                SW_LOG_WARNING_ONCE_ID( "FrameRenderer.LocalFogVolumeLimit", "More than %# local fog volumes are on screen - the rest are not drawn (EngineConfig _render._volumetricFog._maxLocalVolumeCount)", maxCount );
                break;
            }
            FrameRenderState::GPULocalFogVolume& element = _state._listLocalFogVolumeUploadScratch.emplace_back();
            element._worldToLocal                        = volume._worldToLocal;
            element._colorDensity                        = float4{ volume._color._x, volume._color._y, volume._color._z, volume._density };
            element._heightParams                        = float4{ volume._heightFalloff, volume._height, volume._bSmoke == SW_TRUE ? 1.0f : 0.0f, 0.0f };
            element._screenRect                          = float4{ rectMin._x, rectMin._y, rectMax._x, rectMax._y };
        }
        // 연막 구멍은 볼륨 원소 뒤에 잇는다(바인딩을 늘리지 않는다). 상한을 넘으면 옅어진(오래된) 것부터 버린다.
        const uint32               volumeCount = static_cast<uint32>( _state._listLocalFogVolumeUploadScratch.size() );
        vector<SmokeHoleDrawData>& listHole    = _state._listFrameSmokeHole;
        if ( listHole.size() > FrameFog::kMaxSmokeHoleCount )
        {
            VectorUtil::sort<SortStability::Stable>( listHole, []( const SmokeHoleDrawData& left, const SmokeHoleDrawData& right )
            { return left._strength > right._strength; } );
            listHole.resize( FrameFog::kMaxSmokeHoleCount );
        }
        for ( uint32 index = 0; volumeCount > 0 && index < static_cast<uint32>( listHole.size() ); ++index )
        {
            const SmokeHoleDrawData&             hole    = listHole[index];
            FrameRenderState::GPULocalFogVolume& element = _state._listLocalFogVolumeUploadScratch.emplace_back();
            element._colorDensity                        = float4{ hole._start._x, hole._start._y, hole._start._z, hole._radius };
            element._heightParams                        = float4{ hole._end._x, hole._end._y, hole._end._z, hole._strength };
        }
        // 볼륨이 없어도 원소 하나짜리 버퍼를 둔다 — froxel 주입 PSO 가 늘 t11 을 선언하므로 걸 것이 있어야 한다(수가 0 이라 셰이더는 읽지 않는다).
        const uint32     count   = static_cast<uint32>( _state._listLocalFogVolumeUploadScratch.size() );
        constexpr uint32 kStride = static_cast<uint32>( sizeof( FrameRenderState::GPULocalFogVolume ) );
        if ( _state._localFogVolumeBuffer.ensureCapacity( _pDevice, kStride, MathUtil::max( count, 1u ), kRHIStructuredReadUsage, true, false, nullptr ) == false )
            return; // ensureCapacity 가 오류를 남겼다 — 지역 볼륨 없이 그린다
        if ( count == 0 )
            return;
        // 못 올렸으면 이번 프레임은 지역 볼륨 없이 그린다. 다음 프레임이 다시 낸다.
        if ( _state._localFogVolumeBuffer.upload( phase, _state._listLocalFogVolumeUploadScratch.data(), count * kStride ) == RHISubmitResult::Accepted )
        {
            _fog.setLocalVolumeCount( volumeCount );
            _fog.setSmokeHoleCount( count - volumeCount );
        }
    }

    void FrameRenderer::updateLightBuffer( const RHIUploadPhase& phase )
    {
        // 그리드 번호는 이 목록의 순서다 — 주 시점이 0 번, 이번 프레임에 그리는 추가 뷰가 그 뒤다. 뷰-투영은 그 뷰의 g_ViewProj 와 같은 값이다.
        _listScratchGridViewProj.clear();
        for ( unique_ptr<FrameViewTarget>& pView : _state._listView )
        {
            pView->_lightGridIndex = constant::InvalidIndex::kUint32;
        }
        const LightGridProducer producer = selectLightGridProducer();
        if ( producer != LightGridProducer::None )
        {
            for ( unique_ptr<FrameViewTarget>& pView : _state._listView )
            {
                if ( pView->_bRenderThisFrame == SW_FALSE )
                    continue;
                pView->_lightGridIndex = static_cast<uint32>( _listScratchGridViewProj.size() );
                _listScratchGridViewProj.push_back( pView->_cullInput._viewProj );
            }
        }
        // GPU 방출기의 파티클 라이트 — 방출기가 요청한 슬롯의 합이 라이트 버퍼의 GPU 구간 크기다(GPU 생산자가 아니면 버퍼가 거절하고 오류를 남긴다).
        // 범위 나누기는 시뮬레이션(prepareFrame)이 같은 함수로 다시 한다.
        const VFXGPUSimulation::LightAssignment lightAssignment = VFXGPUSimulation::assignLightRanges( _state._gpuScene.getParticleBatches(), _state._gpuScene.getVFXMeshEmitters(), _listScratchGPULightRange );
        _state._lightBuffer.update( phase, _listScratchGridViewProj, producer, lightAssignment._slotCount );
        // 상한을 넘은 프레임은 빛을 골라 줄여 번호가 당겨진다 — 목록 번호를 싣는 주 시점 그림자 상수(접촉 그림자 채널)를 올라간 번호로 다시 싣는다(updateEngineConstants 가 먼저 돌았다).
        _passExecutor.applyViewShadowConstants( _state._frameContext, _state.getMainView()._shadow );
    }

    LightGridProducer FrameRenderer::selectLightGridProducer()
    {
        const LightGridProducer requested = _state._settings._diagnostics._lightGridProducer; // 비교용 생산자(None · CPU)는 개발 도구가 고른다 — 배포는 GPU
        // 컴퓨트 생산자는 컴퓨트 PSO 가 있어야 한다. 없으면 그리드 버퍼를 채울 쪽이 없다 — 채우지 않은 버퍼를 읽게 두지 않고 그리드 없이 그린다(그림은 같고 비용만 다르다).
        const bool bMissingPSO = GPULightBuffer::isComputeProducer( requested ) && _psoManager.getEnginePSO( "LightGrid" ) == nullptr;
        if ( bMissingPSO == false )
            return requested;
        SW_LOG_ERROR_ONCE_ID( "FrameRenderer.LightGridComputePSO", "The light grid compute PSO (%#) is missing - every pixel walks every light", engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._shaderLightGrid.c_str() );
        return LightGridProducer::None;
    }

    void FrameRenderer::setCanvasFrame( CanvasFrameData& inoutFrame )
    {
        std::swap( _state._canvasFrame, inoutFrame );
    }

    void FrameRenderer::prepareFrameUploads( const RHIUploadPhase& phase )
    {
        uploadGPUScene( phase );
        // 라이트 버퍼 · 실시간 프로브를 뷰가 정해진 뒤, 기록 전에 갖춘다(기능 표의 차례 — `FrameRenderer::FeatureHooks`).
        {
            SW_PROFILE_SCOPE( "RT.Packet.beginFeatures" );
            runFrameFeaturePhase( FrameFeaturePhase::BeginRenderFrame, phase );
        }
        // 추가 뷰의 투명 순서(스냅샷)를 뷰 자원에 옮긴다. 컬링과 정렬 디스패치, 기록보다 먼저 한다.
        for ( size_t viewIndex = FrameRenderState::kFirstExtraViewIndex; viewIndex < _state._listView.size(); ++viewIndex )
        {
            FrameViewTarget& view = *_state._listView[viewIndex];
            if ( view._bRenderThisFrame == SW_TRUE )
                applyViewTransparentOrder( phase, view );
        }

        // 병렬 기록은 상수 버퍼 슬롯을 늘릴 수 없다 — 지금까지 한 프레임 최고 수위의 두 배를 기록 전에 붙여 둔다(직렬 기록은 모자라면 그 자리에서 는다).
        _state._engineCbRing.reserveForRecording();

        // 머티리얼 퍼뮤테이션 PSO 도 같은 이유로 여기서 정한다. 기록 중에는 만들 수 없고, 패스들은 병렬로 기록된다.
        // 만드는 일은 빌더 스레드가 한다(`MaterialPSOBuilder`) — 이번 프레임에 필요한 키를 줄에 넣고, 끝난 결과는 다음 프레임 첫머리(`executePacket`)가 캐시에 합친다.
        const uint32 viewModeMask = collectFrameViewModeMask();
        _psoManager.ensureMaterialPSOs( viewModeMask );
        // 아직 씬에 없는 고정 머티리얼(프리로드)의 PSO 도 같은 자리에서 미리 만든다(급하지 않은 줄). 줄은 하나라 주 렌더러만 꺼낸다 — 미리보기 렌더러가 꺼내 가면 주 렌더러가 만들지 못한다.
        if ( _host._pPinnedMaterials != nullptr )
            _psoManager.warmPinnedMaterialPSOs( *_host._pPinnedMaterials, viewModeMask );
        _psoManager.finishFrameMaterialPSOs(); // 결정적 실행만 방금 넣은 줄을 끝내고 같은 프레임에 그린다
        // 이번 프레임의 PSO 가 정해졌다 — 드로우가 잠금 없이 읽을 표로 푼다.
        _psoManager.populateBatchPSOTable( viewModeMask );

        // 캔버스 · 입자처럼 이번 프레임의 PSO 위에 서는 기능의 자원을 기록 전에 갖춘다(패스는 그리기만 한다).
        {
            SW_PROFILE_SCOPE( "RT.Packet.preFeatures" );
            runFrameFeaturePhase( FrameFeaturePhase::PreRenderFrame, phase );
        }
        // 셰이더 메시지 선택도 그래프 앞에서 올린다(프레임 그래프의 `beginFrame` 이 링을 UAV 로 옮긴다).
        _passExecutor.getFramePassRecorder().prepareGPUMessageControl( phase );
    }

    bool FrameRenderer::submitFrame( IRHIDevice* pDevice, const utf8* pCallerName )
    {
        {
            SW_PROFILE_SCOPE( "RT.Packet.prepareCommandList" );
            if ( _passExecutor.prepareCommandList( pDevice, pCallerName ) == false )
                return false;
        }

        bool bOk = false;
        {
            SW_PROFILE_SCOPE( "RT.Packet.submitGraph" ); // 안쪽 `RT.Graph.executeParallel` 과의 차이가 그래프 바깥의 기록 준비 · 제출이다
            bOk = _passExecutor.submitGraph( pDevice );
        }
        _watchValues._occlusionTilesBuilt.store( _state.getMainView()._bOcclusionTilesThisFrame == SW_TRUE ? 1u : 0u );
        _watchValues._occlusionTwoPhase.store( _passExecutor.getFramePassRecorder().isTwoPhaseOcclusionEnabled() ? 1u : 0u );
        _watchValues._occlusionLatePhase.store( _passExecutor.getFramePassRecorder().hasLatePhaseRun() ? 1u : 0u );
        _watchValues._meshletDraws.store( _passExecutor.getMeshletDrawCount() );
        _watchValues._meshletShadowDraws.store( _passExecutor.getMeshletShadowDrawCount() );
        _watchValues._virtualShadowPages.store( _state._virtualShadow.getResidentPageCount() );
        _watchValues._virtualShadowPagesDrawn.store( static_cast<uint32>( _state._virtualShadow.getPageDraws().size() ) );
        _watchValues._strandHairStrands.store( _state._strandHairRenderer.computeSimulatedStrandCount() );
        _watchValues._strandHairShadowDraws.store( _state._strandHairRenderer.getShadowDrawCount() );
        _watchValues._waterRippleSources.store( _state._waterRipple.getSourceCount() );
        const uint32 pendingCodePSOs = _psoManager.takePendingGlobalPSOCount() + static_cast<uint32>( _listPassPSOChange.size() ); // 코드 PSO 와 패스 PSO 도 만드는 중이다
        _lastPendingPSOBatchCount    = _passExecutor.getPendingPSOBatchCount() + pendingCodePSOs;
        _lastBuildingPSOBatchCount   = _passExecutor.getBuildingPSOBatchCount() + pendingCodePSOs;
        _lastFailedBatchCount        = _passExecutor.getFailedBatchCount();
        // 물체가 빠진 면이 반사에 들어가지 않게 한다(다른 캡처의 `CaptureReadiness::isFrameComplete` 와 같은 까닭). 만드는 중인 배치만 세므로 끝나면 0 이다.
        if ( _lastPendingPSOBatchCount != 0 )
            _viewResources.getViewCapture().discardDrawn();
        _watchValues._psoBaseFallbackBatches.store( _passExecutor.getBaseFallbackPSOBatchCount() );
        _watchValues._psoBaseFallbackBatchesTotal.add( _passExecutor.getBaseFallbackPSOBatchCount() );
        // 타임스탬프 슬롯은 디바이스에 하나다 — 미리보기 렌더러가 읽고 켜고 끄면 주 렌더러의 GPU 시간이 흔들린다.
        // 시계가 스위치를 맞추고 끝난 프레임을 읽는다(자동 렌더 배율 표본). 읽은 프레임 한 벌을 프로파일러도 받는다.
        if ( _host._pProfiler != nullptr )
        {
            SW_PROFILE_SCOPE( "RT.Packet.gpuTimestamps" );
            const RHITimestampFrame* pFrame = _state._gpuFrameClock.readBack( pDevice, _state._gpuPassTimeline.isRecording() );
            if ( pFrame != nullptr )
                _state._gpuPassTimeline.reportAndExport( pDevice, *pFrame, _pipelineResource.getDesc()._listPass, _pipelineResource.getDesc()._listFramePass );
        }
        return bOk;
    }

    void FrameRenderer::prepareRealtimeProbes( const RHIUploadPhase& phase )
    {
        const bool bPipelineReady = _psoManager.getEnginePSO( "ProbeUpdate" ) != nullptr && _psoManager.getEnginePSO( "SceneVoxelize" ) != nullptr;
        _state._probeUpdater.prepare( phase, _state._listFrameRealtimeProbe, _state._lightBuffer, _state._frameSkySource, _state._bHasFrameSky == SW_TRUE, bPipelineReady,
                                      _state._gpuScene.isEveryMeshCreatedBeforeHandoff() == false, RenderConvergenceSample::readMaxGIError() );
    }

    namespace
    {
        constexpr float4 kDefaultOutlineColor{ 0.08f, 0.05f, 0.12f, 0.85f };

        // 전역 머티리얼 값마다의 엔진 상수 — 두 열거가 같은 목록 줄(engine_constants.hlsli 의 전역 머티리얼 값 목록)에서 나온다.
        // 서식기는 겹친 중괄호로 끝나는 매크로의 끝 `},` 를 줄 이음 없이 다음 줄로 떼어 매크로를 깨뜨린다.
        // clang-format off
#define SW_MATERIAL_GLOBAL_CONSTANT( name ) { MaterialGlobal::name, EngineConstant::MaterialGlobal##name },
        constexpr EnumArray<MaterialGlobal, EngineConstant> kArrMaterialGlobalConstant = EnumArray<MaterialGlobal, EngineConstant>::makeKeyed( {
            SW_MATERIAL_COLLECTION_GLOBALS( SW_MATERIAL_GLOBAL_CONSTANT )
            SW_MATERIAL_SCENE_GLOBALS( SW_MATERIAL_GLOBAL_CONSTANT )
        } );
#undef SW_MATERIAL_GLOBAL_CONSTANT
        // clang-format on
    } // namespace

    vector<unique_ptr<FrameViewTarget>> FrameRenderState::makeMainViewList()
    {
        vector<unique_ptr<FrameViewTarget>> listView;
        listView.push_back( make_unique<FrameViewTarget>() );
        return listView;
    }

    void FrameRenderer::applyFrameSky( bool bHasSky, const SkyGradient& sky, const SkyLightConstants& skyLight )
    {
        // 셰이더 상수 배치는 SkyGradient 머리 주석이 기준이다(sky.hlsl 의 evaluateSky 가 같은 순서로 읽는다).
        _state._bHasFrameSky   = bHasSky ? SW_TRUE : SW_FALSE;
        _state._frameSkySource = bHasSky ? sky : SkyGradient{};
        // HDRI 텍스처는 워커가 읽는다 — 다 읽기 전 프레임의 하늘은 검다(캔버스의 경로 이미지와 같다). 핸들이 참조를 쥔다.
        const hashed_string hdriPath = bHasSky && sky._mode == SkyMode::Hdri ? sky._hdriTexture : hashed_string{};
        if ( hdriPath != _state._skyHdriPath )
        {
            _state._skyHdriPath = hdriPath;
            _state._skyHdriLoad = hdriPath.empty() || engine::EngineScopeUtil::isEveryEngineSubsystemBound() == false ? TextureHandle{}
                                                                                                                      : engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<TextureCache>().request( hdriPath.view(), TaskExecutionThread::Worker, TextureStreamingGroup::NeverStream );
        }
        if ( bHasSky == false )
        {
            _state._frameSky = FrameSkyState{};
            return;
        }
        // 스카이 라이트의 자리는 같은 패킷의 프로브 원소 묶음(`populate` 가 받는 `_pLightProbe`)을 가리킨다 — 하늘이 없는 프레임은 위에서 0 으로 돌아갔다.
        _state._frameSky._skyLight        = skyLight;
        _state._frameSky._zenithExponent  = float4{ sky._zenithColor._x, sky._zenithColor._y, sky._zenithColor._z, sky._horizonExponent };
        _state._frameSky._horizon         = float4{ sky._horizonColor._x, sky._horizonColor._y, sky._horizonColor._z, sky._hdriRotation };
        _state._frameSky._groundIntensity = float4{ sky._groundColor._x, sky._groundColor._y, sky._groundColor._z, sky._intensity };

        // 대기 산란 — 셰이더가 해 방향 · 색을 키 라이트 상수에서 읽으므로 여기에는 대기의 값만 싣는다. w 가 모드를 고른다(그러데이션 0 · 대기 1 · HDRI 2, sky.hlsl 머리 주석).
        const SkyAtmosphere& atmosphere      = sky._atmosphere;
        const float3         rayleigh        = atmosphere.computeRayleighBeta();
        const float32        skyModeValue    = static_cast<float32>( static_cast<uint8>( sky._mode ) );
        _state._frameSky._atmosphereRayleigh = float4{ rayleigh._x, rayleigh._y, rayleigh._z, skyModeValue };
        _state._frameSky._atmosphereMie      = float4{ atmosphere.computeMieBeta(), SkyAtmosphere::kMieScaleHeightKm, atmosphere._mieAnisotropy, atmosphere._sunIntensity };
        _state._frameSky._atmosphereGeometry = float4{ atmosphere._planetRadiusKm, atmosphere._atmosphereHeightKm, atmosphere._observerAltitudeKm, atmosphere._sunDiscAngle.radians() };

        // 구름 층 — 바람 방향은 라디안을 단위 벡터로 바꿔 싣는다.
        const SkyClouds& clouds      = sky._clouds;
        _state._frameSky._cloudShape = float4{ MathUtil::saturate( clouds._coverage ), clouds._altitudeKm, clouds._scale, MathUtil::saturate( clouds._opacity ) };
        _state._frameSky._cloudWind  = float4{ MathUtil::cos( clouds._windDirection.radians() ), MathUtil::sin( clouds._windDirection.radians() ), clouds._windSpeedKmPerSecond, clouds._softness };
        _state._frameSky._cloudColor = float4{ clouds._color._x, clouds._color._y, clouds._color._z, static_cast<float32>( static_cast<uint8>( clouds._mode ) ) };
        if ( clouds._mode != SkyCloudMode::Volumetric )
            return;
        // 볼륨 구름의 빛 — 프레임에 한 번 구한다(레이마치 셰이더가 대기를 다시 걷지 않는다). 해 색은 셰이더가 키 라이트 상수로 곱한다(sky.hlsl 의 두 갈래와 같다).
        // 해 전달률은 층 가운데 높이에서 잰다 — 전달률 LUT 텍셀과 같은 적분이라 하늘 · 안개와 같은 값이다.
        const bool                       bAtmosphere = sky._mode == SkyMode::Atmosphere;
        const float32                    cloudMiddle = clouds._altitudeKm + clouds._thicknessKm * 0.5f;
        const float3                     sunScale    = bAtmosphere ? atmosphere.computeSunTransmittance( sky._toSunDirection, cloudMiddle ) * ( atmosphere._sunIntensity * sky._intensity ) : float3{ 1.0f, 1.0f, 1.0f };
        const SkyGradient::CloudLighting light       = sky.computeCloudLighting();
        _viewResources.setSkyCloudResolutionDivisor( clouds._resolutionDivisor ); // 바뀌면 다음 트랜지언트 맞추기가 풀을 다시 만든다
        _state._frameSky._cloudVolume  = float4{ clouds._thicknessKm, clouds._extinctionPerKm, clouds._historyWeight, static_cast<float32>( clouds._viewStepCount ) };
        _state._frameSky._cloudSun     = float4{ sunScale._x, sunScale._y, sunScale._z, static_cast<float32>( clouds._scatterOctaveCount ) };
        _state._frameSky._cloudAmbient = float4{ light._sky._x, light._sky._y, light._sky._z, MathUtil::saturate( clouds._bottomOcclusion ) };
        _state._frameSky._cloudGround  = float4{ light._ground._x, light._ground._y, light._ground._z, MathUtil::saturate( clouds._multiScattering ) };
    }

    void FrameRenderer::applyFrameShadow()
    {
        // 게임 스레드가 배치를 만들지 않은 프레임(씬 없음)이거나 그림자 품질이 그 사이 바뀌었으면 아틀라스 레이아웃을 지금 크기로 다시 만든다.
        const uint32 atlasResolution = _state._settings._shadowMapResolution;
        if ( _state._frameShadow._layout.getAtlasResolution() != atlasResolution )
            _state._frameShadow._layout = FrameShadowData::AtlasLayout::make( atlasResolution, _state._frameShadow._layout.getCascadeCount() );
        // 게임 스레드가 그림자 배치를 만들지 않은 프레임(씬 없음)은 그림자 없는 뷰다. 빛이 없는데 그림자 볼륨을 지어내지 않는다.
        if ( _state._frameShadow._mainView._bValid == SW_FALSE )
            _state._frameShadow._mainView = FrameShadowData::makeUnshadowedView( _state._frameShadow._layout );
        _state.getMainView()._shadow = _state._frameShadow._mainView;
        // 그림자 캐시 — 타일마다 다시 그릴지 정한다(프레임에 한 번, 모든 뷰가 같은 타일). 정적 그림자 세대는 이 프레임의 스냅샷 값이다(applyCPUSnapshot 이 먼저 돈다).
        _state._shadowCache.update( _state._frameShadow._listLocalTile, atlasResolution, _state._gpuScene.getStaticShadowGeneration(), _state._settings._bShadowCache != SW_FALSE );
    }

    FrameViewResources::ViewPassSceneState FrameRenderer::prepareViewPassSceneState( const RHIUploadPhase& phase, const RenderFramePacket& packet )
    {
        // 지난 프레임 어느 뷰도 묻지 않은 텍스처(후처리 · 데칼)를 놓는다 — 이번 프레임의 데칼과 뷰들이 묻기 전에 한 번.
        _state._pathTextures.pruneUnused();
        prepareFrameDecals( phase, packet );
        FrameViewResources::ViewPassSceneState sceneState{};
        sceneState._bObjectMotion            = _state._gpuScene.hasObjectMotion() ? SW_TRUE : SW_FALSE;
        sceneState._bContactShadows          = _state._frameShadow.hasContactShadows() ? SW_TRUE : SW_FALSE;
        sceneState._bLocalShadows            = _state._frameShadow._listLocalTile.empty() ? SW_FALSE : SW_TRUE;
        sceneState._bRefractionBatches       = _state._gpuScene.hasRefractionBatches() ? SW_TRUE : SW_FALSE;
        sceneState._bDistortionBatches       = _state._gpuScene.hasDistortionBatches() ? SW_TRUE : SW_FALSE;
        sceneState._bOrderIndependentBatches = _state._gpuScene.hasOrderIndependentBatches() ? SW_TRUE : SW_FALSE;
        sceneState._bDecals                  = _state._listFrameDecalDraw.empty() ? SW_FALSE : SW_TRUE;
        sceneState._bVolumetricClouds        = _state._bHasFrameSky == SW_TRUE && _state._frameSkySource._clouds._mode == SkyCloudMode::Volumetric ? SW_TRUE : SW_FALSE;
        sceneState._bSkyAtmosphere           = _state._bHasFrameSky == SW_TRUE && _state._frameSkySource._mode == SkyMode::Atmosphere ? SW_TRUE : SW_FALSE;
        // 렌즈 플레어 스프라이트는 주 시점(패킷의 뷰-투영 · 화면비)으로 펼쳐 기록 전에 올린다 — 빛이 모두 화면 밖이면 0 이라 고르기가 패스를 뺀다. 추가 뷰는 플레어를 그리지 않는다.
        // 빈 화면(높이 0)은 그릴 것이 없다.
        if ( packet._viewportHeight > 0 )
            _state._lensFlare.prepare( phase, _state._listFrameLensFlare, packet._viewProj, static_cast<float32>( packet._viewportWidth ) / static_cast<float32>( packet._viewportHeight ) );
        else
            _state._lensFlare.prepare( phase, {}, packet._viewProj, 1.0f );
        // 이미지 구간의 텍스처 로드는 기록 전에 청한다(기록은 병렬일 수 있고 `requestReady` 는 항목을 더한다).
        for ( const LensFlareSpriteBuffer::DrawRange& range : _state._lensFlare.getDrawRanges() )
        {
            if ( range._pTexturePath != nullptr )
                (void)_state._pathTextures.requestReady( *range._pTexturePath, "lens flare sprite" );
        }
        // 그릴 것이 없는 덧그리기 패스를 빼는 값 — 하늘 · 안개는 패킷이, 배치 · 입자 · 강조 비트는 스냅샷이 이미 실었다.
        sceneState._bSky               = _state._bHasFrameSky;
        sceneState._bFog               = _fog.hasFrameFog() ? SW_TRUE : SW_FALSE;
        sceneState._bLensFlares        = _state._lensFlare.getSpriteCount() > 0 ? SW_TRUE : SW_FALSE;
        sceneState._bTransparentQueue  = _state._gpuScene.hasTransparentQueue() ? SW_TRUE : SW_FALSE;
        sceneState._bOutlineBatches    = _state._gpuScene.hasOutlineBatches() ? SW_TRUE : SW_FALSE;
        sceneState._highlightStyleMask = _state._gpuScene.getHighlightStyleMask();
        // 대기 LUT 가 읽는 값(sky.hlsl 의 g_SkyAtmosphere* · g_SkyGround · g_KeyLightDirIntensity.xyz) — `updateEngineConstants` 가 싣는 것과 같은 칸이다.
        const float4& lightDir                     = _state._frameLight._dirIntensity;
        sceneState._skyLUTInputs._arrAtmosphere[0] = _state._frameSky._atmosphereRayleigh;
        sceneState._skyLUTInputs._arrAtmosphere[1] = _state._frameSky._atmosphereMie;
        sceneState._skyLUTInputs._arrAtmosphere[2] = _state._frameSky._atmosphereGeometry;
        sceneState._skyLUTInputs._arrAtmosphere[3] = _state._frameSky._groundIntensity;
        sceneState._skyLUTInputs._toLight          = float4{ lightDir._x, lightDir._y, lightDir._z, 0.0f };
        const Duration materialClock               = Duration::fromSeconds( _state._gpuScene.getVertexAnimationTime() ); // 셰이더의 g_SwMaterialTime 과 같은 값
        // 먼 구름 맵의 폭은 파이프라인 XML 의 첨부가 정본이다. 패스가 없는 파이프라인은 0(맵을 굽지 않는다).
        const RenderGraphPassDesc*  pCloudFarPass = _pipelineResource.findUniquePass( "CloudFarBake" );
        const RenderPassAttachment* pCloudFarMap  = pCloudFarPass != nullptr ? _pipelineResource.getDesc().findAttachment( pCloudFarPass->_listOutput[0] ) : nullptr;
        const uint32                cloudFarWidth = pCloudFarMap != nullptr ? pCloudFarMap->_width : 0u;
        sceneState._cloudFarInputs                = CloudFarInputs::make( _state._frameSky, _state._frameLight._colorAmbient, lightDir, materialClock, cloudFarWidth );
        // 볼륨 안개 — 파이프라인의 froxel 패스와 그 PSO 가 있어야 켠다(없으면 상태가 이유를 낸다). 추가 뷰는 고르기에서 뺀다(`prepareExtraView`).
        const RenderGraphPassDesc* pFogVolumePass = _pipelineResource.findUniquePass( "VolumetricFog" );
        const bool                 bFogPassReady  = pFogVolumePass != nullptr && _psoManager.getPassPSO( *pFogVolumePass ) != nullptr;
        _fog.prepareVolumetricFog( _pDevice != nullptr, bFogPassReady, engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render._volumetricFog );
        sceneState._bVolumetricFog = _fog.getVolumeState() == FogVolumeState::Active ? SW_TRUE : SW_FALSE;
        return sceneState;
    }

    FrameViewResources::ViewPassSceneState FrameRenderer::narrowSceneStateToView( const FrameViewResources::ViewPassSceneState& sceneState, const Frustum& frustum, uint32 viewLayerMask ) const
    {
        FrameViewResources::ViewPassSceneState viewState = sceneState;
        if ( viewState._bDecals == SW_TRUE && ContainerUtil::containsIf( _state._listFrameDecalDraw, [&frustum, viewLayerMask]( const FrameRenderState::FrameDecalDraw& draw )
        { return draw.isInLayers( viewLayerMask ) && draw._element.overlaps( frustum ); } ) == false )
            viewState._bDecals = SW_FALSE;
        if ( viewState._bContactShadows == SW_TRUE && _state._frameShadow.hasContactShadowsIn( frustum ) == false )
            viewState._bContactShadows = SW_FALSE;
        return viewState;
    }

    void FrameRenderer::updateEngineConstants( const RHIUploadPhase& phase, FramePassContext& context, const float4x4& mainViewProj, const FrameViewResources::ViewPassSceneState& sceneState )
    {
        // 프레임당 한 번 프레임 시드(_state._frameContext)에만 채운다. 패스 컨텍스트는 이 시드를 복사해
        // 가므로(onGraphPassExecute) 패스마다 다시 계산할 필요가 없고, 드로우마다는 더더욱 없다.
        //
        // 주 시점 뷰-투영은 호출자가 카메라에서 만들어 넘긴다(씬 직접 경로는 씬의 게임 카메라, 패킷 경로는 패킷의 주 시점).
        // 그림자는 `applyFrameShadow` 가 준비한 주 시점의 것이다(그림자 빛이 없으면 그림자 없는 뷰).
        _passExecutor.applyViewShadowConstants( context, _state.getMainView()._shadow );
        uploadLocalFogVolumes( phase, mainViewProj, sceneState._bVolumetricFog == SW_TRUE );
        _state.getMainView()._shadowCullInput.setViewProjection( _state.getMainView()._shadow._cullViewProj );

        _state.getMainView().beginViewHistory();
        // 지난 뷰-투영과 견주므로 applyViewProjection(지난 것을 이번 것으로 바꾼다) 앞이다.
        // 주 시점의 첨부만 렌더 타깃 목록(에디터 패널)에 싣는다 — 가리키는 곳이 바뀌거나 타깃을 만들고 놓았을 때만 다시 싣는다.
        // 주 시점만 컬링 되읽기로 숨은 배치 종류(굴절 · 왜곡)의 패스를 뺀다(추가 뷰는 되읽기가 없어 씬에 있는지만 본다). 절두체는 주 시점 컬링과 같은 지터 없는 행렬이다(`FrameRecorder::applyViewProjection`).
        // 데칼 · 접촉 그림자는 CPU 가 그 프레임에 아는 경계로 좁힌다(`narrowSceneStateToView` — 추가 뷰도 같다).
        const bool                             bHoldCulling   = _state._settings._bFreezeCulling != SW_FALSE && _state.getMainView()._cullInput._bHasFrustum == SW_TRUE;
        const Frustum                          mainFrustum    = bHoldCulling ? _state.getMainView()._cullInput._frustum : Frustum::fromViewProjection( mainViewProj );
        FrameViewResources::ViewPassSceneState mainSceneState = narrowSceneStateToView( sceneState, mainFrustum, _state.getMainView()._settings._renderLayerMask );
        mainSceneState._bMainView                             = SW_TRUE;
        if ( _pDevice != nullptr )
        {
            mainSceneState._hiddenBatchMask = _state._passVisibility.updateHiddenMask( _state._gpuScene, mainFrustum, _pDevice->getFrameNumber(),
                                                                                       engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render._passVisibilityHoldFrames );
        }
        const FrameViewResources::PassSelectionResult selection = _viewResources.applyViewPassSelection( _state.getMainView(), mainViewProj, mainSceneState, _state._transientAliasPlan, _extensionHost.getPasses() );
        _watchValues._visibilitySkippedPasses.store( selection._visibilitySkippedCount );
        _watchValues._unreadCulledPasses.store( selection._unreadCulledCount );
        _watchValues._skyLUTBakedPasses.store( selection._skyLUTBakedCount );
        _watchValues._cloudFarBakes.fetch_add( selection._cloudFarBakedCount );
        if ( selection._bTargetsRebound == SW_TRUE || selection._bTargetsChanged == SW_TRUE )
            publishRenderTargets();
        if ( selection._bTargetsChanged == SW_TRUE )
            reportRenderTargetMemory();
        _passExecutor.applyViewProjection( context, _state.getMainView(), mainViewProj );

        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::KeyLightDirIntensity ), _state._frameLight._dirIntensity );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::KeyLightColor ), _state._frameLight._colorAmbient );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::SkyZenith ), _state._frameSky._zenithExponent );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::SkyHorizon ), _state._frameSky._horizon );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::SkyGround ), _state._frameSky._groundIntensity );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::SkyAtmosphereRayleigh ), _state._frameSky._atmosphereRayleigh );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::SkyAtmosphereMie ), _state._frameSky._atmosphereMie );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::SkyAtmosphereGeometry ), _state._frameSky._atmosphereGeometry );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::SkyCloudShape ), _state._frameSky._cloudShape );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::SkyCloudWind ), _state._frameSky._cloudWind );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::SkyCloudColor ), _state._frameSky._cloudColor );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::SkyCloudVolume ), _state._frameSky._cloudVolume );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::SkyCloudSun ), _state._frameSky._cloudSun );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::SkyCloudAmbient ), _state._frameSky._cloudAmbient );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::SkyCloudGround ), _state._frameSky._cloudGround );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::SkyLight ), _state._frameSky._skyLight._location );
        for ( uint32 element = 0; element < shaderslot::kLightProbeFloat4Count; ++element )
        {
            context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::SkyLightAmbient0, element ), _state._frameSky._skyLight._arrAmbient[element] );
        }
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::FogColorDensity ), _fog.getFrameFog()._colorDensity );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::FogHeightParams ), _fog.getFrameFog()._heightParams );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::FogInscatter ), _fog.getFrameFog()._inscatter );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::FogVolumeParams ), _fog.getFrameFog()._volumeParams );
        // 표면 변형 층의 창 — 텍스처가 아직 올라가지 않았으면 0 이라 셰이더가 정점을 옮기지 않는다(칸과 창이 같이 켜지고 같이 꺼진다).
        const bool bSurfaceDeformReady = _state._surfaceDeform._texture.isReady();
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::SurfaceDeformParams ), bSurfaceDeformReady ? _state._surfaceDeform._params : float4{ 0.0f, 0.0f, 0.0f, 0.0f } );
        // 물 잔물결 층의 창과 상태 텍스처 번호 — 층이 없으면 창이 0 이라 물 셰이더가 읽지 않는다.
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::WaterRippleParams ), _state._waterRipple.makeShaderParams() );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::WaterRippleControl ), _state._waterRipple.makeShaderControl() );
        for ( const MaterialGlobal global : EnumRange<MaterialGlobal>{} )
        {
            context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( kArrMaterialGlobalConstant[global] ), _state._materialGlobals._arrValue[global] );
        }
        context._passValues.setFloat( EngineConstantNames::getBuiltin().get( EngineConstant::PreviousEnvironmentTime ), _state._previousEnvironmentTime );
        context._passValues.setMatrix( EngineConstantNames::getBuiltin().get( EngineConstant::RainOcclusionViewProj ), _state._rainOcclusion.getViewProjection() );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::RainOcclusionParams ), _state._rainOcclusion.getShaderParams() );
        context._passValues.setFloat4( EngineConstantNames::getBuiltin().get( EngineConstant::OutlineColor ), kDefaultOutlineColor );
        // 지난 프레임 어느 뷰도 묻지 않은 후처리 머티리얼의 원소 버퍼를 놓는다.
        _postProcessMaterials.pruneUnused();
        _passExecutor.applyViewEngineConstants( context, _state.getMainView() );
    }

    void FrameRenderer::requestPipeline( const RenderPipelineRequest& pipeline, PassPSOReadyDelegate onReady )
    {
        PassPSOChange change;
        change._pipeline = pipeline;
        change._onReady  = std::move( onReady );
        pushPassPSOChange( std::move( change ) );
    }

    void FrameRenderer::requestShaderReload( const vector<string>& listShaderPath, PassPSOReadyDelegate onReady )
    {
        PassPSOChange change;
        change._listShaderPath = listShaderPath;
        change._onReady        = std::move( onReady );
        pushPassPSOChange( std::move( change ) );
    }

    void FrameRenderer::pushPassPSOChange( PassPSOChange change )
    {
        _listPassPSOChange.push_back( std::move( change ) );
        advancePassPSOChanges( _bOffscreenRenderer != SW_FALSE );
    }

    void FrameRenderer::beginPassPSOChange( PassPSOChange& inoutChange )
    {
        inoutChange._bBegun = true;
        FramePSOManager::PassPSORequest request{};
        request._listShaderPath = inoutChange._listShaderPath;
        if ( inoutChange._pipeline.has_value() )
        {
            // 짓지 않는 것은 `selectPipeline` 이 거절하거나 그대로 둘 판이다 — 까닭은 그쪽이 남긴다.
            const RenderPipelineRequest& pipeline = *inoutChange._pipeline;
            const bool                   bCurrent = isReady() && pipeline.isSameAs( _pipeline );
            const bool                   bMissing = pipeline._asset == nullptr || _pDevice == nullptr;
            if ( bCurrent || bMissing )
                return;
            if ( pipeline._asset->findUnsupportedCapabilities( _pDevice->getCapabilities() ) != RenderPassCapability::None )
                return;
            request._pPipeline   = pipeline._asset;
            request._bRebuildAll = true;
        }
        else
        {
            const bool bReload         = inoutChange._listShaderPath.empty() == false;
            const bool bResourcesReady = _bPassResourcesReady != SW_FALSE;
            if ( bReload && bResourcesReady == false )
                return; // 채울 패스 자원이 없다 — 다음에 자원을 만들 때 새 셰이더를 집는다
            request._pPipeline   = _pipeline._asset;
            request._bRebuildAll = bReload == false && ( bResourcesReady == false || FramePSOManager::PassPSOEnvironment::capture()._bGPUMessages != _passResourcesEnvironment._bGPUMessages );
        }
        inoutChange._pBatch = _psoManager.beginPassPSOs( std::move( request ) );
    }

    void FrameRenderer::advancePassPSOChanges( bool bWait )
    {
        while ( _listPassPSOChange.empty() == false )
        {
            PassPSOChange& front = _listPassPSOChange.front();
            if ( front._bBegun == false )
                beginPassPSOChange( front );
            if ( front._pBatch != nullptr )
            {
                if ( bWait )
                    _psoManager.waitPassPSOs( *front._pBatch );
                switch ( _psoManager.getPassPSOBatchState( *front._pBatch ) )
                {
                    case FramePSOManager::PassPSOBatchState::Preparing:
                    {
                        return;
                    }
                    case FramePSOManager::PassPSOBatchState::Outdated:
                    {
                        front._bBegun = false;
                        front._pBatch.reset();
                        continue;
                    }
                    case FramePSOManager::PassPSOBatchState::Ready:
                    {
                        break;
                    }
                }
            }
            const PassPSOChange ready = std::move( front );
            _listPassPSOChange.erase( _listPassPSOChange.begin() );
            _pReadyPassPSOs = ready._pBatch.get();
            ready._onReady();
            _pReadyPassPSOs = nullptr;
        }
    }

    void FrameRenderer::updatePassEnvironment()
    {
        const bool bOwner   = _psoManager.hasOwnCache();
        const bool bCurrent = _bPassResourcesReady != SW_FALSE &&
                              _passResourcesEnvironment.isSameAs( bOwner ? FramePSOManager::PassPSOEnvironment::capture() : _psoManager.getPassEnvironment() );
        if ( bCurrent )
            return;
        if ( bOwner == false )
        {
            applyPassEnvironment(); // 소유자가 PSO 를 이미 갈아 끼웠다 — 이쪽은 제 링 · 카운터만 맞춘다
            return;
        }
        if ( _listPassPSOChange.empty() == false )
            return; // 앞선 바꾸기를 끝낸 뒤에 다시 본다 — 그것이 지금 정책으로 지었으면 할 일이 없다
        PassPSOChange change;
        change._onReady = SW_DELEGATE_METHOD( PassPSOReadyDelegate, &FrameRenderer::applyPassEnvironment, this );
        pushPassPSOChange( std::move( change ) );
    }

    void FrameRenderer::applyPassEnvironment()
    {
        const FramePSOManager::PassPSOEnvironment environment = _psoManager.hasOwnCache() ? FramePSOManager::PassPSOEnvironment::capture() : _psoManager.getPassEnvironment();
        if ( environment._bGPUMessages != _passResourcesEnvironment._bGPUMessages )
            releasePassResources();
        if ( _bPassResourcesReady == SW_FALSE )
        {
            createPassResources();
            return;
        }
        _passExecutor.ensureNanCheck();
        createPassPSOs();
        _passResourcesEnvironment = _psoManager.getPassEnvironment();
    }

    void FrameRenderer::updateOutputPSOs()
    {
        // 스왑체인을 다시 만들며 백버퍼 형식이 바뀔 수 있다(Vulkan 표면이 다른 형식만 줄 때 · HDR 출력 전환). 그린 프레임의 셋업과 화면 쓰기 앞(`prepareScreenOutput`)이 모두 여기를 지나므로
        // 그리지 않은 프레임에 바뀐 형식도 화면 쓰기 전에 잡힌다. 출력 패스 PSO 는 셋업에서만 만드므로 여기서 빠진 형식 변형을 더한다 — 없으면 `findOutputPSO` 가 멈춘다.
        const bool bNothingToMatch = _pDevice == nullptr || _bPassResourcesReady == SW_FALSE;
        if ( bNothingToMatch || _pDevice->getBackBufferFormat() == _passResourcesBackBufferFormat )
            return;
        _psoManager.createOutputPSOs();
        createFeaturePSOs();
        _passResourcesBackBufferFormat = _pDevice->getBackBufferFormat();
    }

    void FrameRenderer::createPassPSOs()
    {
        if ( _pReadyPassPSOs != nullptr )
            _psoManager.createPassPSOs( *_pReadyPassPSOs );
        else
            _psoManager.createPassPSOs();
        createFeaturePSOs();
    }

    void FrameRenderer::createPassResources()
    {
        if ( _pDevice == nullptr )
            return;

        // 패스마다 자기 상수 버퍼를 갖도록 슬롯을 미리 만들어 둔다.
        if ( _state._engineCbRing.initialize( _pDevice ) == false )
        {
            // 준비 깃발을 세우지 않아 다음 프레임에 다시 시도한다 — 같은 실패를 프레임마다 남기지 않게 한 번만 알린다.
            SW_LOG_ERROR_ONCE_ID( "FrameRenderer.EngineConstantBufferSlots", "Engine constant buffer slots could not be created - passes stay unprepared" );
            return;
        }
        resetEngineCbRing();

        _state._deform.createConstantBuffers( _pDevice );

        // 패스 실행의 상주 자원(assert 링 · NaN 감시 · 컬링 자리표)을 PSO 보다 먼저 만든다 — assert 변형 PSO 는 assert 링 없이는 돌릴 수 없다.
        _passExecutor.ensureResources();

        // 엔진 패스 PSO · 출력 포맷 변형(셋업에서만 만든다 — 패스는 병렬로 기록된다).
        createPassPSOs();

        _passResourcesEnvironment      = _psoManager.getPassEnvironment();
        _passResourcesBackBufferFormat = _pDevice->getBackBufferFormat();
        _bPassResourcesReady           = SW_TRUE;
        SW_LOG_INFO_ID( "FrameRenderer.PassPSOsCBReady", "Pass PSOs/CB ready (forward=%# transparent=%# deferred=%# bloom=%# outline=%#)",
                        _psoManager.getEnginePSO( "ForwardOpaque" ).getPacked(),
                        _psoManager.getEnginePSO( "Transparent" ).getPacked(), _psoManager.getEnginePSO( "Lighting" ).getPacked(),
                        _psoManager.getEnginePSO( "Bloom" ).getPacked(), _psoManager.getEnginePSO( "Outline" ).getPacked() );
    }

    void FrameRenderer::createFeaturePSOs()
    {
        // 기능이 서술을 든 PSO 다 — 패스 PSO 를 만든 뒤에 짓고(조명 타일은 조명 패스의 서술 위에), 처음 그리는 프레임에 쓸 PSO 는 빌더 스레드에 미리 맡긴다.
        runFeaturePhase( FrameFeaturePhase::CreateDeviceResources, _pDevice );
        runFeaturePhase( FrameFeaturePhase::CollectWarmPSODescs, _pDevice );
    }

    void FrameRenderer::releasePassResources()
    {
        // PSO · 레이아웃 · 패스 CB 가 여기서 사라진다. 그것을 가리키던 드로우 캐시도 같이 잊는다.
        // (새 디바이스의 핸들이 옛 값과 겹치면 캐시가 "그대로" 라고 속는다. 백엔드 교체 뒤 빈 화면의 원인이다.)
        _state._frameContext.resetBindingCache();
        // 모듈 요소의 메시(GPU 정점 버퍼)도 이 디바이스의 것이다 — 다음 프레임의 셋업이 다시 읽고 올린다.
        _extensionHost.releaseMeshes();

        // 목록은 하나다. 디바이스가 없으면(초기화 실패) 각 release 가 핸들만 잊는다.
        // 병렬 기록용 커맨드 리스트는 이 디바이스의 것이다. 디바이스가 살아 있을 때 놓는다.
        if ( _pDevice != nullptr )
            _state._graph.releaseDeviceResources();
        _state._frameGraph.releaseDeviceResources();

        // PSO · 레이아웃. 빌려 쓰는 저장소(미리보기 씬 렌더러)는 소유자인 주 렌더러가 놓는다. 프레임 안이라 빌더 스레드를 기다리지 않는다.
        _psoManager.releasePSOs();

        _state._gpuScene.releaseGPU( _pDevice );

        _state._engineCbRing.release( _pDevice );
        _state._frameContext._passCb      = RHIBufferSlice{};
        _state._frameContext._passCbIndex = kInvalidDescriptorIndex;
        _state._deform.releaseConstantBuffers( _pDevice );
        // 뷰마다의 컬링 · 정렬 상수버퍼도 이 디바이스의 것이다(다음 프레임의 prepareExtraViews 가 다시 만든다).
        for ( unique_ptr<FrameViewTarget>& pView : _state._listView )
        {
            releaseViewCullBuffers( *pView );
            releaseViewTransparentOrder( *pView );
        }
        // 주 시점 캐스케이드 컬링 상수버퍼도 마찬가지다(prepareCascadeCullInputs 가 다시 만든다).
        for ( RenderView& cascadeInput : _state._arrCascadeCullInput )
        {
            cascadeInput._cullCb.release( _pDevice );
        }
        _state._cascadeCullCount = 0;
        // 점광 · 스폿 컬링 상수버퍼도 마찬가지다(prepareLocalShadowCullInputs 가 다시 만든다).
        for ( RenderView& localInput : _state._listLocalShadowCullInput )
        {
            localInput._cullCb.release( _pDevice );
        }
        _state._localShadowCullCount = 0;
        _passExecutor.releaseResources();
        _state._deform._meshMorphPool.release( _pDevice );
        _state._deform._vertexAnimationPool.release( _pDevice );
        // 기능이 쥔 디바이스 자원(라이트 버퍼 · 안개 · 프로브 · 캔버스 · 입자 …)은 기능 표가 놓는다. 다음 프레임의 준비 단계가 다시 만든다.
        runFeaturePhase( FrameFeaturePhase::ReleaseDeviceResources, _pDevice );
        // HDRI 텍스처의 참조를 놓는다 — 다음 프레임의 하늘이 새 디바이스에 다시 청한다(경로를 비워 다르게 본다).
        _state._skyHdriLoad   = TextureHandle{};
        _state._skyHdriPath   = hashed_string{};
        _state._surfaceDeform = SurfaceDeformBinding{};
        _bPassResourcesReady  = SW_FALSE;
    }

    void FrameRenderer::resetEngineCbRing()
    {
        // 슬롯은 그리기가 PassCB 를 올릴 때 받는다(`FrameRecorder::bindForDraw`). 시드 문맥은 슬롯을 들지 않는다 — 복사한 문맥들이 한 슬롯을 나눠 쓰지 않게.
        _state._engineCbRing.beginFrame();
        _state._frameContext._passCb      = RHIBufferSlice{};
        _state._frameContext._passCbIndex = kInvalidDescriptorIndex;
    }

    Subscription FrameRenderer::subscribePSOKeptPrevious( RenderPSOCache::KeptPreviousDelegate observer )
    {
        return _psoManager.getCache().subscribeKeptPrevious( std::move( observer ) );
    }

    void FrameRenderer::onShaderRecompiled( const vector<string>& listShaderPath )
    {
        if ( listShaderPath.empty() || _pDevice == nullptr )
            return;

        // 바뀐 셰이더를 쓰는 PSO 만 칸에서 빼고 다시 만든다(언리얼 셰이더 핫 리로드와 같은 범위). PSO 는 바이트코드를 박아 넣은 객체라 레이아웃만 새로 만들면
        // 화면이 옛 셰이더 그대로다. 패스 자원(상수 버퍼 · 풀 · 라이트 버퍼 · 그래프)은 셰이더와 무관해 그대로 둔다 — 예전에는 셰이더 하나에 모두 놓고 동기로 다시 만들었다.
        // 뺀 PSO 는 저장소가 맡아 두었다가 새 PSO 가 그 칸에 들어올 때 놓고, 새 PSO 를 만들지 못하면 되돌린다 — 컴파일은 됐는데 PSO 생성에서 진 셰이더가 패스를 비우지 않는다.
        //
        // ShaderRecompiler 가 바뀐 ShaderCacheSubsystem 항목을 새 바이트로 바꾼 뒤에 알렸고(그래야 새 바이트코드를 집는다), 이 함수는 렌더 스레드가
        // 프레임을 기록하기 전에 돈다 — GPU 를 기다리지 않는다. 옛 PSO 는 디바이스가 그것을 쓴 프레임의 GPU 완료 뒤로 미뤄 놓는다(백엔드 해제 큐).
        for ( const string& shaderPath : listShaderPath )
        {
            _psoManager.onShaderRecompiled( shaderPath );
        }
        // 그리기 캐시가 놓은 PSO 핸들을 쥐고 있을 수 있다 — 다음 그리기가 다시 건다.
        _state._frameContext.resetBindingCache();
        // 빠진 엔진 · 출력 · 파이프라인 컴퓨트 PSO 와 디퍼드 타일 변형을 채운다(있는 것은 건너뛴다). 머티리얼 변형 · 입자 · 모듈 프로그램은 다음 셋업이 지연 생성한다.
        if ( _bPassResourcesReady != SW_FALSE )
            createPassPSOs();
    }

    void FrameRenderer::updateOutputSize( uint32 overrideWidth, uint32 overrideHeight )
    {
        if ( _pDevice == nullptr )
            return;

        uint32 width  = FrameRendererUtil::kDefaultTransientSize;
        uint32 height = FrameRendererUtil::kDefaultTransientSize;
        if ( overrideWidth > 0 && overrideHeight > 0 )
        {
            width  = overrideWidth;
            height = overrideHeight;
        }
        else
        {
            // 창이 아니라 스왑체인의 논리 크기다. 렌더러는 OS 창을 모른다(IRHIDevice::resize 참고).
            const RHILogicalExtent backBuffer = _pDevice->getBackBufferExtent();
            if ( backBuffer._width > 0 )
                width = backBuffer._width;
            if ( backBuffer._height > 0 )
                height = backBuffer._height;
        }
        _state._outputWidth  = width;
        _state._outputHeight = height;
    }

    void FrameRenderer::ensureTransientResources( const RHIUploadPhase& phase )
    {
        if ( _pDevice == nullptr )
            return;

        // 주 시점의 풀은 출력 × 사각형 × 해상도 배율이다(분할 화면의 한 칸 · 낮춘 해상도). 비율을 지키려고 둘 다 같은 배율로 줄인다.
        // 정수 업스케일이면 사각형 픽셀 / 배율(내림)이다 — Present 가 그 배로 키운다.
        const uint32              width      = _state._outputWidth;
        const uint32              height     = _state._outputHeight;
        const RenderViewSettings& settings   = _state.getMainView()._settings;
        const uint32              poolWidth  = FrameRendererUtil::computeViewPoolExtent( static_cast<float32>( width ) * settings._screenRect._z,
                                                                                         settings._resolutionScale, settings._upscaleZoom );
        const uint32              poolHeight = FrameRendererUtil::computeViewPoolExtent( static_cast<float32>( height ) * settings._screenRect._w,
                                                                                         settings._resolutionScale, settings._upscaleZoom );
        if ( _viewResources.updateViewTransients( _state.getMainView(), poolWidth, poolHeight, _state._transientAliasGeneration, true ) )
        {
            publishRenderTargets(); // 놓은 첨부를 목록에서 뺀다 — 새 첨부는 패스 고르기가 만든 뒤 다시 싣는다(`updateEngineConstants`)
            _watchValues._viewTransientRebuildCount.add();
        }
        // 자동 렌더 배율은 풀이 아니라 사각형만 줄인다(정수 업스케일은 풀 전체가 화면 픽셀과 짝이라 늘 1).
        _state.getMainView().updateViewRect( settings._upscaleZoom > 0 ? 1.0f : settings._rectScale );
        _watchValues._viewRectWidth.store( _state.getMainView()._rect._width );
        _watchValues._viewRectHeight.store( _state.getMainView()._rect._height );
        _watchValues._viewPoolWidth.store( _state.getMainView()._transientPool.getWidth() );
        // Present 뷰포트(출력 × 사각형) — FSR 1 로 키우면 중간 RT 가 이 크기다(executePresentPass 의 뷰포트와 같은 식).
        const uint32 viewportWidth  = MathUtil::roundToInt<uint32>( static_cast<float32>( width ) * settings._screenRect._z );
        const uint32 viewportHeight = MathUtil::roundToInt<uint32>( static_cast<float32>( height ) * settings._screenRect._w );
        _upscale.prepareUpscale( _state.getMainView(), viewportWidth, viewportHeight );
        _postProcessMaterials.prepareView( phase, _state.getMainView() );
        if ( _pCapture != nullptr )
        {
            // 캡처의 블릿 상대: 출력 RT(에디터 게임 뷰)면 그 RT, 화면이면 화면 대상(백버퍼 · HDR 의 UI RT 모두 UI 대상 형식으로 만든다).
            const RHIFormat captureExchangeFormat = _state._outputRenderTarget != nullptr ? _pDevice->getTextureFormat( _state._outputRenderTarget ) : _pDevice->getUITargetFormat();
            _pCapture->ensurePresentCapture( _state._outputWidth, _state._outputHeight, captureExchangeFormat );
        }
        prepareDisplayEncode();
    }

    void FrameRenderer::prepareScreenOutput( IRHICommandList& cmd )
    {
        if ( _pDevice == nullptr )
            return;
        // 인코딩 · UI 출력 PSO 는 지금 백버퍼 형식으로 있어야 한다. 형식이 바뀐 것을 그린 프레임만 알면 기동부터 HDR 인 첫 프레임이 PSO 없이 인코딩한다.
        updateOutputPSOs();
        prepareDisplayEncode();
        _displayEncode.recordPendingClear( cmd );
    }

    void FrameRenderer::prepareDisplayEncode()
    {
        // HDR 출력의 두 RT 는 지금 스왑체인의 논리 크기다(SDR 은 놓기만 한다). 그린 프레임이 적은 출력 크기(`_state._outputWidth`)를 쓰면 그리지 않은 프레임이 크기 바뀜 앞의 RT 를 쓴다.
        // 크기 0(최소화)도 1 로 둔다. RT 를 놓으면 장치는 HDR 인데 화면 대상이 백버퍼로 돌아가 SDR 형식 PSO 가 HDR 백버퍼에 그린다.
        const RHILogicalExtent backBuffer  = _pDevice->getBackBufferExtent();
        const bool             bOwnsScreen = _bOffscreenRenderer == SW_FALSE;
        _displayEncode.prepare( bOwnsScreen ? MathUtil::max( backBuffer._width, 1u ) : 0u, bOwnsScreen ? MathUtil::max( backBuffer._height, 1u ) : 0u, _state._settings._displayOutput );
        // HDR 출력의 두 RT 는 풀과 따로 서고 놓인다(출력 장치를 바꾸면 풀은 그대로다) — 목록이 그 RT 를 잃지도 죽은 핸들을 들지도 않게 바뀔 때 다시 싣는다.
        if ( _displayEncode.getSceneTarget() != _publishedDisplaySceneTarget )
        {
            _publishedDisplaySceneTarget = _displayEncode.getSceneTarget();
            publishRenderTargets();
        }
    }

    void FrameRenderer::releaseTransientResources()
    {
        // 목록을 먼저 비운다. 놓는 도중에 UI 가 죽은 핸들을 집어 가면 안 된다.
        if ( _host._pRenderTargets != nullptr )
            _host._pRenderTargets->clear();

        for ( unique_ptr<FrameViewTarget>& pView : _state._listView )
        {
            _viewResources.releaseViewTransients( *pView );
        }
        // 캡처도 트랜지언트와 크기가 같아야 한다. 같이 버리고 다음 ensureTransientResources 가 새 크기로 만든다.
        if ( _pCapture != nullptr )
            _pCapture->releasePresentCapture();
        _displayEncode.release();
    }

    void FrameRenderer::reportRenderTargetMemory() const
    {
#if SW_LOG_LEVEL_COMPILED( SW_LOG_VERBOSITY_INFO )
        // 주 시점의 첨부마다 크기를 남긴다(렌더 타깃 패널 `RenderTargetRegistrySubsystem` 와 같은 목록). `[Profile] GPU memory by type` 가 늘면 어느 첨부가 늘었는지 이 줄로 나눈다(측정 기준을 다시 뜰 때 함께 본다).
        // 패스 고르기가 첨부를 만들거나 놓은 프레임에만 부른다.
        uint64 totalBytes = 0;
        for ( const auto& [name, attachment] : _state.getMainView()._transientPool.getAll() )
        {
            totalBytes += static_cast<uint64>( attachment._width ) * attachment._height * RHIFormatInfo::getBytesPerPixel( attachment._format );
        }
        const uint64 totalKilobytes = totalBytes / constant::memory::kBytesPerKilobyte;
        SW_LOG_INFO_ID( "FrameRenderer.MainViewXKB", "[RenderTargets] main view %#x%#: %# KB in %# attachments", _state.getMainView()._transientPool.getWidth(), _state.getMainView()._transientPool.getHeight(),
                        totalKilobytes, _state.getMainView()._transientPool.getAll().size() );
        for ( const auto& [name, attachment] : _state.getMainView()._transientPool.getAll() )
        {
            const uint64 kilobytes = static_cast<uint64>( attachment._width ) * attachment._height * RHIFormatInfo::getBytesPerPixel( attachment._format ) / constant::memory::kBytesPerKilobyte;
            SW_LOG_INFO_ID( "FrameRenderer.XKB", "[RenderTargets]   %#  %#x%#  %# KB", name.c_str(), attachment._width, attachment._height, kilobytes );
        }
#endif
    }

    void FrameRenderer::publishRenderTargets() const
    {
        RenderTargetRegistrySubsystem* const pRegistry = _host._pRenderTargets; // 목록은 주 렌더러의 것이다(화면 밖 렌더러는 호스트가 없다)
        IRenderDebugHook* const              pChecks   = _passExecutor.findDebugChecks();
        if ( pRegistry == nullptr || pChecks == nullptr )
            return;

        // 화면에 나가는 것이 무엇인지 함께 실어 준다. 꺼진 효과의 출력이면 그것이 가리키는 원본이 화면에 나간다(`TransientAttachmentPool::forward`).
        const hashed_string presented = _state.getMainView()._transientPool.resolveName( hashed_string::findInterned( getPresentedAttachmentName() ) );

        // HDR 출력의 장면 출력 RT(디스플레이 기준 선형 [0,1] 신호)와 SDR UI RT 도 싣는다 — 인코딩 앞의 두 그림이라 HDR 이 깨질 때 먼저 보는 곳이다.
        // 패스가 아니라 그래프 밖 출력(`FrameDisplayEncode`)이 쓰고 읽어 생산자 · 소비자 대신 그 이름을 적는다.
        vector<RenderTargetInfo> listExtraTarget;
        const auto               appendDisplayTarget = [&]( const utf8* pName, RHITextureHandle texture, RHIFormat format )
        {
            if ( texture == nullptr )
                return;
            RenderTargetInfo info{};
            info._name    = pName;
            info._texture = texture;
            info._width   = _displayEncode.getWidth();
            info._height  = _displayEncode.getHeight();
            info._format  = format;
            info._listProducer.push_back( "DisplayEncode" );
            info._listConsumer.push_back( "DisplayEncode" );
            listExtraTarget.push_back( std::move( info ) );
        };
        appendDisplayTarget( "DisplaySceneTarget", _displayEncode.getSceneTarget(), FrameDisplayEncode::getSceneFormat() );
        // UI RT 는 장치가 고른 포맷으로 선다(`FrameDisplayEncode::prepare`) — RT 가 있으면 장치도 있다.
        if ( _pDevice != nullptr )
            appendDisplayTarget( "DisplayUITarget", _displayEncode.getUITarget(), _pDevice->getUITargetFormat() );
        pChecks->publishRenderTargets( *pRegistry, _state.getMainView()._transientPool, _pipelineResource.getDesc()._listPass, presented, std::move( listExtraTarget ) );
    }

    string_view FrameRenderer::getPresentedAttachmentName() const
    {
        const RenderGraphPassDesc* const pPresent = _pipelineResource.findUniquePass( "Present" );
        return pPresent != nullptr && pPresent->_listInput.empty() == false ? pPresent->_listInput.front().view() : string_view{};
    }

    void FrameRenderer::prepareExtraViews( const RHIUploadPhase& phase, const vector<RenderViewRequest>& listRequest, const FrameViewResources::ViewPassSceneState& sceneState )
    {
        if ( _pDevice == nullptr )
            return;
        // 주 시점은 늘 있다 — 컬링 상수 버퍼를 못 만들면 오류가 남고 GPU 컬링이 그 슬롯을 돌리지 않는다(`FramePassRecorder::isCullViewReady`).
        (void)ensureViewCullBuffers( _state.getMainView() );
        for ( unique_ptr<FrameViewTarget>& pView : _state._listView )
        {
            pView->_bSeenThisFrame = SW_FALSE;
        }
        _state.getMainView()._bSeenThisFrame = SW_TRUE;

        const uint32 requestCount = MathUtil::min( static_cast<uint32>( listRequest.size() ), RenderViewCollector::getMaxExtraViewCount() );
        for ( uint32 requestIndex = 0; requestIndex < requestCount; ++requestIndex )
        {
            FrameViewTarget& view = getOrCreateExtraView( listRequest[requestIndex]._viewID );
            prepareExtraView( phase, view, listRequest[requestIndex], sceneState );
            // 그리지 않는 프레임(갱신 주기 · 예산 · 숨음)을 적는다 — 다음에 그리는 프레임은 시간 누적 기록을 버린다(물체의 지난 행렬은 한 프레임 전 것이라 어긋난다).
            if ( view._bRenderThisFrame == SW_FALSE )
                view.markFrameSkipped();
        }

        // 이번 요청에 없는 뷰(카메라가 사라졌다)는 놓는다. 컬링 칸은 목록 순서다 — 뷰마다 둘(시점, 그림자).
        for ( unique_ptr<FrameViewTarget>& pView : _state._listView )
        {
            if ( pView->_bSeenThisFrame == SW_FALSE )
                releaseExtraView( *pView );
        }
        VectorUtil::removeIf( _state._listView, []( const unique_ptr<FrameViewTarget>& pView )
        { return pView->_bSeenThisFrame == SW_FALSE; } );
        for ( uint32 viewIndex = 0; viewIndex < static_cast<uint32>( _state._listView.size() ); ++viewIndex )
        {
            _state._listView[viewIndex]->_cullSlot       = viewIndex * kCullSlotsPerView;
            _state._listView[viewIndex]->_shadowCullSlot = viewIndex * kCullSlotsPerView + 1u;
        }
        // 캐스케이드 컬링 슬롯은 뷰 슬롯 뒤에 붙는다. 슬롯 수가 바뀌면(캐스케이드 수 · 스위치) 새 칸의 버퍼는 다음 업로드가 만든다.
        _state._cascadeCullSlotBase = static_cast<uint32>( _state._listView.size() ) * kCullSlotsPerView;
        _state._cascadeCullCount    = prepareCascadeCullInputs();
        // 점광 · 스폿 컬링 슬롯은 캐스케이드 슬롯 뒤다. 잡아 둔 칸(`_listLocalShadowCullInput`) 수만큼 슬롯을 지켜 빛이 들고 나도 슬롯 수가 흔들리지 않는다.
        _state._localShadowCullSlotBase = _state._cascadeCullSlotBase + _state._cascadeCullCount;
        _state._localShadowCullCount    = prepareLocalShadowCullInputs();
        // 비 가림 맵의 컬링 슬롯은 그 뒤다 — 맵을 그리는 프레임만 하나 늘린다.
        const uint32 rainCullSlot = _state._localShadowCullSlotBase + static_cast<uint32>( _state._listLocalShadowCullInput.size() );
        _state._rainOcclusion.setCullSlot( rainCullSlot );
        // 가상 그림자 페이지의 컬링 슬롯은 맨 뒤다(레벨마다 하나) — 그릴 페이지가 있는 프레임만 늘린다.
        const uint32 pageCullSlot = rainCullSlot + ( _state._rainOcclusion.isActive() ? 1u : 0u );
        _state._virtualShadow.setCullSlotBase( pageCullSlot );
        const bool bHasPageDraws = _state._virtualShadow.getPageDraws().empty() == false;
        assignCullSlotVisibility( pageCullSlot + ( bHasPageDraws ? VirtualShadowClipmap::kLevelCount : 0u ) );
    }

    void FrameRenderer::assignCullSlotVisibility( uint32 slotCount )
    {
        // 슬롯 수와 값을 한 목록으로 넘긴다. 잡아 두기만 한 점광 칸(`_listLocalShadowCullInput` 가운데 이번 프레임 타일이 없는 칸)은 기본값이다.
        vector<GPUCullSlotVisibility>& listSlot = _state._listScratchCullSlot;
        listSlot.assign( slotCount, GPUCullSlotVisibility{} );
        // 번호를 센 곳(prepareExtraViews)과 어긋나면 그 슬롯 값을 버리지 않고 모든 구성에서 오류로 알린다.
        const auto setSlot = [&listSlot]( uint32 slot, const GPUCullSlotVisibility& visibility )
        {
            if ( SW_ENSURE( slot < listSlot.size(), "Cull slot %# is outside the %# slots of this frame", slot, listSlot.size() ) )
                listSlot[slot] = visibility;
        };
        const FrameShadowData& frame = _state._frameShadow;
        // 그림자 슬롯은 그릴 것의 조명 채널을 빛의 채널로 거르고 뷰 카메라의 렌더 레이어는 보지 않는다(언리얼 조명 채널 · Godot shadow_caster_mask). 점광 · 스폿 타일 슬롯을 모든 뷰가 나눠 쓰므로
        // 카메라 레이어로 거르면 추가 뷰가 주 시점 레이어의 그림자를 받는다. 합친 칸은 그 칸을 읽는 빛(방향광 · 자기 슬롯이 없는 타일) 모두의 채널 합이다.
        const ViewShadowData& mainShadow     = _state.getMainView()._shadow;
        uint32                shadowChannels = 0;
        for ( uint32 cascadeIndex = 0; cascadeIndex < mainShadow._cascadeCount && cascadeIndex < shaderslot::kShadowCascadeMax; ++cascadeIndex )
        {
            shadowChannels |= mainShadow._arrCascadeTile[cascadeIndex]._lightingChannels;
        }
        for ( const ShadowTileDraw& tile : frame._listLocalTile )
        {
            shadowChannels |= tile._lightingChannels;
        }
        for ( const unique_ptr<FrameViewTarget>& pView : _state._listView )
        {
            // 렌더 텍스처 뷰(CCTV · 백미러)는 캡처 패스다(언리얼 bHiddenInSceneCapture 자리). 나머지(주 시점 · 화면 사각형 · 에디터 뷰)는 메인 패스다.
            const GPUInstance::Flag pass = pView->_outputType == RenderViewOutputType::RenderTexture ? GPUInstance::Flag::Capture : GPUInstance::Flag::MainPass;
            setSlot( pView->_cullSlot, GPUCullSlotVisibility::makeView( pass, pView->_settings._renderLayerMask ) );
            setSlot( pView->_shadowCullSlot, GPUCullSlotVisibility::makeShadow( shadowChannels ) );
        }
        for ( uint32 cascadeIndex = 0; cascadeIndex < _state._cascadeCullCount; ++cascadeIndex )
        {
            setSlot( _state._cascadeCullSlotBase + cascadeIndex, GPUCullSlotVisibility::makeShadow( mainShadow._arrCascadeTile[cascadeIndex]._lightingChannels ) );
        }
        for ( uint32 tileIndex = 0; tileIndex < _state._localShadowCullCount; ++tileIndex )
        {
            setSlot( _state._localShadowCullSlotBase + tileIndex, GPUCullSlotVisibility::makeShadow( frame._listLocalTile[tileIndex]._lightingChannels ) );
        }
        // 비 가림 맵은 보이는 물체가 비를 막으므로 메인 패스 비트를 본다(그림자만 드리우는 대역은 막지 않는다). 뷰에 매이지 않은 맵이라 레이어는 모두다.
        if ( _state._rainOcclusion.isActive() )
            setSlot( _state._rainOcclusion.getCullSlot(), GPUCullSlotVisibility::makeView( GPUInstance::Flag::MainPass, GPUInstance::kAllLayers ) );
        for ( uint32 level = 0; level < VirtualShadowClipmap::kLevelCount; ++level )
        {
            if ( _state._virtualShadow.isLevelDrawn( level ) )
                setSlot( _state._virtualShadow.getCullSlot( level ), GPUCullSlotVisibility::makeShadow( mainShadow._arrCascadeTile[0]._lightingChannels ) );
        }
        _state._gpuScene.setCullSlots( listSlot );
    }

    void FrameRenderer::prepareRainOcclusion( const RenderFramePacket& packet )
    {
        // 읽는 것이 있는 프레임만 그린다 — 날씨 값이 모두 0 이고 맵을 읽는 강수도 없으면 비용이 없다.
        const float4& weather    = packet._materialGlobals._arrValue[MaterialGlobal::Weather];
        const bool    bWet       = weather._x > 0.0f || weather._y > 0.0f || weather._z > 0.0f || packet._materialGlobals._arrValue[MaterialGlobal::Rain]._x > 0.0f;
        const bool    bParticles = VFXGPUSimulation::usesRainOcclusion( _state._gpuScene.getParticleBatches(), _state._gpuScene.getVFXMeshEmitters() );
        // 그림자 PSO 로 그린다(깊이만 쓰는 같은 셰이더 · 머티리얼 변형) — 깊이 형식도 그 PSO 의 것이다. 그림자 패스가 없는 파이프라인(2D)은 맵이 없다.
        const RenderGraphPassDesc*   pShadowPass = nullptr;
        const RHIPipelineStateHandle shadowPSO   = FrameRainOcclusion::findShadowPSO( _psoManager, _pipelineResource, pShadowPass );
        const RHIFormat              depthFormat = shadowPSO != nullptr ? _psoManager.getCache().findDepthStencilFormat( shadowPSO ) : RHIFormat::Unknown;
        _state._rainOcclusion.beginFrame( _pDevice, packet._rainOcclusion, packet._cameraPosition, depthFormat, bWet || bParticles, bParticles );
    }

    void FrameRenderer::prepareVirtualShadow( const RenderFramePacket& packet )
    {
        // 페이지는 컬링 뷰의 간접 인자로 그리고 조명 셰이더가 풀을 읽는다 — 하나라도 안 되면 끈다(캐스케이드만 쓴다).
        const bool bPoolUnreadable = _pDevice != nullptr && FrameVirtualShadow::isSupported( _pDevice->getBackendType() ) == false;
        const bool bSupported      = _pDevice != nullptr && bPoolUnreadable == false && _passExecutor.getFramePassRecorder().usesGPUGeneratedCommands();
        const bool bRequested      = _state._settings._bVirtualShadowMap != SW_FALSE;
        const bool bEnabled        = bSupported && bRequested;
        // GPU 컬링은 PSO 가 준비될 때까지 잠깐 꺼져 있을 수 있어 백엔드가 못 하는 것만 알린다.
        if ( bRequested && bPoolUnreadable )
            SW_LOG_WARNING_ONCE_ID( "FrameRenderer.VirtualShadowUnsupported", "gv_virtualShadowMap 을 켰지만 이 백엔드는 단계 텍스처 한도가 모자라 페이지 풀을 읽지 못합니다. 방향광 그림자는 캐스케이드만 그립니다" );

        // 지난 프레임 깊이의 타일 — 고운 레벨의 페이지를 보이는 곳으로 거른다. 입력이 사는 동안 잡는다.
        const shared_ptr<const OcclusionTileSnapshot> pDepthTiles = _passExecutor.getOcclusionSnapshot();

        VirtualShadowInput        input{};
        const VirtualShadowInput* pInput      = nullptr;
        RHIFormat                 depthFormat = RHIFormat::Unknown;
        const ViewShadowData&     shadow      = _state.getMainView()._shadow;
        const bool                bHasSun     = shadow._cascadeCount > 0 && shadow._shadowParams._y > 0.0f;
        if ( bEnabled && bHasSun )
        {
            const RenderGraphPassDesc*   pShadowPass = nullptr;
            const RHIPipelineStateHandle shadowPSO   = FrameRainOcclusion::findShadowPSO( _psoManager, _pipelineResource, pShadowPass );
            if ( shadowPSO != nullptr && _psoManager.getEnginePSO( "VirtualShadowPageClear" ) != nullptr )
            {
                const float4 column = shadow._lightViewProj.getColumn( 0 );
                const float3 scale{ column._x, column._y, column._z };
                depthFormat           = _psoManager.getCache().findDepthStencilFormat( shadowPSO );
                input._lightViewProj  = shadow._lightViewProj;
                input._cameraViewProj = packet._viewProj;
                input._cameraPosition = packet._cameraPosition;
                // 마지막 캐스케이드의 깊이 끝. 직교 카메라는 끝이 없어 방향광 볼륨의 폭이 상한이다.
                input._shadowDistance   = MathUtil::min( shadow._arrCascade[shadow._cascadeCount - 1]._w, 2.0f / MathUtil::max( scale.getLength(), MathUtil::kEpsilon ) );
                input._staticGeneration = _state._gpuScene.getStaticShadowGeneration();
                input._pDepthTiles      = pDepthTiles.get();
                pInput                  = &input;
            }
        }
        _state._virtualShadow.beginFrame( _pDevice, bEnabled, pInput, depthFormat, _state._frameShadow._listTileElement );
    }

    uint32 FrameRenderer::prepareLocalShadowCullInputs()
    {
        const RenderSettings& render    = engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render;
        const uint32          slotLimit = render._shadowLocalCullSlotLimit;
        if ( render._bRectLightShadows )
            SW_LOG_ERROR_ONCE_ID( "FrameRenderer.RectLightShadowsMissing", "EngineConfig _render._bRectLightShadows is on, but rect lights have no shadow path yet - they draw unshadowed" );
        // 상한이 줄었으면(설정을 다시 읽었다) 넘는 칸을 놓는다. 그 밖에는 줄이지 않는다.
        while ( _state._listLocalShadowCullInput.size() > slotLimit )
        {
            _state._listLocalShadowCullInput.back()._cullCb.release( _pDevice );
            _state._listLocalShadowCullInput.pop_back();
        }
        if ( _pDevice == nullptr )
            return 0;
        // 타일(점광은 면)마다 그 타일의 뷰-투영으로 거른다. 점광 면 여섯이 빛 전체 목록을 나눠 쓰면 정점 일이 여섯 배다(언리얼 VSM 도 큐브 면마다 뷰로 거른다).
        const vector<ShadowTileDraw>& listTile  = _state._frameShadow._listLocalTile;
        const uint32                  tileCount = MathUtil::min( static_cast<uint32>( listTile.size() ), slotLimit );
        if ( _state._listLocalShadowCullInput.size() < tileCount )
            _state._listLocalShadowCullInput.resize( tileCount );
        for ( uint32 tileIndex = 0; tileIndex < tileCount; ++tileIndex )
        {
            RenderView& input = _state._listLocalShadowCullInput[tileIndex];
            if ( input._cullCb.isValid() == false && input._cullCb.create( _pDevice, sizeof( GPUCullParams ) ) == false )
            {
                // 만들지 못하면 이 프레임은 모든 타일이 합친 칸이다(같은 그림, 컬링만 덜 좁다).
                SW_LOG_ERROR_ID( "FrameRenderer.FailedCreateLocalShadowCullConstant", "Failed to create the cull constant buffer of point/spot shadow tile %# - the combined shadow cull slot is used this frame", tileIndex );
                return 0;
            }
            input.setViewProjection( listTile[tileIndex]._viewProj );
        }
        return tileCount;
    }

    uint32 FrameRenderer::prepareCascadeCullInputs()
    {
        // 캐스케이드 하나뿐이면 합친 칸이 곧 그 캐스케이드라 나눌 이득이 없다. 그림자 없는 뷰(`makeUnshadowedView`)도 캐스케이드 1 이다.
        const ViewShadowData& shadow       = _state.getMainView()._shadow;
        const bool            bHasCascades = shadow._bValid == SW_TRUE && shadow._cascadeCount >= 2;
        // 점광 · 스폿 타일이 슬롯 상한을 넘으면 합친 칸이 넘친 타일을 그린다. 방향광이 그 칸에 남으면 화면 크기 문턱이 통째로 꺼져 작은 그림자가 튀므로 나눈다.
        const uint32 localSlotLimit     = engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render._shadowLocalCullSlotLimit;
        const bool   bLocalTileOverflow = _state._frameShadow._listLocalTile.size() > localSlotLimit;
        const bool   bWanted            = _state._settings._bShadowCascadeCulling != SW_FALSE || bLocalTileOverflow;
        const bool   bEnabled           = bWanted && _pDevice != nullptr && bHasCascades;
        if ( bEnabled == false )
            return 0;
        for ( uint32 cascadeIndex = 0; cascadeIndex < shadow._cascadeCount; ++cascadeIndex )
        {
            RenderView& input = _state._arrCascadeCullInput[cascadeIndex];
            if ( input._cullCb.isValid() || input._cullCb.create( _pDevice, sizeof( GPUCullParams ) ) )
                continue;
            // 만들지 못하면 이 프레임은 합친 칸으로 돌아간다(같은 결과, 컬링만 덜 좁다). 칸마다 부분적으로 섞어 쓰지 않는다.
            SW_LOG_ERROR_ID( "FrameRenderer.FailedCreateCullConstant", "Failed to create the cull constant buffer of shadow cascade %# - the combined shadow cull slot is used this frame", cascadeIndex );
            return 0;
        }
        return shadow._cascadeCount;
    }

    FrameViewTarget& FrameRenderer::getOrCreateExtraView( uint64 viewID )
    {
        for ( size_t viewIndex = FrameRenderState::kFirstExtraViewIndex; viewIndex < _state._listView.size(); ++viewIndex )
        {
            if ( _state._listView[viewIndex]->_viewID == viewID )
                return *_state._listView[viewIndex];
        }
        _state._listView.push_back( make_unique<FrameViewTarget>() );
        FrameViewTarget& view = *_state._listView.back();
        view._viewID          = viewID;
        return view;
    }

    bool FrameRenderer::ensureViewCullBuffers( FrameViewTarget& view )
    {
        // 컬링 · 정렬 상수버퍼는 뷰마다 자기 것이다(나눠 쓰면 뒤 업로드가 앞 디스패치를 덮어쓴다). 그림자 패스의 컬링도 뷰마다 자기 슬롯 · 상수버퍼다
        // (정렬은 그림자에 필요 없다 — 깊이만 쓴다).
        const bool bCullCb       = view._cullInput._cullCb.isValid() || view._cullInput._cullCb.create( _pDevice, sizeof( GPUCullParams ) );
        const bool bSortCb       = view._cullInput._sortCb.isValid() || view._cullInput._sortCb.create( _pDevice, sizeof( GPUSortParams ) );
        const bool bShadowCullCb = view._shadowCullInput._cullCb.isValid() || view._shadowCullInput._cullCb.create( _pDevice, sizeof( GPUCullParams ) );
        const bool bAllBuffers   = bCullCb && bSortCb && bShadowCullCb;
        if ( bAllBuffers )
            return true;
        SW_LOG_ERROR_ONCE_ID( "FrameRenderer.FailedCreateCullSort", "Failed to create the cull / sort constant buffers of view %# - it is not culled on the GPU (an extra view is not drawn)", view._viewID );
        return false;
    }

    void FrameRenderer::releaseViewCullBuffers( FrameViewTarget& view )
    {
        view._cullInput._cullCb.release( _pDevice );
        view._cullInput._sortCb.release( _pDevice );
        view._shadowCullInput._cullCb.release( _pDevice );
    }

    void FrameRenderer::prepareExtraView( const RHIUploadPhase& phase, FrameViewTarget& view, const RenderViewRequest& request, const FrameViewResources::ViewPassSceneState& sceneState )
    {
        view._bSeenThisFrame = SW_TRUE;
        view._settings       = request._settings;
        view._outputType     = request._outputType;
        view._captureSerial  = request._captureSerial;
        // 찍는 뷰는 앞 그림의 되읽기가 끝난 프레임에만 그린다. 되읽기는 풀을 다시 만들 수 있는 아래 준비보다 먼저 나아간다.
        const bool  bCaptureView = view._captureSerial != 0;
        const bool  bCaptureHeld = bCaptureView && _viewResources.getViewCapture().update( view, view._captureSerial ) == false;
        const uint8 bRender      = bCaptureHeld ? SW_FALSE : request._bRender;
        view.acceptDrawRequest( bRender );
        view._bRenderThisFrame = bRender;
        view._outputWidth      = request._outputWidth;
        view._outputHeight     = request._outputHeight;
        view._viewportTarget   = request._outputType == RenderViewOutputType::ViewportTarget ? request._viewportTarget : RHITextureHandle{ 0 };
        if ( view._outputType == RenderViewOutputType::ViewportTarget && view._viewportTarget == nullptr )
            view._bRenderThisFrame = SW_FALSE;

        // 렌더 텍스처는 캐시에서 빌린다 — 머티리얼이 같은 경로로 읽는다. 크기는 텍스처의 실제 크기다(먼저 만든 쪽이 정했다).
        const bool bRenderTexture       = view._outputType == RenderViewOutputType::RenderTexture;
        const bool bBorrowRenderTexture = bRenderTexture && ( view._outputPath == request._renderTexture ) == false && engine::EngineScopeUtil::isEveryEngineSubsystemBound();
        if ( bBorrowRenderTexture )
        {
            TextureCache& textures = engine::EngineScopeUtil::getSubsystem<AssetManager>().getAssetCache<TextureCache>();
            textures.getRenderTargetDeclarationSink().declareRenderTarget( request._renderTexture.view(), request._outputWidth, request._outputHeight, RenderTargetColorSpace::Linear ); // 선형 장면 값(FrameRecorder `g_DisplayOutput.z`)
            // 기다리지 않고 요청한다 — 0 채우기 전송은 진행 중인 프레임 뒤에 실행되므로(전송 계약 3) 이 스레드의 펌프가 끝낸다(`CanvasTextureReferences::prepareTargets` 와 같다).
            // 옛 경로의 핸들은 덮어쓰며 놓인다(캐시에 돌려준다).
            view._outputLoad     = textures.request( request._renderTexture.view(), TaskExecutionThread::Worker, TextureStreamingGroup::NeverStream );
            view._pOutputTexture = nullptr;
            view._outputPath     = request._renderTexture;
        }
        if ( bRenderTexture )
        {
            if ( view._pOutputTexture == nullptr && view._outputLoad.isReady() )
                view._pOutputTexture = view._outputLoad.getOperation()->getTexture();
            if ( view._pOutputTexture == nullptr || view._pOutputTexture->isRHIValid() == false )
            {
                view._bRenderThisFrame = SW_FALSE;
                return;
            }
            view._outputWidth  = view._pOutputTexture->getWidth();
            view._outputHeight = view._pOutputTexture->getHeight();
        }

        if ( ensureViewCullBuffers( view ) == false )
        {
            view._bRenderThisFrame = SW_FALSE;
            return;
        }
        view._cullInput.setViewProjection( request._viewProj, _state._settings._bFreezeCulling != SW_FALSE );
        view._cullInput._position = request._position;
        if ( view._bRenderThisFrame == SW_FALSE )
            return;
        // 방향광 그림자는 이 뷰의 카메라에 맞춘 것이다 — 그리는 뷰는 게임 스레드가 늘 채운다(그림자 빛이 없으면 그림자 없는 뷰, `FrameShadowData::makeViewShadowFor`).
        // 비었으면 주 시점 것을 빌리지 않는다(다른 곳을 보는 뷰는 그림자가 빠진다) — 이 뷰를 그리지 않는다.
        if ( request._shadow._bValid == SW_FALSE )
        {
            SW_LOG_ERROR_ID( "FrameRenderer.ExtraViewNoShadow", "Extra view %# has no shadow data of its own - it is not drawn", view._viewID );
            view._bRenderThisFrame = SW_FALSE;
            return;
        }
        view._shadow = request._shadow;
        view._shadowCullInput.setViewProjection( view._shadow._cullViewProj );
        view._shadowCullInput._position = request._position;
        // 정수 업스케일(화면 사각형 뷰)이면 사각형 픽셀 / 배율(내림)이다. 렌더 텍스처 · 호스트 타깃은 자기 크기에 그대로 그린다.
        const float32 scale  = MathUtil::clamp( view._settings._resolutionScale, CameraRenderOutput::kMinResolutionScale, CameraRenderOutput::kMaxResolutionScale );
        const uint32  zoom   = view._outputType == RenderViewOutputType::ScreenRect ? view._settings._upscaleZoom : 0u;
        const uint32  width  = FrameRendererUtil::computeViewPoolExtent( static_cast<float32>( view._outputWidth ), scale, zoom );
        const uint32  height = FrameRendererUtil::computeViewPoolExtent( static_cast<float32>( view._outputHeight ), scale, zoom );
        (void)_viewResources.updateViewTransients( view, width, height, _state._transientAliasGeneration, false );
        view.updateViewRect( zoom > 0 ? 1.0f : view._settings._rectScale );
        // 기록을 버릴지는 컬링(가림 판정)이 기록 전에 보므로 그리기(renderExtraView)가 아니라 여기서 정한다.
        view.beginViewHistory();
        if ( bCaptureView )
            view._bPeriodicDraw = SW_TRUE; // 그릴 때마다 다른 면이라 누적이 쌓이지 않는다 — 사진 앞 정착이 기다리지 않는다
        // 이 뷰가 기록할 풀스크린 패스를 고르고 도는 패스의 타깃을 만든다 — 텍스처는 기록 중에 만들 수 없어 셋업에서 한다. 지난 뷰-투영은 그리기(applyViewProjection)가 바꾼다.
        // 볼륨 안개는 주 시점만 계산한다(froxel 패스 둘 · 기록이 뷰마다 늘지 않게) — 추가 뷰의 안개 패스는 평범한 안개다.
        FrameViewResources::ViewPassSceneState extraState = narrowSceneStateToView( sceneState, view._cullInput._frustum, view._settings._renderLayerMask );
        extraState._bVolumetricFog                        = SW_FALSE;
        // 찍는 뷰는 메모리를 겹치지 않는다 — 톤맵 원본이 톤맵 뒤 첨부에 덮이면 되읽을 그림이 없다.
        const RenderGraphAliasPlan  ownedPlan{};
        const RenderGraphAliasPlan& aliasPlan = bCaptureView ? ownedPlan : _state._transientAliasPlan;
        (void)_viewResources.applyViewPassSelection( view, request._viewProj, extraState, aliasPlan, _extensionHost.getPasses() ); // 추가 뷰의 첨부는 렌더 타깃 목록에 싣지 않는다
        _upscale.prepareUpscale( view, view._outputWidth, view._outputHeight );
        _postProcessMaterials.prepareView( phase, view );
        if ( bCaptureView )
            _viewResources.getViewCapture().markDrawn( view._captureSerial );
    }

    RenderConvergenceSample FrameRenderer::getConvergenceSample() const
    {
        const FrameViewTarget&  mainView = _state.getMainView();
        RenderConvergenceSample sample{};
        sample._stillFrameCount      = mainView._stillFrameCount;
        sample._exposureErrorEv      = mainView._exposureErrorEv;
        sample._exposureAdaptationEv = mainView._exposureAdaptationEv.value_or( 0.0f );
        sample._bExposureAdaptation  = mainView._exposureAdaptationEv.has_value() ? SW_TRUE : SW_FALSE;
        sample._giAccumulatedFrames  = _state._probeUpdater.getAccumulatedFrames();
        sample._giError              = _state._probeUpdater.getError();
        sample._bAutoExposure        = mainView._autoExposureHistory.isWritten() ? SW_TRUE : SW_FALSE;
        sample._bRealtimeGI          = _state._probeUpdater.isActive() ? SW_TRUE : SW_FALSE;
        // 시간 누적은 기록 첨부(TAA · 볼륨 구름 · XML 이 더한 것)다. 쌓이는 뷰 모두의 카메라 정지 프레임 · 지터 위상을 기다린다. 갱신 주기를 낮춘 추가 뷰만 뺀다.
        // 주 시점은 늘 기다린다(건너뛴 프레임이 잇달아도 정지 프레임이 0 이라 기다리는 쪽이 맞다).
        sample._cameraStillFrameCount = mainView._cameraStillFrameCount;
        for ( const unique_ptr<FrameViewTarget>& pView : _state._listView )
        {
            const bool bWaited = pView.get() == &mainView ? pView->hasWrittenAttachmentHistory() : pView->hasTemporalAccumulation();
            if ( bWaited )
            {
                sample.addTemporalView( pView->_cameraStillFrameCount, _state._temporalJitter.getNextSampleIndex( pView->computeTemporalJitterPhaseCount() ) );
                // 고정 비율 기록(볼륨 구름 · 볼륨 안개)은 첫 표본의 남은 몫을 기다린다(조건 `RenderHistoryConvergence`). 비율은 그 패스가 적었다(`FrameRecorder::declarePassHistoryWeight`).
                // Adaptive(TAA)는 위 정지 프레임 · 지터 위상이, Feedback(잔상)은 아무 조건도 기다리지 않는다(`RenderHistoryBlend`).
                for ( const FrameAttachmentHistory& attachmentHistory : pView->_listAttachmentHistory )
                {
                    if ( attachmentHistory._history.isWritten() == false || attachmentHistory._blend != RenderHistoryBlend::FixedWeight )
                        continue;
                    if ( attachmentHistory.hasDeclaredHistoryWeight() == false )
                    {
                        // 몫이 1 로 남아 정착이 끝나지 않는다. 비율을 모른 채 준비됨으로 넘기면 덜 모인 기록이 사진에 찍힌다
                        SW_LOG_ERROR_ONCE_ID( "FrameRenderer.HistoryWeightUndeclared", "Attachment '%#' is a FixedWeight history but its pass never declared the weight (FrameRecorder::declarePassHistoryWeight)",
                                              attachmentHistory._attachment.c_str() );
                    }
                    sample.addFixedWeightHistory( attachmentHistory._accumulatedFrames, attachmentHistory.computeFirstSampleShare() );
                }
            }
            // 갱신 주기를 낮춘 뷰(CCTV · 미니맵)는 누적이 없어 위에서 빠진다. 버린 뒤 한 번은 그려져야 사진의 렌더 텍스처가 앞 단계의 그림이 아니다.
            if ( pView->isDrawPending() )
                ++sample._pendingExtraViewCount;
        }
        return sample;
    }

    void FrameRenderer::resetViewTargets()
    {
        releaseExtraViews();
        releaseTransientResources(); // 주 시점의 풀 · 기록, 렌더 타깃 목록, 캡처 — 다음 `ensureTransientResources` 가 다시 만든다
        FrameViewTarget& mainView = _state.getMainView();
        releaseViewTransparentOrder( mainView );
        releaseViewCullBuffers( mainView ); // 다음 프레임의 `prepareExtraViews` 가 다시 만든다
        mainView.resetState();              // 커맨드 리스트도 여기서 놓는다. 풀은 위 `releaseTransientResources` 가 비웠다
        // 지터 위상도 처음으로 — TAA 가 없는 주 시점은 원점을 옮기지 않으므로, 추가 뷰의 위상이 앞 단계에서 흐른 프레임 수를 따르지 않게 여기서 정한다.
        _state._temporalJitter.restart();
        _state._frameClock = RenderFrameClock{}; // 인스턴스 회전 · 모프의 위상도 앞 단계에서 그린 프레임 수를 따르지 않는다
        // 뷰 밖의 시간 누적(실시간 GI 프로브)도 버린다. 남기면 사진이 앞 단계 · 앞 실행에서 쌓인 GI 에 따라 갈린다. 무엇을 버릴지는 기능 표의 한 칸이 정한다.
        runFeaturePhase( FrameFeaturePhase::DiscardHistory, _pDevice );
    }

    void FrameRenderer::resetGameInstanceCounters()
    {
        _watchValues.resetGameInstanceCounters();
        _state._passVisibility.resetCounters();
        _state._waterRipple.resetCounters();
    }

    void FrameRenderer::releaseMaterialPSOVariants()
    {
        if ( _pDevice == nullptr || _psoManager.hasOwnCache() == false )
            return;
        (void)_psoManager.getCache().releaseMaterialPSOs( _pDevice ); // 놓은 수는 쓰지 않는다 — 빈 자리는 다음 셋업의 지연 생성이 채운다
        _state._frameContext.resetBindingCache();                     // 그리기 캐시가 놓은 핸들을 쥐고 있을 수 있다
    }

    void FrameRenderer::releaseExtraViews()
    {
        for ( size_t viewIndex = FrameRenderState::kFirstExtraViewIndex; viewIndex < _state._listView.size(); ++viewIndex )
        {
            releaseExtraView( *_state._listView[viewIndex] );
        }
        _state._listView.resize( FrameRenderState::kFirstExtraViewIndex );
    }

    void FrameRenderer::releaseExtraView( FrameViewTarget& view )
    {
        _viewResources.releaseViewTransients( view );
        releaseViewCullBuffers( view );
        releaseViewTransparentOrder( view );
        view._commandList.reset();
        view._outputLoad.reset(); // 핸들이 쥔 참조를 놓는다(캐시에 돌려준다)
        view._pOutputTexture = nullptr;
        view._outputPath     = hashed_string{};
    }

    void FrameRenderer::applyViewTransparentOrder( const RHIUploadPhase& phase, FrameViewTarget& view )
    {
        view.clearTransparentOrder();
        const GPUViewTransparentOrder* pOrder = _state._gpuScene.findViewTransparentOrder( view._viewID );
        // 배치 순서와 입자 자리는 한 쌍이다 — 입자 자리(`_drawPosition`)는 그 순서 안의 번호라, 뷰의 순서에 주 시점의 자리를 섞으면 입자가 엉뚱한 배치 사이에 끼인다.
        // 그래서 둘 다 이 뷰의 것을 쓰거나 둘 다 주 시점의 것을 쓴다. 빌더는 입자마다 자리를 싣는다(`computeViewTransparentOrders`) — 수가 다르면 계약 위반이다.
        const bool bParticleSlotsComplete = pOrder != nullptr && pOrder->_listParticleSlot.size() == _state._gpuScene.getParticleBatches().size();
        SW_ASSERT( pOrder == nullptr || bParticleSlotsComplete );
        const bool bUsable = bParticleSlotsComplete && pOrder->_pListRank != nullptr &&
                             pOrder->_listBatchOrder.size() == _state._gpuScene.getTransparentBatches().size() &&
                             pOrder->_tailBase + pOrder->_pListRank->size() == _state._gpuScene.getInstanceOrderCount();
        // 메시 투명이 없으면 입자 자리만 이 뷰의 것이다(배치 순서가 비어 짝이 될 것이 없다).
        const bool bParticleOrderOnly  = bParticleSlotsComplete && pOrder->_listBatchOrder.empty() && _state._gpuScene.getTransparentBatches().empty();
        const bool bParticleSlotsMatch = bUsable || bParticleOrderOnly;
        if ( bParticleSlotsMatch )
        {
            view._listParticleSlot  = pOrder->_listParticleSlot;
            view._bHasParticleOrder = SW_TRUE;
        }
        if ( bUsable == false )
            return;
        view._listTransparentBatchOrder = pOrder->_listBatchOrder;
        view._transparentTailBase       = pOrder->_tailBase;
        const uint32 tailCount          = static_cast<uint32>( pOrder->_pListRank->size() );
        if ( _state._gpuScene.isIndirectCountGPUFilled() )
        {
            // GPU 정렬이 순번으로 되돌린다(instance_sort.hlsl). 표는 뷰마다 자기 것 — 나눠 쓰면 뒤 업로드가 앞 디스패치를 덮는다(정렬 CB 와 같은 함정).
            if ( view._transparentRank.ensureCapacity( _pDevice, sizeof( uint32 ), tailCount, RHIBufferUsage::ShaderResource, true, false, nullptr ) == false )
                return;
            // 못 올렸으면 이번 프레임은 순번 표 없이 그린다(다음 프레임이 다시 낸다).
            if ( view._transparentRank.upload( phase, pOrder->_pListRank->data(), tailCount * static_cast<uint32>( sizeof( uint32 ) ) ) == RHISubmitResult::Accepted )
                view._bHasTransparentRank = SW_TRUE;
            return;
        }
        // 컬링이 없는 백엔드는 인스턴스 슬롯 스트림이 곧 그리는 순서다. 앞(불투명)은 항등, 꼬리는 배치 안을 뷰 순서로 다시 놓는다 — 컬링이 돌면 GPU 정렬이 하는 일이라
        // 여기(컬링 없음)에서만 CPU 로 한다(`GPUTransparentSorter::computeViewTailSlots`).
        // 내용이 지난 프레임과 같으면 버퍼를 그대로 쓴다(뷰 카메라 · 투명 물체가 서 있으면 순서가 같다).
        GPUTransparentSorter::computeViewTailSlots( vector_reference<const uint32>( *pOrder->_pListRank ), pOrder->_tailBase, _state._gpuScene.getTransparentBatches(), _listScratchTailSlot );
        const uint32 instanceCount = pOrder->_tailBase + tailCount;
        const bool   bSameContent  = view._instanceSlotStream.isValid() && view._listInstanceSlot.size() == instanceCount &&
                                     Memory::compare( view._listInstanceSlot.data() + pOrder->_tailBase, _listScratchTailSlot.data(), tailCount * sizeof( uint32 ) ) == 0;
        if ( bSameContent == false )
        {
            // 수가 같으면 버퍼를 그대로 두고 내용만 덮는다 — 카메라가 도는 동안 뷰마다 · 프레임마다 버퍼를 새로 만들지 않는다.
            const bool bSameSize = view._instanceSlotStream.isValid() && view._listInstanceSlot.size() == instanceCount;
            view._listInstanceSlot.resize( instanceCount );
            for ( uint32 slot = 0; slot < pOrder->_tailBase; ++slot )
            {
                view._listInstanceSlot[slot] = slot;
            }
            Memory::copy( view._listInstanceSlot.data() + pOrder->_tailBase, _listScratchTailSlot.data(), tailCount * sizeof( uint32 ) );
            // 덮어쓰기는 프레임 스트림의 순서가 앞 프레임의 읽기 뒤에 두고, 다시 만들 때의 옛 버퍼 반환은 디바이스가 미룬다(releaseHandle).
            const uint32 sizeBytes = instanceCount * static_cast<uint32>( sizeof( uint32 ) );
            const bool   bWritten  = bSameSize ? _pDevice->updateBufferRange( view._instanceSlotStream._buffer, view._listInstanceSlot.data(), sizeBytes, 0 ) == RHISubmitResult::Accepted
                                               : view._instanceSlotStream.createVertex( *_pDevice, view._listInstanceSlot.data(), sizeBytes );
            if ( bWritten == false )
            {
                view._listInstanceSlot.clear(); // 다음 프레임에 다시 만든다
                return;
            }
        }
        view._bUsesViewSlotStream = SW_TRUE;
    }

    void FrameRenderer::releaseViewTransparentOrder( FrameViewTarget& view )
    {
        view._transparentRank.release( _pDevice );
        view._instanceSlotStream.release( _pDevice );
        view._listInstanceSlot.clear();
        view.clearTransparentOrder();
    }

    uint32 FrameRenderer::collectFrameViewModeMask() const
    {
        // 이번 프레임에 만들 변형은 (패스, 퍼뮤테이션, 뷰 모드)로 정해진다. 보기 모드는 뷰마다의 설정이라 이번 프레임에 그리는 뷰들의 모드를 모은다.
        // 뷰 설정은 프레임 시작에 정해지고 기록 중에 바뀌지 않으므로, 드로우가 고르는 PSO 는 여기서 준비한 집합 안에 있다.
        // 겹침 모드(ShadedWireframe)는 배치를 Lit 으로 한 번 더 그리므로 Lit 변형도 모은다.
        auto viewModeBits = []( RenderViewMode viewMode ) -> uint32
        {
            const uint32 bit = EnumUtil::bit<uint32>( RenderViewModeInfo::getPipelineMode( viewMode ) );
            return RenderViewModeInfo::find( viewMode )._bOverlay ? ( bit | EnumUtil::bit<uint32>( RenderViewMode::Lit ) ) : bit;
        };
        uint32 viewModeMask = viewModeBits( _state.getMainView()._settings._viewMode );
        for ( const unique_ptr<FrameViewTarget>& pView : _state._listView )
        {
            if ( pView->_bRenderThisFrame == SW_TRUE )
                viewModeMask |= viewModeBits( pView->_settings._viewMode );
        }
        return viewModeMask;
    }

    bool FrameRenderer::supportsViewMode( RenderViewMode viewMode ) const
    {
        // 와이어프레임 채우기가 없는 디바이스(Vulkan fillModeNonSolid 없음)는 와이어프레임 모드를 받지 않는다 — 솔리드 그림이 와이어프레임으로 통과하지 않게.
        const bool bNeedsWireframe = RenderViewModeInfo::find( viewMode )._bWireframe;
        const bool bDeviceDraws    = bNeedsWireframe == false || _pDevice == nullptr || _pDevice->getCapabilities()._bWireframeFill != SW_FALSE;
        // 파이프라인 쪽 답은 파이프라인을 고칠 때 모아 둔다(`rebuildPipeline`). 에디터 콤보가 메인 스레드에서 프레임마다 묻는다.
        const bool bPipelineDraws = ( _supportedViewModeMask.load( std::memory_order_relaxed ) & EnumUtil::bit<uint32>( viewMode ) ) != 0u;
        // 쿠킹본(배포 · `-cooked-content`)의 팩에는 보기 모드 셰이더 변형이 없다(`ShaderRequestUse::Shipping`) — 셰이더를 바꾸는 모드를 받으면 그 PSO 가 없어 조용히 Lit 으로 그려진다.
        const bool bShadersBaked = RenderViewModeInfo::find( viewMode )._pShaderDefine == nullptr || AssetIO::getContentSource() != ContentSource::Cooked;
        return bDeviceDraws && bPipelineDraws && bShadersBaked;
    }

    bool FrameRenderer::acceptViewMode( RenderViewMode viewMode, const utf8* pCaller ) const
    {
        if ( viewMode >= RenderViewMode::Count )
        {
            SW_LOG_ERROR_ID( "FrameRenderer.SetViewModeNotViewMode", "%#: %# is not a view mode - the view keeps its mode", pCaller, static_cast<uint32>( viewMode ) );
            SW_ASSERT( viewMode < RenderViewMode::Count );
            return false;
        }
        if ( supportsViewMode( viewMode ) )
            return true;
        SW_LOG_ERROR_ID( "FrameRenderer.ViewModeNotSupported",
                         "%#: view mode %# needs a device capability (wireframe fill), a pass and input this pipeline '%#' does not have, or shader variants that cooked content does not carry - the mode is not applied",
                         pCaller, EnumNameCache::getEnumName( viewMode ), _pipeline._path );
        return false;
    }

    void FrameRenderer::setViewMode( RenderViewMode viewMode )
    {
        // 범위 밖 값을 Lit 으로 바꾸지 않는다 — 들어오는 번호는 부르는 쪽이 거른다(RenderViewModeInfo::isValidMode).
        if ( acceptViewMode( viewMode, "setViewMode" ) == false )
            return;
        const RenderViewMode previous = _viewMode.exchange( viewMode, std::memory_order_relaxed );
        if ( previous == viewMode )
            return;

        // 바뀔 때만 남긴다. 뷰 모드는 화면 전체를 바꾸는 상태다. 로그가 없으면 "왜 와이어프레임인가" 를 화면만 보고 되짚어야 한다.
        SW_LOG_INFO_ID( "FrameRenderer.MainOutputViewMode", "Main output view mode: %#", EnumNameCache::getEnumName( viewMode ) );
    }

    RenderViewMode FrameRenderer::getViewMode() const
    {
        return _viewMode.load( std::memory_order_relaxed );
    }

    void FrameRenderer::setSceneViewMode( RenderViewMode viewMode )
    {
        if ( acceptViewMode( viewMode, "setSceneViewMode" ) == false )
            return;
        const RenderViewMode previous = _sceneViewMode.get();
        _sceneViewMode.set( viewMode );
        if ( previous == viewMode )
            return;
        SW_LOG_INFO_ID( "FrameRenderer.SceneViewMode", "Scene view mode: %#", EnumNameCache::getEnumName( viewMode ) );
    }

    RenderViewMode FrameRenderer::getSceneViewMode() const
    {
        return _sceneViewMode.get();
    }

    bool FrameRenderer::initializeOffscreen( IRHIDevice* pDevice, FrameRenderer& mainRenderer, const RenderPipelineRequest& pipeline )
    {
        // 호스트는 걸지 않는다(주 렌더러의 일). PSO 저장소는 initialize 앞에 둔다 — 같은 파이프라인일 때만 함께 쓴다.
        _bOffscreenRenderer       = SW_TRUE;
        const bool bSharePipeline = pipeline._path.empty();
        if ( bSharePipeline )
            _psoManager.shareCache( mainRenderer._psoManager );
        // 설정은 주 렌더러가 든 사본이다 — 이 렌더러는 렌더 스레드에서 서므로 변수를 읽지 않는다.
        return initialize( pDevice, mainRenderer._state._pTaskManager, mainRenderer._state._settings, bSharePipeline ? mainRenderer._pipeline : pipeline,
                           mainRenderer._state._occlusionConfig );
    }

    /**
     * @struct FrameRenderer::FeatureHooks
     * @brief 렌더러 기능마다의 단계 훅 표입니다. 기능은 단계(`FrameFeaturePhase`)마다 함수 하나를 걸고, 렌더러는 단계마다 표를 차례대로 돈다(`FrameRenderer::runFeaturePhase`).
     * @details 언리얼 `FSceneViewExtension` 목록처럼 기능이 같은 단계 계약을 걸고 렌더러는 목록을 돌 뿐이다. 기능끼리 차례가 있으면 줄 차례에 기대지 않고 한 훅 안의
     *          호출 순서로 적는다(라이트 버퍼 → 실시간 프로브, `beginLightBuffer`). 렌더러의 private 칸을 읽으므로 렌더러의 안쪽 형식이다.
     */
    struct FrameRenderer::FeatureHooks
    {
        using DeviceFunction  = void ( * )( FrameRenderer& renderer, IRHIDevice& device );
        using WarmFunction    = void ( * )( FrameRenderer& renderer, vector<RHIPipelineStateDesc>& inoutListDesc );
        using UploadFunction  = void ( * )( FrameRenderer& renderer, const RHIUploadPhase& phase ); ///< 프레임 단계(그래프 앞) — 업로드 토큰을 받는다
        using ReleaseFunction = void ( * )( FrameRenderer& renderer, IRHIDevice* pDevice );

        /** @brief 기능 하나의 단계 훅입니다. 걸지 않은 단계는 nullptr 이다. */
        struct Row
        {
            DeviceFunction  _pCreateDeviceResources;
            WarmFunction    _pCollectWarmPSODescs;
            UploadFunction  _pBeginRenderFrame;
            UploadFunction  _pPreRenderFrame;
            ReleaseFunction _pReleaseDeviceResources;
            ReleaseFunction _pDiscardHistory; ///< 프레임을 넘어 쌓는 시간 누적을 버린다. 누적이 없는 기능은 nullptr
        };

        // --- 라이트 버퍼 · 볼륨 안개 · 실시간 프로브: 프로브는 라이트 버퍼(프로브 버퍼의 UAV)가 올라간 뒤에 갖춘다 ---
        // 라이트 버퍼는 뷰가 정해진 뒤에 올린다 — 뷰마다 라이트 그리드가 붙는다(주 시점과 이번 프레임에 그리는 추가 뷰).
        static void beginLightBuffer( FrameRenderer& renderer, const RHIUploadPhase& phase )
        {
            renderer.updateLightBuffer( phase );
            renderer.prepareRealtimeProbes( phase );
        }
        static void releaseLightBuffer( FrameRenderer& renderer, IRHIDevice* pDevice ) { renderer._state._lightBuffer.release( pDevice ); }
        static void releaseRainOcclusion( FrameRenderer& renderer, IRHIDevice* pDevice ) { renderer._state._rainOcclusion.release( pDevice ); }
        static void releaseVirtualShadow( FrameRenderer& renderer, IRHIDevice* pDevice ) { renderer._state._virtualShadow.release( pDevice ); }
        // 볼륨 안개는 froxel 패스 둘(뷰 그래프)이 그린다. 켤지는 패스 고르기(`prepareViewPassSceneState`)가, 지역 볼륨 버퍼는 주 시점 뷰-투영이 정해진 뒤(`uploadLocalFogVolumes`)가 올린다.
        static void releaseVolumetricFog( FrameRenderer& renderer, IRHIDevice* pDevice ) { renderer._state._localFogVolumeBuffer.release( pDevice ); }
        static void releaseRealtimeProbes( FrameRenderer& renderer, IRHIDevice* pDevice ) { renderer._state._probeUpdater.release( pDevice ); }
        static void discardRealtimeProbeHistory( FrameRenderer& renderer, IRHIDevice* /*pDevice*/ ) { renderer._state._probeUpdater.discardHistory(); }

        // --- 디바이스 자원만 쥔 기능 ---
        static void releaseLensFlare( FrameRenderer& renderer, IRHIDevice* pDevice ) { renderer._state._lensFlare.release( pDevice ); }
        static void releaseDecalBuffer( FrameRenderer& renderer, IRHIDevice* pDevice ) { renderer._state._decalBuffer.release( pDevice ); }
        static void releasePathTextures( FrameRenderer& renderer, IRHIDevice* /*pDevice*/ ) { renderer._state._pathTextures.release(); }
        static void releasePostProcessMaterials( FrameRenderer& renderer, IRHIDevice* /*pDevice*/ ) { renderer._postProcessMaterials.release(); }
        static void releaseShadowCache( FrameRenderer& renderer, IRHIDevice* pDevice ) { renderer._state._shadowCache.releaseLayer( pDevice ); }
        // 그림자 타일 표: 뷰마다의 캐스케이드가 정해진 뒤(뷰 준비) 올린다. 그림자 패스가 타일을 한 묶음으로 그릴 때 정점 셰이더가 읽는다(`FrameRecorder::drawShadowTiles`).
        static void beginShadowTileViews( FrameRenderer& renderer, const RHIUploadPhase& phase )
        {
            FrameRenderState& state = renderer._state;
            FrameShadowData::collectLocalTileViews( state._frameShadow._listLocalTile, state._listShadowTileView );
            for ( const unique_ptr<FrameViewTarget>& pView : state._listView )
            {
                pView->_cascadeTileView = FrameShadowData::appendCascadeTileViews( pView->_shadow, state._listShadowTileView );
            }
            constexpr uint32 kStride   = static_cast<uint32>( sizeof( float4x4 ) );
            const uint32     count     = static_cast<uint32>( state._listShadowTileView.size() );
            const bool       bUploaded = state._shadowTileViewBuffer.ensureCapacity( &phase.getDevice(), kStride, count, kRHIStructuredReadUsage, true, false, nullptr ) &&
                                         state._shadowTileViewBuffer.upload( phase, state._listShadowTileView.data(), count * kStride ) == RHISubmitResult::Accepted;
            // 못 올린 프레임은 표 없이 타일마다 따로 그린다(그림은 같다).
            if ( bUploaded == false )
                state._listShadowTileView.clear();
        }
        static void releaseShadowTileViews( FrameRenderer& renderer, IRHIDevice* pDevice )
        {
            renderer._state._shadowTileViewBuffer.release( pDevice );
            renderer._state._listShadowTileView.clear();
        }

        // --- PSO 서술을 든 기능 ---
        static void warmLightCookieAtlas( FrameRenderer& /*renderer*/, vector<RHIPipelineStateDesc>& inoutListDesc )
        {
            inoutListDesc.push_back( LightCookieAtlas::makeCellPSODesc() );
        }
        static void releaseLightCookieAtlas( FrameRenderer& renderer, IRHIDevice* pDevice ) { renderer._state._cookieAtlas.release( pDevice ); }
        static void createDeferredTileLighting( FrameRenderer& renderer, IRHIDevice& device ) { renderer._state._deferredTilePSOs.create( renderer._psoManager, renderer._pipelineResource, device ); }
        static void warmTextureLayerBake( FrameRenderer& /*renderer*/, vector<RHIPipelineStateDesc>& inoutListDesc )
        {
            inoutListDesc.push_back( TextureLayerBakeRequest::makePSODesc( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._shaderLayerBake.get(), constant::render::kOffscreenColorFormat ) );
        }
        static void preRenderCanvas( FrameRenderer& renderer, const RHIUploadPhase& phase )
        {
            // 캔버스의 아틀라스 텍스처, 사각형 버퍼, 렌더 텍스처 대상을 기록 전에 갖춘다(Canvas 패스와 대상 그리기는 그리기만 한다).
            renderer._state._canvasRenderer.prepareFrame( phase, renderer._state._canvasFrame, renderer._psoManager.getCache() );
        }
        // 캔버스 거울은 남고 디바이스 자원만 놓는다 — 다음 프레임의 preRenderCanvas 가 다시 올린다.
        static void releaseCanvas( FrameRenderer& renderer, IRHIDevice* pDevice ) { renderer._state._canvasRenderer.release( pDevice ); }
        static void warmParticles( FrameRenderer& renderer, vector<RHIPipelineStateDesc>& inoutListDesc )
        {
            // 입자 PSO 는 투명 패스 PSO 의 서술 위에 짓는다 — 투명 패스가 없는 파이프라인은 데울 것이 없다.
            RHIPipelineStateDesc transparentDesc{};
            if ( renderer._psoManager.getCache().tryGetDesc( renderer._psoManager.getEnginePSO( "Transparent" ), transparentDesc ) )
                inoutListDesc.push_back( VFXParticleRenderer::makePSODesc( transparentDesc, engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._shaderParticle.get() ) );
        }
        static void preRenderParticles( FrameRenderer& renderer, const RHIUploadPhase& phase )
        {
            // 입자 버퍼 · 입자 텍스처 · 입자 PSO 를 기록 전에 갖춘다(투명 패스는 그리기만 한다).
            FrameRenderState& state = renderer._state;
            state._particleRenderer.ensurePSO( renderer._psoManager, state._gpuScene.getParticleBatches().empty() == false );
            state._particleRenderer.prepareFrame( phase, state._gpuScene.getParticleBatches(), vector_reference<const uint32>( state._gpuScene.getParticleOrder() ), state._gpuScene.getVFXMeshEmitters(),
                                                  vector_reference<const VFXGPUParticleSortJob>( state._gpuScene.getGPUParticleSortJobs() ), state._gpuScene.getGPUParticleOrderCount(),
                                                  renderer._passExecutor.getFramePassRecorder().makeVFXSimulationInput() );
        }
        static void releaseParticles( FrameRenderer& renderer, IRHIDevice* pDevice ) { renderer._state._particleRenderer.release( pDevice ); }
        static void warmStrandHair( FrameRenderer& renderer, vector<RHIPipelineStateDesc>& inoutListDesc )
        {
            // 가닥 머리카락 PSO 는 불투명 패스 PSO 의 서술 위에 짓는다(디퍼드는 ForwardOnlyOpaque).
            RHIPipelineStateDesc opaqueDesc{};
            const bool           bHasOpaqueDesc = renderer._psoManager.getCache().tryGetDesc( renderer._psoManager.getEnginePSO( "ForwardOpaque" ), opaqueDesc ) ||
                                                  renderer._psoManager.getCache().tryGetDesc( renderer._psoManager.getEnginePSO( "ForwardOnlyOpaque" ), opaqueDesc );
            if ( bHasOpaqueDesc )
                inoutListDesc.push_back( StrandHairRenderer::makePSODesc( opaqueDesc, engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._shaderStrandHair.get() ) );
            for ( const RenderGraphPassDesc& pass : renderer._pipelineResource.getDesc()._listPass )
            {
                const bool           bDepthPass = RenderPassTypeInfo::find( pass._type ).shouldDrawStrandHairDepth();
                RHIPipelineStateDesc passDesc{};
                if ( bDepthPass && renderer._psoManager.getCache().tryGetDesc( renderer._psoManager.getPassPSO( pass ), passDesc ) )
                    inoutListDesc.push_back( StrandHairRenderer::makeDepthPSODesc( passDesc, engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._shaderStrandHairDepth.get() ) );
            }
        }
        static void preRenderStrandHair( FrameRenderer& renderer, const RHIUploadPhase& phase )
        {
            // 그룸 버퍼 · PSO 를 기록 전에 갖춘다. 끄면 그룸이 없는 것과 같아 버퍼를 놓는다.
            FrameRenderState& state = renderer._state;
            if ( state._settings._bStrandHair == SW_FALSE )
                state._listFrameStrandHair.clear();
            state._strandHairRenderer.ensurePSO( renderer._psoManager, renderer._pipelineResource.getDesc()._listPass, state._listFrameStrandHair.empty() == false );
            state._strandHairRenderer.prepareFrame( phase, state._listFrameStrandHair, state._materialGlobals._arrValue[MaterialGlobal::Environment]._w, state._materialGlobals._arrValue[MaterialGlobal::Wind] );
        }
        static void releaseStrandHair( FrameRenderer& renderer, IRHIDevice* pDevice ) { renderer._state._strandHairRenderer.release( pDevice ); }
        // 물 잔물결 층 — 걸음은 패킷을 받을 때 정했다(`WaterRippleRenderer::beginFrame`). 여기서는 버퍼 · 텍스처를 갖추고 원천을 올린다.
        static void preRenderWaterRipple( FrameRenderer& renderer, const RHIUploadPhase& phase ) { renderer._state._waterRipple.prepareFrame( phase ); }
        static void releaseWaterRipple( FrameRenderer& renderer, IRHIDevice* pDevice ) { renderer._state._waterRipple.release( pDevice ); }

        // clang-format off
        static constexpr Row kArrRow[] = {
            { nullptr,                    nullptr,              &beginLightBuffer,    nullptr,             &releaseLightBuffer, nullptr }, // LightBuffer
            { nullptr,                    nullptr,              nullptr,              nullptr,             &releaseRainOcclusion, nullptr }, // RainOcclusion
            { nullptr,                    nullptr,              nullptr,              nullptr,             &releaseVirtualShadow, nullptr }, // VirtualShadow
            { nullptr,                    nullptr,              nullptr,              nullptr,             &releaseVolumetricFog, nullptr }, // VolumetricFog
            { nullptr,                    nullptr,              nullptr,              nullptr,             &releaseRealtimeProbes, &discardRealtimeProbeHistory }, // RealtimeProbes(갖추기는 beginLightBuffer)
            { nullptr,                    nullptr,              nullptr,              nullptr,             &releaseLensFlare, nullptr }, // LensFlare
            { nullptr,                    nullptr,              nullptr,              nullptr,             &releaseDecalBuffer, nullptr }, // DecalBuffer
            { nullptr,                    &warmLightCookieAtlas, nullptr,             nullptr,             &releaseLightCookieAtlas, nullptr }, // LightCookieAtlas
            { nullptr,                    nullptr,              nullptr,              nullptr,             &releasePathTextures, nullptr }, // PathTextures
            { nullptr,                    nullptr,              nullptr,              nullptr,             &releasePostProcessMaterials, nullptr }, // PostProcessMaterials
            { nullptr,                    nullptr,              nullptr,              nullptr,             &releaseShadowCache, nullptr }, // ShadowCache
            { nullptr,                    nullptr,              &beginShadowTileViews, nullptr,            &releaseShadowTileViews, nullptr }, // ShadowTileViews
            { &createDeferredTileLighting, nullptr,             nullptr,              nullptr,             nullptr, nullptr }, // DeferredTileLighting
            { nullptr,                    &warmTextureLayerBake, nullptr,             nullptr,             nullptr, nullptr }, // TextureLayerBake
            { nullptr,                    nullptr,              nullptr,              &preRenderCanvas,    &releaseCanvas, nullptr }, // Canvas
            { nullptr,                    &warmParticles,       nullptr,              &preRenderParticles, &releaseParticles, nullptr }, // Particles
            { nullptr,                    &warmStrandHair,      nullptr,              &preRenderStrandHair, &releaseStrandHair, nullptr }, // StrandHair
            { nullptr,                    nullptr,              nullptr,              &preRenderWaterRipple, &releaseWaterRipple, nullptr }, // WaterRipple
        };
        // clang-format on
    };

    void FrameRenderer::runFeaturePhase( FrameFeaturePhase phase, IRHIDevice* pDevice )
    {
        if ( phase == FrameFeaturePhase::ReleaseDeviceResources || phase == FrameFeaturePhase::DiscardHistory )
        {
            for ( const FeatureHooks::Row& row : FeatureHooks::kArrRow )
            {
                const FeatureHooks::ReleaseFunction pHook = phase == FrameFeaturePhase::DiscardHistory ? row._pDiscardHistory : row._pReleaseDeviceResources;
                if ( pHook != nullptr )
                    pHook( *this, pDevice );
            }
            return;
        }
        if ( pDevice == nullptr )
            return;
        if ( phase == FrameFeaturePhase::CollectWarmPSODescs )
        {
            // 처음 그리는 프레임에 쓸 PSO 를 빌더 스레드에 미리 맡긴다 — 그 프레임이 만드는 중이라 비지 않는다.
            vector<RHIPipelineStateDesc> listWarm;
            for ( const FeatureHooks::Row& row : FeatureHooks::kArrRow )
            {
                if ( row._pCollectWarmPSODescs != nullptr )
                    row._pCollectWarmPSODescs( *this, listWarm );
            }
            _psoManager.warmGlobalPSOs( listWarm, "feature" );
            return;
        }
        // 프레임 단계는 업로드 토큰을 받는 쪽(`runFrameFeaturePhase`)이다. 여기 오면 부른 쪽의 결함이다.
        SW_ASSERT( phase == FrameFeaturePhase::CreateDeviceResources );
        for ( const FeatureHooks::Row& row : FeatureHooks::kArrRow )
        {
            if ( row._pCreateDeviceResources != nullptr )
                row._pCreateDeviceResources( *this, *pDevice );
        }
    }

    void FrameRenderer::runFrameFeaturePhase( FrameFeaturePhase phase, const RHIUploadPhase& uploadPhase )
    {
        SW_ASSERT( phase == FrameFeaturePhase::BeginRenderFrame || phase == FrameFeaturePhase::PreRenderFrame );
        for ( const FeatureHooks::Row& row : FeatureHooks::kArrRow )
        {
            const FeatureHooks::UploadFunction pHook = phase == FrameFeaturePhase::BeginRenderFrame ? row._pBeginRenderFrame : row._pPreRenderFrame;
            if ( pHook != nullptr )
                pHook( *this, uploadPhase );
        }
    }
} // namespace sw
