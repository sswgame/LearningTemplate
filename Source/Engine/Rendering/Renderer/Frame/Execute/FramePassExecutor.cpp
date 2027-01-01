/**
 * @file FramePassExecutor.cpp
 * @brief 프레임 패스 실행기입니다 — 프레임 시작의 자원 등록, 실행 원형이 함께 쓰는 도움 함수(깊이 사본 · 장면 깊이 HZB · 입자 입력), 프레임 끝의 되읽기.
 *        패스 종류마다의 기록(실행 원형)은 `<원형>PassExecutor.cpp` 가 몸통과 등록 줄을 든다(PassExecutorRegistration.h).
 * @details 순서는 여기에 없다. 파이프라인 XML 의 `_listFramePass` 가 자원(`_listResource`)의 읽기 · 쓰기로 선언하고 프레임 그래프가 정한다
 *          (애니메이션 · 모프 · 스킨이 컬링보다 앞인 것(컬링이 이번 프레임 바운드로 판정한다)은 `InstanceBuffer` · `DeformVertices` 의 쓰기 · 읽기다).
 *          프레임 시작에 등록한 버퍼(`beginFrame`)의 앞뒤 전이는 그래프가 내고, 패스는 안의 UAV 배리어 · 왕복 전이만 선언한 접근 핸들로 낸다.
 *          상수 버퍼는 `RHIConstantBuffer` 이고 프레임 데이터(`FrameRenderState::_deform` · 뷰)에 있다.
 */
#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Execute/FramePassExecutor.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Renderer/Frame/AttachmentNames.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameGPUCulling.h"
#include "Engine/Rendering/Renderer/Frame/Execute/FrameGraphResource.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/Execute/ViewGraphResource.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewTarget.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraphImportedResourceTable.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"
#include "Engine/Rendering/Renderer/VFX/VFXGPUSimulation.h"
#include "Engine/World/Environment/Surface/SurfaceDeformLayer.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    FramePassExecutor::FramePassExecutor( IRHIDevice* const& pDevice, FrameRenderState& state, FramePSOManager& psoManager, FrameGPUCulling& gpuCulling )
        : _pDevice{ pDevice }
        , _state{ state }
        , _psoManager{ psoManager }
        , _gpuCulling{ gpuCulling }
    {
    }

    const vector<hashed_string>& FramePassExecutor::getReadsAfterFrameGraph() const
    {
        return _state._particleRenderer.getGPUSimulation().writesParticleLights() ? FrameGraphResource::getMeshInputAndLights() : FrameGraphResource::getMeshInput();
    }

    void FramePassExecutor::ensureResources()
    {
        // 셰이더 메시지 링은 PSO 보다 먼저 만든다 — 메시지 변형 PSO 는 이 버퍼 없이는 돌릴 수 없으므로 만들지 못하면 멈춘다(폴백 없음).
        if ( _state._gpuMessages.initialize( _pDevice ) == false )
            FatalFormat::reportFatalError( "GPU messages are on but the message ring could not be created - see the log above" );
        const GPUInstance noInstance{};
        if ( _instancePlaceholder.ensureCapacity( _pDevice, sizeof( GPUInstance ), 1, RHIBufferUsage::ShaderResource, true, false, &noInstance ) == false )
            SW_LOG_ERROR_ID( "FramePassExecutor.FailedCreateInstancePlaceholder", "마커 투영의 인스턴스 자리 표시 버퍼를 만들지 못했다 - GPU 로 투영하는 마커가 빈 슬롯을 바인딩한다" );
    }

    void FramePassExecutor::releaseResources()
    {
        _instancePlaceholder.release( _pDevice );
        _state._gpuMessages.shutdown();
        _state._vfxMeshReadback.release( _pDevice );
        _state._vfxParticleReadback.release( _pDevice );
    }

    void FramePassExecutor::beginFrame( IRHICommandList& cmd, RenderGraphImportedResourceTable& table )
    {
        _state._gpuMessages.poll();
        _state._vfxMeshReadback.poll();
        _state._vfxParticleReadback.poll();
        _state._gpuMessages.transitionForWrite( *_pDevice, cmd ); // 준비 단계의 업로드(`prepareGPUMessageControl`)가 읽기 상태로 남긴다. 패스 몸통은 전이하지 않는다
        // 가닥 머리카락은 그래프 자원이 아니라 상태 버퍼를 스스로 전이하므로, 패스보다 먼저 한 번에 푼다.
        _state._strandHairRenderer.simulate( cmd, _psoManager.getComputePSO( "StrandHairSimulate" ) );
        // 물 잔물결 층도 제 버퍼 · 텍스처를 스스로 전이한다. 물을 그리는 패스보다 먼저 한 걸음을 푼다.
        _state._waterRipple.simulate( cmd, _psoManager.getComputePSO( "WaterRippleSimulate" ) );
        // 표면 변형 층(자국 · 수면 물결)도 제 버퍼 · 텍스처를 스스로 전이한다. 지면 · 물을 그리는 패스보다 먼저 푼다.
        if ( _state._surfaceDeform._pLayer != nullptr )
            _state._surfaceDeform._pLayer->simulate( cmd, _psoManager.getComputePSO( "SurfaceDeformSimulate" ) );
        // 컬링 일감은 프레임 시작에 모은다 — 등록(아래 `registerCullResources`)과 디스패치(GPUCull 패스)가 같은 목록을 본다. 준비되지 않은 추가 뷰를 쉬게 하므로 HZB 등록보다 앞이다.
        _gpuCulling.beginFrame();
        // 이번 프레임에 짓는 뷰의 피라미드 · 가림 타일 — 그래프가 짓기 앞(UAV) · 컬링 앞(SRV) 전이를 낸다. 칸 번호는 `recordFrameHZBs` 와 같다.
        for ( uint32 viewIndex = 0; viewIndex < static_cast<uint32>( _state._listView.size() ); ++viewIndex )
        {
            const FrameViewTarget& view = *_state._listView[viewIndex];
            if ( view._bRenderThisFrame == SW_TRUE && shouldBuildFrameHZB( view ) )
                HZBOcclusion::registerFrameResources( table, viewIndex, view );
        }
        // GPU 입자 — 방출기 버퍼(시뮬레이션 · 정렬 · 메시 쓰기의 세 프레임 패스)와, 이번 프레임에 쓸 때만 라이트 버퍼 GPU 구간 · 인스턴스 칸(쓰지 않는 프레임에 UAV 로 오가지 않게).
        const VFXGPUSimulation& simulation = _state._particleRenderer.getGPUSimulation();
        simulation.registerFrameResources( table );
        if ( simulation.writesParticleLights() )
            table.registerBuffer( VFXGPUSimulation::getLightBufferUAV()._name, 0, _state._lightBuffer.getBuffer(), RenderGraphAccess::ShaderRead );
        // 이번 프레임에 쓰는 패스가 있는 버퍼만 등록한다 — 쓰지 않는 프레임은 등록 접근(셰이더 읽기)에서 쉬어 쓰는 패스 앞뒤의 전이가 나지 않는다(읽는 패스는 이미 그 상태를 본다).
        if ( shouldAnimateInstances() || simulation.writesMeshInstances() )
            table.registerBuffer( VFXGPUSimulation::getInstanceBufferUAV()._name, 0, _state._gpuScene.getInstanceBuffer(), RenderGraphAccess::ShaderRead );
        const GPUDeformPool& morphPool           = _state._deform._meshMorphPool;
        const bool           bDeformDispatchable = morphPool.isDispatchable() || morphPool.isSkinDispatchable();
        if ( morphPool.getMorphBuffer().isValid() && bDeformDispatchable )
            table.registerBuffer( FrameGraphResource::deformVertices(), 0, morphPool.getMorphBuffer(), RenderGraphAccess::ShaderRead );
        if ( morphPool.isSkinDispatchable() )
            table.registerBuffer( FrameGraphResource::skinPalette(), 0, morphPool.getSkinPaletteBuffer(), RenderGraphAccess::ShaderRead );
        if ( _state._lightBuffer.getGPUGridViewCount() > 0 )
            table.registerBuffer( FrameGraphResource::lightGrid(), 0, _state._lightBuffer.getGPUGridBuffer(), RenderGraphAccess::ShaderRead );
        _gpuCulling.registerCullResources( table );
        registerDepthHistoryResources( table );
        // 실시간 프로브 · 화면 마커 — 도는 프레임에만(등록 접근: 프로브 · 사각형은 그리기가 읽는 셰이더 읽기, 프로브 기록은 컴퓨트만 읽고 쓴다).
        const bool bUpdateProbes = shouldUpdateRealtimeProbes();
        if ( bUpdateProbes || _state._lightBuffer.hasPendingReflectionFilter() )
            table.registerBuffer( FrameGraphResource::probeIrradiance(), 0, *_state._lightBuffer.findProbeBuffer(), RenderGraphAccess::ShaderRead );
        if ( bUpdateProbes )
        {
            table.registerBuffer( FrameGraphResource::probeHistory(), 0, _state._probeUpdater.getHistoryBuffer(), RenderGraphAccess::UnorderedAccess );
            // 복셀은 칠하는 프레임에만 등록한다 — 바뀐 것이 없으면 셰이더 읽기에서 쉰다.
            if ( _state._probeUpdater.hasPendingVoxelize() )
                table.registerBuffer( FrameGraphResource::sceneVoxelBuffer(), 0, _state._probeUpdater.getVoxelBuffer(), RenderGraphAccess::ShaderRead );
        }
        if ( _state._canvasRenderer.getMarkerCount() > 0 && _state._canvasRenderer.getQuadBuffer().isValid() )
            table.registerBuffer( FrameGraphResource::canvasMarkers(), 0, _state._canvasRenderer.getQuadBuffer(), RenderGraphAccess::ShaderRead );
    }

    void FramePassExecutor::prepareGPUMessageControl( const RHIUploadPhase& phase )
    {
        // 이번 프레임의 출력 선택(`GPUMessageSelection`)과 로그 예산을 그래프 기록 전에 올린다.
        _state._gpuMessages.updateControl( phase, _state._devSettings._messageSelection, _state._settings._diagnostics._gpuMessageLogBudget );
    }

    void FramePassExecutor::executePass( const hashed_string& type, const RenderGraphPassContext& graphContext )
    {
        // 리스트가 없으면(GPU 없는 테스트) 기록하지 않는다. 실행 함수는 패스 기록 면(`graphContext.getCommandList()`)이 있다고 보고 쓴다 — 전이는 이 패스가 쓰기로 선언한 자원의
        // `RenderGraphPassContext::transition` 뿐이다.
        if ( graphContext.getCommandList() == nullptr )
            return;
        const PassExecutor executor = findPassExecutor( type );
        // 로드 검증(`RenderPipelineAsset::validate`)이 프레임 패스 목록에 다른 종류를 받지 않는다. 그 종류의 줄이 적은 원형 이름이 등록부에 없으면 기록할 함수가 없다 — 건너뛰지 않고 멈춘다.
        if ( executor == nullptr )
            FatalFormat::reportFatalError( "프레임 패스 종류 '%#' 이 적은 실행 원형이 프레임 패스 원형 등록부에 없다(FramePassExecutorRegistration) - 패스 종류 표의 _executor 철자를 본다", type );
        executor( FramePassExecuteContext{ *this, _state, _psoManager, graphContext } );
    }

    SW_DEFINE_REGISTRY( FramePassExecuteContext::getPassExecutorEntries, FramePassExecutorRegistration::EntryList, RegistrationOrder::Insertion, TextCase::IgnoreCase )

    FramePassExecutor::PassExecutor FramePassExecutor::findPassExecutor( const hashed_string& type )
    {
        // 프레임 패스 종류의 줄이 원형을 이름으로 고른다(`RenderPassTypeInfo::getExecutorName`). 이름을 적지 않은 프레임 패스는 표 검사가 거절한다.
        const RenderPassTypeInfo& info           = RenderPassTypeInfo::find( type );
        const bool                bNamesExecutor = info.isFramePass() && info.getExecutorName().empty() == false;
        return bNamesExecutor ? FramePassExecutorRegistration::find( info.getExecutorName() ) : nullptr;
    }

    void FramePassExecutor::endFrame( IRHICommandList& cmd )
    {
        // 프레임 그래프의 디스패치가 끝났다 — 링을 읽기 버퍼로 복사하는 명령을 넣는다(그래픽스 패스의 기록은 다음 프레임 사본에 실린다).
        _state._gpuMessages.requestReadback( cmd );
        // 가림 타일의 되읽기 — 짓기(HZBBuild 패스)와 컬링이 끝난 프레임 끝이다. 컬링이 없는 백엔드(DX11)는 짓지 않는다.
        _gpuCulling.getOcclusion().requestReadback( cmd, _pDevice, _gpuCulling.isOcclusionCullingEnabled(), _state.getMainView() );
        // 2 단계 가림의 뒤 단계는 뷰 그래프에서 개수를 더한다 — 그 프레임의 컬링 결과는 뷰 뒤에 복사한다(`FrameGraphExecutor::recordFrameTail`).
        // 조인하지 않은 비동기 묶음이 있는 프레임도 뒤로 미룬다 — 입자 되읽기가 컴퓨트 큐가 아직 쓰는 페이지를 그래픽스 큐에서 복사하면 두 큐가 겹친다(D3D12 id 1047).
        _bCullReadbackAfterViews = _gpuCulling.needsCullReadbackAfterViews() || _state._frameGraph.hasPendingAsync() ? SW_TRUE : SW_FALSE;
        if ( _bCullReadbackAfterViews == SW_FALSE )
            requestCullResultReadback( cmd );
    }

    void FramePassExecutor::requestCullResultReadback( IRHICommandList& cmd )
    {
        if ( _pDevice == nullptr )
            return;
        // GPU 메시 입자의 살아 있는 수 · 주 시점이 그린 수(자동화 감시 값 `VFX.GPUMesh*`)
        _state._vfxMeshReadback.requestReadback( *_pDevice, cmd, _state._particleRenderer.getGPUSimulation(), _state._gpuScene.getInstances(), _state._gpuScene.getCullArgs()._buffer,
                                                 _gpuCulling.isGPUCullingActive() );
        _state._vfxParticleReadback.requestReadback( *_pDevice, cmd, _state._particleRenderer.getGPUSimulation() );
        _gpuCulling.requestVisibilityReadback( cmd );
    }

    bool FramePassExecutor::shouldAnimateInstances() const
    {
        // 회전을 요청한 인스턴스가 하나도 없으면 디스패치 자체를 건너뛴다. 안 그러면 회전을 쓰지 않는 씬도
        // 매 프레임 인스턴스당 96바이트를 읽고 아무 일도 하지 않는다. 컬링 능력과는 무관하다(DX11 도 돈다).
        const bool bSpinAnimationNeeded =
            _state._gpuScene.isUploaded() && _state._gpuScene.getInstanceSlotCount() > 0 && _state._gpuScene.getSpinInstanceCount() > 0;
        return bSpinAnimationNeeded && _psoManager.getEnginePSO( "InstanceAnimation" ) != nullptr && _state._deform._instanceAnimationCb.isValid() &&
               _state._gpuScene.getInstanceBuffer()._uav != kInvalidDescriptorIndex;
    }

    bool FramePassExecutor::canCopyDepthHistory( const FrameViewTarget& view ) const
    {
        // 읽는 쪽이 없으면 옮기지 않는다 — 화면 크기 R32 전체 화면 복사라 타일 기반 GPU 의 대역을 그냥 쓴다. 읽는 쪽은 프레임 HZB(가림 컬링)와 주 시점의 지난 깊이에
        // 부딪히는 GPU 입자 둘이다(뷰 그래프의 HZB 는 스스로 다시 옮긴다).
        const bool bReadByFrameHZB  = _gpuCulling.isOcclusionCullingEnabled() && view._bHistoryReset == SW_FALSE && view._bRenderThisFrame == SW_TRUE;
        const bool bReadByParticles = &view == &_state.getMainView() && VFXGPUSimulation::usesCollisionMethod( _state._gpuScene.getParticleBatches(), _state._gpuScene.getVFXMeshEmitters(), VFXCollisionMethod::SceneDepth );
        return view._depthHistory._bLastFrameDepthValid == SW_TRUE && ( bReadByFrameHZB || bReadByParticles ) && canCopySceneDepth( view );
    }

    bool FramePassExecutor::canCopySceneDepth( const FrameViewTarget& view ) const
    {
        const bool bHasTarget = view._depthHistory._copy.isValid() && _psoManager.getEnginePSO( "DepthHistory" ) != nullptr;
        return bHasTarget && view.findSceneDepth()._texture != nullptr;
    }

    bool FramePassExecutor::canCopyRainOcclusion() const
    {
        return _state._rainOcclusion.hasParticleDepth() && _psoManager.getEnginePSO( "DepthHistory" ) != nullptr;
    }

    void FramePassExecutor::registerDepthHistoryResources( RenderGraphImportedResourceTable& table ) const
    {
        // 깊이 히스토리 패스가 이번 프레임에 옮기는 뷰만(`canCopyDepthHistory` — 짓기 · 복사가 같은 판정을 본다). 처음 접근: 지난 장면 깊이는 뷰 그래프가 남긴 깊이 쓰기,
        // 히스토리는 읽는 쪽 상태(RW 텍스처) — 그래프 끝에 그 상태로 되돌린다(`RenderGraph::importResources`).
        for ( uint32 viewIndex = 0; viewIndex < static_cast<uint32>( _state._listView.size() ); ++viewIndex )
        {
            const FrameViewTarget& view = *_state._listView[viewIndex];
            if ( canCopyDepthHistory( view ) == false )
                continue;
            table.registerTexture( FrameGraphResource::getPreviousSceneDepth()._name, viewIndex, view.findSceneDepth()._texture, RenderGraphAccess::DepthWrite );
            table.registerTexture( ViewGraphResource::getDepthHistory()._name, viewIndex, view._depthHistory._copy._texture, RenderGraphAccess::UnorderedAccessRead );
        }
        // 비 가림 맵 — 깊이는 지난 프레임의 그리기가 셰이더 읽기로 남겼다(뷰 다음 칸).
        if ( canCopyRainOcclusion() )
        {
            const uint32 rainSlot = static_cast<uint32>( _state._listView.size() );
            table.registerTexture( FrameGraphResource::getRainOcclusionDepth()._name, 0, _state._rainOcclusion.getDepth()._texture, RenderGraphAccess::ShaderRead );
            table.registerTexture( ViewGraphResource::getDepthHistory()._name, rainSlot, _state._rainOcclusion.getParticleDepth()._texture, RenderGraphAccess::UnorderedAccessRead );
        }
    }

    bool FramePassExecutor::shouldBuildFrameHZB( const FrameViewTarget& view ) const
    {
        // 컬링이 없는 백엔드(DX11)는 읽을 쪽이 없다. 기록을 버리는 프레임은 지난 깊이가 다른 장면이라 짓지 않는다. 깊이 히스토리 복사가 없으면 읽을 사본이 없다
        // (복사 PSO 는 파이프라인이 DepthHistory 패스를 선언했을 때만 있다 — 그 패스가 같은 판정으로 이번 프레임에 사본을 RW 상태로 채웠다).
        return _gpuCulling.isOcclusionCullingEnabled() && view._bHistoryReset == SW_FALSE && canCopyDepthHistory( view );
    }

    void FramePassExecutor::recordDepthHistory( const RenderGraphPassContext& graphContext, FrameViewTarget& target, uint32 slot )
    {
        IRHIPassCommandList& cmd = *graphContext.getCommandList();
        // 등록(`registerDepthHistoryResources`)과 같은 판정이다 — 등록한 칸은 레벨 콜백이 지난 장면 깊이를 셰이더 읽기, 히스토리를 렌더 타깃으로 옮겼다.
        if ( canCopyDepthHistory( target ) == false || graphContext.isRegistered( ViewGraphResource::getDepthHistory(), slot ) == false )
            return;
        drawSceneDepthCopy( cmd, target );
        // 읽는 쪽(HZB 짓기 · GPU 입자, UAV 읽기로 선언)의 상태로 넘겨 둔다. 함수 머리말 참고. 이 패스가 쓰기로 선언한 자원이라 패스 안에서 옮긴다.
        graphContext.transition( ViewGraphResource::getDepthHistory(), RenderGraphAccess::UnorderedAccessRead, slot );
    }

    void FramePassExecutor::drawSceneDepthCopy( IRHIPassCommandList& cmd, const FrameViewTarget& target ) const
    {
        drawDepthCopy( cmd, target.findSceneDepth()._srv, target._depthHistory._copy );
    }

    void FramePassExecutor::drawDepthCopy( IRHIPassCommandList& cmd, RHITextureSRVIndex sourceSRV, const RHITextureSlot& target ) const
    {
        cmd.beginRenderPass( RHIRenderPassBeginInfo::color( target._texture, RHIRenderPassLoadOp::Clear, float4{ 1.0f, 0.0f, 0.0f, 0.0f } ).setExtent( RHIPhysicalExtent{ target._desc._width, target._desc._height } ) );
        cmd.setPipelineState( _psoManager.getEnginePSO( "DepthHistory" ) );
        // 원본 깊이 — 네이티브는 bindless 번호(루트 상수), 에뮬은 SceneDepth 칸(depth_history.hlsl 이 같은 이름으로 읽는다). PSO 뒤에 건다(setPipelineState 가 슬롯 상태를 비운다).
        const uint32 sourceIndex = cmd.bindTextureParameter( EngineTextureRole::SceneDepth, sourceSRV );
        static_assert( sizeof( sourceIndex ) == shaderslot::GPUStructSize::findBytes( "engine/shaders/post/depth_history.hlsl", shaderslot::cbname::kRootConstants ),
                       "depth_history.hlsl 의 루트 상수와 크기가 같아야 한다(shaderslot::kArrGPUStructSize)" );
        cmd.setGraphicsRootConstants( 1, &sourceIndex, 0 );
        cmd.draw( 3, 0 );
        cmd.endRenderPass();
    }

    void FramePassExecutor::rememberDepthHistoryViews()
    {
        for ( unique_ptr<FrameViewTarget>& pView : _state._listView )
        {
            if ( pView->_bRenderThisFrame == SW_TRUE )
                pView->_depthHistory.rememberSceneDepth( pView->_cullInput );
        }
    }

    VFXSimulationFrameInput FramePassExecutor::makeVFXSimulationInput() const
    {
        VFXSimulationFrameInput input{};
        input._bSimulationPipelineReady = _psoManager.getEnginePSO( "VFXSimulation" ) != nullptr;
        input._bMeshPipelineReady       = _psoManager.getEnginePSO( "VFXMeshInstance" ) != nullptr;
        input._bSortPipelineReady       = _psoManager.getEnginePSO( "VFXParticleSort" ) != nullptr;
        input._bNativeBindless          = _pDevice != nullptr && _pDevice->supportsNativeBindlessSampling();
        input._instanceBuffer           = _state._gpuScene.getInstanceBuffer()._buffer;
        input._instanceUAV              = _state._gpuScene.getInstanceBuffer()._uav;
        // 파티클 라이트는 라이트 버퍼의 GPU 구간에 쓴다. 구간이 없는 프레임(요청 없음 · 생산자가 GPU 가 아님)은 슬롯 수 0 이라 쓰지 않는다.
        input._lightBuffer    = _state._lightBuffer.getBuffer()._buffer;
        input._lightUAV       = _state._lightBuffer.getGPULightUAV();
        input._lightBase      = _state._lightBuffer.getGPULightBase();
        input._lightSlotCount = _state._lightBuffer.getGPULightCount();
        // 깊이 충돌은 주 시점의 지난 깊이만 본다(VFXCollisionDef 설명의 한계). 옮길 수 없는 프레임(첫 프레임 · 크기가 바뀐 프레임)은 히스토리가 없다.
        if ( canCopyDepthHistory( _state.getMainView() ) )
        {
            const TransientAttachmentPool::Attachment& depth = _state.getMainView().findSceneDepth();
            input._depth._texture                            = _state.getMainView()._depthHistory._copy._texture;
            input._depth._uav                                = _state.getMainView()._depthHistory._copy._uav;
            // 지난 프레임 사각형 크기다(자동 렌더 배율) — 셰이더가 화면 UV 에 곱해 사각형 안 텍셀만 읽는다.
            input._depth._width    = _state.getMainView().scaleToPreviousRect( depth._width, true );
            input._depth._height   = _state.getMainView().scaleToPreviousRect( depth._height, false );
            input._depth._viewProj = _state.getMainView()._depthHistory._viewProj;
            input._depth._eye      = _state.getMainView()._depthHistory._eye;
        }
        // 비 가림 맵을 읽는 강수는 지난 프레임의 맵이다(없는 프레임은 가려지지 않는다 — 장면 깊이와 같은 규칙).
        if ( canCopyRainOcclusion() )
            input._rainOcclusion = _state._rainOcclusion.makeParticleInput();
        return input;
    }

    bool FramePassExecutor::registerViewGraphResources( RenderGraphImportedResourceTable& table, const FrameViewTarget& view, bool bBuildsSceneDepthHZB )
    {
        const bool bHZBReady      = view._depthHistory.hasHZB() && canCopySceneDepth( view );
        const bool bLateOcclusion = bHZBReady && _gpuCulling.registerLatePhaseResources( table, view );
        // 이번 장면 깊이로 HZB 를 짓는 패스(뒤 단계 · 화면 공간 반사)가 쓰는 깊이 사본 · 피라미드 · 가림 타일 — 짓는 패스가 없는 뷰는 등록하지 않는다(그래프가 쓰지 않는 자원에 전이를 내지 않게).
        // 등록 접근은 프레임 그래프가 남긴 상태다 — 뷰 그래프가 들이고 끝에 되돌린다(`RenderGraph::importResources`).
        const bool bBuildsHZB = bLateOcclusion || bBuildsSceneDepthHZB;
        if ( bBuildsHZB && bHZBReady )
        {
            table.registerTexture( ViewGraphResource::getDepthHistory()._name, 0, view._depthHistory._copy._texture, RenderGraphAccess::UnorderedAccessRead );
            table.registerBuffer( ViewGraphResource::getHZB()._name, 0, view._depthHistory._hzb, RenderGraphAccess::ShaderRead );
            table.registerBuffer( ViewGraphResource::getOcclusionTiles()._name, 0, view._depthHistory._occlusionTiles, RenderGraphAccess::ShaderRead );
        }
        if ( bLateOcclusion == false )
            return false;
        // 장면 깊이는 뒤 단계 패스 안에서 셰이더 읽기로 갔다가 깊이 쓰기로 돌아온다.
        table.registerAttachment( AttachmentNames::getBuiltin()._sceneDepth, view.findSceneDepth()._texture );
        return true;
    }

    HZBPyramid FramePassExecutor::recordSceneDepthHZB( const RenderGraphPassContext& graphContext, const FrameViewTarget& view ) const
    {
        // 깊이 사본 · 피라미드는 부르는 패스가 선언했고 짓는 뷰만 등록했다(`registerViewGraphResources`). 등록이 없으면 짓지 않는다(뒤 단계는 판정 없이 돈다, 발자국 0).
        const bool bRegistered    = graphContext.isRegistered( ViewGraphResource::getDepthHistory() ) && graphContext.isRegistered( ViewGraphResource::getHZB() ) &&
                                    graphContext.isRegistered( ViewGraphResource::getOcclusionTiles() );
        const bool bNoCommandList = graphContext.getCommandList() == nullptr || _pDevice == nullptr;
        if ( bNoCommandList || bRegistered == false )
            return HZBPyramid{};
        // 깊이 히스토리 텍스처를 사본 자리로 다시 쓴다 — 지난 깊이는 프레임 처음 프레임 패스(입자 충돌 · 지난 HZB)가 다 읽었고, 다음 프레임 처음에 다시 채운다.
        // 장면 깊이는 셰이더 읽기, 사본은 렌더 타깃이다(레벨 콜백 · 부르는 패스가 옮겼다). 그린 뒤 사본을 짓기가 읽는 RW 텍스처로 옮긴다.
        drawSceneDepthCopy( *graphContext.getCommandList(), view );
        graphContext.transition( ViewGraphResource::getDepthHistory(), RenderGraphAccess::UnorderedAccessRead );
        // 이번 프레임 사각형만 읽는다(자동 렌더 배율 — 사각형 밖은 옛 깊이다).
        const TransientAttachmentPool::Attachment& depth   = view.findSceneDepth();
        const HZBPyramid                           pyramid = _gpuCulling.getOcclusion().record( graphContext, 0, _psoManager.getComputePSO( "HZBBuild" ), view.scaleToRect( depth, true ),
                                                                                                view.scaleToRect( depth, false ), view._cullInput._viewProj, false, view );
        // 컬링(t2) · 화면 공간 반사(t11)가 같은 패스 안에서 읽는다. 쓰기가 끝났음을 알린다(빠지면 DX12 · Vulkan 에서 지난 피라미드를 읽는다).
        graphContext.transition( ViewGraphResource::getHZB(), RenderGraphAccess::ShaderRead );
        graphContext.transition( ViewGraphResource::getOcclusionTiles(), RenderGraphAccess::ShaderRead );
        return pyramid;
    }

    bool FramePassExecutor::shouldUpdateRealtimeProbes() const
    {
        return _state._probeUpdater.isActive() && _state._lightBuffer.findProbeBuffer() != nullptr && _state._lightBuffer.getProbeUAV() != kInvalidDescriptorIndex &&
               _state._probeUpdater.getHistoryBuffer().isValid();
    }
} // namespace sw
