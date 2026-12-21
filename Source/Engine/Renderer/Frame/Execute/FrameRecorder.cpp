/**
 * @file FrameRecorder.cpp
 * @brief 렌더 그래프 패스 실행기의 그래프 짓기와 제출입니다 — 수명, 커맨드 리스트 준비 · 제출, 뷰별 그래프(주 시점 · 추가 뷰), 뷰 엔진 상수, 첨부 조회,
 *        콜백 묶기 · 트랜지언트 앨리어싱 계획, 그래프 콜백, 그래프 뒤 NaN 감시.
 * @details 한 클래스를 세 TU 로 나눈다 — 패스 종류마다의 기록은 `FrameRecorderPasses.cpp`, 렌더 패스 열기와 씬 드로우는 `FrameRecorderDraw.cpp`
 *          (언리얼 `DeferredShadingRenderer.cpp` 와 패스별 `*Rendering.cpp` 나눔과 같다). 프레임 패스의 실행은 `FramePassRecorder`, HZB 짓기 · 가림 판정은 `HZBOcclusion` 이 맡는다.
 */
#include "pch.h"

#include "Engine/Renderer/Frame/Execute/FrameRecorder.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/EnumUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/array.h"
#include "Core/Container/string.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Serialization/ByteOrderCodec.h"
#include "Core/String/formatString.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Graphics/Debug/GPUBreadcrumbs.h"
#include "Engine/Graphics/Debug/GPUPixelInspectorSubsystem.h"
#include "Engine/Graphics/Material/Material.h"
#include "Engine/Graphics/Material/MaterialInstance.h"
#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Graphics/Mesh/MeshCache.h"
#include "Engine/Graphics/Mesh/PrimitiveMeshBuilder.h"
#include "Engine/Graphics/RHI/Diagnostics/IBindlessIndexValidator.h"
#include "Engine/Graphics/RHI/IRHICommandList.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/RHIBufferTransition.h"
#include "Engine/Graphics/RHI/RHIDrawIndexedIndirectCommand.h"
#include "Engine/Graphics/RHI/RHIFormatInfo.h"
#include "Engine/Graphics/RHI/RHIMeshVertexStreams.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingLayout.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Graphics/Texture/Texture2D.h"
#include "Engine/Graphics/Texture/TextureCache.h"
#include "Engine/Graphics/Texture/TextureLayerBakeRequest.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Renderer/Debug/RenderDebugRegistrySubsystem.h"
#include "Engine/Renderer/Extension/FrameExtensionHost.h"
#include "Engine/Renderer/Extension/IRenderExtension.h"
#include "Engine/Renderer/Extension/RenderExtensionRegistrySubsystem.h"
#include "Engine/Renderer/Frame/AttachmentNames.h"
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
#include "Engine/Renderer/Frame/Timeline/GPUTimestampSlotLayout.h"
#include "Engine/Renderer/Lighting/ShadowFilter.h"
#include "Engine/Renderer/Pipeline/GBufferLayout.h"
#include "Engine/Renderer/Pipeline/RenderPassKindInfo.h"
#include "Engine/Renderer/Pipeline/RenderPipelineAsset.h"
#include "Engine/Visual/Component/MeshComponent.h"

#include "Foundation/Reflection/HasStaticType.h"

namespace sw
{
    // PassCB g_DisplayOutput 의 y(톤 곡선) · w(화면 버퍼)는 열거 값 그대로 간다 — 셰이더 번호(binding_slots.hlsli)와 어긋나면 여기서 컴파일이 멈춘다.
    static_assert( static_cast<uint32>( RenderViewScreenBuffer::None ) == SW_SCREEN_BUFFER_NONE && static_cast<uint32>( RenderViewScreenBuffer::AmbientOcclusion ) == SW_SCREEN_BUFFER_AMBIENT_OCCLUSION );
    static_assert( static_cast<uint32>( RenderViewScreenBuffer::Velocity ) == SW_SCREEN_BUFFER_VELOCITY && static_cast<uint32>( RenderViewScreenBuffer::PreTonemapHDRColor ) == SW_SCREEN_BUFFER_PRE_TONEMAP_HDR_COLOR );
    static_assert( static_cast<uint32>( RenderViewScreenBuffer::ExposureFalseColor ) == SW_SCREEN_BUFFER_EXPOSURE_FALSE_COLOR );
    static_assert( static_cast<uint32>( ToneCurve::Reinhard ) == SW_TONE_CURVE_REINHARD && static_cast<uint32>( ToneCurve::ACES ) == SW_TONE_CURVE_ACES );
    static_assert( static_cast<uint32>( ToneCurve::Agx ) == SW_TONE_CURVE_AGX && static_cast<uint32>( ToneCurve::LUT ) == SW_TONE_CURVE_LUT );

    namespace
    {
        /// 블룸 세기(y) · 무릎(z)의 고정 값입니다. 문턱(x) · 산란(w)은 뷰의 후처리 값이 채운다.
        constexpr float4 kDefaultBloomParams{ 0.0f, 0.65f, 0.25f, 0.0f };

        /**
         * @brief 장벽 누락 찾기(`-gv_serializePasses`)가 패스마다 거는 전역 장벽입니다. `IRHICommandList::fullBarrier` 는 개발 구성에만 있다.
         * @details 템플릿이라 `SW_DEV_ONLY_FUNCTION` 이 배포에서 nullptr 일 때 만들어지지 않는다(본문의 호출이 배포 구성에서 검사되지 않는다 — `ConfigSubsystem::reloadFromSource` 와 같은 꼴).
         */
        template <typename TCommandList>
        void issueFullBarrier( IRHICommandList& cmd )
        {
            static_cast<TCommandList&>( cmd ).fullBarrier();
        }
        /// 피사계 심도 착란원 반지름의 상한(px)입니다. depth_of_field.hlsl 의 탭 16 개가 이 반지름 안에 퍼지므로, 더 키우면 탭 사이가 벌어져 고리 무늬가 보인다.
        constexpr float32 kMaxDepthOfFieldRadiusPixels = 8.0f;
        /// 센서 높이(mm, `CameraDepthOfFieldValues::_sensorHeight`)를 m 로 바꾸는 비율입니다.
        constexpr float32 kMillimetersPerMeter = 1000.0f;

        /**
         * @brief 뷰 패스의 첨부 접근 하나를 @p inoutListAccess 에 더합니다. 이미 있는 첨부면 쓰기 접근만 덮는다 — 한 첨부를 읽고 쓰는 패스는 쓰기 하나다
         *        (그래프가 레벨에서 하던 합치기와 같고, 접근 판 `addPass` 는 한 패스 한 자원 한 접근이다).
         */
        void addAttachmentAccess( vector<RenderGraphResourceAccess>& inoutListAccess, hashed_string name, RenderGraphAccess access )
        {
            for ( RenderGraphResourceAccess& existing : inoutListAccess )
            {
                if ( existing._resource != name )
                    continue;
                if ( isRenderGraphWriteAccess( access ) )
                    existing._access = access;
                return;
            }
            inoutListAccess.push_back( RenderGraphResourceAccess{ name, access, RenderGraphViewableKind::Texture } );
        }
    } // namespace

    FrameRecorder::~FrameRecorder() = default;

    FrameRecorder::FrameRecorder( IRHIDevice* const& pDevice, const RenderPipelineAsset& pipeline, FrameRenderState& state, FramePSOManager& psoManager,
                                  FrameAutoExposure& autoExposure, FrameUpscale& upscale, FrameFog& fog, FrameExtensionHost& extensionHost, IFrameCapture* pCapture,
                                  FrameDisplayEncode& displayEncode )
        : _pDevice{ pDevice }
        , _pipelineResource{ pipeline }
        , _state{ state }
        , _psoManager{ psoManager }
        , _autoExposure{ autoExposure }
        , _upscale{ upscale }
        , _fog{ fog }
        , _extensionHost{ extensionHost }
        , _pCapture{ pCapture }
        , _displayEncode{ displayEncode }
        , _framePassRecorder{ pDevice, state, psoManager }
        , _frameGraphContext{}
        , _pActiveView{ &state.getMainView() }
        , _pMainView{ &state.getMainView() }
        , _pCommandOwnerDevice{ nullptr }
        , _frameCommand{}
        , _asyncComputeCommand{}
        , _pCmd{ nullptr }
        , _passContextSlots{}
        , _graphContext{}
        , _frameEndCommandList{}
        , _pLastSwapchainWriter{ nullptr }
        , _pMainOutputCanvasView{ nullptr }
        , _frameArena{}
        , _pendingPSOBatchCount{ 0 }
        , _fallbackPSOBatchCount{ 0 }
        , _baseFallbackPSOBatchCount{ 0 }
        , _disabledInputRoleMask{ 0 }
        , _bHasExecutedDepthPrepass{ 0 }
    {
        _pDebugChecks = IRenderDebugChecks::create(); // 개발 도구가 등록한 만들기 함수가 없으면(배포 · 전용 서버) 비어 있다
    }

    void FrameRecorder::ensureResources()
    {
        _framePassRecorder.ensureResources();
        if ( _pDebugChecks != nullptr && _pDebugChecks->initializeNanCheck( _pDevice ) == false )
            reportFatalError( "The NaN check is on but its counters could not be created - see the log above" );
    }

    void FrameRecorder::releaseResources()
    {
        _framePassRecorder.releaseResources();
        if ( _pDebugChecks != nullptr )
            _pDebugChecks->release( _pDevice );
        _frameEndCommandList.reset();
    }

    void FrameRecorder::clearDevice()
    {
        // 리소스 상태 추적은 이름에서 상태를 찾는 구조라 디바이스가 바뀌어도 살아남는다. 새 디바이스의 텍스처는 다시 Undefined 다.
        // 지우지 않으면 첫 프레임이 "이미 렌더 타깃 상태" 로 믿고 배리어를 건너뛴다.
        _graphContext.reset();
        _frameGraphContext.reset();
        _frameCommand.reset();
        _asyncComputeCommand.reset();
        _frameEndCommandList.reset();
        _pCommandOwnerDevice = nullptr;
        _pCmd                = nullptr;
    }

    void FrameRecorder::resetViewRecordState()
    {
        resetClearedAttachments();
        _bHasExecutedDepthPrepass.store( 0 );
    }

    bool FrameRecorder::prepareCommandList( IRHIDevice* pDevice, [[maybe_unused]] const utf8* pCallerName )
    {
        if ( _frameCommand && _pCommandOwnerDevice != pDevice )
        {
            // 리스트는 만든 디바이스의 것이다. 뷰마다의 리스트도 함께 버린다.
            _frameCommand.reset();
            _asyncComputeCommand.reset();
            for ( unique_ptr<FrameViewTarget>& pView : _state._listView )
            {
                pView->_commandList.reset();
            }
        }

        if ( _frameCommand == nullptr )
            _frameCommand = pDevice->createCommandList();

        _pCommandOwnerDevice = pDevice;
        _pCmd                = _frameCommand.get();

        if ( _pCmd == nullptr )
        {
            SW_LOG_ERROR_ONCE_ID( "FrameRecorder.CreateCommandListReturnedNull", "%#: createCommandList returned null", pCallerName );
            return false;
        }

        return true;
    }

    bool FrameRecorder::isDrawMergeEnabled() const
    {
        return _state._settings._bDrawMerge != SW_FALSE;
    }

    bool FrameRecorder::submitGraph( IRHIDevice* pDevice )
    {
        // 패스 컨텍스트 슬롯은 병렬 기록 전에 맞춘다. 기록 중에 늘리면 워커끼리 경합한다.
        const size_t passCount = _pipelineResource.getDesc()._listPass.size() + _extensionHost.getPasses().size(); // XML 패스 + 모듈 확장 패스(칸 = 그래프 패스 번호)
        _passContextSlots.ensureCount( passCount );
        _frameArena.reset(); // 앞 프레임의 아레나 목록(`FrameAllocator`)은 모두 사라졌다(기록 지역 목록만 잡는다)
        _graphTransitionCount = 0;

        _pCmd->beginCommandList();
        _pendingPSOBatchCount.store( 0, std::memory_order_relaxed );
        _fallbackPSOBatchCount.store( 0, std::memory_order_relaxed );
        _baseFallbackPSOBatchCount.store( 0, std::memory_order_relaxed );

        // 프레임의 첫 GPU 명령 위치다(Shipping 포함 — 자동 렌더 배율의 입력). 패스 시간 합과 이 값의 차이가 "패스 밖의 GPU 시간"(컴퓨트
        // 프리패스, 업로드, 배리어)이다. 쓸지는 시계가 정한다(`GPUFrameClock::readBack`).
        _state._gpuFrameClock.writeFrameBegin( *_pCmd );
        // 프레임 업로드 단계 — 파이프라인 XML 의 패스가 아니라 실행기가 첫 리스트 맨 앞에 고정으로 기록한다(언리얼 RDG 초기 업로드 · 유니티 SRP 프레임 시작 CommandBuffer).
        // 정점 풀의 GPU 복사가 여기 든다 — 어느 파이프라인이든 그리기보다 먼저 풀이 채워진다(R-15).
        // 시작하지 못한 프레임은 여기 오지 않는다(`RenderThread::executeFrameBody` · `SceneCapture` 가 그리지 않는다).
        SW_ASSERT( pDevice->isFrameStarted() );
        _state._gpuScene.recordFrameUploads( *_pCmd, *pDevice );
        // 실시간 프로브의 복셀 칠하기가 읽을 위치 흐름의 GPU 복사도 같은 단계다.
        _state._probeUpdater.recordUploads( *_pCmd );
        // 셋업이 새로 만든 화면 대상(HDR 의 두 RT)도 이 단계에서 비운다. 화면 쓰기는 Load 로 연다.
        _displayEncode.recordPendingClear( *_pCmd );
        // 개발 검사(정점 대조 · RHI 계약)는 우편함이 있는 주 렌더러만 든다. 개발 도구를 짓지 않은 구성은 `create` 가 비어 늘 건너뛴다.
        if ( _state._pRenderDebug != nullptr )
        {
            if ( _pDebugChecks != nullptr )
                _pDebugChecks->recordAfterFrameUploads( *_pCmd, *pDevice, _state._gpuScene, *_state._pRenderDebug );
        }
#if SW_PROFILE_COMPILED
        // 프레임 그래프 구간은 프로파일러 기록 중일 때만 쓴다. 게이트는 패스 타임스탬프와 같다(`onGraphPassExecute`).
        const bool bWriteGPUTime = _state._gpuPassTimeline.isRecording() && GPUTimestampSlotLayout::kComputeEnd < pDevice->getTimestampSlotCount();
        if ( bWriteGPUTime )
            _pCmd->writeTimestamp( GPUTimestampSlotLayout::kComputeBegin );
#endif

        // 프레임 그래프(파이프라인 XML 의 `_listFramePass`) — 깊이 히스토리 · 입자 · 변형 · 컬링 · 라이트 그리드 등, 이번 프레임에 그리는 모든 뷰의 몫이다.
        // 순서는 XML 의 자원 읽기 · 쓰기가 정한다. 앞 프레임들의 셰이더 assert · NaN 기록이 도착했으면 로그로 낸다(몇 프레임 늦다).
        if ( _pDebugChecks != nullptr )
            _pDebugChecks->pollNanCheck();
        recordFrameGraph( pDevice );
        drawRainOcclusion(); // 컬링 뒤 · 모든 뷰 앞 — 이번 프레임의 뷰가 같은 맵을 읽는다
        // 월드 공간 UI 의 렌더 텍스처다. 장면 뷰가 그 텍스처를 읽기 전에 먼저 제출하는 프리패스 리스트(같은 큐)로 그린다.
        _state._canvasRenderer.drawTargets( *_pCmd, _state._canvasFrame, _psoManager.getCache() );
        // 2D 빛 쿠키 아틀라스 — 새로 칸을 받은 쿠키만 그 칸에 그린다. 빛 받는 스프라이트 패스가 읽기 전에 같은 프리패스 리스트에서 끝난다.
        drawLightCookieAtlas();
        // UV 공간 층 굽기(피부 화장 · 문신 · 번짐) — 구운 텍스처를 머티리얼이 읽기 전에 같은 프리패스 리스트에서 끝난다.
        drawTextureLayerBakes();

#if SW_PROFILE_COMPILED
        if ( bWriteGPUTime )
            _pCmd->writeTimestamp( GPUTimestampSlotLayout::kComputeEnd );
#endif

        // 프리패스 리스트를 먼저 닫아 큐에 낸다. 뷰마다의 리스트와 병렬 패스 리스트보다 인다이렉트 인자 준비가 GPU 타임라인에서 먼저 끝나게 하려는 것이다
        // (같은 큐의 ExecuteCommandLists 호출 순서가 곧 실행 순서다).
        pDevice->executeCommandList( _pCmd->closeCommandList() );
        _pCmd = nullptr;

        // 주 시점이 읽는 렌더 텍스처(CCTV 모니터)를 먼저 그린다. 주 시점의 패스 시드는 추가 뷰가 덮어쓰므로 보존해 둔다.
        // 시드 사본은 값 목록 · 레지스트리를 통째로 복사한다 — 그릴 추가 뷰가 없는 프레임(대부분)은 세 번 모두 건너뛴다.
        // 그릴 뷰는 프레임 그래프 기록(컬링이 준비 못 한 뷰를 뺀다)이 끝나면 정해지고 이 사이에 바뀌지 않는다.
        const bool bHasExtraView = hasExtraViewToRender();
        if ( bHasExtraView )
            _state._mainSeedScratch = _state._frameContext;
        renderExtraViewsOfKind( pDevice, RenderViewOutputKind::RenderTexture );
        // 주 시점의 시드와 클리어 기록으로 돌아온다(추가 뷰가 자기 값을 덮어썼다).
        if ( bHasExtraView )
            _state._frameContext = _state._mainSeedScratch;
        _bHasExecutedDepthPrepass.store( 0 );

        // 주 출력의 캔버스는 주 출력에 마지막으로 그리는 뷰가 그린다. 화면 사각형 뷰는 주 시점 뒤에 겹치므로, 주 시점이 그리면 그 뷰가 UI 를 덮는다.
        _pMainOutputCanvasView = &_state.getMainView();
        for ( const unique_ptr<FrameViewTarget>& pView : _state._listView )
        {
            if ( pView->_bRenderThisFrame == SW_TRUE && pView->_outputKind == RenderViewOutputKind::ScreenRect )
                _pMainOutputCanvasView = pView.get();
        }

        const bool bOk = executeMainGraph( pDevice );
        // 그래프가 끝난 주 시점의 패스 출력을 NaN · Inf 감시 컴퓨트로 훑는다(진단 정책이 NaN 감시를 켰을 때만).
        scanPassOutputsForNan( pDevice );

        // 화면 사각형 뷰(분할 화면, PiP)는 주 시점 위에 겹친다.
        renderExtraViewsOfKind( pDevice, RenderViewOutputKind::ScreenRect );
        // 호스트 타깃 뷰(에디터 씬 뷰)는 자기 RT 에 그린다. 이번 프레임에 그린 렌더 텍스처(CCTV)를 읽을 수 있도록 마지막에 그린다.
        renderExtraViewsOfKind( pDevice, RenderViewOutputKind::ViewportTarget );
        if ( bHasExtraView )
            _state._frameContext = _state._mainSeedScratch;
        writeFrameEndTimestamp( pDevice );
        // 다음 프레임의 깊이 히스토리가 이번 프레임의 장면 깊이와 짝이 되도록 뷰-투영을 적는다.
        _framePassRecorder.rememberDepthHistoryViews();
        // 그래프가 낸 전이 수 — 손 전이를 그래프로 옮기는 단계(렌더 그래프 접근 핸들 ②)마다 이 수가 늘지 않아야 한다.
        SW_PROFILE_COUNT( "RT.Graph.transitions", _graphTransitionCount );
        return bOk;
    }

    void FrameRecorder::writeFrameEndTimestamp( IRHIDevice* pDevice )
    {
        // 마지막 패스가 어느 리스트(병렬 레벨 · 추가 뷰)에서 끝나든 그 뒤에 제출되는 작은 리스트 하나에 끝 시각을 쓴다(같은 큐는 제출 순서로 실행된다).
        if ( _state._gpuFrameClock.isWritingFrame() == false )
            return;
        if ( _frameEndCommandList == nullptr )
            _frameEndCommandList = pDevice->createCommandList();
        IRHICommandList* pCmd = _frameEndCommandList.get();
        if ( pCmd == nullptr )
            return;
        pCmd->beginCommandList();
        _state._gpuFrameClock.writeFrameEnd( *pCmd );
        pDevice->executeCommandList( pCmd->closeCommandList() );
    }

    bool FrameRecorder::hasExtraViewToRender() const
    {
        for ( size_t viewIndex = FrameRenderState::kFirstExtraViewIndex; viewIndex < _state._listView.size(); ++viewIndex )
        {
            if ( _state._listView[viewIndex]->_bRenderThisFrame != SW_FALSE )
                return true;
        }
        return false;
    }

    uint32 FrameRecorder::renderExtraViewsOfKind( IRHIDevice* pDevice, RenderViewOutputKind outputKind )
    {
        uint32 renderedCount = 0;
        for ( size_t viewIndex = FrameRenderState::kFirstExtraViewIndex; viewIndex < _state._listView.size(); ++viewIndex )
        {
            FrameViewTarget& view = *_state._listView[viewIndex];
            if ( view._bRenderThisFrame == SW_FALSE || view._outputKind != outputKind )
                continue;
            renderExtraView( pDevice, view );
            ++renderedCount;
        }
        return renderedCount;
    }

    void FrameRecorder::prepareShadowCacheLayerResource()
    {
        // 그림자 캐시 층은 기록 전에 만든다 — 패스 기록(병렬 레벨) 안에서 텍스처를 등록하면 자원 표를 바꿔 디바이스가 멈춘다(`requireRegistryMutableNow`).
        // 아틀라스는 점광 · 스폿 그림자 패스(깊이 첨부가 LocalShadowMap 역할)의 깊이 첨부다(첨부 풀이 이미 잡았다). 같은 형식 · 크기면 아무것도 하지 않는다.
        ShadowCache& cache = _state._shadowCache;
        if ( cache.usesCacheLayer() == false )
            return;
        const RenderGraphPassDesc* const pLocalShadowPass = _pipelineResource.findShadowPassByDepthRole( EngineTextureRole::LocalShadowMap );
        if ( pLocalShadowPass == nullptr )
            return;
        const TransientAttachmentPool::Attachment& atlas = findTransientAttachment( pLocalShadowPass->_depthAttachment );
        if ( atlas._texture != nullptr )
            (void)cache.ensureLayer( _pDevice, atlas._format, atlas._width ); // 실패하면 패스가 층 없음을 보고 캐시 없이 다 그린다
    }

    bool FrameRecorder::executeMainGraph( IRHIDevice* pDevice )
    {
        prepareShadowCacheLayerResource();
        registerViewResources( _state.getMainView() );
        _state._engineCbRing.beginView(); // 주 시점의 첫 패스가 제 ViewCB 를 올린다(앞서 그린 추가 뷰의 것을 쓰지 않는다)
        const IRHIDevice::PassRecordingScope recordingScope{ *pDevice };
        // 병렬 기록이 가능하면(백엔드 capability, TaskSubsystem, 레벨이 나올 만큼 컴파일된 그래프) 레벨마다 여러 리스트로 기록한다.
        // 첫 프레임처럼 그래프가 아직 컴파일되지 않았으면(getCompiledPassCount() 가 0 이면) 직렬 경로로 간다.
        // 상수 슬롯 수를 아직 재지 않았어도 직렬이다 — 병렬 기록은 슬롯을 늘릴 수 없어 잰 수의 두 배를 미리 붙여 두고 그린다(`EngineConstantRing::reserveForRecording`).
        const bool bCanRunParallel = _state._pTaskManager != nullptr &&
                                     pDevice->getCapabilities()._bParallelCommandRecording != SW_FALSE &&
                                     _state._graph.getCompiledPassCount() > 1 && _state._engineCbRing.hasMeasuredFrame();
        if ( bCanRunParallel )
            return _state._graph.executeParallel( _graphContext, *_state._pTaskManager, *pDevice );

        // 직렬 경로도 그래프가 추론한 배리어를 쓴다. 패스가 기록하는 리스트와 같은 것을 넘긴다.
        if ( _state.getMainView()._commandList == nullptr )
            _state.getMainView()._commandList = pDevice->createCommandList();
        IRHICommandList* pMainCommand = _state.getMainView()._commandList.get();
        if ( pMainCommand == nullptr )
            return false;
        // 직렬 경로도 그래프가 패스 문맥에 이 리스트를 싣는다(`RenderGraph::execute` — 병렬과 같은 `recordPassBody`).
        pMainCommand->beginCommandList();
        const bool bOk = _state._graph.execute( _graphContext, pMainCommand );
        pDevice->executeCommandList( pMainCommand->closeCommandList() );
        return bOk;
    }

    void FrameRecorder::renderExtraView( IRHIDevice* pDevice, FrameViewTarget& view )
    {
        if ( view._commandList == nullptr )
            view._commandList = pDevice->createCommandList();
        IRHICommandList* pCmd = view._commandList.get();
        if ( pCmd == nullptr )
            return;

        // 주 시점의 시드에서 출발해 이 뷰의 것(뷰-투영 · 풀 크기 · 플래그 · 컬링 칸 · 방향광 그림자)만 덮어쓴다. 라이트 목록과 점광 · 스폿 그림자는 프레임 공통이다.
        _pActiveView         = &view;
        _state._frameContext = _state._mainSeedScratch;
        applyViewProjection( _state._frameContext, view, view._cullInput._viewProj );
        applyViewEngineConstants( _state._frameContext, view );
        applyViewShadowConstants( _state._frameContext, view._shadow );
        _state._frameContext._cullViewIndex = view._cullSlot;
        resetClearedAttachments();
        _bHasExecutedDepthPrepass.store( 0 );
        prepareShadowCacheLayerResource(); // 주 시점보다 먼저 그리는 뷰도 있다 — 층은 기록 전에
        registerViewResources( view );
        _state._engineCbRing.beginView(); // 이 뷰의 첫 패스가 제 ViewCB(뷰-투영 · 카메라 후처리)를 올린다

        const IRHIDevice::PassRecordingScope recordingScope{ *pDevice };
        pCmd->beginCommandList();
        if ( _state._graph.execute( _graphContext, pCmd ) == false )
            SW_LOG_ERROR_ONCE_ID( "FrameRecorder.RenderGraphCouldNot", "Render graph could not run for an extra view (cycle or compile failure)" );
        // 렌더 텍스처는 이어서 주 시점의 머티리얼이, 호스트 타깃은 에디터 UI 가 읽는다 — 읽기 상태로 돌려 둔다(DX11 은 RTV 슬롯에서 뗀다).
        if ( view._outputKind == RenderViewOutputKind::RenderTexture && view._pOutputTexture != nullptr )
            pCmd->prepareTextureForShaderRead( view._pOutputTexture->getHandle() );
        else if ( view._outputKind == RenderViewOutputKind::ViewportTarget && view._viewportTarget != nullptr )
            pCmd->prepareTextureForShaderRead( view._viewportTarget );
        pDevice->executeCommandList( pCmd->closeCommandList() );

        _pActiveView = &_state.getMainView();
    }

    bool FrameRecorder::shouldDrawBatchInPass( const MaterialPassFilter& filter, const GPUMeshBatch& batch, const GPUMeshBatchBinding& binding ) const
    {
        // 변형 풀이 받지 못한 메시(상한 초과 · 버퍼 실패)는 어느 패스에서도 그리지 않는다 — 바인드 · 레스트 포즈로 대신 그리지 않는다(풀이 오류를 남겼다).
        if ( binding._bDeformRefused != SW_FALSE )
            return false;
        if ( filter.isEmpty() )
            return true;
        const GPUShaderPermutation* pPermutation =
            ( batch._shaderPermutation == kInvalidShaderPermutation ) ? nullptr : _state._gpuScene.findShaderPermutation( batch._shaderPermutation );
        return filter.shouldDraw( pPermutation != nullptr ? &pPermutation->_listDefine : nullptr );
    }

    bool FrameRecorder::shouldDrawCasterBatch( ShadowCasterFilter filter, const GPUMeshBatch& batch )
    {
        const bool bStatic = batch._bStaticShadowCaster != SW_FALSE;
        return filter == ShadowCasterFilter::All || ( filter == ShadowCasterFilter::StaticOnly ) == bStatic;
    }

    bool FrameRecorder::shouldDrawHighlightBatch( uint8 passHighlightStyles, const GPUMeshBatch& batch )
    {
        return passHighlightStyles == 0u || ( batch._highlightStyleMask & passHighlightStyles ) != 0u;
    }

    float32 FrameRecorder::computeTextureMipBias( uint32 renderHeight, uint32 outputHeight )
    {
        const bool bNoScale = renderHeight == 0 || outputHeight == 0 || renderHeight == outputHeight;
        if ( bNoScale )
            return 0.0f;
        return MathUtil::log2( static_cast<float32>( renderHeight ) / static_cast<float32>( outputHeight ) );
    }

    void FrameRecorder::applyViewShadowConstants( FramePassContext& context, const ViewShadowData& shadow ) const
    {
        const EngineConstantNames& names = engineConstantNames();
        context._passValues.setMatrix( names.get( EngineConstant::LightViewProj ), shadow._lightViewProj );
        // 그림자 패스는 루트 상수 행렬로 투영한다(binding.hlsli View::getViewProjection) — 타일을 그리지 않는 그리기는 기준 볼륨 그대로다.
        context._drawRoot._matrix = shadow._lightViewProj;
        context._passValues.setFloat4( names.get( EngineConstant::ShadowParams ), shadow._shadowParams );
        context._passValues.setFloat4( names.get( EngineConstant::ShadowCascadeLayout ), shadow._cascadeLayout );
        for ( uint32 cascadeIndex = 0; cascadeIndex < shaderslot::kShadowCascadeMax; ++cascadeIndex )
        {
            context._passValues.setFloat4( names.get( EngineConstant::ShadowCascade0, cascadeIndex ), shadow._arrCascade[cascadeIndex] );
        }
        context._passValues.setFloat4( names.get( EngineConstant::ShadowFilter ), ShadowFilter::makeShaderParams( static_cast<ShadowFilterMode>( _state._settings._shadowFilter ), shadow._directionalPenumbraScale ) );
        // 접촉 그림자 채널은 프레임 공통이다(빛 목록이 프레임 공통이다) — 추가 뷰도 같은 값이다. 채널의 값은 목록 번호라 올라간 버퍼의 번호로 옮긴다
        // (상한을 넘은 프레임은 빛을 골라 줄여 번호가 당겨진다 — 빠진 빛의 채널은 빈 채널 -1).
        const float4& sourceLights                                            = _state._frameShadow._contactShadowLights;
        float32       arrChannel[FrameShadowData::kContactShadowChannelCount] = { sourceLights._x, sourceLights._y, sourceLights._z, sourceLights._w };
        for ( float32& channel : arrChannel )
        {
            if ( channel < 0.0f )
                continue;
            const uint32 uploaded = _state._lightBuffer.findUploadedLightIndex( MathUtil::roundToInt<uint32>( channel ) );
            channel               = uploaded == constant::invalid_index::kUint32 ? -1.0f : static_cast<float32>( uploaded );
        }
        context._passValues.setFloat4( names.get( EngineConstant::ContactShadowLights ), float4{ arrChannel[0], arrChannel[1], arrChannel[2], arrChannel[3] } );
    }

    void FrameRecorder::applyViewEngineConstants( FramePassContext& context, FrameViewTarget& view )
    {
        // 화면 텍셀 크기는 지금 그리는 뷰의 풀 크기다(뷰마다 해상도가 다르다).
        const TransientAttachmentPool& pool     = view._transientPool;
        const float32                  outlineY = pool.getWidth() > 0 ? ( 1.0f / static_cast<float32>( pool.getWidth() ) ) : 0.001f;
        const float32                  outlineZ = pool.getHeight() > 0 ? ( 1.0f / static_cast<float32>( pool.getHeight() ) ) : 0.001f;
        context._passValues.setFloat4( engineConstantNames().get( EngineConstant::OutlineParams ), float4{ 0.02f, outlineY, outlineZ, 0.0f } );
        // 원본 텍셀의 기본값은 프레임 텍셀이다. 원본 역할 입력을 바인딩하는 패스가 그 첨부의 실제 크기로 덮는다(registerPassTexture).
        context._passValues.setFloat4( engineConstantNames().get( EngineConstant::SourceTexel ),
                                       float4{ outlineY, outlineZ, static_cast<float32>( pool.getWidth() ), static_cast<float32>( pool.getHeight() ) } );
        // 뷰 사각형 — 풀은 최대 크기 그대로이고 자동 렌더 배율은 이 사각형만 줄인다(`FrameViewTarget::updateViewRect`). 배율 1 이면 셰이더의 UV 변환이 값을 바꾸지 않는다.
        const FrameRendererUtil::ViewRectConstants viewRect =
            FrameRendererUtil::makeViewRectConstants( view._rect._width, view._rect._height, pool.getWidth(), pool.getHeight(), view._previousRectScale );
        context._passValues.setFloat4( engineConstantNames().get( EngineConstant::ViewRectScale ), viewRect._scale );
        context._passValues.setFloat4( engineConstantNames().get( EngineConstant::ViewRectSize ), viewRect._size );
        // 출력 해상도 공간(TAA 뒤) — 사각형 배율은 렌더 공간과 같고 크기만 다르다(`FrameViewTarget::updateViewRect`). 업스케일하지 않으면 위 값과 같다.
        const FrameRendererUtil::ViewRectConstants outputRect =
            FrameRendererUtil::makeViewRectConstants( view._outputRect._width, view._outputRect._height, pool.getOutputWidth(), pool.getOutputHeight(), view._previousRectScale );
        context._passValues.setFloat4( engineConstantNames().get( EngineConstant::OutputRectSize ), outputRect._size );
        const float32 renderToOutput = pool.getOutputWidth() > 0 ? static_cast<float32>( pool.getWidth() ) / static_cast<float32>( pool.getOutputWidth() ) : 1.0f;
        context._passValues.setFloat4( engineConstantNames().get( EngineConstant::TemporalUpscale ), float4{ pool.hasTemporalUpscale() ? 1.0f : 0.0f, renderToOutput, 0.0f, 0.0f } );
        // 카메라별 후처리 값(PostProcessValues)도 뷰마다다. 중립 값(노출 0, 배율 1, 비네트 · 레터박스 0)이면 셰이더 결과가 전역 값과 같다.
        const PostProcessValues& post = view._settings._postProcess;
        float4                   bloomParams{ kDefaultBloomParams };
        bloomParams._x = MathUtil::max( 0.0f, post._bloomThreshold );
        bloomParams._y *= MathUtil::max( 0.0f, post._bloomScale );
        bloomParams._w = MathUtil::clamp( post._bloomScatter, 0.0f, 1.0f );
        context._passValues.setFloat4( engineConstantNames().get( EngineConstant::BloomParams ), bloomParams );
        // 노출 배율 = 보정 2^EV × (자동 노출을 재지 않는 카메라의 고정 노출 2^-EV). 측정하는 카메라는 셰이더가 이번 EV(`g_AutoExposureIndex`)를 더 곱한다.
        float32 exposureScale = MathUtil::pow( 2.0f, post._exposureCompensation );
        // 적응 시계는 패킷의 게임 시계다(멈춘 게임은 적응도 멈춘다 — 언리얼 눈 적응의 월드 델타). 벽시계면 고정 프레임 시간 실행에서 같은 프레임이 다른 노출이 된다.
        _autoExposure.prepareAutoExposure( view, _state._gpuScene.getVertexAnimationTime(), exposureScale );
        context._passValues.setFloat4( engineConstantNames().get( EngineConstant::CameraGrade ), float4{ exposureScale, MathUtil::max( 0.0f, post._saturation ), MathUtil::max( 0.0f, post._contrast ),
                                                                                                         MathUtil::saturate( post._vignetteIntensity ) } );
        const float32 viewAspect = pool.getHeight() > 0 ? static_cast<float32>( pool.getWidth() ) / static_cast<float32>( pool.getHeight() ) : 0.0f;
        // 색각 보정은 화면 · 호스트 출력 뷰만 건다. 렌더 텍스처는 주 화면에 그려진 뒤 그 뷰의 톤맵에서 보정된다(두 번 걸지 않는다).
        const bool    bScreenOutput   = view._pOutputTexture == nullptr;
        const float32 colorVisionMode = bScreenOutput ? static_cast<float32>( _state._canvasFrame._colorVisionMode ) : 0.0f;
        context._passValues.setFloat4( engineConstantNames().get( EngineConstant::CameraFrame ), float4{ MathUtil::max( 0.0f, post._letterboxAspectRatio ), viewAspect, colorVisionMode, 0.0f } );
        // 카메라 가림 구멍(binding.hlsli Appearance::computeHoleMask) — 뷰마다다. 구멍을 걸지 않은 카메라는 반지름 0 이라 구멍 방식 메시를 버리지 않는다.
        context._passValues.setFloat4( engineConstantNames().get( EngineConstant::CameraOcclusionHole ), view._settings._occlusionHole );
        // 톤 곡선 어깨는 SDR 이 1 이다. HDR 출력의 장면 출력 RT 에 그리는 뷰(화면 출력이고 주 출력이 호스트 RT 가 아닌 뷰)만 늘린다(display_encode.hlsli).
        const bool    bHDRSceneView = bScreenOutput && _state._outputRenderTarget == nullptr && _displayEncode.isActive();
        const float32 toneShoulder  = bHDRSceneView ? _displayEncode.getToneShoulder() : 1.0f;
        // y 는 톤 곡선 번호(ToneCurve 값 그대로, display_encode.hlsli kToneCurve*), z 는 선형 렌더 텍스처 뷰(1)다. 공간은 텍스처가 알린 값 하나를 쓴다 — UI 가 같은 값으로 다시
        // 부호화할지 정한다(`Texture2D::isSampledLinear`). 머티리얼이 렌더 텍스처를 선형으로 샘플하므로 카메라 렌더 텍스처는 `Linear` 로 알린다(`FrameRenderer`).
        const bool bLinearOutput = bScreenOutput == false && view._pOutputTexture->getRenderTargetColorSpace() == RenderTargetColorSpace::Linear;
        // w 는 보기 모드가 고른 화면 버퍼다(RenderViewScreenBuffer 값 그대로, post_grade.hlsli CameraGrade::applyScreenBuffer). 톤맵하는 패스가 출력 대신 그 버퍼를 낸다.
        const float32 screenBuffer = static_cast<float32>( RenderViewModeInfo::find( view._settings._viewMode )._screenBuffer );
        context._passValues.setFloat4( engineConstantNames().get( EngineConstant::DisplayOutput ),
                                       float4{ toneShoulder, static_cast<float32>( post._toneCurve ), bLinearOutput ? 1.0f : 0.0f, screenBuffer } );
        // 컬러 그레이딩(post_grade.hlsli) — 화이트 밸런스 · 범위 보정 · LUT. LUT 는 세기가 있는 후처리 뷰만 묻는다(안 쓰는 경로를 읽지 않는다). 띠 모양이 아니면 데이터 오류라 걸지 않는다.
        // 겹친 볼륨의 둘째 LUT(무게 _colorGradingLUTBlendWeight)도 같은 규칙으로 묻는다. 읽히지 않은 쪽은 항등 LUT 로 보고 남은 쪽의 무게만 세기에 곱한다(PostGradeConstants::make).
        const bool bWantsLUT = view._settings.usesPostProcess() && post._colorGradingLUTIntensity > 0.0f;
        // LUT 곡선은 LUT 가 곡선이다. 없으면 화면이 Reinhard 로 나가므로 데이터 오류로 알린다(읽는 중인 LUT 는 경로가 있으니 알리지 않는다).
        const bool bToneLUT      = post._toneCurve == ToneCurve::LUT;
        const bool bToneLUTDrawn = bToneLUT && view._settings.usesPostProcess();
        const bool bLUTMissing   = post._colorGradingLUT.isSet() == false || post._colorGradingLUTIntensity <= 0.0f;
        if ( bToneLUTDrawn && bLUTMissing )
            SW_LOG_ERROR_ONCE_ID( "FrameRecorder.ToneCurveLUTMissing", "Tone curve LUT needs a colour grading LUT with intensity above 0 - bake one with 'py -3 -m Scripts bake-tone-lut'" );
        // 톤 LUT(선형 출력, sRGB 텍스처로 풀어 선형 보간)와 그레이딩 LUT(신호 → 신호, 선형 텍스처)는 같은 띠라도 읽는 공간이 달라 곡선과 텍스처의 sRGB 여부가 맞아야 건다.
        const auto findLUT = [this, bToneLUT]( const DataPath& path ) -> const Texture2D*
        {
            const Texture2D* pFound = path.isSet() ? _state._pathTextures.requestReady( path, "colour grading LUT" ) : nullptr;
            if ( pFound != nullptr && PostGradeConstants::isLUTStrip( pFound->getWidth(), pFound->getHeight() ) == false )
            {
                SW_LOG_ERROR_ONCE_ID( "FrameRecorder.ColorGradingLUTShape", "Colour grading LUT '%#' is %#x%# - it must be an N*N wide, N tall strip (e.g. 256x16); the LUT is left out",
                                      path.c_str(), pFound->getWidth(), pFound->getHeight() );
                return nullptr;
            }
            if ( pFound != nullptr && RHIFormatInfo::isSRGB( pFound->getFormat() ) != bToneLUT )
            {
                SW_LOG_ERROR_ONCE_ID( "FrameRecorder.ColorGradingLUTSpace",
                                      "LUT '%#' is %# but the tone curve is %# - tone curve LUTs are sRGB textures named lut_tone_*, grading LUTs are linear lut_*; the LUT is left out", path.c_str(),
                                      RHIFormatInfo::isSRGB( pFound->getFormat() ) ? "an sRGB texture" : "a linear texture", bToneLUT ? "LUT" : "not LUT" );
                return nullptr;
            }
            return pFound;
        };
        const Texture2D* pLUT      = bWantsLUT ? findLUT( post._colorGradingLUT ) : nullptr;
        const Texture2D* pBlendLUT = bWantsLUT && post._colorGradingLUTBlendWeight > 0.0f ? findLUT( post._colorGradingLUTBlend ) : nullptr;
        float32          lutWeight = 1.0f - MathUtil::saturate( post._colorGradingLUTBlendWeight ); // 첫 LUT 의 무게 — 둘째가 나머지
        if ( pLUT == nullptr && pBlendLUT != nullptr )
        {
            pLUT      = pBlendLUT; // 첫 LUT 가 없으면(항등) 둘째를 첫 칸에 건다
            pBlendLUT = nullptr;
            lutWeight = 1.0f - lutWeight;
        }
        view._pColorGradingLUT         = pLUT;
        view._pColorGradingLUTBlend    = pBlendLUT;
        const PostGradeConstants grade = PostGradeConstants::make( post, pLUT != nullptr ? pLUT->getHeight() : 0u, pBlendLUT != nullptr ? pBlendLUT->getHeight() : 0u, lutWeight );
        static_assert( EngineConstantInfo::getRunLength( EngineConstant::GradeWhiteBalance0, EngineConstant::GradeWhiteBalance2 ) == SW_COUNT_OF( grade._arrWhiteBalance ),
                       "화이트 밸런스 상수 이름 수가 상수 배치와 다르다" );
        for ( uint32 row = 0; row < SW_COUNT_OF( grade._arrWhiteBalance ); ++row )
        {
            context._passValues.setFloat4( engineConstantNames().get( EngineConstant::GradeWhiteBalance0, row ), grade._arrWhiteBalance[row] );
        }
        static_assert( EngineConstantInfo::getRunLength( EngineConstant::GradeShadowsSaturation, EngineConstant::GradeHighlightsOffset ) == SW_COUNT_OF( grade._arrRange ),
                       "그레이딩 범위 상수 이름 수가 상수 배치와 다르다" );
        for ( uint32 index = 0; index < SW_COUNT_OF( grade._arrRange ); ++index )
        {
            context._passValues.setFloat4( engineConstantNames().get( EngineConstant::GradeShadowsSaturation, index ), grade._arrRange[index] );
        }
        context._passValues.setFloat4( engineConstantNames().get( EngineConstant::GradeParams ), grade._params );
        context._passValues.setFloat4( engineConstantNames().get( EngineConstant::GradeLUT ), grade._lut );
        // 렌즈 · 필름(post_grade.hlsli) — 모두 0 이면 셰이더가 원본을 다시 읽지 않는다. 범위는 칸의 Min · Max 와 같게 자른다(데이터 오류가 화면 밖을 읽지 않게).
        context._passValues.setFloat4( engineConstantNames().get( EngineConstant::LensParams ), float4{ MathUtil::max( 0.0f, post._chromaticAberrationIntensity ), MathUtil::saturate( post._chromaticAberrationStart ),
                                                                                                        MathUtil::clamp( post._lensDistortion, -1.0f, 1.0f ), MathUtil::max( 0.0f, post._sharpen ) } );
        context._passValues.setFloat4( engineConstantNames().get( EngineConstant::GrainParams ), float4{ MathUtil::saturate( post._filmGrainIntensity ), MathUtil::max( 1.0f, post._filmGrainSize ), 0.0f, 0.0f } );
        // 블룸 렌즈(post_bloom.hlsli) — 먼지 마스크는 LUT 와 같이 세기가 있는 후처리 뷰만 묻고, 읽힌 마스크가 없으면 세기를 0 으로 보낸다(셰이더가 읽지 않는다).
        const bool       bWantsDirt = view._settings.usesPostProcess() && post._bloomDirtMaskIntensity > 0.0f;
        const Texture2D* pDirt      = bWantsDirt ? _state._pathTextures.requestReady( post._bloomDirtMask, "bloom dirt mask" ) : nullptr;
        view._pBloomDirtMask        = pDirt;
        context._passValues.setFloat4( engineConstantNames().get( EngineConstant::BloomLens ), float4{ pDirt != nullptr ? post._bloomDirtMaskIntensity : 0.0f, MathUtil::max( 0.0f, post._lensFlareIntensity ),
                                                                                                       MathUtil::saturate( post._lensFlareGhostSpacing ), MathUtil::saturate( post._lensFlareHaloWidth ) } );
        context._passValues.setFloat4( engineConstantNames().get( EngineConstant::FlareTint ), float4{ post._lensFlareTint._x, post._lensFlareTint._y, post._lensFlareTint._z, MathUtil::max( 0.0f, post._lensFlareThreshold ) } );
        context._passValues.setFloat4( engineConstantNames().get( EngineConstant::SSRParams ), float4{ MathUtil::saturate( post._screenSpaceReflectionIntensity ), MathUtil::max( 0.0f, post._screenSpaceReflectionMaxDistance ),
                                                                                                       MathUtil::max( 0.0f, post._screenSpaceReflectionThickness ),
                                                                                                       MathUtil::saturate( post._screenSpaceReflectionMaxRoughness ) } );
        // 피사계 심도(depth_of_field.hlsl) — 얇은 렌즈의 착란원. 지름 / 센서 높이 = 센서 높이 · s² / ( 4 · N · 초점 거리 ) · |1 - 초점 거리 / 깊이|
        // (s = 1 / tan( fovY / 2 ) 라 초점 길이 = 센서 높이 · s / 2, 구경 = 초점 길이 / N, 초점 길이가 초점 거리보다 훨씬 짧다고 본다). y 는 그 반지름을 화면 높이 px 로 바꾼 배율이다.
        // 조리개 0(핀홀) · 직교 · 후처리를 끈 뷰는 패스를 기록하지 않는다(applyViewPassSelection). 그때는 배율을 0 으로 두고 w 도 0 이다(셰이더는 w 를 읽지 않는다).
        const CameraDepthOfFieldValues& lens          = view._settings._depthOfField;
        const float32                   scaleY        = view._settings._projectionScaleY;
        const bool                      bDepthOfField = view._settings.usesPostProcess() && lens.hasDepthOfField() && scaleY > 0.0f;
        float32                         cocScale      = 0.0f;
        if ( bDepthOfField )
        {
            const float32 sensorHeightMeters = lens._sensorHeight / kMillimetersPerMeter;
            // 반지름은 피사계 심도 패스가 그리는 해상도 공간의 px 다(디퍼드는 TAA 뒤라 출력 공간 — 시간 업스케일이면 렌더보다 크다).
            const uint32 passHeight = pool.getExtent( findPassResolutionSpace( RenderPassKind::DepthOfField ), false );
            cocScale                = 0.5f * static_cast<float32>( passHeight ) * sensorHeightMeters * scaleY * scaleY / ( 4.0f * lens._aperture * lens._focusDistance );
        }
        context._passValues.setFloat4( engineConstantNames().get( EngineConstant::CameraLens ),
                                       float4{ lens._focusDistance, cocScale, kMaxDepthOfFieldRadiusPixels, bDepthOfField ? 1.0f : 0.0f } );
        // 패스 플래그: 비트는 binding_slots.hlsli 의 SW_PASS_FLAG_*(C++ 는 shaderslot::kPassFlag*)가 기준이다. 후처리는 뷰마다 끌 수 있다(CCTV).
        uint32 flags = ( _pDevice != nullptr && _pDevice->supportsNativeBindlessSampling() ) ? shaderslot::kPassFlagNativeBindless : 0u;
        if ( view._settings.usesPostProcess() == false )
            flags |= shaderslot::kPassFlagSkipPost;
        if ( view._settings.usesTonemap() == false )
            flags |= shaderslot::kPassFlagSkipTonemap;
        if ( view._settings._upscaleZoom > 0 )
            flags |= shaderslot::kPassFlagPointUpscale;
        // 픽셀 퍼펙트 뷰는 FXAA 가 원본 픽셀 경계를 번지게 해 걸지 않는다.
        if ( _state._settings.resolveAntiAliasing( _pipelineResource.findTemporalJitterPass() != nullptr ) == AntiAliasingMethod::FXAA && view._settings._upscaleZoom == 0 )
            flags |= shaderslot::kPassFlagFXAA;
        context._passValues.setUint( engineConstantNames().get( EngineConstant::Flags ), flags );
    }

    RenderResolutionSpace FrameRecorder::findPassResolutionSpace( RenderPassKind type ) const
    {
        // 종류 칸 조회다(부르는 DepthOfField 는 한 번만 두는 종류). 뷰마다 패스 목록을 훑지 않는다.
        const RenderGraphPassDesc* pPass = _pipelineResource.findUniquePass( type );
        if ( pPass == nullptr || pPass->_listResolvedColorOutput.empty() )
            return RenderResolutionSpace::Render;
        const optional<uint32>& declaredIndex = pPass->_listResolvedColorOutput[0]._declaredIndex; // 로드 때 정한 선언 번호라 이름을 찾지 않는다
        return declaredIndex.has_value() ? _pipelineResource.getDesc()._listAttachment[*declaredIndex]._resolutionSpace : RenderResolutionSpace::Render;
    }

    void FrameRecorder::applyViewProjection( FramePassContext& context, FrameViewTarget& view, const float4x4& viewProj )
    {
        // 지터 패스(`_bTemporalJitter` — TAA)가 도는 뷰만 서브픽셀 지터를 래스터 행렬에 싣는다(언리얼 TAA · 유니티 URP/HDRP · Godot 의 Halton 지터). 지터 든 행렬은 이 함수 안에만 있다 —
        // 컬링 · 지난 뷰-투영(속도 기준)은 받은 @p viewProj(지터 없음)를 쓰고, 화면 속도는 셰이더가 `g_TemporalJitter` 를 빼서 물체 · 카메라 움직임만 남긴다.
        const TransientAttachmentPool& pool = view._transientPool;
        // 기록을 버리는 프레임(처음 · 컷 · 건너뛴 프레임 뒤)은 이번 원본만 남으므로 지터하지 않는다 — 한 장짜리 그림이 흔들리기만 한다.
        const RenderGraphPassDesc* pJitterPass    = _pipelineResource.findTemporalJitterPass();
        const FrameViewHistory*    pJitterHistory = pJitterPass != nullptr ? findPassHistory( view, *pJitterPass ) : nullptr;
        const bool                 bJitter        = pJitterHistory != nullptr && pJitterHistory->isWritten() && pJitterHistory->isReset() == false;
        // 주 시점의 기록 첨부(TAA · 볼륨 구름 · 볼륨 안개)가 새로 시작하면 렌더러의 지터 위상도 첫 표본부터다. 그 전에 흐른 프레임 수(앞 씬 · 대기)가 그림을 바꾸지 않는다.
        // 쉬던 패스가 다시 도는 프레임도 기록을 버리므로 여기에 든다. 기록 첨부가 쌓이지 않는 주 시점은 원점을 옮기지 않는다(옮기면 추가 뷰의 지터가 한 표본에 묶인다).
        // 추가 뷰는 원점을 옮기지 않고 같은 위상을 따른다. 늦게 생긴 뷰도 주 시점과 같은 프레임에 바퀴 처음에 닿아 사진 앞 정착이 모두를 함께 기다릴 수 있다.
        if ( &view == &_state.getMainView() && view.hasRestartedAttachmentHistory() )
            _state._temporalJitter.restart();
        // 지터는 렌더 공간 픽셀이다. 시간 업스케일이면 출력 픽셀마다 표본이 모이게 바퀴를 늘린다(`TemporalJitterSequence::computePhaseCount`).
        // 디더 문턱 오프셋도 이번 표본 번호로 정한다. TAA 가 없는 뷰는 0 이라 문턱이 고정이다.
        const uint32   sampleIndex = _state._temporalJitter.getSampleIndex( view.computeTemporalJitterPhaseCount() );
        const float32  ditherShift = bJitter ? TemporalJitterSequence::getDitherOffset( sampleIndex ) : 0.0f;
        const float2   ndcJitter   = bJitter ? TemporalJitterSequence::computeNdcOffset( sampleIndex, pool.getWidth(), pool.getHeight() ) : float2{};
        const float4x4 raster      = TemporalJitterSequence::applyToViewProjection( viewProj, ndcJitter );
        context._passValues.setMatrix( engineConstantNames().get( EngineConstant::ViewProj ), raster );
        // 역행렬은 여기서만 만든다. 디퍼드 조명이 깊이에서 월드 위치를 복원하는 데 쓰는데,
        // 뷰와 따로 채우면 언젠가 한쪽만 갱신되고, 그 증상은 "빛이 한 프레임 늦게 따라온다"이다. 깊이는 지터 든 행렬로 그렸으므로 역행렬도 그것이다.
        context._passValues.setMatrix( engineConstantNames().get( EngineConstant::InvViewProj ), raster.inverse() );
        context._passValues.setFloat4( engineConstantNames().get( EngineConstant::TemporalJitter ), float4{ ndcJitter._x, ndcJitter._y, ditherShift, 0.0f } );
        // 줄여 그려 키우는 뷰는 텍스처를 출력 해상도만큼 선명하게 읽는다(R-15 — 배율 1 이면 0). 렌더 크기는 첨부 풀, 출력 크기는 뷰가 든다.
        context._passValues.setFloat4( engineConstantNames().get( EngineConstant::TextureMipBias ), float4{ FrameRecorder::computeTextureMipBias( pool.getHeight(), view._outputHeight ), 0.0f, 0.0f, 0.0f } );
        // 컬링은 기록 시작 전에 도는데 그때는 상수 버퍼에서 도로 꺼낼 수 없다. 지금 그리는 뷰에 같은 값을 남긴다(지터 없는 것 — 절두체가 프레임마다 흔들리지 않는다).
        view._cullInput.setViewProjection( viewProj );

        // 시간 누적 기록을 버릴지는 셋업이 뷰마다 프레임에 한 번 정했다(`beginViewHistory` — 처음 그리는 프레임과 컷). TAA · 모션 블러 · 자동 노출 · 가림 판정이
        // 모두 `_bHistoryReset` 하나를 본다 — 모션 블러는 지난 뷰-투영을 이번 것으로 둬 속도가 0 이다.
        context._passValues.setMatrix( engineConstantNames().get( EngineConstant::PreviousViewProj ), view._bHistoryReset == SW_TRUE ? viewProj : view._previousViewProj );
        view._previousViewProj = viewProj;
        const float3& eye      = view._cullInput._position;
        const float3& previous = view._bHistoryReset == SW_TRUE ? eye : view._previousViewPosition;
        context._passValues.setFloat4( engineConstantNames().get( EngineConstant::PreviousViewPosition ), float4{ previous._x, previous._y, previous._z, 0.0f } );
        context._passValues.setFloat4( engineConstantNames().get( EngineConstant::ViewPosition ), float4{ eye._x, eye._y, eye._z, 0.0f } );
        view._previousViewPosition = eye;
    }

    void FrameRecorder::acquirePassCb( FramePassContext& context )
    {
        // 슬롯 하나를 잡는다. `bindForDraw` 가 PassCB 를 올려야 할 때마다 부른다 — 받은 슬롯은 한 번만 쓰인다.
        // 링은 늘 칸을 준다(모자라면 직렬 기록은 늘리고 병렬 기록은 멈춘다 — `EngineConstantRing::acquire`). 그리기를 건너뛰는 길은 없다.
        // 그리기마다 바뀌는 값은 모두 루트 상수다. 패스 안에서 다시 잡는 것은 PassCB 배치가 다른 PSO 로 바꿔 그릴 때와 그림자 타일 묶음뿐이다.
        // ViewCB · FrameCB 슬롯은 뷰 · 프레임마다 한 번이라 따로 센다(RT.Bind.cbAcquires.View · .Frame — `ShaderParameterBinder::resolveSharedConstantBuffer`).
        ShaderParameterBinder::countConstantBufferAcquire( EngineConstantBuffer::Pass );
        const EngineConstantRing::Slot slot = _state._engineCbRing.acquire();
        context._passCb                     = slot._range;
        context._passCbIndex                = slot._index;
        // 값은 드로우 직전 ShaderParameterBinder::bindGraphics 가 리플렉션 오프셋으로 채운다
        // (context._passValues 에 이미 프레임 시드가 들어 있으므로 따로 먼저 올릴 필요가 없다).
    }

    bool FrameRecorder::markAttachmentCleared( const hashed_string& key )
    {
        return activePool().markCleared( key );
    }

    void FrameRecorder::resetClearedAttachments()
    {
        activePool().resetCleared();
    }

    const TransientAttachmentPool::Attachment& FrameRecorder::findTransientAttachment( const hashed_string& name ) const
    {
        return activePool().find( name );
    }

    bool FrameRecorder::isAttachmentExtracted( const hashed_string& name ) const
    {
        if ( name == _state._extractedAttachment )
            return true;
        if ( _pDebugChecks != nullptr && _pDebugChecks->isNanCheckActive() )
            return true;
        const GPUPixelInspectorSubsystem* const pInspector = _state._pPixelInspector;
        string                                  visualized;
        return pInspector != nullptr && pInspector->findVisualizedAttachment( visualized ) && hashed_string::findInterned( visualized ) == name;
    }

    RHIRenderPassStoreOp FrameRecorder::resolveStoreOp( const FramePassContext& context, const hashed_string& name, RHIRenderPassStoreOp declared ) const
    {
        const RenderGraphPassDesc* const pPass       = context._pPassDesc;
        const bool                       bKeptByPass = pPass == nullptr || pPass->canDiscardAttachment( name ) == false;
        if ( bKeptByPass || isAttachmentExtracted( name ) )
            return declared;
        SW_PROFILE_COUNT( "RT.Frame.discardedAttachments", 1 ); // 버리기로 연 첨부 수 — 앞 패스가 저장하기로 연 렌더 패스를 이으면 실제 끝 동작은 저장이다
        return RHIRenderPassStoreOp::DontCare;
    }

    RHITextureHandle FrameRecorder::findTransient( const hashed_string& name ) const
    {
        return activePool().findTexture( name );
    }

    hashed_string FrameRecorder::resolvePresentSource() const
    {
        // Present 의 SourceColor 입력이 원본이다(계약의 필수 입력 — 로드가 선언을 요구한다). 이름 후보로 "가장 나중 컬러" 를 짐작하지 않는다.
        // Present 는 파이프라인에 한 번이라 종류 칸(`findUniquePass`)이 바로 답한다 — 패스 목록을 프레임마다 훑지 않는다.
        const RenderGraphPassDesc* const pPresent = _pipelineResource.findUniquePass<RenderPassKind::Present>();
        if ( pPresent == nullptr )
            return hashed_string{};
        for ( const RenderGraphPassDesc::ResolvedAttachment& input : pPresent->_listResolvedInput )
        {
            if ( input._role == EngineTextureRole::SourceColor && findTransient( input._attachment ) != nullptr )
                return input._attachment;
        }
        return hashed_string{};
    }

    void FrameRecorder::prepareVisualizedAttachment( IRHICommandList& cmd ) const
    {
        // 개발 보기 `gpu.show <첨부>` — Present 가 선언하지 않은 첨부를 읽는다. 앞 레벨이 쓴 첨부라 같은 레벨의 다른 패스가 그것을 쓰지 않는다(쓰기 사슬).
        string                                     attachment;
        hashed_string                              name;
        const TransientAttachmentPool::Attachment* pTarget = nullptr;
        if ( tryFindVisualizedTarget( attachment, name, pTarget ) == false )
            return;
        if ( pTarget->_texture != nullptr && pTarget->_bMemoryless == 0 ) // 메모리 없는 첨부는 셰이더 읽기 상태가 없다(아래 등록이 알린다)
            cmd.prepareTextureForShaderRead( pTarget->_texture );
    }

    bool FrameRecorder::tryFindVisualizedTarget( string& outAttachment, hashed_string& outName, const TransientAttachmentPool::Attachment*& outTarget ) const
    {
        // 주 시점만 바꾼다 — 추가 뷰(CCTV · 렌더 텍스처)는 제 원본을 그대로 낸다.
        const GPUPixelInspectorSubsystem* const pInspector   = _state._pPixelInspector;
        const bool                              bNoInspector = isRenderingExtraView() || pInspector == nullptr;
        if ( bNoInspector || pInspector->findVisualizedAttachment( outAttachment ) == false )
            return false;
        outName   = hashed_string::findInterned( outAttachment );
        outTarget = &findTransientAttachment( outName ); // 빈 이름도 풀에 없는 이름이라 빈 첨부다
        return true;
    }

    void FrameRecorder::registerVisualizedAttachment( FramePassContext& context )
    {
        // 없는 이름이면 원본을 그대로 둔다(개발 명령이 이미 이름을 알렸다).
        string                                     attachment;
        hashed_string                              name;
        const TransientAttachmentPool::Attachment* pFound = nullptr;
        if ( tryFindVisualizedTarget( attachment, name, pFound ) == false )
            return;
        const TransientAttachmentPool::Attachment& target = *pFound;
        if ( target._texture == nullptr )
        {
            SW_LOG_WARNING_ONCE_ID( "FrameRecorder.VisualizedAttachmentMissing", "gpu.show: attachment '%#' is not allocated in this view - showing the normal output", attachment.c_str() );
            return;
        }
        if ( target._bMemoryless != 0 )
        {
            // 언리얼 VisualizeTexture 도 메모리 없는 텍스처는 보여 주지 못한다 — 타일 메모리에만 있다.
            SW_LOG_WARNING_ONCE_ID( "FrameRecorder.VisualizedAttachmentMemoryless", "gpu.show: attachment '%#' lives only in tile memory (memoryless) - showing the normal output", attachment.c_str() );
            return;
        }
        registerPassTexture( context, EngineTextureRole::SourceColor, name );
    }

    void FrameRecorder::scanPassOutputsForNan( IRHIDevice* pDevice )
    {
        const bool bNoChecks = _pDebugChecks == nullptr || pDevice == nullptr;
        if ( bNoChecks || _pDebugChecks->isNanCheckActive() == false )
            return;
        _pDebugChecks->recordNanCheck( *pDevice, _pipelineResource.getDesc()._listPass, _state.getMainView()._transientPool, _psoManager.getComputePSO( RenderPassKind::NanCheck ) );
    }

    bool FrameRecorder::registerPassCallbacks()
    {
        const vector<RenderGraphPassDesc>& listPass = _pipelineResource.getDesc()._listPass;
        _state._graph.clear();
        // Swapchain 을 쓰는 마지막 패스다. 그래프는 같은 출력의 쓰기를 선언 순서로 연결한다(쓰기 사슬). 스크린샷 캡처를 백버퍼로 복사하는 일은 그 패스 끝에서 한다.
        _pLastSwapchainWriter = nullptr;
        for ( const RenderGraphPassDesc& pass : listPass )
        {
            if ( VectorUtil::contains( pass._listOutput, getSwapchainOutputName() ) )
                _pLastSwapchainWriter = &pass;
        }
        ViewGraphResource::declarePersistentResources( _state._graph );
        // 기록 첨부의 기록(`<첨부>History`)도 그래프보다 오래 산다 — 쓰는 패스가 끝에 복사하고 다음 프레임이 읽는다.
        for ( const RenderGraphPassDesc& pass : listPass )
        {
            for ( const RenderGraphPassDesc::ResolvedAttachment& output : pass._listResolvedColorOutput )
            {
                if ( output._historyResource.empty() == false )
                    _state._graph.declareResource( output._historyResource, RenderGraphResourceKind::Persistent );
            }
        }

        // 모듈 확장 패스(ExtensionRenderPass M3)가 끼는 자리 — 단계마다 XML 패스 목록의 정해진 첫 자리 앞이다(없으면 끝). 선언 순서가 쓰기 사슬이라 같은 자리의 모듈 패스는 선언한 순서다.
        // 모듈 패스도 같은 그래프의 노드다 — 읽기 · 쓰기 선언이 같은 위상 정렬과 배리어 추론을 탄다. 패스 번호(`_payload`)는 XML 패스 뒤에 이어 붙인다.
        const uint32 passCount    = static_cast<uint32>( listPass.size() );
        const size_t anchorPre    = 0;
        size_t       anchorPost   = listPass.size();
        size_t       anchorOutput = listPass.size();
        for ( size_t anchorIndex = 0; anchorIndex < listPass.size(); ++anchorIndex )
        {
            const RenderPassKindInfo& anchorInfo  = RenderPassKindInfo::find( listPass[anchorIndex]._type );
            const bool                bPostAnchor = anchorInfo.shouldSkipWithoutPostProcess() || anchorInfo.isOutputPass();
            if ( anchorPost == listPass.size() && bPostAnchor )
                anchorPost = anchorIndex;
            if ( anchorOutput == listPass.size() && anchorInfo.isOutputPass() )
                anchorOutput = anchorIndex;
        }
        auto addExtensionPasses = [this, passCount]( ExtensionHookStage stage )
        {
            for ( uint32 moduleIndex = 0; moduleIndex < static_cast<uint32>( _extensionHost.getPasses().size() ); ++moduleIndex )
            {
                const ExtensionFramePass&  modulePass = _extensionHost.getPasses()[moduleIndex];
                const ExtensionPassParams& params     = *modulePass._pParams;
                if ( params._stage != stage )
                    continue;
                vector<RenderGraphResourceAccess> listExtensionAccess;
                for ( const ExtensionPassRead& read : params._listRead )
                {
                    addAttachmentAccess( listExtensionAccess, read._attachment, RenderGraphAccess::ShaderRead );
                }
                for ( const hashed_string& write : params._listWrite )
                {
                    addAttachmentAccess( listExtensionAccess, write, RenderGraphAccess::RenderTarget );
                }
                // 깊이 첨부도 쓰기 선언이다(XML 패스와 같은 규칙 — 레벨 프롤로그가 첨부 전이를 낸다).
                if ( params._depthAttachment.empty() == false )
                    addAttachmentAccess( listExtensionAccess, params._depthAttachment, RenderGraphAccess::DepthWrite );
                _state._graph.addPass( modulePass._graphName, std::move( listExtensionAccess ),
                                       SW_DELEGATE_METHOD( RenderGraphPassExecuteFn, &FrameRecorder::onGraphPassExecute, this ), RHIQueueKind::Graphics, passCount + moduleIndex );
            }
        };
        auto addModulePassesAt = [&]( size_t index )
        {
            if ( index == anchorPre )
                addExtensionPasses( ExtensionHookStage::PreRenderView );
            if ( index == anchorPost )
                addExtensionPasses( ExtensionHookStage::PrePostProcess );
            if ( index == anchorOutput )
                addExtensionPasses( ExtensionHookStage::PostRenderView );
        };

        // 컴퓨트 구현(`_implementation="Compute"`)은 네이티브 bindless 에서만 돈다 — PSO 와 실행이 같은 판정을 본다(`FramePSOManager::createPassPSOs` · `executeGenericFullscreenPass`).
        const bool                 bNativeBindless = _pDevice != nullptr && _pDevice->supportsNativeBindlessSampling();
        const RenderGraphPassDesc* pTonemapPass    = _pipelineResource.findTonemapPass();
        for ( uint32 index = 0; index < passCount; ++index )
        {
            addModulePassesAt( index );
            const RenderGraphPassDesc& pass = listPass[index];

            // 접근 판: 입력은 셰이더 읽기, 컬러 출력은 렌더 타깃, 깊이 첨부는 깊이 쓰기다(언리얼 RDG 의 RTV · DSVWrite). 한 첨부를 읽고 쓰는 패스는 쓰기 하나다(`addAttachmentAccess`).
            // 깊이 첨부도 그래프가 아는 접근이다. 깊이를 쓰지 않는 패스(투명)도 그것을 DSV 로 바인딩하므로 "첨부" 상태가 필요하다. 입력에만 적었어도
            // 여기서 쓰기로 적는다. 그래야 레벨 프롤로그가 첨부 전이(prepareTextureForRenderTarget)를 미리 내고, 앞 패스가 SRV 로 바인딩해 둔 깊이를
            // D3D11 이 해제하며(OMSetRenderTargets 해저드), 뒤에서 깊이를 읽는 패스가 다시 읽기 전이를 받는다(언리얼 RDG 의 깊이 첨부 접근).
            // 순서는 쓰기 사슬을 따른다. 이 패스보다 먼저 선언한 읽는 패스는 앞 버전을 읽고 이 패스 앞에 온다.
            // 컴퓨트로 쓰는 패스는 그 첨부를 UAV 로 선언한다. 패스 몸통이 전이하지 않고 레벨 콜백이 RW 텍스처 상태로 옮긴다(Compute 패스는 입력을 RW 텍스처로 읽기만 한다, UAV 읽기).
            // 앞 컴퓨트의 쓰기 뒤에 오는 UAV 접근은 레벨 콜백이 텍스처 UAV 배리어를 낸다(`RenderGraphBarrier::_bUAVBarrier`).
            // 첨부를 RW 로 만드는 쪽(`RenderGraphPassDesc::isUnorderedAccessAttachment`)과 같은 판정이다 — 둘이 갈리면 UAV 용도 없는 첨부를 RW 로 묶는다.
            const bool                        bComputeOutput = pass.usesUAVOutputs( bNativeBindless );
            const bool                        bRWInput       = pass.usesUAVInputs(); // 이름 바인딩은 셰이더 읽기 번호로 읽는다(`executeNamedComputePass`)
            vector<RenderGraphResourceAccess> listAccess;
            for ( const hashed_string& in : pass._listInput )
            {
                addAttachmentAccess( listAccess, in, bRWInput ? RenderGraphAccess::UnorderedAccessRead : RenderGraphAccess::ShaderRead );
            }
            for ( const hashed_string& outName : pass._listOutput )
            {
                const RenderGraphAccess colorAccess = bComputeOutput ? RenderGraphAccess::UnorderedAccess : RenderGraphAccess::RenderTarget;
                addAttachmentAccess( listAccess, outName, outName == pass._depthAttachment ? RenderGraphAccess::DepthWrite : colorAccess );
            }
            if ( pass._depthAttachment.empty() == false )
                addAttachmentAccess( listAccess, pass._depthAttachment, RenderGraphAccess::DepthWrite );
            appendEngineResourceAccesses( pass, &pass == pTonemapPass, listAccess );

            // 패스 번호(`_payload`)는 이 패스의 차례다 — 실행 콜백이 이름으로 서술을 다시 찾지 않는다. 이름이 겹치면 그래프가 뒤의 선언을 버린다(파이프라인 검사가 먼저 알린다).
            _state._graph.addPass( pass._name, std::move( listAccess ), SW_DELEGATE_METHOD( RenderGraphPassExecuteFn, &FrameRecorder::onGraphPassExecute, this ), RHIQueueKind::Graphics,
                                   index );
        }

        addModulePassesAt( listPass.size() ); // 자리를 못 찾은 단계(출력 패스가 없는 파이프라인)는 끝에 붙는다
        _extensionHost.markBound();

        _state._graph.setLevelPrologue( SW_DELEGATE_METHOD( RenderGraphLevelPrologueFn, &FrameRecorder::onGraphLevelPrologue, this ) );

        if ( _state._graph.compile() == false )
        {
            SW_LOG_ERROR_ID( "FrameRecorder.CallbackBindCompileFailed", "Callback bind compile failed" );
            return false;
        }
        rebuildTransientAliasPlan();
        return registerFramePassCallbacks();
    }

    void FrameRecorder::appendEngineResourceAccesses( const RenderGraphPassDesc& pass, bool bTonemapPass, vector<RenderGraphResourceAccess>& inoutListAccess )
    {
        // 기록 첨부를 쓰는 패스는 그 기록을 복사 대상으로 쥔다(패스 끝의 `copyOutputHistories`) — 지난 기록을 읽는 것도 같은 패스라 다음 프레임 순서가 선다.
        for ( const RenderGraphPassDesc::ResolvedAttachment& output : pass._listResolvedColorOutput )
        {
            if ( output._historyResource.empty() == false )
                inoutListAccess.push_back( RenderGraphTextureCopyDestination{ output._historyResource } );
        }
        // 패스 종류가 스스로 쓰는 엔진 자원을 그 종류가 선언한다(XML 은 첨부만 적는다) — 패스 안 왕복(UAV ↔ 셰이더 읽기)은 쓰기로 선언한 자원만 `RenderGraphPassContext::transition` 으로 한다.
        // 자동 노출 — 톤맵하는 패스가 지난 칸을 읽고 이번 칸에 쓴 뒤 같은 패스가 읽는다.
        if ( bTonemapPass )
        {
            inoutListAccess.push_back( ViewGraphResource::autoExposureHistory() );
            inoutListAccess.push_back( ViewGraphResource::autoExposureTarget() );
        }
        // 그 밖의 엔진 자원은 종류 표가 고른다(`RenderPassKindInfo::usesEngineResource`) — 종류마다 if 를 늘어놓지 않는다. 서술이 고르는 자원(그림자 캐시 층 · 후처리 자리 사본)은 `RenderGraphPassDesc::usesEngineResource` 가 본다.
        for ( const RenderPassEngineResource resource : EnumRange<RenderPassEngineResource>{} )
        {
            if ( pass.usesEngineResource( resource ) == false )
                continue;
            // 2 단계 가림의 뒤 단계는 장면 깊이를 깊이 쓰기로 선언한다(패스 안에서 복사 동안만 셰이더 읽기로 옮기고 되돌린다. 돌지 않는 프레임에는 전이가 없다).
            if ( resource == RenderPassEngineResource::SceneDepthAttachment )
                addAttachmentAccess( inoutListAccess, attachmentNames()._sceneDepth, RenderGraphAccess::DepthWrite );
            else
                inoutListAccess.push_back( ViewGraphResource::getEngineResource( resource ) );
        }
    }

    void FrameRecorder::rebuildTransientAliasPlan()
    {
        ++_state._transientAliasGeneration; // 뷰 풀이 다음 셋업에서 새 계획으로 다시 만든다
        _state._transientAliasPlan = RenderGraphAliasPlan{};
        if ( _state._settings._bAliasTransients == SW_FALSE )
            return;

        const RenderGraph&                   graph    = _state._graph;
        const vector<RenderGraphPassDesc>&   listPass = _pipelineResource.getDesc()._listPass;
        unordered_map<hashed_string, size_t> mapCandidateIndex;
        vector<RenderGraphAliasCandidate>    listCandidate;
        const vector<RenderPassAttachment>&  listAttachment = _pipelineResource.getDesc()._listAttachment;
        for ( uint32 attachmentIndex = 0; attachmentIndex < static_cast<uint32>( listAttachment.size() ); ++attachmentIndex )
        {
            const RenderPassAttachment& attachment = listAttachment[attachmentIndex];
            // 나누지 않는 것: 깊이(장면 깊이는 다음 프레임의 깊이 히스토리가 읽는다 · 그림자 맵), 프레임을 넘어 내용을 잇는 첨부(`Load`), 그래프가 모르는 첨부.
            // 메모리 없는 첨부(타일 GPU)는 나눌 바이트가 없고, 나누면 보통 텍스처인 짝이 그 텍스처를 읽게 된다.
            const bool bDepth       = RHIFormatInfo::isDepth( attachment._format );
            const bool bMemoryless  = _pDevice != nullptr && attachment.isMemoryless( _pDevice->getCapabilities()._bLazilyAllocatedMemory != SW_FALSE );
            const bool bOwnsTexture = bDepth || bMemoryless || attachment.getOps().usesPreviousFrameContent();
            if ( bOwnsTexture || attachment.isFixedSize() )
                continue; // 고정 크기는 풀 크기에서 나온 서술 키(나눗수)로 견줄 수 없다
            const hashed_string& name = attachment._name;
            // 그래프 뒤에 읽는 첨부(NaN 감시가 켜지면 모든 출력)는 나누지 않는다. 나눠 쓴 텍스처는 앞 첨부의 내용이 이미 덮였다. 저장 동작(`resolveStoreOp`)과 같은 판정을 쓴다.
            // shortcut: 계획은 콜백을 묶을 때 한 번 짓는다. 프레임마다 바뀌는 추출(장면 캡처 · gpu.show 대상)은 다음 묶기까지 반영되지 않는다. 그 길이 별칭 첨부를 읽게 되면 추출이 바뀔 때 세대를 올린다.
            if ( isAttachmentExtracted( name ) )
                continue;
            const RenderGraphResourceLifetime* pLife = graph.findResourceLifetime( name );
            if ( pLife == nullptr )
                continue;
            // 서술 키 — 같은 텍스처로 넘길 수 있는 조건(형식 · 나눗수 · RW 용도 · 클리어 값, D3D12 의 최적 클리어 값이 서술에 든다).
            // 칸마다 32 비트로 옮겨 해시한다(구조체째 해시하면 정렬 채움 바이트가 섞인다).
            // 공간이 다르면 크기가 다를 수 있다(시간 업스케일) — 나눗수 칸에 공간을 함께 싣는다.
            const uint32 sizeWord = attachment._resolutionDivisor | ( static_cast<uint32>( attachment._resolutionSpace ) << 16u );
            uint32       arrDescWord[7]{ static_cast<uint32>( attachment._format ), sizeWord, RenderGraphPassDesc::isUnorderedAccessAttachment( listPass, attachment._name, _pDevice != nullptr && _pDevice->supportsNativeBindlessSampling() ) ? 1u : 0u, 0u, 0u, 0u, 0u };
            const float4 clearColor = attachment.getOps()._clearColor; // 텍스처가 받는 값(sRGB 로 적은 배경색은 풀린 값)이라야 같은 클리어 값끼리 나눈다
            Memory::copy( &arrDescWord[3], &clearColor._x, sizeof( float32 ) );
            Memory::copy( &arrDescWord[4], &clearColor._y, sizeof( float32 ) );
            Memory::copy( &arrDescWord[5], &clearColor._z, sizeof( float32 ) );
            Memory::copy( &arrDescWord[6], &clearColor._w, sizeof( float32 ) );
            const uint64 descKey = Hash::compute( arrDescWord, sizeof( arrDescWord ) );
            // 힙에 겹쳐 놓으려면 프레임의 첫 쓰기가 지우기여야 한다(앞 텍스처가 남긴 바이트가 내용이 된다) — RW(컴퓨트가 처음 쓴다)는 빼고 Clear 만 받는다.
            const uint8 bPlaceable  = attachment._loadOp == RHIRenderPassLoadOp::Clear && arrDescWord[2] == 0u ? 1 : 0;
            mapCandidateIndex[name] = listCandidate.size();
            listCandidate.push_back( RenderGraphAliasCandidate{ name, descKey, pLife->_firstLevel, pLife->_lastLevel, bPlaceable, attachmentIndex } );
        }

        // 꺼진 효과는 출력 이름이 원본을 가리킨다(`kBypassesToSource`) — 그 출력을 읽는 패스가 원본을 읽으므로 원본의 수명이 출력의 끝까지 늘어난다. 둘을 한 구간으로 묶는다.
        // 기록 출력은 나눠도 안전하다. 기록 복사가 그 패스 끝(`copyOutputHistories`)에서 끝나고 셋업은 출력의 서술(형식 · 크기 — 서술 키가 같다)만 읽는다(볼륨 구름 · Fullscreen 출력은 나눈다).
        // 꺼지면 원본으로 우회하는 패스의 기록 출력(TAA)만 옛 계획대로 나누지 않는다. 후보에는 남겨 꺼진 효과의 원본 수명 묶음(아래)이 그 출력을 본다.
        vector<uint8>                listExcluded( listCandidate.size(), 0 );
        vector<RenderGraphAliasJoin> listJoin;
        for ( const RenderGraphPassDesc& pass : listPass )
        {
            const RenderPassKindInfo& info = RenderPassKindInfo::find( pass._type );
            for ( const RenderGraphPassDesc::ResolvedAttachment& output : pass._listResolvedColorOutput )
            {
                const auto outputIt = mapCandidateIndex.find( output._attachment );
                if ( outputIt == mapCandidateIndex.end() )
                    continue;
                if ( info.shouldBypassToSource() == false )
                    continue;
                if ( output._historyResource.empty() == false )
                    listExcluded[outputIt->second] = 1;
                for ( const RenderGraphPassDesc::ResolvedAttachment& input : pass._listResolvedInput )
                {
                    const auto inputIt = mapCandidateIndex.find( input._attachment );
                    if ( input._role != EngineTextureRole::SourceColor )
                        continue;
                    if ( inputIt == mapCandidateIndex.end() )
                    {
                        listExcluded[outputIt->second] = 1; // 원본이 후보가 아니면(깊이 · Load) 출력도 나누지 않는다
                        continue;
                    }
                    listJoin.push_back( RenderGraphAliasJoin{ static_cast<uint32>( inputIt->second ), static_cast<uint32>( outputIt->second ) } );
                }
            }
        }
        // 사슬(꺼진 효과 둘이 잇따라 원본을 가리킨다)도 한 구간이다 — 짝마다 맞추면 한 단계만 전파된다.
        RenderGraphAliasPlan::joinLifetimes( listCandidate, listJoin );
        vector<RenderGraphAliasCandidate> listAliasable;
        for ( size_t candidateIndex = 0; candidateIndex < listCandidate.size(); ++candidateIndex )
        {
            if ( listExcluded[candidateIndex] == 0 )
                listAliasable.push_back( listCandidate[candidateIndex] );
        }
        _state._transientAliasPlan = RenderGraphAliasPlan::make( listAliasable );
        SW_PROFILE_COUNT( "RT.Frame.transientAliases", _state._transientAliasPlan._mapAliasToOwner.size() );
    }

    bool FrameRecorder::registerFramePassCallbacks()
    {
        RenderGraph& frameGraph = _state._frameGraph;
        frameGraph.clear();
        _frameGraphContext.reset();
        for ( const RenderGraphResourceDesc& resource : _pipelineResource.getDesc()._listResource )
        {
            frameGraph.declareResource( resource._name, resource._kind );
        }
        const vector<RenderGraphPassDesc>& listFramePass = _pipelineResource.getDesc()._listFramePass;
        for ( uint32 index = 0; index < static_cast<uint32>( listFramePass.size() ); ++index )
        {
            const RenderGraphPassDesc& pass = listFramePass[index];
            // 접근은 XML 규칙에서 나온다(버퍼 입력 SRV · 출력 UAV · 간접 인자 · 복사 — `RenderPipelineAsset::makeFramePassAccesses`). 패스 번호(`_payload`)는 `_listFramePass` 차례다.
            frameGraph.addPass( pass._name, _pipelineResource.makeFramePassAccesses( pass ),
                                SW_DELEGATE_METHOD( RenderGraphPassExecuteFn, &FrameRecorder::onFrameGraphPassExecute, this ), pass._queue, index );
        }
        // 비동기 컴퓨트 큐가 없는 백엔드(DX11 · GL · WebGPU · 큐가 하나인 Vulkan 장치)는 AsyncCompute 패스를 그래픽스 큐로 계획한다(능력 표가 정한 길).
        const bool bAsyncCompute = _state._settings._bAsyncCompute != SW_FALSE && _pDevice != nullptr && _pDevice->getCapabilities()._bAsyncCompute != SW_FALSE;
        frameGraph.setAsyncComputeSupported( bAsyncCompute );
        // 프레임 패스가 없는 파이프라인(미리보기 · 시험 파이프라인)은 빈 그래프다 — 컬링 · 그리드 등은 PSO 도 없다(`FramePSOManager::getEnginePSO`).
        if ( listFramePass.empty() )
            return true;
        // 등록한 자원(`RenderGraphImportedResourceTable`)의 전이는 레벨 콜백이 낸다. 등록하지 않은 자원은 아직 패스가 스스로 전이한다(렌더 그래프 접근 핸들 ② 의 차례).
        frameGraph.setLevelPrologue( SW_DELEGATE_METHOD( RenderGraphLevelPrologueFn, &FrameRecorder::onFrameGraphLevelPrologue, this ) );
        if ( frameGraph.compile() == false )
        {
            SW_LOG_ERROR_ID( "FrameRecorder.FrameGraphCompileFailed", "Frame graph (_listFramePass) could not be compiled - see the cycle report above" );
            return false;
        }
        return true;
    }

    void FrameRecorder::recordFrameGraph( IRHIDevice* pDevice )
    {
        _importedResourceTable.reset();
        _framePassRecorder.beginFrame( *_pCmd, _importedResourceTable );
        RenderGraph& frameGraph = _state._frameGraph;
        // 장벽 누락 찾기(`-gv_serializePasses`)는 프레임마다 패킷의 설정 사본으로 두 그래프에 건다. 프레임 그래프가 뷰 그래프보다 먼저 기록된다.
        const RenderGraph::PassBarrierFn pfnPassBarrier =
            _state._settings._bSerializePasses != SW_FALSE ? SW_DEV_ONLY_FUNCTION( &issueFullBarrier<IRHICommandList> ) : nullptr;
        frameGraph.setPassBarrier( pfnPassBarrier );
        _state._graph.setPassBarrier( pfnPassBarrier );
        // 주인이 등록한 접근이 프레임 그래프의 시작이자 끝이다(언리얼 RegisterExternalBuffer) — 그래프가 끝에 되돌린다.
        frameGraph.importResources( _importedResourceTable );
        bool bOk = true;
        if ( frameGraph.getNodeCount() > 0 && frameGraph.getAsyncBatchCount() > 0 )
        {
            // 비동기 묶음이 있다 — 컴퓨트 큐 리스트를 그래프가 포크마다 열고 닫는다. 프리패스 리스트는 포크 · 조인에서 잘려 큐에 나가고 다시 열린다.
            if ( _asyncComputeCommand == nullptr )
                _asyncComputeCommand = pDevice->createAsyncComputeCommandList();
            const IRHIDevice::PassRecordingScope recordingScope{ *pDevice };
            bOk = _asyncComputeCommand != nullptr && frameGraph.executeOnQueues( _frameGraphContext, *pDevice, *_pCmd, _asyncComputeCommand.get() );
        }
        else if ( frameGraph.getNodeCount() > 0 )
        {
            const IRHIDevice::PassRecordingScope recordingScope{ *pDevice };
            bOk = frameGraph.execute( _frameGraphContext, _pCmd );
        }
        if ( bOk == false )
            SW_LOG_ERROR_ONCE_ID( "FrameRecorder.FrameGraphExecuteFailed", "Frame graph could not run - culling, light grid and skinning results are stale this frame" );
        // 버퍼 보기: 그래프가 되돌려 둔 접근(등록 접근)에서 읽고 그 상태로 되돌린다.
        if ( _pDebugChecks != nullptr && _state._pRenderDebug != nullptr )
            _pDebugChecks->recordAfterFrameGraph( *_pCmd, pDevice, _importedResourceTable, _frameGraphContext, _psoManager.getCache(), *_state._pRenderDebug );
        _framePassRecorder.endFrame( *_pCmd );
    }

    void FrameRecorder::onFrameGraphPassExecute( const RenderGraphPassContext& graphContext )
    {
        // 패스 번호(`_payload`)는 `_listFramePass` 차례다(`registerFramePassCallbacks`). 리스트는 그래프가 늘 싣는다 — 직렬 · 큐 실행이 같은 `recordPassBody` 다.
        const vector<RenderGraphPassDesc>& listFramePass = _pipelineResource.getDesc()._listFramePass;
        const uint32                       passIndex     = graphContext._payload;
        SW_ASSERT( passIndex < listFramePass.size() );
        IRHIPassCommandList* const pCmd = graphContext.getCommandList();
        if ( passIndex >= listFramePass.size() || pCmd == nullptr )
            return;
        const RenderGraphPassDesc& passDesc = listFramePass[passIndex];
        // 프레임 패스마다 GPU 시간(`GPU.<프레임 패스>` — gpu.timings · 렌더 디버거가 읽는다)을 고정 칸 쌍에 쓴다. 게이트는 뷰 패스와 같다(계측 스위치 · 칸 수).
        // 비동기 컴퓨트 큐 리스트(pCmd != _pCmd)는 백엔드가 큐 사이의 리셋 · 해석 순서와 시계를 대조했을 때만 잰다(`IRHIDevice::isComputeQueueTimestampComparable`).
        uint32 timestampBeginSlot = GPUPassScope::kNoTimestamp;
#if SW_PROFILE_COMPILED
        const uint32 frameSlot        = GPUTimestampSlotLayout::findFramePassSlot( passIndex );
        const bool   bQueueComparable = pCmd == _pCmd || ( _pDevice != nullptr && _pDevice->isComputeQueueTimestampComparable() );
        const bool   bWriteGPUTime    = _pDevice != nullptr && bQueueComparable && _state._gpuPassTimeline.isRecording() && frameSlot != constant::invalid_index::kUint32 &&
                                   ( frameSlot + 1u ) < _pDevice->getTimestampSlotCount();
        if ( bWriteGPUTime )
            timestampBeginSlot = frameSlot;
#endif
        // 이벤트 표시 + 브레드크럼(시작 · 끝) + GPU 시간 한 벌 — 캡처 · 장치 손실 보고 · 프레임 프로파일러에 프레임 패스 이름(XML 의 `_name`)이 남는다.
        const GPUPassScope scope{ *pCmd, passDesc._name.view(), timestampBeginSlot };
        // 패스 몸통은 선언한 접근 핸들로만 등록 자원을 받는다(`RenderGraphPassContext::getBuffer` · `uavBarrier`) — 표와 이 패스의 리스트를 문맥에 싣는다.
        RenderGraphPassContext passContext = graphContext;
        passContext._pResourceTable        = &_importedResourceTable;
        _framePassRecorder.executePass( passDesc._type, passContext );
    }

    void FrameRecorder::onGraphLevelPrologue( const RenderGraphLevelContext& levelContext )
    {
        // 뷰 그래프 — 등록 자원은 지금 뷰의 엔진 자원 표다(`registerViewResources`). 첨부는 풀에서 찾는다.
        issueLevelBarriers( levelContext, _viewResourceTable );
    }

    void FrameRecorder::onFrameGraphLevelPrologue( const RenderGraphLevelContext& levelContext )
    {
        issueLevelBarriers( levelContext, _importedResourceTable );
    }

    void FrameRecorder::issueLevelBarriers( const RenderGraphLevelContext& levelContext, const RenderGraphImportedResourceTable& table )
    {
        if ( _pDevice == nullptr || levelContext._pCommandList == nullptr )
            return;

        if ( levelContext._pListBarrier == nullptr )
            return;

        // 그래프가 실제로 바뀌는 전이만 추려서 준다. 여기서는 이름으로 텍스처를 찾아 레벨의 전이를 한 묶음으로 낸다(`IRHICommandList::transitionTextures` —
        // DX12 ResourceBarrier · Vulkan vkCmdPipelineBarrier 한 번, 언리얼 RDG 의 패스 앞 전이 배치와 같은 자리). 같은 자원을 여러 패스가 읽어도, 이미 맞는 상태여도 다시 내지 않는다.
        // 이 뷰에서 빠진 패스는 실행 계획에 없고 꺼진 효과의 출력을 읽는 접근은 계획이 원본 이름으로 바꿨다(`selectGraphPlan`) — 이름은 늘 그 이름으로 만든 텍스처다.
        // 등록 자원(프레임 그래프는 `_importedResourceTable`, 뷰 그래프는 지금 뷰의 `_viewResourceTable`)은 이름의 모든 칸을 버퍼는 `transitionBuffers` 한 번으로, UAV → UAV 는 UAV 배리어로 낸다.
        // 큐: 그래프가 그 패스의 리스트를 넘긴다 — 비동기 컴퓨트 패스의 전이는 컴퓨트 리스트에 들어간다(D3D12 는 그 큐가 받는 상태로 접는다).
        IRHICommandList&                                                   cmd = *levelContext._pCommandList;
        vector<RHITextureTransition, FrameAllocator<RHITextureTransition>> listTransition{ FrameAllocator<RHITextureTransition>{ _frameArena } };
        listTransition.reserve( levelContext._pListBarrier->size() );
        uint32 uavBarrierCount = 0;
        for ( const RenderGraphBarrier& barrier : *levelContext._pListBarrier )
        {
            bool                  bRegistered = false;
            const vector<uint32>* pSlots      = table.findSlots( barrier._resource );
            for ( size_t slot = 0; pSlots != nullptr && slot < pSlots->size(); ++slot )
            {
                const uint32 entryIndex = ( *pSlots )[slot];
                if ( entryIndex == constant::invalid_index::kUint32 || table.getEntries()[entryIndex]._viewable != barrier._viewable )
                    continue;
                const RenderGraphImportedResourceTable::Entry& entry = table.getEntries()[entryIndex];
                bRegistered                                          = true;
                if ( barrier._viewable == RenderGraphViewableKind::Buffer )
                {
                    if ( barrier._bUAVBarrier != 0 )
                    {
                        cmd.uavBarrier( entry.getBuffer() );
                        ++uavBarrierCount;
                    }
                    else if ( const optional<RHIBufferState> state = findRenderGraphBufferState( barrier._access ) )
                    {
                        // 그래프가 만든 버퍼의 첫 쓰기 — 앞 이름(앞 뷰의 그래프)이 같은 버퍼를 UAV 로 남겼으면 상태 전이가 없다. 그 쓰기를 기다린다.
                        const bool bFirstUAVWrite = barrier._before.has_value() == false && barrier._access == RenderGraphAccess::UnorderedAccess;
                        if ( entry._bGraphOwned && bFirstUAVWrite )
                        {
                            cmd.uavBarrier( entry.getBuffer() );
                            ++uavBarrierCount;
                        }
                        _levelBufferTransitions.add( entry.getBuffer(), *state );
                    }
                }
                else if ( barrier._bUAVBarrier != 0 )
                {
                    cmd.uavBarrierTexture( entry.getTexture() );
                    ++uavBarrierCount;
                }
                else if ( const optional<RHITextureState> state = findRenderGraphTextureState( barrier._access ) )
                {
                    listTransition.push_back( RHITextureTransition{ entry.getTexture(), *state } );
                }
            }
            // 등록하지 않은 버퍼는 이 프레임 · 뷰에 일하지 않는다(등록 조건이 실행 조건) — 전이를 내지 않는다.
            if ( bRegistered || barrier._viewable != RenderGraphViewableKind::Texture )
                continue;
            // 컴퓨트로 쓰고 읽는 첨부(UAV · UAV 읽기) — 앞 레벨의 UAV 쓰기 뒤면(`_bUAVBarrier`) 상태는 그대로이고 텍스처 UAV 배리어로 기다린다.
            if ( barrier._access == RenderGraphAccess::UnorderedAccess || barrier._access == RenderGraphAccess::UnorderedAccessRead )
            {
                const TransientAttachmentPool::Attachment* const pOwn = activePool().findOwn( barrier._resource );
                if ( pOwn != nullptr && pOwn->_texture != nullptr )
                {
                    if ( barrier._bUAVBarrier != 0 )
                    {
                        cmd.uavBarrierTexture( pOwn->_texture );
                        ++uavBarrierCount;
                    }
                    else
                    {
                        listTransition.push_back( RHITextureTransition{ pOwn->_texture, RHITextureState::UnorderedAccess } );
                    }
                }
                continue;
            }
            const bool bAttachmentWrite = barrier._access == RenderGraphAccess::RenderTarget || barrier._access == RenderGraphAccess::DepthWrite;
            const bool bShaderRead      = barrier._access == RenderGraphAccess::ShaderRead || barrier._access == RenderGraphAccess::DepthRead;
            if ( bAttachmentWrite )
            {
                // 스왑체인은 전용 핸들(`kRHIBackBufferTexture`)이다. 이름으로는 트랜지언트에서 찾을 수 없다.
                if ( barrier._resource == attachmentNames()._swapchain )
                {
                    listTransition.push_back( RHITextureTransition{ kRHIBackBufferTexture, RHITextureState::RenderTarget } );
                    continue;
                }
                const TransientAttachmentPool::Attachment* const pOwn = activePool().findOwn( barrier._resource );
                if ( pOwn == nullptr || pOwn->_texture == nullptr )
                    continue;
                // 힙에 겹쳐 놓은 텍스처는 같은 바이트의 앞 텍스처 일이 끝난 뒤에 쓴다(앨리어싱 배리어). 묶음보다 먼저 낸다 — 앨리어싱 시작이 내용을 버린 뒤에 첫 쓰기 전이가 온다.
                // 쓰기 전이마다 내도 맞다 — 첫 쓰기만 골라내는 표를 두지 않는다.
                if ( pOwn->_bPlaced != 0 )
                    levelContext._pCommandList->beginTextureAlias( pOwn->_texture );
                listTransition.push_back( RHITextureTransition{ pOwn->_texture, RHITextureState::RenderTarget } );
            }
            else if ( bShaderRead )
            {
                const TransientAttachmentPool::Attachment* const pOwn = activePool().findOwn( barrier._resource );
                if ( pOwn != nullptr && pOwn->_texture != nullptr )
                    listTransition.push_back( RHITextureTransition{ pOwn->_texture, RHITextureState::ShaderResource } );
            }
        }
        _graphTransitionCount += static_cast<uint32>( listTransition.size() + _levelBufferTransitions.getPending().size() ) + uavBarrierCount;
        _levelBufferTransitions.flush( cmd );
        if ( listTransition.empty() == false )
            cmd.transitionTextures( listTransition.data(), static_cast<uint32>( listTransition.size() ) );
    }

    void FrameRecorder::onGraphPassExecute( const RenderGraphPassContext& graphContext )
    {
        if ( _pDevice == nullptr )
            return;

        // 패스 번호(`_payload`)는 파이프라인 패스 차례이고 그 뒤가 모듈 확장 패스다(`registerPassCallbacks`) — 이름 해시로 다시 찾지 않는다.
        const vector<RenderGraphPassDesc>& listPass    = _pipelineResource.getDesc()._listPass;
        const uint32                       passCount   = static_cast<uint32>( listPass.size() );
        const uint32                       passIndex   = graphContext._payload;
        const bool                         bModulePass = passIndex >= passCount;
        const uint32                       moduleIndex = bModulePass ? passIndex - passCount : 0u;
        SW_ASSERT( bModulePass == false || moduleIndex < _extensionHost.getPasses().size() );
        if ( bModulePass && moduleIndex >= _extensionHost.getPasses().size() )
            return;
        // 이번 뷰에 할 일이 없는 패스(뷰 패스 고르기)는 이 뷰의 실행 계획에 없다(`selectGraphPlan`) — 여기 오지 않는다.
        SW_ASSERT( bModulePass || isPassDisabledInView( passIndex ) == false );

        // 패스 로컬 상태를 새로 만든다. 주의: 멤버 _pCmd 를 저장하고 복원하는 방식은 "한 번에 한 패스만 돈다" 는 전제라 병렬 기록에서 서로를 덮어쓴다.
        // 패스 슬롯(= 패스 번호)의 컨텍스트에 프레임 시드를 대입한다. 복사본을 새로 만들면 값 목록과 레지스트리가 프레임마다 다시 늘어난다.
        // 슬롯 수는 submitGraph 가 기록 전에 맞춰 둔다(`FramePassContextSlots` — 워커는 제 칸만 고친다).
        SW_ASSERT( passIndex < _passContextSlots.size() );
        if ( passIndex >= _passContextSlots.size() )
            return;
        FramePassContext& passContext = _passContextSlots.slot( passIndex );
        {
            SW_PROFILE_SCOPE( "RT.Pass.contextCopy" ); // 값 목록 · 레지스트리 맵 복사(패스마다)
            passContext = _state._frameContext;
        }
        passContext._passName = graphContext._passName;
        passContext._pCmd     = graphContext.getCommandList(); // 직렬 · 병렬 모두 그래프가 패스의 리스트를 싣는다(`recordPassBody`) — 패스 기록 면만
        // 패스 몸통은 뷰 엔진 자원(`ViewGraphResource`)을 선언한 핸들로만 받고 패스 안 왕복도 그 핸들로 옮긴다 — 지금 뷰의 표를 실은 문맥을 넘긴다(몸통이 도는 동안만 산다).
        RenderGraphPassContext viewGraphContext = graphContext;
        viewGraphContext._pResourceTable        = &_viewResourceTable;
        passContext._pGraphPass                 = &viewGraphContext;
        // PassCB 슬롯은 첫 그리기가 올릴 때 받는다(`bindForDraw`).
        if ( passContext._pCmd == nullptr )
            return;
        if ( bModulePass )
        {
            executeExtensionPass( passContext, _extensionHost.getPasses()[moduleIndex] );
            passContext._pCmd->endRenderPass(); // 모듈 패스는 렌더 패스를 열어 두지 않는다 — 앞 패스가 열어 둔 것도 여기까지다
            return;
        }

        // 타입은 로드 시점에 한 번 해석해 둔 값을 쓴다. 여기서 문자열을 다시 비교하면 디스패치와
        // PSO 생성이 서로 다른 표기를 받아 줄 여지가 생긴다.
        const RenderGraphPassDesc& passDesc = listPass[passIndex];
        // 개발 보기 `gpu.show <첨부>` 는 Present 가 선언 밖 첨부를 읽는 유일한 길이다 — 무엇을 보일지가 실행 중에 바뀌어(개발 명령) 선언으로 적을 수 없다.
        // 패스 몸통은 전체 리스트에 닿지 않으므로 실행기(그래프 문맥의 friend — 이 한 자리)가 몸통 앞에서 이 패스의 리스트로 옮긴다(개발 전용).
        if ( passDesc._type == RenderPassKind::Present && graphContext._pCommandList != nullptr )
            prepareVisualizedAttachment( *graphContext._pCommandList );

#if SW_PROFILE_COMPILED
        // GPU 시간은 패스 인덱스로 고정된 슬롯 쌍에 기록한다. 패스는 병렬로 기록될 수 있어
        // 흐르는 카운터를 쓰면 경쟁이 된다. 인덱스로 고정하면 각 패스가 자기 슬롯 두 개만 건드린다.
        //
        // 계측에는 비용이 든다. 타임스탬프 하나가 GPU 파이프라인에 표식을 넣고 프레임 끝에
        // resolve 와 읽기가 붙는다. 그래서 (1) Shipping 에서는 이 블록이 통째로 사라지고,
        // (2) Dev 에서도 프로파일러가 켜져 있을 때만 기록한다(`-gv_profileFrames`).
        const uint32 timestampBegin = passIndex * 2u;
        // 패스 슬롯은 패스 번호로 고정이라 주 시점만 기록한다(추가 뷰가 같은 슬롯을 다시 쓰면 주 시점의 시간이 덮인다).
        const bool bWriteGPUTime = _pDevice != nullptr && isRenderingExtraView() == false && _state._gpuPassTimeline.isRecording() &&
                                   passIndex < GPUTimestampSlotLayout::kTimedPassCapacity && ( timestampBegin + 1u ) < _pDevice->getTimestampSlotCount();
        if ( bWriteGPUTime )
            passContext._pCmd->writeTimestamp( timestampBegin );
#endif

        executePass( passContext, passDesc );

#if SW_PROFILE_COMPILED
        if ( bWriteGPUTime )
            passContext._pCmd->writeTimestamp( timestampBegin + 1u );
#endif
        // 앞 패스가 열어 둔 렌더 패스를 이 패스가 잇지 않았으면(그리지 않고 끝난 패스) 여기서 닫는다 — 열어 둔 패스는 다음 패스 하나까지만 산다.
        if ( passDesc._bSuspendRenderPass == SW_FALSE )
            passContext._pCmd->endRenderPass();
        passContext._pGraphPass = nullptr; // 문맥은 이 함수의 지역 값이다 — 몸통 밖에서 가리키지 않는다
    }

    void FrameRecorder::registerViewResources( FrameViewTarget& view )
    {
        SW_ASSERT( &view == _pActiveView ); // 고르기 결과(`isPassEnabledInView`)는 지금 뷰의 것이다
        _viewResourceTable.reset();
        // 등록 접근은 이 뷰 그래프의 시작이자 끝이다 — 아래 끝에서 그래프에 들이고, 그래프가 끝에 그 접근으로 되돌린다(패스가 돌지 않아 UAV 로 남은 자원도 다음 사용자가 같은 상태를 본다).
        // 자동 노출 — 이번 프레임에 재는 뷰만(`prepareAutoExposure`). 지난 칸을 읽고 이번 칸에 쓴다.
        if ( view._autoExposureHistory.isWritten() && view._autoExposureHistory.isValid() )
        {
            _viewResourceTable.registerTexture( ViewGraphResource::autoExposureHistory()._name, 0, view._autoExposureHistory.getPrevious()._texture, RenderGraphAccess::ShaderRead );
            _viewResourceTable.registerTexture( ViewGraphResource::autoExposureTarget()._name, 0, view._autoExposureHistory.getCurrent()._texture, RenderGraphAccess::ShaderRead );
        }
        // 기록 첨부의 기록 — 쓰는 패스가 도는 뷰만(`applyViewPassSelection`). 지난 프레임의 복사 끝에 셰이더 읽기로 남았다.
        for ( const FrameAttachmentHistory& attachmentHistory : view._listAttachmentHistory )
        {
            if ( attachmentHistory._history.isWritten() && attachmentHistory._history.isValid() )
                _viewResourceTable.registerTexture( attachmentHistory._resource, 0, attachmentHistory._history.getCurrent()._texture, RenderGraphAccess::ShaderRead );
        }
        // FSR 1 — 이번 프레임에 키우는 뷰만(`prepareUpscale`).
        if ( view._bUpscaleThisFrame == SW_TRUE && view._upscaleIntermediate.isValid() )
            _viewResourceTable.registerTexture( ViewGraphResource::upscaleIntermediate()._name, 0, view._upscaleIntermediate._texture, RenderGraphAccess::ShaderRead );
        // 그림자 캐시 층 — 다시 그리는 프레임만(층은 모든 뷰가 같아 처음 그리는 뷰가 다시 그리고 표시를 내린다). 다시 그리지 않는 프레임은 층이 셰이더 읽기 그대로라 전이가 없다.
        const ShadowCache& cache         = _state._shadowCache;
        const bool         bLayerRebuild = cache.usesCacheLayer() && cache.needsRebuild();
        if ( bLayerRebuild && cache.getLayer()._texture != nullptr )
            _viewResourceTable.registerTexture( ViewGraphResource::shadowCacheLayer()._name, 0, cache.getLayer()._texture, RenderGraphAccess::ShaderRead );
        // 후처리 머티리얼의 앞 결과 사본 — 그 자리에 이어 그리는 머티리얼이 있는 뷰만 만들었다(`FramePostProcessMaterials::prepareChain`).
        if ( view._postProcessChainBeforeTonemap.isValid() )
            _viewResourceTable.registerTexture( ViewGraphResource::postProcessChainBeforeTonemap()._name, 0, view._postProcessChainBeforeTonemap._texture, RenderGraphAccess::ShaderRead );
        if ( view._postProcessChainAfterTonemap.isValid() )
            _viewResourceTable.registerTexture( ViewGraphResource::postProcessChainAfterTonemap()._name, 0, view._postProcessChainAfterTonemap._texture, RenderGraphAccess::ShaderRead );
        // 이번 장면 깊이로 HZB 를 짓는 패스(화면 공간 반사)와 2 단계 가림의 뒤 단계(주 시점)가 쓰는 깊이 사본 · HZB · 컬링 버퍼.
        _framePassRecorder.registerViewGraphResources( _viewResourceTable, view, isPassEnabledInView( _pipelineResource.findUniquePass<RenderPassKind::ScreenSpaceReflection>() ) );
        _state._graph.importResources( _viewResourceTable );
        // 디퍼드 조명 타일 — 조명 패스가 도는 뷰에서 분류를 돌릴 수 있을 때만(능력 · PSO). 이 그래프 안에서 쓰고 버리므로 그래프가 만든다. 등록이 곧 실행 조건이다(`executeTiledLighting`).
        if ( isPassEnabledInView( _pipelineResource.findUniquePass<RenderPassKind::Lighting>() ) && isTiledLightingReady( view ) )
        {
            constexpr RHIBufferUsage kArgsUsage = RHIBufferUsage::UnorderedAccess | RHIBufferUsage::IndirectArgs | RHIBufferUsage::Raw | RHIBufferUsage::ShaderResource;
            _state._graph.createBuffer( ViewGraphResource::deferredTileArgs()._name, RenderGraphBufferDesc{ static_cast<uint32>( sizeof( RHIDrawIndirectCommand ) ), kDeferredTileClassCount, kArgsUsage } );
            _state._graph.createBuffer( ViewGraphResource::deferredTileList()._name,
                                        RenderGraphBufferDesc{ static_cast<uint32>( sizeof( uint32 ) ), kDeferredTileClassCount * view._deferredTileCapacity, kRHIStructuredReadWriteUsage } );
        }
        if ( _pDevice != nullptr )
            _state._graph.allocateBuffers( *_pDevice, _viewResourceTable );
        selectGraphPlan();
    }

    void FrameRecorder::selectGraphPlan()
    {
        const vector<RenderGraphPassDesc>& listPass = _pipelineResource.getDesc()._listPass;
        const TransientAttachmentPool&     pool     = activePool();
        // 칸마다 — 돈다 · 빠지고 출력은 그대로이거나 없다 · 빠지고 출력이 원본을 가리킨다. 같은 패스가 빠져도 가리키는지가 다르면 읽는 쪽의 전이가 다르다.
        constexpr uint8 kOmitted   = 1;
        constexpr uint8 kForwarded = 2;
        _listScratchPassState.assign( listPass.size(), 0 );
        for ( uint32 passIndex = 0; passIndex < static_cast<uint32>( listPass.size() ); ++passIndex )
        {
            if ( isPassDisabledInView( passIndex ) == false )
                continue;
            const bool bForwarded            = VectorUtil::containsIf( listPass[passIndex]._listResolvedColorOutput, [&pool]( const RenderGraphPassDesc::ResolvedAttachment& output )
                       { return pool.isForwarded( output._attachment ) && pool.resolveName( output._attachment ).empty() == false; } );
            _listScratchPassState[passIndex] = bForwarded ? kForwarded : kOmitted;
        }
        if ( _state._graph.selectPlan( _listScratchPassState ) )
            return;
        unordered_map<hashed_string, hashed_string> mapForward;
        for ( const RenderGraphPassDesc& pass : listPass )
        {
            for ( const RenderGraphPassDesc::ResolvedAttachment& output : pass._listResolvedColorOutput )
            {
                if ( pool.isForwarded( output._attachment ) )
                    mapForward[output._attachment] = pool.resolveName( output._attachment );
            }
        }
        SW_PROFILE_COUNT( "RT.Graph.planBuilds", 1 ); // 계획을 새로 지은 수 — 켜짐 조합이 프레임마다 바뀌면 는다
        _state._graph.addPlan( _listScratchPassState, mapForward );
    }

    void FrameRecorder::setInputRoleEnabled( EngineTextureRole role, bool bEnabled )
    {
        const uint32 bit = EnumUtil::bit<uint32>( role );
        if ( bEnabled )
            _disabledInputRoleMask &= ~bit;
        else
            _disabledInputRoleMask |= bit;
    }

    EngineTextureRole FrameRecorder::resolveInputRole( EngineTextureRole role )
    {
        // Invalid 는 로드 검증이 첨부 역할로 받지 않는다(tryParseAttachmentRole). 닿으면 원본 색 칸으로 둔다.
        return role < EngineTextureRole::Count ? role : EngineTextureRole::SourceColor;
    }

    void FrameRecorder::registerDeclaredInputs( FramePassContext& context, const RenderGraphPassDesc& passDesc )
    {
        for ( const RenderGraphPassDesc::ResolvedAttachment& input : passDesc._listResolvedInput )
        {
            const EngineTextureRole role = input._role;
            if ( ( _disabledInputRoleMask & EnumUtil::bit<uint32>( role ) ) != 0 )
                continue;
            // 이 뷰에서 빠진 패스의 출력은 걸리지 않는다(`registerPassTexture`) — 로드 검증 3-7 이 선택 입력만 그렇게 읽게 한다.
            registerPassTexture( context, resolveInputRole( role ), input._attachment );
        }
    }
} // namespace sw
