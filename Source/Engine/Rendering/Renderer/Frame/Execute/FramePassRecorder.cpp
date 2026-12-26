/**
 * @file FramePassRecorder.cpp
 * @brief 프레임 패스 종류마다의 실행입니다 — 깊이 히스토리 · HZB · GPU 입자 · 인스턴스 애니메이션 · 메시 모프 · 메시 스킨 · GPU 컬링(+ 정렬 · 2 단계 가림) · 라이트 그리드 ·
 *        볼륨 안개 · 실시간 프로브 · 화면 마커 투영.
 * @details 순서는 여기에 없다. 파이프라인 XML 의 `_listFramePass` 가 자원(`_listResource`)의 읽기 · 쓰기로 선언하고 프레임 그래프가 정한다
 *          (애니메이션 · 모프 · 스킨이 컬링보다 앞인 것(컬링이 이번 프레임 바운드로 판정한다)은 `InstanceBuffer` · `DeformVertices` 의 쓰기 · 읽기다).
 *          프레임 시작에 등록한 버퍼(`beginFrame`)의 앞뒤 전이는 그래프가 내고, 패스는 안의 UAV 배리어 · 왕복 전이만 선언한 접근 핸들로 낸다.
 *          상수 버퍼는 `RHIConstantBuffer` 이고 프레임 데이터(`FrameRenderState::_deform` · 뷰)에 있다.
 */
#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Execute/FramePassRecorder.h"

#include "Core/Math/BitUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Scene/AnimationLODState.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Debug/GPUBreadcrumbs.h"
#include "Engine/Rendering/Graphics/Debug/GPUPixelInspectorSubsystem.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/RHI/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHIDrawIndexedIndirectCommand.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPUCullShader.h"
#include "Engine/Rendering/Renderer/Frame/AttachmentNames.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorTable.h"
#include "Engine/Rendering/Renderer/Frame/Execute/ViewGraphResource.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderState.h"
#include "Engine/Rendering/Renderer/Frame/FrameRendererUtil.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Frame/View/FrameViewTarget.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraphImportedResourceTable.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassKindInfo.h"
#include "Engine/Rendering/Renderer/Scene/GPUMeshletCulling.h"
#include "Engine/Rendering/Visual/MeshLODSettings.h"
#include "Engine/System/Config/EngineConfig.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        /**
         * @brief GPU 인스턴스 회전의 기준 각속도와 편차 폭(라디안/초)입니다.
         * @details 편차가 기준보다 커야 인스턴스마다 속도가 확연히 갈린다. 폭이 기준보다 작으면 "다 같은 속도" 로 보인다.
         *          instance_animation.hlsl 이 시드 해시로 [기준, 기준+폭) 에서 속도를 고르고 방향도 정한다.
         */
        constexpr float32 kGPUSpinBaseSpeed  = 0.35f;
        constexpr float32 kGPUSpinSpeedRange = 1.75f;

        /**
         * @brief GPU 메시 모프의 변형 크기(로컬 단위)와 공간 주파수입니다.
         * @details 도형이 모두 단위 크기(반지름 0.5)라 진폭이 0.5 에 가까우면 원점을 지나 뒤집힌다. 주파수는 정점마다 위상을 어긋나게 한다 —
         *          0 이면 도형이 통째로 커졌다 작아질 뿐이라 모프가 적용됐는지 이미지로 가를 수 없다.
         */
        constexpr float32 kMeshMorphAmplitude = 0.12f;
        constexpr float32 kMeshMorphFrequency = 6.0f;

        /** @brief 투명 정렬(instance_sort.hlsl)의 매개변수입니다. 워크그룹 하나짜리와 다단 커널이 같은 표다. */
        ComputeShaderParameters<InstanceSortShader> makeSortParameters( const GPUScene& gpuScene, const RenderView& renderView, RHIBufferSRVIndex rankSRV )
        {
            // 컬링이 쓴 인자와 가시 목록을 그대로 읽고 쓴다(슬롯 구간은 정렬 상수의 g_Segment). 순번 테이블은 추가 뷰의 것이고, 그 밖의 뷰는 자리 표시용이다.
            ComputeShaderParameters<InstanceSortShader> parameters;
            parameters.set( InstanceSortShader::SortParams, renderView._sortCb._index );
            parameters.set( InstanceSortShader::Instances, gpuScene.getInstanceBuffer()._srv );
            parameters.set( InstanceSortShader::BatchInfo, gpuScene.getBatchInfoBuffer()._srv );
            parameters.set( InstanceSortShader::ViewRank, rankSRV );
            // 정렬 배치는 컬링이 차례를 적어 두었다 — 정렬한 뒤 차례 → 칸으로 바꿔 쓴다.
            parameters.set( InstanceSortShader::InstanceOrder, gpuScene.getInstanceOrderBuffer()._srv );
            parameters.set( InstanceSortShader::IndirectArgs, gpuScene.getCullArgs()._uav );
            parameters.set( InstanceSortShader::VisibleInstanceIDs, gpuScene.getCullVisibleInstances()._uav );
            return parameters;
        }

        /**
         * @brief 컬링 파일(gpu_cull.hlsl)의 커널들(되돌리기 · 컬링 · 압축 · 인자 모으기)이 함께 거는 매개변수 — 상수 @p cullConstants · 배치 표 · 간접 인자 · 가시 목록입니다.
         * @details 커널마다 더 거는 칸은 부르는 쪽이 덧붙이거나 덮는다. 표에 있어도 그 커널이 읽지 않는 칸은 걸리지 않는다(`ComputeShaderParameters`).
         */
        ComputeShaderParameters<GPUCullShader> makeCullParameters( const GPUScene& gpuScene, const RHIConstantBuffer& cullConstants )
        {
            ComputeShaderParameters<GPUCullShader> parameters;
            parameters.set( GPUCullShader::CullParams, cullConstants._index );
            parameters.set( GPUCullShader::BatchInfo, gpuScene.getBatchInfoBuffer()._srv );
            parameters.set( GPUCullShader::IndirectArgs, gpuScene.getCullArgs()._uav );
            parameters.set( GPUCullShader::VisibleInstanceIDs, gpuScene.getCullVisibleInstances()._uav );
            return parameters;
        }

        /** @brief 앞 컬링 디스패치가 쓴 간접 인자 · 가시 목록을 다음 디스패치가 읽게 기다립니다(같은 UAV 상태라 전이로는 알 수 없는 의존 — 선언한 UAV 핸들의 배리어). */
        void barrierCullBuffers( const RenderGraphPassContext& graphContext )
        {
            graphContext.uavBarrier( ViewGraphResource::getCullArgs(), 0 );
            graphContext.uavBarrier( ViewGraphResource::getCullVisibleInstances(), 0 );
        }

        /**
         * @brief 프레임 그래프에만 있는 자원 이름(파이프라인 XML `frame_compute.renderfeature.xml` 의 `_listResource`)입니다. 한 번만 intern 한다(전역 문자열 표의 뮤텍스를 프레임마다 잡지 않는다).
         * @details 뷰 그래프도 쓰는 이름(컬링 버퍼 · 차례 표시 · 깊이 사본 · HZB · 가림 타일)은 `ViewGraphResource` 한 곳에 있다 — 두 그래프가 같은 이름으로 같은 버퍼를 가리킨다.
         *          컬링 버퍼는 등록 접근(프레임 시작이자 끝)이 달라 이름을 나눈다 — 인자는 간접 인자, 가시 목록은 셰이더 읽기, 전환 상태 · 차례 표시는 UAV.
         */
        struct FrameResource
        {
            /// @brief 뷰 그래프 `OccludedOrders` 의 칸 1 — 뒤 단계 간접 디스패치 인자(`_lateCullDispatchArgs`). 칸 0 은 차례 목록이다.
            static constexpr uint32 kLateDispatchArgsSlot = 1;

            static const hashed_string& deformVertices() { return names()._deformVertices; }
            static const hashed_string& lightGrid() { return names()._lightGrid; }
            static const hashed_string& sceneVoxelBuffer() { return names()._sceneVoxelBuffer; }
            static const hashed_string& probeIrradiance() { return names()._probeIrradiance; }
            static const hashed_string& probeHistory() { return names()._probeHistory; }
            static const hashed_string& canvasMarkers() { return names()._canvasMarkers; }
            /** @brief 뷰마다 지난 프레임 장면 깊이(첨부) — 깊이 히스토리 패스가 셰이더 읽기로 읽는다. */
            static const RenderGraphTextureSRV& getPreviousSceneDepth() { return names()._previousSceneDepth; }
            /** @brief 지난 프레임의 비 가림 맵 깊이 — 깊이 히스토리 패스가 셰이더 읽기로 읽는다. 셰이더 읽기에서 시작해 장면 깊이(깊이 쓰기)와 이름을 나눈다(그래프는 이름마다 상태 하나). */
            static const RenderGraphTextureSRV& getRainOcclusionDepth() { return names()._rainOcclusionDepth; }
            /** @brief 메시 드로우가 선언 없이 읽는 버퍼(인스턴스 · 변형 정점)입니다. */
            static const vector<hashed_string>& getMeshInput() { return names()._listMeshInput; }
            /** @brief 메시 입력에 라이트 버퍼를 더한 것입니다(입자 라이트를 쓰는 프레임). */
            static const vector<hashed_string>& getMeshInputAndLights() { return names()._listMeshInputAndLights; }

        private:
            /** @brief 이름 전부를 한 번에 intern 해 두는 표입니다(초기화 가드는 `names()` 하나). */
            struct Names
            {
                hashed_string         _deformVertices{ "DeformVertices" };
                hashed_string         _lightGrid{ "LightGrid" };
                hashed_string         _sceneVoxelBuffer{ "SceneVoxels" };
                hashed_string         _probeIrradiance{ "ProbeIrradiance" };
                hashed_string         _probeHistory{ "ProbeHistory" };
                hashed_string         _canvasMarkers{ "CanvasMarkers" };
                RenderGraphTextureSRV _previousSceneDepth{ hashed_string( "PreviousSceneDepth" ) };
                RenderGraphTextureSRV _rainOcclusionDepth{ hashed_string( "RainOcclusionDepth" ) };
                vector<hashed_string> _listMeshInput{ VFXGPUSimulation::getInstanceBufferUAV()._name, _deformVertices };
                vector<hashed_string> _listMeshInputAndLights{ VFXGPUSimulation::getInstanceBufferUAV()._name, _deformVertices, VFXGPUSimulation::getLightBufferUAV()._name };
            };

            static const Names& names()
            {
                static const Names s_names{};
                return s_names;
            }
        };
    } // namespace

    FramePassRecorder::FramePassRecorder( IRHIDevice* const& pDevice, FrameRenderState& state, FramePSOManager& psoManager )
        : _pDevice{ pDevice }
        , _state{ state }
        , _psoManager{ psoManager }
        , _occlusion{}
    {
    }

    const vector<hashed_string>& FramePassRecorder::getReadsAfterFrameGraph() const
    {
        return _state._particleRenderer.getGPUSimulation().writesParticleLights() ? FrameResource::getMeshInputAndLights() : FrameResource::getMeshInput();
    }

    void FramePassRecorder::ensureResources()
    {
        // 셰이더 메시지 링은 PSO 보다 먼저 만든다 — 메시지 변형 PSO 는 이 버퍼 없이는 돌릴 수 없으므로 만들지 못하면 멈춘다(폴백 없음).
        if ( _state._gpuMessages.initialize( _pDevice ) == false )
            reportFatalError( "GPU messages are on but the message ring could not be created - see the log above" );
        // 정렬 디스패치의 t2 자리표 — 순번 표가 없는 뷰도 빈 슬롯으로 디스패치하지 않는다(DX12 는 빈 디스크립터를 읽으면 폴트).
        constexpr uint32 kZeroRank = 0;
        if ( _transparentRankPlaceholder.ensureCapacity( _pDevice, sizeof( uint32 ), 1, RHIBufferUsage::ShaderResource, true, false, &kZeroRank ) == false )
            SW_LOG_ERROR_ID( "FramePassRecorder.FailedCreateTransparentRank", "Failed to create the transparent rank placeholder - extra views draw transparency in the main view order" );
        const GPUInstance noInstance{};
        if ( _instancePlaceholder.ensureCapacity( _pDevice, sizeof( GPUInstance ), 1, RHIBufferUsage::ShaderResource, true, false, &noInstance ) == false )
            SW_LOG_ERROR_ID( "FramePassRecorder.FailedCreateInstancePlaceholder", "마커 투영의 인스턴스 자리 표시 버퍼를 만들지 못했다 - GPU 로 투영하는 마커가 빈 슬롯을 바인딩한다" );
        _occlusion.ensurePlaceholder( _pDevice );
        // 컬링 UAV 자리표 — 컴퓨트 컬링이 없는 백엔드는 UAV 버퍼를 만들지 못하므로 만들지 않는다(`RHIStructuredBuffer::ensureCapacity` 의 계약).
        const RHIBufferUsage cullPlaceholderUsage = RHIBufferUsage::Structured | RHIBufferUsage::UnorderedAccess;
        const bool           bCullsOnGPU          = _pDevice != nullptr && _pDevice->getCapabilities()._bGPUCulling != SW_FALSE;
        const bool           bPlaceholderFailed   = bCullsOnGPU && ( _lodStatePlaceholder.ensureCapacity( _pDevice, sizeof( uint32 ), 1, cullPlaceholderUsage, false, true, nullptr ) == false ||
                                                                     _occludedOrdersPlaceholder.ensureCapacity( _pDevice, sizeof( uint32 ), 1, cullPlaceholderUsage, false, true, nullptr ) == false );
        if ( bPlaceholderFailed )
            SW_LOG_ERROR_ID( "FramePassRecorder.FailedCreateCullPlaceholder", "Failed to create the GPU cull UAV placeholders - culling binds no buffer at the unused LOD state / occluded order slots" );
        if ( _lateCullCb.isValid() == false && _lateCullCb.create( _pDevice, sizeof( GPUCullParams ) ) == false )
            SW_LOG_ERROR_ID( "FramePassRecorder.FailedCreateLateCullCb", "Failed to create the late occlusion cull constant buffer - two-phase occlusion runs only its first phase" );
        // meshlet 컬링이 도는 백엔드(`GPUScene::rebuildMeshletJobs` 의 조건)만 만든다. 없으면 그 배치들은 배치 단위 인자로 그린다.
        const bool bDrawsByCount    = bCullsOnGPU && _pDevice->getCapabilities()._bMultiDrawIndirect != SW_FALSE && _pDevice->getCapabilities()._bDrawIndirectCount != SW_FALSE;
        bool       bMeshletCbFailed = bDrawsByCount && _meshletLateCullCb.isValid() == false && _meshletLateCullCb.create( _pDevice, sizeof( GPUMeshletCullParams ) ) == false;
        _listMeshletCullCb.resize( GPUMeshletCulling::kViewCount );
        for ( RHIConstantBuffer& constants : _listMeshletCullCb )
        {
            if ( bDrawsByCount && constants.isValid() == false )
                bMeshletCbFailed = constants.create( _pDevice, sizeof( GPUMeshletCullParams ) ) == false || bMeshletCbFailed;
        }
        if ( bMeshletCbFailed )
            SW_LOG_ERROR_ID( "FramePassRecorder.FailedCreateMeshletCullCb", "meshlet 컬링 상수 버퍼를 만들지 못했다 - meshlet 배치를 배치 단위로 그린다" );
        // 뒤 단계 간접 디스패치 인자 — 되돌리기 커널이 차례 목록 머리의 앞 세 단어를 옮겨 받는다(gpu_cull.hlsl SW_CULL_RESET_ARGS). 간접 인자 버퍼는 원시 버퍼다(IRHIDevice::isValidBufferDesc).
        static_assert( sizeof( RHIDispatchIndirectCommand ) == SW_OCCLUDED_ORDERS_COUNT_WORD * sizeof( uint32 ), "the occluded order header starts with the dispatch arguments" );
        RHIDispatchIndirectCommand noGroups{};
        noGroups._threadGroupCountX                 = 0;
        constexpr RHIBufferUsage kDispatchArgsUsage = RHIBufferUsage::UnorderedAccess | RHIBufferUsage::IndirectArgs | RHIBufferUsage::Raw;
        const bool               bNeedsDispatchArgs = bCullsOnGPU && _lateCullDispatchArgs.isValid() == false;
        if ( bNeedsDispatchArgs && _lateCullDispatchArgs.ensureCapacity( _pDevice, sizeof( uint32 ), SW_OCCLUDED_ORDERS_COUNT_WORD, kDispatchArgsUsage, false, true, &noGroups ) == false )
            SW_LOG_ERROR_ID( "FramePassRecorder.FailedCreateLateDispatchArgs", "Failed to create the late occlusion dispatch arguments - two-phase occlusion runs only its first phase" );
    }

    void FramePassRecorder::releaseResources()
    {
        _transparentRankPlaceholder.release( _pDevice );
        _instancePlaceholder.release( _pDevice );
        _occlusion.release( _pDevice );
        _lateCullCb.release( _pDevice );
        for ( RHIConstantBuffer& constants : _listMeshletCullCb )
        {
            constants.release( _pDevice );
        }
        _meshletLateCullCb.release( _pDevice );
        _occludedOrders.release( _pDevice );
        _lateCullDispatchArgs.release( _pDevice );
        _lodStatePlaceholder.release( _pDevice );
        _occludedOrdersPlaceholder.release( _pDevice );
        _bLatePhasePending = 0;
        _state._gpuMessages.shutdown();
        _state._vfxMeshReadback.release( _pDevice );
        _state._passVisibility.release();
    }

    void FramePassRecorder::beginFrame( IRHICommandList& cmd, RenderGraphImportedResourceTable& table )
    {
        _bGPUCullingActive = 0;
        _state._gpuMessages.poll();
        _state._vfxMeshReadback.poll();
        _state._passVisibility.poll();
        _state._gpuMessages.transitionForWrite( cmd ); // 준비 단계의 업로드(`prepareGPUMessageControl`)가 읽기 상태로 남긴다. 패스 몸통은 전이하지 않는다
        // 가닥 머리카락은 그래프 자원이 아니라 상태 버퍼를 스스로 전이하므로, 패스보다 먼저 한 번에 푼다.
        _state._strandHairRenderer.simulate( cmd, _psoManager.getComputePSO( RenderPassKind::StrandHairSimulate ) );
        // 물 잔물결 층도 제 버퍼 · 텍스처를 스스로 전이한다. 물을 그리는 패스보다 먼저 한 걸음을 푼다.
        _state._waterRipple.simulate( cmd, _psoManager.getComputePSO( RenderPassKind::WaterRippleSimulate ) );
        // HZB · 가림 타일 표시는 짓는 쪽(HZBBuild 패스 · 프리패스 뒤 · 반사 앞)이 다시 켠다. 패스가 없는 파이프라인에서 지난 프레임의 표시가 남아 컬링이 낡은 피라미드를 읽지 않게 비운다.
        _bLatePhasePending = 0;
        _bLatePhaseRan     = 0;
        for ( unique_ptr<FrameViewTarget>& pView : _state._listView )
        {
            pView->_bOcclusionTilesThisFrame = SW_FALSE;
            pView->_bHZBValid                = SW_FALSE;
        }
        // 컬링 일감은 프레임 시작에 모은다 — 등록(아래 `registerCullResources`)과 디스패치(GPUCull 패스)가 같은 목록을 본다. 준비되지 않은 추가 뷰를 쉬게 하므로 HZB 등록보다 앞이다.
        collectCullJobs( _state._gpuScene.getInstanceOrderCount() );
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
            table.registerBuffer( FrameResource::deformVertices(), 0, morphPool.getMorphBuffer(), RenderGraphAccess::ShaderRead );
        if ( _state._lightBuffer.getGPUGridViewCount() > 0 )
            table.registerBuffer( FrameResource::lightGrid(), 0, _state._lightBuffer.getGPUGridBuffer(), RenderGraphAccess::ShaderRead );
        registerCullResources( table );
        registerDepthHistoryResources( table );
        // 실시간 프로브 · 화면 마커 — 도는 프레임에만(등록 접근: 프로브 · 사각형은 그리기가 읽는 셰이더 읽기, 프로브 기록은 컴퓨트만 읽고 쓴다).
        if ( shouldUpdateRealtimeProbes() )
        {
            table.registerBuffer( FrameResource::probeIrradiance(), 0, *_state._lightBuffer.findProbeBuffer(), RenderGraphAccess::ShaderRead );
            table.registerBuffer( FrameResource::probeHistory(), 0, _state._probeUpdater.getHistoryBuffer(), RenderGraphAccess::UnorderedAccess );
            // 복셀은 칠하는 프레임에만 등록한다 — 바뀐 것이 없으면 셰이더 읽기에서 쉰다.
            if ( _state._probeUpdater.hasPendingVoxelize() )
                table.registerBuffer( FrameResource::sceneVoxelBuffer(), 0, _state._probeUpdater.getVoxelBuffer(), RenderGraphAccess::ShaderRead );
        }
        if ( _state._canvasRenderer.getMarkerCount() > 0 && _state._canvasRenderer.getQuadBuffer().isValid() )
            table.registerBuffer( FrameResource::canvasMarkers(), 0, _state._canvasRenderer.getQuadBuffer(), RenderGraphAccess::ShaderRead );
    }

    void FramePassRecorder::prepareGPUMessageControl( const RHIUploadPhase& phase )
    {
        // 이번 프레임의 출력 선택(`gpu.inspect` · `gpu.thread`)과 로그 예산을 그래프 기록 전에 올린다.
        const GPUPixelInspectorSubsystem* const pInspector = _state._pPixelInspector;
        _state._gpuMessages.updateControl( phase, pInspector != nullptr ? pInspector->getSelection() : GPUMessageSelection{}, _state._settings._diagnostics._gpuMessageLogBudget );
    }

    void FramePassRecorder::executePass( RenderPassKind type, const RenderGraphPassContext& graphContext )
    {
        // 리스트가 없으면(GPU 없는 테스트) 기록하지 않는다. 실행 함수는 패스 기록 면(`graphContext.getCommandList()`)이 있다고 보고 쓴다 — 전이는 이 패스가 쓰기로 선언한 자원의
        // `RenderGraphPassContext::transition` 뿐이다.
        if ( graphContext.getCommandList() == nullptr )
            return;
        const PassExecutor executor = findPassExecutor( type );
        // 로드 검증(`RenderPipelineAsset::validate`)이 프레임 패스 목록에 다른 종류를 받지 않는다.
        SW_ASSERT( executor != nullptr );
        if ( executor != nullptr )
            ( this->*executor )( graphContext );
    }

    FramePassRecorder::PassExecutor FramePassRecorder::findPassExecutor( RenderPassKind type )
    {
        using Table = PassExecutorTable<PassExecutor>;
        // clang-format off
        static constexpr Table::Row kArrRow[] = {
            { RenderPassKind::DepthHistory,      &FramePassRecorder::recordDepthHistories },
            { RenderPassKind::HZBBuild,          &FramePassRecorder::recordFrameHZBs },
            { RenderPassKind::VFXSimulation,     &FramePassRecorder::recordVFXSimulation },
            { RenderPassKind::VFXParticleSort,   &FramePassRecorder::recordVFXParticleSort },
            { RenderPassKind::VFXMeshInstance,   &FramePassRecorder::recordVFXMeshInstances },
            { RenderPassKind::InstanceAnimation, &FramePassRecorder::dispatchInstanceAnimation },
            { RenderPassKind::MeshMorph,         &FramePassRecorder::dispatchMeshMorph },
            { RenderPassKind::MeshSkin,          &FramePassRecorder::dispatchMeshSkin },
            { RenderPassKind::GPUCull,           &FramePassRecorder::dispatchGPUCull },
            { RenderPassKind::LightGrid,         &FramePassRecorder::dispatchLightGrid },
            { RenderPassKind::SceneVoxelize,     &FramePassRecorder::dispatchSceneVoxelize },
            { RenderPassKind::ProbeUpdate,       &FramePassRecorder::dispatchRealtimeProbes },
            { RenderPassKind::CanvasMarker,      &FramePassRecorder::dispatchCanvasMarkers },
        };
        // clang-format on
        static constexpr Table kTable = Table::make( kArrRow, &RenderPassKindInfo::isFramePass );
        static_assert( kTable._bValid, "프레임 패스 종류마다 실행 함수가 하나 있어야 하고 다른 종류는 칸이 없어야 한다(FramePassRecorder::findPassExecutor)" );
        return kTable.find( type );
    }

    void FramePassRecorder::recordVFXSimulation( const RenderGraphPassContext& graphContext )
    {
        // 빌보드 · 띠는 투명 패스가 렌더 입력과 간접 인자를 읽는다(그 상태는 그래프 끝에 그래프가 되돌린다 — `RenderGraph::importResources`).
        _state._particleRenderer.getGPUSimulation().recordSimulation( graphContext, _psoManager.getComputePSO( RenderPassKind::VFXSimulation ) );
    }

    void FramePassRecorder::recordVFXParticleSort( const RenderGraphPassContext& graphContext )
    {
        _state._particleRenderer.getGPUSimulation().recordSort( graphContext, _psoManager.getComputePSO( RenderPassKind::VFXParticleSort ) );
    }

    void FramePassRecorder::recordVFXMeshInstances( const RenderGraphPassContext& graphContext )
    {
        // 메시 입자가 인스턴스 칸에 행렬 · 바운드를 쓴다 — 인스턴스 애니메이션 · 컬링 앞(XML 의 `InstanceBuffer` 쓰기 순서).
        _state._particleRenderer.getGPUSimulation().recordMeshInstances( graphContext, _psoManager.getComputePSO( RenderPassKind::VFXMeshInstance ) );
    }

    void FramePassRecorder::dispatchGPUCull( const RenderGraphPassContext& graphContext )
    {
        dispatchCullAndSort( graphContext, _state._gpuScene.getInstanceOrderCount() ); // 차례마다 스레드 하나(인스턴스 버퍼는 칸 순 — 차례 → 칸 목록으로 찾는다)
    }

    void FramePassRecorder::dispatchSceneVoxelize( const RenderGraphPassContext& graphContext )
    {
        IRHIPassCommandList& cmd = *graphContext.getCommandList();
        // 칠하는 프레임에만 등록했다(`beginFrame` — 등록 조건이 곧 실행 조건).
        if ( graphContext.isRegistered( RenderGraphBufferUAV{ FrameResource::sceneVoxelBuffer() } ) == false )
            return;
        SW_PROFILE_SCOPE( "RT.Probe.Voxelize" );
        const ComputePipeline voxelizePipeline = _psoManager.getComputePSO( RenderPassKind::SceneVoxelize );
        for ( uint32 dispatchIndex = 0; dispatchIndex < RealtimeProbeUpdater::kVoxelDispatchCount; ++dispatchIndex )
        {
            if ( _state._probeUpdater.hasVoxelDispatch( dispatchIndex ) == false )
                continue;
            if ( dispatchIndex > 0 )
                graphContext.uavBarrier( RenderGraphBufferUAV{ FrameResource::sceneVoxelBuffer() } ); // 앞 디스패치가 쓴 칸 위에 칠한다
            _state._probeUpdater.dispatchVoxelPass( cmd, voxelizePipeline, dispatchIndex );
        }
        _state._probeUpdater.finishVoxelize();
    }

    void FramePassRecorder::dispatchCanvasMarkers( const RenderGraphPassContext& graphContext )
    {
        IRHIPassCommandList& cmd = *graphContext.getCommandList();
        // 캔버스 업로드(기록 전)가 올린 앵커 원소를 GPU 가 덮어쓴다. 주 출력 캔버스를 그리는 패스(뷰 그래프)보다 앞이다. 전이는 그래프가 낸다(`CanvasMarkers`).
        // 마커가 있는 프레임에만 등록했다(`beginFrame`). 판정을 다시 하지 않는다.
        if ( graphContext.isRegistered( RenderGraphBufferUAV{ FrameResource::canvasMarkers() } ) == false )
            return;
        _state._canvasRenderer.recordMarkerProjection( cmd, _psoManager.getComputePSO( RenderPassKind::CanvasMarker ), _state._gpuScene.getInstanceBuffer()._buffer,
                                                       _state._gpuScene.getInstanceBuffer()._srv, _instancePlaceholder._srv, _state._gpuMessages,
                                                       _state.getMainView()._settings._viewMode == RenderViewMode::MarkerSlots );
    }

    void FramePassRecorder::endFrame( IRHICommandList& cmd )
    {
        // 메시지가 켜진 디스패치(컬링 · 모프 · 마커)가 끝났다 — 링을 읽기 버퍼로 복사하는 명령을 넣는다(그래픽스 패스의 기록은 다음 프레임 사본에 실린다).
        _state._gpuMessages.requestReadback( cmd );
        // 가림 타일의 되읽기 — 짓기(HZBBuild 패스)와 컬링이 끝난 프레임 끝이다. 컬링이 없는 백엔드(DX11)는 짓지 않는다.
        _occlusion.requestReadback( cmd, _pDevice, isOcclusionCullingEnabled(), _state.getMainView() );
        // 2 단계 가림의 뒤 단계는 뷰 그래프에서 개수를 더한다 — 그 프레임의 컬링 결과는 뷰 뒤에 복사한다(`FrameRecorder::recordFrameTail`).
        if ( needsCullReadbackAfterViews() == false )
            requestCullResultReadback( cmd );
    }

    void FramePassRecorder::requestCullResultReadback( IRHICommandList& cmd )
    {
        if ( _pDevice == nullptr )
            return;
        // GPU 메시 입자의 살아 있는 수 · 주 시점이 그린 수(자동화 감시 값 `VFX.GPUMesh*`)
        _state._particleRenderer.getGPUSimulation().collectMeshProbeSources( _listScratchMeshProbeSource );
        _state._vfxMeshReadback.requestReadback( *_pDevice, cmd, _listScratchMeshProbeSource, _state._gpuScene.getInstances(), _state._gpuScene.getCullArgs()._buffer,
                                                 isGPUCullingActive() );
        // 주 시점이 배치마다 그린 수 — 다음 프레임들의 패스 고르기가 숨은 굴절 · 왜곡 패스를 뺀다(`FrameRenderer::prepareViewPassSceneState`).
        // 빠진 수를 세는 프레임이면 돈 시점마다의 수도 되읽는다(렌더 디버거 · HUD).
        vector<PassVisibilityReadback::CullViewSlot> listView;
        if ( _state._passVisibility.isCountingCullReasons() )
        {
            for ( const CullJob& job : _listCullJob )
            {
                listView.push_back( PassVisibilityReadback::CullViewSlot{ job._cullViewIndex, job._kind, job._kindIndex } );
            }
        }
        _state._passVisibility.requestReadback( *_pDevice, cmd, _state._gpuScene, isGPUCullingActive(), _pDevice->getFrameNumber(), std::move( listView ) );
    }

    bool FramePassRecorder::usesGPUGeneratedCommands() const
    {
        // 컴퓨트가 드로우 커맨드를 만드는 경로를 쓰려면 인다이렉트 드로우와 컬링 디스패치가 둘 다 켜져
        // 있고 컬링 PSO 가 실제로 만들어져 있어야 한다. 셋 중 하나라도 없으면 CPU 가 채운 개수로 그린다.
        // 되돌리는 커널이 없으면 성긴 칸 · 블록 개수가 프레임마다 쌓인다 · 차례 보존 압축 커널이 없으면 개수와 그리는 칸이 비고 · 인자 압축 커널이 없으면 모은 인자가 빈 채로
        // 그려진다 — 모두 있어야 GPU 가 개수를 맡는다.
        const bool bCullPSOsReady = _psoManager.getEnginePSO( RenderPassKind::GPUCull ) != nullptr && _psoManager.getEnginePSO( RenderPassKind::IndirectArgsReset ) != nullptr &&
                                    _psoManager.getEnginePSO( RenderPassKind::VisibleInstanceBlockOffsets ) != nullptr &&
                                    _psoManager.getEnginePSO( RenderPassKind::VisibleInstanceCompact ) != nullptr &&
                                    _psoManager.getEnginePSO( RenderPassKind::IndirectArgsCompact ) != nullptr;
        return canGenerateCommandsOnGPU( _state._settings._bGPUCulling != SW_FALSE, bCullPSOsReady, _state.getMainView() );
    }

    bool FramePassRecorder::canGenerateCommandsOnGPU( bool bGPUCullingSetting, bool bCullPSOsReady, const FrameViewTarget& mainView )
    {
        // 주 시점을 컬링할 수 없는 프레임을 GPU 개수 길에 들이면 지난 프레임의 개수 · 가시 구간으로 그린다.
        // 언리얼 FInstanceCullingContext 는 컬링하지 않는 뷰도 그 프레임의 인자를 새로 만든다(모두 통과). 이 엔진에서 그 자리는 CPU 가 센 개수 길이다.
        return bGPUCullingSetting && bCullPSOsReady && mainView._cullInput.isReadyForCulling() && mainView._shadowCullInput.isReadyForCulling();
    }

    float32 FramePassRecorder::selectScreenRadiusThreshold( const RenderFrameSettings& settings, bool bCameraSlot, bool bMainDirectionalShadowSlot, bool bDrawsLocalTile )
    {
        if ( bCameraSlot )
            return settings._viewRadiusThreshold;
        return bMainDirectionalShadowSlot && bDrawsLocalTile == false ? settings._shadowRadiusThreshold : 0.0f;
    }

    bool FramePassRecorder::isMainDirectionalShadowSlot( uint32 cullViewIndex, uint32 mainShadowSlot, uint32 cascadeSlotBase, uint32 cascadeCount )
    {
        return cullViewIndex == mainShadowSlot || ( cascadeSlotBase <= cullViewIndex && cullViewIndex < cascadeSlotBase + cascadeCount );
    }

    float32 FramePassRecorder::computeSizeCullFactor( float32 threshold, float32 projectionScaleY )
    {
        return projectionScaleY > 0.0f ? threshold / projectionScaleY : 0.0f;
    }

    bool FramePassRecorder::shouldAnimateInstances() const
    {
        // 회전을 요청한 인스턴스가 하나도 없으면 디스패치 자체를 건너뛴다. 안 그러면 회전을 쓰지 않는 씬도
        // 매 프레임 인스턴스당 96바이트를 읽고 아무 일도 하지 않는다. 컬링 능력과는 무관하다(DX11 도 돈다).
        const bool bSpinAnimationNeeded =
            _state._gpuScene.isUploaded() && _state._gpuScene.getInstanceSlotCount() > 0 && _state._gpuScene.getSpinInstanceCount() > 0;
        return bSpinAnimationNeeded && _psoManager.getEnginePSO( RenderPassKind::InstanceAnimation ) != nullptr && _state._deform._instanceAnimationCb.isValid() &&
               _state._gpuScene.getInstanceBuffer()._uav != kInvalidDescriptorIndex;
    }

    void FramePassRecorder::dispatchInstanceAnimation( const RenderGraphPassContext& graphContext )
    {
        IRHIPassCommandList& cmd = *graphContext.getCommandList();
        // 인스턴스 애니메이션이 컬링보다 먼저다(XML 의 `InstanceBuffer` 쓰기 · 읽기). 순서가 뒤집히면 컬링이
        // 이번 프레임에 회전하기 전의 바운드로 판정한다. 애니메이션이 회전만 바꾸므로 지금 씬에서는
        // 결과가 같지만, 이동을 넣는 순간 한 프레임 늦은 컬링이 된다.
        // 쓰기 앞 UAV · 읽는 쪽(컬링 · 정점 셰이더) 앞 셰이더 읽기는 그래프가 낸다(`beginFrame` 이 같은 판정 `shouldAnimateInstances` 로 등록했다).
        // 등록은 인스턴스 칸을 쓰는 패스(애니메이션 · 메시 입자) 어느 하나가 도는 프레임이다 — 이 패스의 판정은 그중 애니메이션 몫이다.
        if ( shouldAnimateInstances() == false || graphContext.isRegistered( VFXGPUSimulation::getInstanceBufferUAV() ) == false )
            return;
        const uint32       instanceCount = _state._gpuScene.getInstanceSlotCount();
        GPUAnimationParams animationParams{};
        animationParams._time = _state.getAnimationTime();
        // 기준 각속도와 편차 폭(라디안/초). 편차가 기준보다 커야 "다 같은 속도" 로 보이지 않는다.
        animationParams._baseSpeed     = kGPUSpinBaseSpeed;
        animationParams._speedRange    = kGPUSpinSpeedRange;
        animationParams._instanceCount = instanceCount;
        _state._deform._instanceAnimationCb.update( cmd, &animationParams, sizeof( animationParams ) );
        ComputeShaderParameters<InstanceAnimationShader> parameters;
        parameters.set( InstanceAnimationShader::AnimationParams, _state._deform._instanceAnimationCb._index );
        parameters.set( InstanceAnimationShader::Instances, _state._gpuScene.getInstanceBuffer()._uav );
        if ( parameters.apply( cmd, _psoManager.getComputePSO( RenderPassKind::InstanceAnimation ) ) )
            cmd.dispatchThreads( instanceCount, 1, 1 );
    }

    bool FramePassRecorder::canRunGPUDeform( MeshMorphDiagMode morphDiag ) const
    {
        // 능력이 없는 백엔드는 풀도 디스패치도 두지 않는다. 진단(ForceOn · SkipDispatch)은 능력을 무시한다.
        return _pDevice->getCapabilities()._bGPUMeshMorph != SW_FALSE || morphDiag != MeshMorphDiagMode::Normal;
    }

    bool FramePassRecorder::isDeformPassDeclared() const
    {
        return _psoManager.getEnginePSO( RenderPassKind::MeshMorph ) != nullptr || _psoManager.getEnginePSO( RenderPassKind::MeshSkin ) != nullptr;
    }

    bool FramePassRecorder::isMeshMorphDiagValid( MeshMorphDiagMode mode )
    {
        // 모든 열거자를 나열한다 — 열거자를 더하면 여기서 컴파일 경고가 난다. 범위 밖 값은 Normal 로 바꾸지 않고 알린다.
        switch ( mode )
        {
            case MeshMorphDiagMode::Normal:
            case MeshMorphDiagMode::ForceOn:
            case MeshMorphDiagMode::SkipDispatch:
            {
                return true;
            }
        }
        SW_LOG_ERROR_ID( "FramePassRecorder.MeshMorphDiagModeInvalid", "The frame settings have no mesh morph diagnostic mode for the value %# (Normal, ForceOn or SkipDispatch)", static_cast<uint32>( mode ) );
        return false;
    }

    void FramePassRecorder::prepareMeshMorphPool( const RHIUploadPhase& phase )
    {
        const MeshMorphDiagMode morphDiag = _state._settings._meshMorphDebugMode;
        // 백엔드가 못 하면 풀을 만들지도 않는다. 배치의 base 가 kInvalidPoolBase 로 남아 셰이더가
        // 레스트 포즈로 그린다(언리얼의 스킨 캐시 폴백과 같다). 자세한 사연은 RHICapabilities.h 를 참고한다.
        _state._deform._bDeformDispatchSkipped = SW_FALSE;
        if ( _pDevice == nullptr || canRunGPUDeform( morphDiag ) == false )
            return;
        // 결과 버퍼를 채우는 패스가 이 파이프라인에 없다 — 능력이 없을 때와 같이 풀을 만들지 않는다(배치는 레스트 포즈로 그린다).
        if ( isDeformPassDeclared() == false )
            return;

        // 풀은 배치가 가진 메시에서 만든다. 스냅샷 배치가 소유권을 가지고 있으므로 이 프레임 동안 살아 있다.
        // 스킨드 메시는 스킨 구간(뒤)으로, 모프를 켠 메시는 모프 구간(앞)으로 간다.
        SW_PROFILE_SCOPE( "RT.Deform.preparePool" );
        _state._deform._listScratchMorphMesh.clear();
        _state._deform._listScratchSkinMesh.clear();
        _state._deform._listScratchSkinSlot.clear();
        _state._deform._listScratchSkinLOD.clear();
        _state._deform._listScratchVertexAnimationMesh.clear();
        _state._deform._uniqueScratchSeenMesh.clear();
        const vector<GPUMeshBatch>& listBatch = _state._gpuScene.getAllBatches();
        for ( const GPUMeshBatch& batch : listBatch )
        {
            Mesh* pMesh = batch._mesh.get();
            if ( pMesh == nullptr )
                continue;
            // 같은 메시가 여러 배치에 나올 수 있다(불투명, 투명, 뷰). 메시의 분류(VAT · 스킨 · 모프 · 없음)는 하나뿐이므로
            // 처음 본 배치에서만 분류한다. 목록 순서는 처음 나온 순서 그대로라 풀 배치가 예전과 같다.
            if ( _state._deform._uniqueScratchSeenMesh.insert( pMesh ).second == false )
                continue;
            // 정점 애니메이션(VAT) 메시는 컴퓨트 없이 정점 셰이더가 테이블을 읽는다. 테이블 풀로 간다.
            if ( pMesh->findVertexAnimation() != nullptr )
            {
                _state._deform._listScratchVertexAnimationMesh.push_back( pMesh );
                continue;
            }
            // 스킨 메시는 칸마다 결과다 — 아래에서 팔레트(칸)로 모은다. 모프를 켠 메시만 메시마다 결과(모프 구간)다.
            if ( pMesh->hasSkin() == false && pMesh->isGPUMorphEnabled() )
                _state._deform._listScratchMorphMesh.push_back( pMesh );
        }
        collectSkinInstances();
        // 중복 제거의 규모다. 배치 수 대비 고유 메시 수를 보면 이 루프가 무엇에 비례하는지 안다.
        SW_PROFILE_COUNT( "RT.Deform.batches", listBatch.size() );
        SW_PROFILE_COUNT( "RT.Deform.uniqueMeshes", _state._deform._uniqueScratchSeenMesh.size() );

        // 아래 세 구간이 preparePool 안의 무거운 단계다 — 목록이 바뀐 프레임의 풀 재구성(GPU 업로드 포함), 매 프레임의 팔레트 업로드, VAT 테이블 풀.
        {
            SW_PROFILE_SCOPE( "RT.Deform.rebuildMorphPool" );
            _state._deform._meshMorphPool.update( phase, _state._deform._listScratchMorphMesh, _state._deform._listScratchSkinMesh, _state._deform._listScratchSkinSlot,
                                                  _state._deform._listScratchSkinLOD, engine::getSubsystem<EngineConfig>()._render._meshDeformPoolMaxVertices );
            // 변형 프로그램(에디터 모디파이어 미리보기)은 레스트와 따로 바뀐다 - 번호가 바뀐 프레임에만 올린다
            _state._deform._meshMorphPool.updateDeformPrograms( phase );
        }
        {
            SW_PROFILE_SCOPE( "RT.Deform.uploadSkinPalettes" );
            _state._deform._meshMorphPool.uploadSkinPalettes( phase, _state._gpuScene.getSkinPalettes(), _state._gpuScene.findSkinPaletteRows(), _state._gpuScene.findMorphWeights() );
            // 스킨 결과의 쓰는 벌을 바꾼다 — 다른 벌에 지난 프레임 결과가 남아 화면 속도의 지난 위치가 된다(디스패치가 이번 벌에 쓴다).
            _state._deform._meshMorphPool.advanceSkinHistory();
        }

        // 배치에 구간을 기록해 둔다. upload() 가 배치 테이블(g_SwBatches)에 싣는다. 풀에 들어가지 못한 메시(상한 초과 · 버퍼 실패)는
        // kInvalidPoolBase 와 _bDeformRefused 를 받아 그리지 않는다 — 레스트 포즈로 대신 그리지 않는다(풀이 오류를 남겼다).
        _state._gpuScene.assignMorphBases( _state._deform._meshMorphPool );
        {
            SW_PROFILE_SCOPE( "RT.Deform.rebuildVertexAnimationPool" );
            _state._deform._vertexAnimationPool.rebuild( phase, _state._deform._listScratchVertexAnimationMesh );
        }
        _state._gpuScene.assignVertexAnimationBases( _state._deform._vertexAnimationPool );
        if ( morphDiag == MeshMorphDiagMode::SkipDispatch )
            uploadRestAsMorphResult( phase );
        SW_PROFILE_COUNT( "RT.Skin.instances", _state._deform._meshMorphPool.getSkinInstanceCount() );
        SW_PROFILE_COUNT( "RT.Skin.vertices", _state._deform._meshMorphPool.getSkinVertexCount() );
        SW_PROFILE_COUNT( "RT.Skin.sourceVertices", _state._deform._meshMorphPool.getSkinSourceVertexCount() );
    }

    void FramePassRecorder::uploadRestAsMorphResult( const RHIUploadPhase& phase )
    {
        // 레스트를 결과 배치로 묶어 결과 버퍼에 올린다 — 정점 셰이더의 결과 읽기(원소 번호 · 풀기)를 컴퓨트 없이 본다. 패스 안에서 올리면 그래프가 낸 전이와 어긋나 준비 단계에서 올린다.
        // 메시마다 풀 구간(getBaseOf)에 쓴다 — 구간은 목록 순서로 이어져 있지 않다(C-43 부분 갱신).
        FrameMeshDeformState& deform = _state._deform;
        if ( deform._meshMorphPool.isDispatchable() == false )
            return;
        for ( const Mesh* pMesh : deform._listScratchMorphMesh )
        {
            const uint32 base = ( pMesh != nullptr ) ? deform._meshMorphPool.getBaseOf( pMesh ) : kInvalidPoolBase;
            if ( base == kInvalidPoolBase )
                continue;
            deform._listScratchRestResult.clear();
            for ( const MeshVertex& vertex : pMesh->getCPUView().getVertices() )
            {
                deform._listScratchRestResult.push_back( GPUDeformResult::fromVertex( vertex ) );
            }
            // 디스패치를 거르는 프레임마다 다시 쓴다. 못 쓴 프레임은 지난 결과로 그린다.
            (void)deform._meshMorphPool.getMorphBuffer().upload( phase, deform._listScratchRestResult.data(), static_cast<uint32>( deform._listScratchRestResult.size() * sizeof( GPUDeformResult ) ),
                                                                 base * static_cast<uint32>( sizeof( GPUDeformResult ) ) );
        }
        deform._bDeformDispatchSkipped = SW_TRUE;
    }

    void FramePassRecorder::collectSkinInstances()
    {
        FrameMeshDeformState& deform = _state._deform;
        deform._listScratchDrawnSkinSlot.clear();
        // 팔레트가 없으면 그릴 스킨 결과도 없다 — 인스턴스 전체(수십만)를 훑지 않는다.
        if ( _state._gpuScene.getSkinPalettes().empty() )
        {
            SW_PROFILE_COUNT( "RT.Deform.skinSlots", 0 );
            return;
        }
        for ( const GPUInstance& instance : _state._gpuScene.getInstances() )
        {
            const uint32 skinSlot = instance._skinSlot;
            if ( skinSlot == constant::invalid_index::kUint32 )
                continue;
            if ( skinSlot >= deform._listScratchDrawnSkinSlot.size() )
                deform._listScratchDrawnSkinSlot.resize( static_cast<size_t>( skinSlot ) + 1u, SW_FALSE );
            deform._listScratchDrawnSkinSlot[skinSlot] = SW_TRUE;
        }
        for ( const GPUSkinPalette& palette : _state._gpuScene.getSkinPalettes() )
        {
            const uint32 skinSlot = palette._skinSlot._slot;
            const bool   bDrawn   = skinSlot < deform._listScratchDrawnSkinSlot.size() && deform._listScratchDrawnSkinSlot[skinSlot] == SW_TRUE;
            const bool   bSkin    = palette._mesh != nullptr && palette._mesh->hasSkin() && palette._mesh->findVertexAnimation() == nullptr;
            if ( bDrawn == false || bSkin == false )
                continue;
            deform._listScratchSkinMesh.push_back( palette._mesh.get() );
            deform._listScratchSkinSlot.push_back( palette._skinSlot );
            deform._listScratchSkinLOD.push_back( palette._lodIndex );
        }
        SW_PROFILE_COUNT( "RT.Deform.skinSlots", deform._listScratchSkinSlot.size() );
    }

    void FramePassRecorder::dispatchMeshMorph( const RenderGraphPassContext& graphContext )
    {
        IRHIPassCommandList&    cmd       = *graphContext.getCommandList();
        const MeshMorphDiagMode morphDiag = _state._settings._meshMorphDebugMode;
        if ( _pDevice == nullptr || canRunGPUDeform( morphDiag ) == false )
            return;
        if ( _state._deform._meshMorphPool.isDispatchable() == false )
            return;

        // 진단 SkipDispatch: 컴퓨트를 돌리지 않는다 — 결과 버퍼는 준비 단계가 레스트로 채웠다(`uploadRestAsMorphResult`).
        if ( morphDiag == MeshMorphDiagMode::SkipDispatch )
            return;

        const ComputePipeline   morphPipeline    = _psoManager.getComputePSO( RenderPassKind::MeshMorph );
        const RHIBufferSRVIndex programSRV       = _state._deform._meshMorphPool.getDeformProgramBuffer()._srv;
        const bool              bMissingResource = morphPipeline.isValid() == false || _state._deform._meshMorphCb.isValid() == false || programSRV == kInvalidDescriptorIndex;
        if ( bMissingResource )
            return;

        GPUMorphParams morphParams{};
        morphParams._time        = _state.getAnimationTime();
        morphParams._amplitude   = kMeshMorphAmplitude;
        morphParams._frequency   = kMeshMorphFrequency;
        morphParams._vertexCount = _state._deform._meshMorphPool.getMorphVertexCount();
        // 쓰기 앞 UAV · 드로우 앞 셰이더 읽기는 그래프가 낸다(`DeformVertices` — `beginFrame` 이 등록했다). 정점 셰이더가 이 버퍼를 읽으므로 전이가 빠지면
        // DX12 와 Vulkan 에서 조용히 예전 값이 나온다 — 선언 · 등록이 없으면 디스패치하지 않는다(오류는 문맥이 남겼다).
        if ( morphParams._vertexCount == 0 || graphContext.getBuffer( RenderGraphBufferUAV{ FrameResource::deformVertices() } ) == nullptr )
            return;
        _state._deform._meshMorphCb.update( cmd, &morphParams, sizeof( morphParams ) );
        ComputeShaderParameters<MeshMorphShader> parameters;
        parameters.set( MeshMorphShader::MorphParams, _state._deform._meshMorphCb._index );
        parameters.set( MeshMorphShader::RestVertices, _state._deform._meshMorphPool.getRestBuffer()._srv );
        parameters.set( MeshMorphShader::DeformPrograms, programSRV ); // 칸 표 + 변형 프로그램
        parameters.set( MeshMorphShader::MorphVertices, _state._deform._meshMorphPool.getMorphBuffer()._uav );
        parameters.set( MeshMorphShader::GPUMessages, _state._gpuMessages.getComputeUAV() ); // 메시지 변형 PSO 일 때만 셰이더가 읽는다
        if ( parameters.apply( cmd, morphPipeline ) )
            cmd.dispatchThreads( morphParams._vertexCount, 1, 1 );
    }

    void FramePassRecorder::dispatchMeshSkin( const RenderGraphPassContext& graphContext )
    {
        IRHIPassCommandList& cmd = *graphContext.getCommandList();
        if ( _pDevice == nullptr )
            return;
        const MeshMorphDiagMode morphDiag = _state._settings._meshMorphDebugMode;
        // 진단 SkipDispatch 는 "컴퓨트 없이" 를 본다. 스키닝도 돌리지 않는다(칸 표를 걸지 않아 스킨 메시는 그리지 않는다).
        const bool bSkipMorphSkinning = canRunGPUDeform( morphDiag ) == false || morphDiag == MeshMorphDiagMode::SkipDispatch;
        if ( bSkipMorphSkinning )
            return;
        if ( _state._deform._meshMorphPool.isSkinDispatchable() == false )
            return;
        const ComputePipeline skinPipeline = _psoManager.getComputePSO( RenderPassKind::MeshSkin );
        // 모프와 같은 결과 버퍼의 뒤 구간에 쓴다 — 전이와 모프 뒤 UAV 배리어(같은 이름의 UAV 연속)는 그래프가 낸다.
        const bool bNoSkinPipeline = skinPipeline.isValid() == false || _state._deform._meshSkinCb.isValid() == false;
        if ( bNoSkinPipeline || graphContext.getBuffer( RenderGraphBufferUAV{ FrameResource::deformVertices() } ) == nullptr )
            return;

        GPUSkinParams skinParams{};
        skinParams._skinVertexBase = _state._deform._meshMorphPool.getSkinVertexBase() + _state._deform._meshMorphPool.getSkinCurrentShift(); // 이번 벌

        skinParams._skinVertexCount   = _state._deform._meshMorphPool.getSkinVertexCount();
        skinParams._skinBoneCount     = _state._deform._meshMorphPool.getSkinBoneCount();
        skinParams._skinInstanceCount = _state._deform._meshMorphPool.getSkinInstanceCount();
        _state._deform._meshSkinCb.update( cmd, &skinParams, sizeof( skinParams ) );

        ComputeShaderParameters<MeshSkinShader> parameters;
        parameters.set( MeshSkinShader::SkinParams, _state._deform._meshSkinCb._index );
        parameters.set( MeshSkinShader::RestVertices, _state._deform._meshMorphPool.getSkinRestBuffer()._srv ); // 원본 레스트
        parameters.set( MeshSkinShader::SkinWeights, _state._deform._meshMorphPool.getSkinWeightBuffer()._srv );
        parameters.set( MeshSkinShader::SkinPalette, _state._deform._meshMorphPool.getSkinPaletteBuffer()._srv );
        parameters.set( MeshSkinShader::SkinInstances, _state._deform._meshMorphPool.getSkinInstanceBuffer()._srv );
        parameters.set( MeshSkinShader::MorphVertices, _state._deform._meshMorphPool.getMorphBuffer()._uav );
        if ( parameters.apply( cmd, skinPipeline ) == false )
            return;
        cmd.dispatchThreads( skinParams._skinVertexCount, 1, 1 );
        _state._deform._meshMorphPool.markSkinDispatched();
    }

    void FramePassRecorder::computeLODFadeStep()
    {
        // 전환 진행량은 렌더러 시계의 프레임 간격에서 센다. 진행은 게임 시간이 아니라 화면에서 보이는 시간이고, 결정적 실행은 고정 프레임 시간이다(`RenderFrameClock`).
        // 간격이 길어도(정지 · 히치) 한 프레임에 끝내지 않도록 0.1 초로 막는다.
        constexpr float32 kMaxFrameSeconds = 0.1f;
        const float32     frameSeconds     = _state._frameClock.getFrameSeconds();
        const float32     fadeSeconds      = _state._gpuScene.getLODCrossfadeSeconds().toSecondsFloat32();
        if ( fadeSeconds <= 0.0f )
        {
            _lodFadeStep = 0;
            return;
        }
        // 진행은 0 ~ 255 로 센다. 한 프레임에 적어도 1 은 간다(멈춘 전환이 남지 않는다).
        const float32 progress = MathUtil::min( frameSeconds, kMaxFrameSeconds ) / fadeSeconds * 255.0f;
        _lodFadeStep           = static_cast<uint32>( MathUtil::clamp( progress, 1.0f, 255.0f ) );
    }

    void FramePassRecorder::collectCullJobs( uint32 instanceCount )
    {
        _listCullJob.clear();
        _bCullJobsCoverAllViews = 0;
        _bOccludedOrdersReady   = 0;
        _meshletArgsReadyMask   = 0;
        // 컬링은 GPUScene 이 "개수를 컴퓨트에 맡겼다" 고 답할 때만 돈다. 그래야 인자의 초기 개수(0)와
        // 디스패치 여부가 절대 어긋나지 않는다. 어긋나면 한쪽은 빈 화면, 다른 쪽은 낡은 목록이다.
        //
        // 뷰마다 한 번씩 돈다. 컬링 결과는 절두체에 종속이라, 메인 카메라로 거른 목록을 그림자 패스가
        // 쓰면 화면 밖에서 화면 안으로 그림자를 드리우는 물체가 사라진다. 언리얼이 뷰마다
        // FInstanceCullingContext 를 두는 것과 같은 이유다. 이번 프레임에 그리는 추가 뷰(CCTV, PiP)도 자기 슬롯을 돈다.
        if ( _state._gpuScene.isUploaded() == false || _state._gpuScene.isIndirectCountGPUFilled() == false )
            return;
        // 컬링이 읽는 버퍼(인스턴스 · 배치 표 · 차례 목록 · 슬롯 구간)는 GPU 개수 길을 정할 때 이미 보았다(`GPUScene::hasAllCullViewBuffers`).
        const bool bCullingUnavailable = _psoManager.getEnginePSO( RenderPassKind::GPUCull ) == nullptr || _psoManager.getEnginePSO( RenderPassKind::IndirectArgsReset ) == nullptr;
        if ( bCullingUnavailable )
            return;

        computeLODFadeStep();
        // 돌릴 슬롯을 모은다. 돌 수 있는지는 디스패치 전에 정해진다(isCullViewReady) — 그래서 추가 뷰의 그림자 슬롯 조건도 여기서 가린다.
        bool bAllViewsCulled = true;
        // 캐스케이드가 각자 슬롯을 돌고 점광 · 스폿이 모두 자기 슬롯을 가지면 합친 칸(주 시점 그림자 슬롯)은 아무 패스도 읽지 않는다 — 돌리지 않는다.
        const bool bMainShadowSlotUnused =
            _state._cascadeCullCount > 0 && _state._localShadowCullCount == static_cast<uint32>( _state._frameShadow._listLocalTile.size() );
        // 슬롯마다의 패스 · 레이어는 슬롯을 나눌 때 정했다(`FrameRenderer::assignCullSlotVisibility` — 컬링이 없는 길과 같은 값).
        for ( uint32 viewIndex = 0; viewIndex < static_cast<uint32>( _state._listView.size() ); ++viewIndex )
        {
            unique_ptr<FrameViewTarget>& pView = _state._listView[viewIndex];
            // 그림자 패스도 이 뷰의 그림자 볼륨으로 따로 거른다 — 주 시점의 그림자 슬롯을 쓰면 이 뷰만 보는 곳의 가리는 물체가 빠진다.
            if ( pView->_bRenderThisFrame == SW_FALSE )
                continue;
            const bool bMainView  = pView.get() == &_state.getMainView();
            const bool bBothReady = isCullViewReady( pView->_cullSlot, pView->_cullInput ) && isCullViewReady( pView->_shadowCullSlot, pView->_shadowCullInput );
            // 컬링하지 못한 추가 뷰는 그리지 않는다. 가시 목록을 바인딩하는 프레임에 갱신되지 않은 목록을 읽게 된다.
            // 주 시점이 준비되지 않은 프레임은 업로드 앞에서 CPU 개수 길로 보냈다(`canGenerateCommandsOnGPU`). 그래도 빠지면 장면 배치를 그리지 않는다(`FrameRecorder::drawGPUBatches`).
            if ( bMainView == false && bBothReady == false )
            {
                pView->_bRenderThisFrame = SW_FALSE;
                continue;
            }
            const bool bSceneQueued  = enqueueCullView( CullJob{ pView->_cullSlot, &pView->_cullInput, pView.get(), RenderCullViewKind::SceneView, viewIndex } );
            const bool bShadowQueued = ( bMainView && bMainShadowSlotUnused ) ||
                                       enqueueCullView( CullJob{ pView->_shadowCullSlot, &pView->_shadowCullInput, nullptr, RenderCullViewKind::ViewShadow, viewIndex } );
            if ( bMainView )
                bAllViewsCulled = bSceneQueued && bShadowQueued;
        }
        // 주 시점 캐스케이드마다 자기 절두체(그 캐스케이드의 그림자 행렬)로 거른다. 정렬은 그림자에 필요 없어 상수 버퍼가 없다(dispatchInstanceSort 가 건너뛴다).
        for ( uint32 cascadeIndex = 0; cascadeIndex < _state._cascadeCullCount; ++cascadeIndex )
        {
            RenderView& cascadeInput = _state._arrCascadeCullInput[cascadeIndex];
            cascadeInput.setViewProjection( _state.getMainView()._shadow._arrCascadeTile[cascadeIndex]._viewProj );
            bAllViewsCulled = enqueueCullView( CullJob{ _state._cascadeCullSlotBase + cascadeIndex, &cascadeInput, nullptr, RenderCullViewKind::SunCascade, cascadeIndex } ) && bAllViewsCulled;
        }
        // 점광 · 스폿 타일(점광은 면)마다 자기 절두체로 거른다(감사 RN-5). 타일은 모든 뷰가 같아 프레임에 한 번이다. 절두체는 prepareLocalShadowCullInputs 가 맞췄다.
        for ( uint32 tileIndex = 0; tileIndex < _state._localShadowCullCount; ++tileIndex )
        {
            const CullJob job{ _state._localShadowCullSlotBase + tileIndex, &_state._listLocalShadowCullInput[tileIndex], nullptr, RenderCullViewKind::LocalShadow, tileIndex };
            bAllViewsCulled = enqueueCullView( job ) && bAllViewsCulled;
        }

        // 비 가림 맵도 자기 정사영 상자로 거른다.
        if ( _state._rainOcclusion.isActive() )
        {
            const CullJob job{ _state._rainOcclusion.getCullSlot(), &_state._rainOcclusion.getCullInput(), nullptr, RenderCullViewKind::RainOcclusion, 0 };
            bAllViewsCulled = enqueueCullView( job ) && bAllViewsCulled;
        }

        // 가상 그림자는 레벨마다 그 레벨에서 그릴 페이지를 덮는 볼륨으로 거른다.
        for ( uint32 level = 0; level < VirtualShadowClipmap::kLevelCount; ++level )
        {
            if ( _state._virtualShadow.isLevelDrawn( level ) == false )
                continue;
            const CullJob job{ _state._virtualShadow.getCullSlot( level ), &_state._virtualShadow.getCullInput( level ), nullptr, RenderCullViewKind::VirtualShadow, level };
            bAllViewsCulled = enqueueCullView( job ) && bAllViewsCulled;
        }

        // 2 단계 가림의 가려진 차례 목록: 주 시점 앞 단계가 모으고 프리패스 뒤 뒤 단계가 읽는다. 머리 + 차례 수만큼(만들지 못하면 한 단계로 돈다, dispatchCullGroup 이 본다).
        _lateInstanceCount = instanceCount;
        const bool bOrdersReady =
            isTwoPhaseOcclusionEnabled() && _lateCullDispatchArgs._uav != kInvalidDescriptorIndex &&
            _occludedOrders.ensureCapacity( _pDevice, sizeof( uint32 ), instanceCount + SW_OCCLUDED_ORDERS_HEADER_UINTS, RHIBufferUsage::Structured | RHIBufferUsage::UnorderedAccess, false,
                                            true, nullptr );
        _bOccludedOrdersReady   = bOrdersReady ? 1u : 0u;
        _bCullJobsCoverAllViews = bAllViewsCulled ? 1u : 0u;
    }

    void FramePassRecorder::registerCullResources( RenderGraphImportedResourceTable& table ) const
    {
        // 등록 접근은 프레임 시작이자 끝의 상태다 — 인자는 간접 그리기, 가시 목록은 정점 셰이더 읽기(그래프 끝에 표가 되돌린다), 전환 상태 · 차례 표시는 컬링만 읽고 쓴다(UAV).
        // 버퍼는 모든 슬롯이 나눠 쓰는 하나라 칸 0 하나로 등록한다(`GPUCullLayout`). 돌릴 슬롯이 있을 때만 등록한다(`collectCullJobs`).
        if ( _listCullJob.empty() )
            return;
        const GPUScene& scene = _state._gpuScene;
        table.registerBuffer( ViewGraphResource::getCullArgs()._name, 0, scene.getCullArgs(), RenderGraphAccess::IndirectArgs );
        table.registerBuffer( ViewGraphResource::getCullVisibleInstances()._name, 0, scene.getCullVisibleInstances(), RenderGraphAccess::ShaderRead );
        if ( scene.hasLODState( kMainCullSlot ) )
            table.registerBuffer( ViewGraphResource::getCullLODState()._name, 0, scene.getCullLODState(), RenderGraphAccess::UnorderedAccess );
        if ( _bOccludedOrdersReady != 0 )
            table.registerBuffer( ViewGraphResource::getOccludedOrders()._name, 0, _occludedOrders, RenderGraphAccess::UnorderedAccess );
    }

    void FramePassRecorder::dispatchCullAndSort( const RenderGraphPassContext& graphContext, uint32 instanceCount )
    {
        // 일감과 전이: `beginFrame` 이 모으고(`collectCullJobs`) 등록했다 — 슬롯 버퍼의 UAV 전이(앞)와 그리는 쪽 상태(인자 간접 인자 · 가시 목록 셰이더 읽기)는 그래프가 낸다.
        if ( _listCullJob.empty() )
            return;
        // 선언 · 등록이 없으면 그래프가 전이를 내지 않았다 — 돌리지 않는다(오류는 문맥이 남겼다). 파이프라인 XML 의 `GPUCull` 이 컬링 버퍼 이름을 출력으로 적어야 한다.
        const bool bDeclared = graphContext.getBuffer( ViewGraphResource::getCullArgs(), 0 ) != nullptr &&
                               graphContext.getBuffer( ViewGraphResource::getCullVisibleInstances(), 0 ) != nullptr;
        if ( bDeclared == false )
        {
            _bGPUCullingActive = 0;
            return;
        }
        // 가림을 보지 않는 슬롯(그림자 · 캐스케이드 · 점광 · 비 가림)은 디스패치 한 벌로 묶는다(스레드 = 차례 × 슬롯). 가림을 보는 슬롯은 뷰마다 피라미드(t2)가 달라 혼자 돈다.
        // 언리얼 FInstanceCullingManager 가 뷰들을 한 번에 거르는 자리. 묶음은 표의 상한(`kMaxCullViewsPerDispatch`)에서 끊는다.
        uint32 groupFirst = 0;
        uint32 groupCount = 0;
        bool   bAllRan    = true; // 한 묶음이라도 못 돌면 그리기가 갱신되지 않은 목록을 읽지 않게 이번 프레임 GPU 컬링을 끈다
        for ( uint32 jobIndex = 0; jobIndex < static_cast<uint32>( _listCullJob.size() ); ++jobIndex )
        {
            const CullJob& job = _listCullJob[jobIndex];
            if ( job._pView != nullptr && HZBOcclusion::usesOcclusion( *job._pView ) )
            {
                bAllRan = dispatchCullGroup( graphContext, jobIndex, 1u, instanceCount ) && bAllRan;
                continue;
            }
            if ( groupCount == 0 )
                groupFirst = jobIndex;
            // 묶음의 슬롯은 이어져 있어야 한다 — 가림을 보는 슬롯이 사이에 끼면 앞 묶음을 먼저 낸다.
            if ( groupCount > 0 && groupFirst + groupCount != jobIndex )
            {
                bAllRan    = dispatchCullGroup( graphContext, groupFirst, groupCount, instanceCount ) && bAllRan;
                groupFirst = jobIndex;
                groupCount = 0;
            }
            ++groupCount;
            if ( groupCount == FrameRendererUtil::kMaxCullViewsPerDispatch )
            {
                bAllRan    = dispatchCullGroup( graphContext, groupFirst, groupCount, instanceCount ) && bAllRan;
                groupCount = 0;
            }
        }
        if ( groupCount > 0 )
            bAllRan = dispatchCullGroup( graphContext, groupFirst, groupCount, instanceCount ) && bAllRan;
        _bGPUCullingActive = bAllRan ? _bCullJobsCoverAllViews : 0;
    }

    void FramePassRecorder::dispatchLightGrid( const RenderGraphPassContext& graphContext )
    {
        IRHIPassCommandList& cmd = *graphContext.getCommandList();
        // 생산자가 GPU 인 프레임에만 뷰 수가 0 보다 크다(GPULightBuffer::updateGPUGrid). 그때 PSO 와 버퍼는 이미 확인됐다(selectLightGridProducer, updateGPUGrid) —
        // 여기서 건너뛰면 채우지 않은 그리드를 셰이더가 읽으므로 더 거르지 않는다.
        // 쓰기 앞 UAV · 읽는 쪽(조명 패스 t12 · 볼륨 안개 · 프로브) 앞 셰이더 읽기는 그래프가 낸다(`LightGrid` — `beginFrame` 이 같은 판정으로 등록했다).
        const uint32 viewCount        = _state._lightBuffer.getGPUGridViewCount();
        const bool   bNothingToRecord = viewCount == 0;
        if ( bNothingToRecord || graphContext.getBuffer( RenderGraphBufferUAV{ FrameResource::lightGrid() } ) == nullptr )
            return;
        const RHIStructuredBuffer& gridBuffer = _state._lightBuffer.getGPUGridBuffer();
        // 상수 버퍼는 없다(뷰마다의 값은 뷰 버퍼).
        ComputeShaderParameters<LightGridShader> parameters;
        parameters.set( LightGridShader::Lights, _state._lightBuffer.getBuffer()._srv );
        parameters.set( LightGridShader::Views, _state._lightBuffer.getGPUGridViewBuffer()._srv );
        parameters.set( LightGridShader::Grid, gridBuffer._uav );
        // 그룹 하나 = 뷰 하나. 그룹 안에서 세기 · 접두사 합 · 채우기를 그룹 동기화로 잇는다.
        if ( parameters.apply( cmd, _psoManager.getComputePSO( RenderPassKind::LightGrid ) ) )
            cmd.dispatchCompute( viewCount, 1, 1 );
    }

    bool FramePassRecorder::canCopyDepthHistory( const FrameViewTarget& view ) const
    {
        return view._bLastFrameDepthValid == SW_TRUE && canCopySceneDepth( view );
    }

    bool FramePassRecorder::canCopySceneDepth( const FrameViewTarget& view ) const
    {
        const bool bHasTarget = view._depthHistory.isValid() && _psoManager.getEnginePSO( RenderPassKind::DepthHistory ) != nullptr;
        return bHasTarget && view.findSceneDepth()._texture != nullptr;
    }

    void FramePassRecorder::recordDepthHistories( const RenderGraphPassContext& graphContext )
    {
        IRHIPassCommandList& cmd = *graphContext.getCommandList();
        if ( _pDevice == nullptr )
            return;
        // 주 시점과 추가 뷰: 장면 깊이 첨부는 프레임 사이에 그대로 남아 있다(이번 프레임 뷰 그래프가 쓰기 전이다). 칸은 HZB 와 같다(뷰 번호, 주 시점이 0).
        for ( uint32 viewIndex = 0; viewIndex < static_cast<uint32>( _state._listView.size() ); ++viewIndex )
        {
            recordDepthHistory( graphContext, *_state._listView[viewIndex], viewIndex );
        }
        // 비 가림 맵 — 지난 프레임에 그린 맵을 GPU 강수가 읽는 R32 로 옮긴다(뷰 다음 칸). 상태 규칙은 장면 깊이와 같다.
        const uint32 rainSlot = static_cast<uint32>( _state._listView.size() );
        if ( canCopyRainOcclusion() && graphContext.isRegistered( ViewGraphResource::getDepthHistory(), rainSlot ) )
        {
            drawDepthCopy( cmd, _state._rainOcclusion.getDepth()._srv, _state._rainOcclusion.getParticleDepth() );
            graphContext.transition( ViewGraphResource::getDepthHistory(), RenderGraphAccess::UnorderedAccessRead, rainSlot );
        }
    }

    bool FramePassRecorder::canCopyRainOcclusion() const
    {
        return _state._rainOcclusion.hasParticleDepth() && _psoManager.getEnginePSO( RenderPassKind::DepthHistory ) != nullptr;
    }

    void FramePassRecorder::registerDepthHistoryResources( RenderGraphImportedResourceTable& table ) const
    {
        // 깊이 히스토리 패스가 이번 프레임에 옮기는 뷰만(`canCopyDepthHistory` — 짓기 · 복사가 같은 판정을 본다). 처음 접근: 지난 장면 깊이는 뷰 그래프가 남긴 깊이 쓰기,
        // 히스토리는 읽는 쪽 상태(RW 텍스처) — 그래프 끝에 그 상태로 되돌린다(`RenderGraph::importResources`).
        for ( uint32 viewIndex = 0; viewIndex < static_cast<uint32>( _state._listView.size() ); ++viewIndex )
        {
            const FrameViewTarget& view = *_state._listView[viewIndex];
            if ( canCopyDepthHistory( view ) == false )
                continue;
            table.registerTexture( FrameResource::getPreviousSceneDepth()._name, viewIndex, view.findSceneDepth()._texture, RenderGraphAccess::DepthWrite );
            table.registerTexture( ViewGraphResource::getDepthHistory()._name, viewIndex, view._depthHistory._texture, RenderGraphAccess::UnorderedAccessRead );
        }
        // 비 가림 맵 — 깊이는 지난 프레임의 그리기가 셰이더 읽기로 남겼다(뷰 다음 칸).
        if ( canCopyRainOcclusion() )
        {
            const uint32 rainSlot = static_cast<uint32>( _state._listView.size() );
            table.registerTexture( FrameResource::getRainOcclusionDepth()._name, 0, _state._rainOcclusion.getDepth()._texture, RenderGraphAccess::ShaderRead );
            table.registerTexture( ViewGraphResource::getDepthHistory()._name, rainSlot, _state._rainOcclusion.getParticleDepth()._texture, RenderGraphAccess::UnorderedAccessRead );
        }
    }

    bool FramePassRecorder::shouldBuildFrameHZB( const FrameViewTarget& view ) const
    {
        // 컬링이 없는 백엔드(DX11)는 읽을 쪽이 없다. 기록을 버리는 프레임은 지난 깊이가 다른 장면이라 짓지 않는다. 깊이 히스토리 복사가 없으면 읽을 사본이 없다
        // (복사 PSO 는 파이프라인이 DepthHistory 패스를 선언했을 때만 있다 — 그 패스가 같은 판정으로 이번 프레임에 사본을 RW 상태로 채웠다).
        return isOcclusionCullingEnabled() && view._bHistoryReset == SW_FALSE && canCopyDepthHistory( view );
    }

    bool FramePassRecorder::isOcclusionCullingEnabled() const
    {
        const bool bAsked = _state._settings._bOcclusionCulling != SW_FALSE && _state._settings._bFreezeCulling == SW_FALSE; // 컬링 고정 중에는 끈다 — 지난 깊이는 붙잡은 절두체의 것이 아니다
        return _pDevice != nullptr && bAsked && _pDevice->getCapabilities()._bGPUCulling != SW_FALSE;
    }

    void FramePassRecorder::recordFrameHZBs( const RenderGraphPassContext& graphContext )
    {
        if ( _pDevice == nullptr )
            return;
        // HZB 는 옮긴 깊이 히스토리(지난 장면 깊이)에서 짓는다 — 컬링(GPUCull 패스)이 `HZB` 를 읽어 이 뒤에 온다. 전이는 그래프가 냈다(`beginFrame` 이 등록한 칸).
        const ComputePipeline pipeline = _psoManager.getComputePSO( RenderPassKind::HZBBuild );
        // 지난 프레임 사각형만 읽는다(자동 렌더 배율 — 사각형 밖은 옛 깊이다).
        const auto recordView = [this, &graphContext, &pipeline]( FrameViewTarget& view, uint32 viewSlot, bool bWriteTiles )
        {
            if ( shouldBuildFrameHZB( view ) == false )
                return false;
            const TransientAttachmentPool::Attachment& depth = view.findSceneDepth();
            return _occlusion.record( graphContext, viewSlot, pipeline, view.scaleToPreviousRect( depth._width, true ), view.scaleToPreviousRect( depth._height, false ),
                                      view._depthHistoryViewProj, bWriteTiles, view );
        };
        // 주 시점만 가림 타일(16 px 밉)도 쓴다 — 게임 스레드의 가림 질의가 되읽는다(복사는 그래프 뒤 `endFrame`).
        for ( uint32 viewIndex = 0; viewIndex < static_cast<uint32>( _state._listView.size() ); ++viewIndex )
        {
            FrameViewTarget& view = *_state._listView[viewIndex];
            if ( view._bRenderThisFrame == SW_FALSE )
                continue;
            const bool bMainView = &view == &_state.getMainView();
            if ( recordView( view, viewIndex, bMainView ) && bMainView )
                view._bOcclusionTilesThisFrame = SW_TRUE;
        }
    }

    void FramePassRecorder::recordDepthHistory( const RenderGraphPassContext& graphContext, FrameViewTarget& target, uint32 slot )
    {
        IRHIPassCommandList& cmd = *graphContext.getCommandList();
        // 등록(`registerDepthHistoryResources`)과 같은 판정이다 — 등록한 칸은 레벨 콜백이 지난 장면 깊이를 셰이더 읽기, 히스토리를 렌더 타깃으로 옮겼다.
        if ( canCopyDepthHistory( target ) == false || graphContext.isRegistered( ViewGraphResource::getDepthHistory(), slot ) == false )
            return;
        drawSceneDepthCopy( cmd, target );
        // 읽는 쪽(HZB 짓기 · GPU 입자, UAV 읽기로 선언)의 상태로 넘겨 둔다. 함수 머리말 참고. 이 패스가 쓰기로 선언한 자원이라 패스 안에서 옮긴다.
        graphContext.transition( ViewGraphResource::getDepthHistory(), RenderGraphAccess::UnorderedAccessRead, slot );
    }

    void FramePassRecorder::drawSceneDepthCopy( IRHIPassCommandList& cmd, const FrameViewTarget& target ) const
    {
        drawDepthCopy( cmd, target.findSceneDepth()._srv, target._depthHistory );
    }

    void FramePassRecorder::drawDepthCopy( IRHIPassCommandList& cmd, RHITextureSRVIndex sourceSRV, const RHITextureSlot& target ) const
    {
        cmd.beginRenderPass( RHIRenderPassBeginInfo::color( target._texture, RHIRenderPassLoadOp::Clear, float4{ 1.0f, 0.0f, 0.0f, 0.0f } ).setExtent( RHIPhysicalExtent{ target._desc._width, target._desc._height } ) );
        cmd.setPipelineState( _psoManager.getEnginePSO( RenderPassKind::DepthHistory ) );
        // 원본 깊이 — 네이티브는 bindless 번호(루트 상수), 에뮬은 SceneDepth 칸(depth_history.hlsl 이 같은 이름으로 읽는다). PSO 뒤에 건다(setPipelineState 가 슬롯 상태를 비운다).
        const uint32 sourceIndex = cmd.bindTextureParameter( EngineTextureRole::SceneDepth, sourceSRV );
        static_assert( sizeof( sourceIndex ) == shaderslot::GPUStructSize::findBytes( "engine/shaders/post/depth_history.hlsl", shaderslot::cbname::kRootConstants ),
                       "depth_history.hlsl 의 루트 상수와 크기가 같아야 한다(shaderslot::kGPUStructSizes)" );
        cmd.setGraphicsRootConstants( 1, &sourceIndex, 0 );
        cmd.draw( 3, 0 );
        cmd.endRenderPass();
    }

    void FramePassRecorder::rememberDepthHistoryViews()
    {
        // 장면 깊이 첨부가 있는 뷰만 — 히스토리가 없으면(2D 파이프라인) 짝을 적을 필요가 없다.
        for ( unique_ptr<FrameViewTarget>& pView : _state._listView )
        {
            if ( pView->_bRenderThisFrame == SW_FALSE || pView->_depthHistory.isValid() == false )
                continue;
            pView->_depthHistoryViewProj = pView->_cullInput._viewProj;
            pView->_depthHistoryEye      = pView->_cullInput._position;
            pView->_bLastFrameDepthValid = SW_TRUE;
        }
    }

    VFXSimulationFrameInput FramePassRecorder::makeVFXSimulationInput() const
    {
        VFXSimulationFrameInput input{};
        input._bSimulationPipelineReady = _psoManager.getEnginePSO( RenderPassKind::VFXSimulation ) != nullptr;
        input._bMeshPipelineReady       = _psoManager.getEnginePSO( RenderPassKind::VFXMeshInstance ) != nullptr;
        input._bSortPipelineReady       = _psoManager.getEnginePSO( RenderPassKind::VFXParticleSort ) != nullptr;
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
            input._depth._texture                            = _state.getMainView()._depthHistory._texture;
            input._depth._uav                                = _state.getMainView()._depthHistory._uav;
            // 지난 프레임 사각형 크기다(자동 렌더 배율) — 셰이더가 화면 UV 에 곱해 사각형 안 텍셀만 읽는다.
            input._depth._width    = _state.getMainView().scaleToPreviousRect( depth._width, true );
            input._depth._height   = _state.getMainView().scaleToPreviousRect( depth._height, false );
            input._depth._viewProj = _state.getMainView()._depthHistoryViewProj;
            input._depth._eye      = _state.getMainView()._depthHistoryEye;
        }
        // 비 가림 맵을 읽는 강수는 지난 프레임의 맵이다(없는 프레임은 가려지지 않는다 — 장면 깊이와 같은 규칙).
        if ( canCopyRainOcclusion() )
            input._rainOcclusion = _state._rainOcclusion.makeParticleInput();
        return input;
    }

    bool FramePassRecorder::isCullViewReady( uint32 cullViewIndex, const RenderView& renderView ) const
    {
        return _state._gpuScene.isCullSlotReady( cullViewIndex ) && renderView.isReadyForCulling();
    }

    bool FramePassRecorder::enqueueCullView( const CullJob& job )
    {
        if ( isCullViewReady( job._cullViewIndex, *job._pRenderView ) == false )
            return false;
        _listCullJob.push_back( job );
        return true;
    }

    bool FramePassRecorder::dispatchCullGroup( const RenderGraphPassContext& graphContext, uint32 firstJob, uint32 jobCount, uint32 instanceCount )
    {
        IRHIPassCommandList& cmd = *graphContext.getCommandList();
        SW_ASSERT( 0 < jobCount && jobCount <= FrameRendererUtil::kMaxCullViewsPerDispatch && firstJob + jobCount <= _listCullJob.size() );
        // 묶음의 슬롯마다 뷰 표의 한 행이다. 가림을 보는 슬롯은 혼자 돈다(`dispatchCullAndSort`) — 피라미드 · 차례 표시는 그 한 행의 것이다.
        GPUCullParams cullParams{};
        fillCullHeader( instanceCount, jobCount, cullParams );
        const CullJob&    headJob      = _listCullJob[firstJob];
        RHIBufferSRVIndex occlusionSRV = _occlusion.getPlaceholderSRV();
        bool              bEarly       = false;
        for ( uint32 row = 0; row < jobCount; ++row )
        {
            const CullJob&         job   = _listCullJob[firstJob + row];
            const FrameViewTarget* pView = job._pView;
            GPUCullView&           view  = cullParams._views[row];
            // 컷 · 처음 그리는 프레임은 전환 상태를 비워 단계를 바로 맞춘다(`FrameViewTarget::beginViewHistory` 가 컬링 전에 정했다). 비우기 신호는 한 번만 꺼낸다 — 뒤 단계가 같은 값을 받는다.
            const FrameViewTarget& lodTarget   = ( pView != nullptr ) ? *pView : _state.getMainView();
            const bool             bResetState = _state._gpuScene.takeLODStateReset( job._cullViewIndex ) || lodTarget._bHistoryReset == SW_TRUE;
            fillCullParams( job._cullViewIndex, *job._pRenderView, pView, bResetState, view );
            // 가림 판정은 장면을 그리는 뷰의 슬롯만 본다(fillCullParams). 주 시점은 2 단계 가림이면 앞 단계로 돌아 빠진 차례를 적는다 — 지난 HZB 가 있어야 적을 것이 있다.
            const bool bOccludes = pView != nullptr && view._hzbControl[3] != 0u; // 대상 없는 슬롯(그림자)은 `fillCullParams` 가 가림을 켜지 않는다
            SW_ASSERT( bOccludes == false || jobCount == 1 );
            if ( bOccludes )
                occlusionSRV = pView->_hzb._srv;
            const bool bMainView = pView == &_state.getMainView();
            // 차례 표시를 갖췄는지(2 단계 가림 켬 · 인자 버퍼 · 용량)는 프레임 시작에 `collectCullJobs` 가 정했다.
            const bool bRowEarly = bMainView && bOccludes && _bOccludedOrdersReady != 0 && _lateCullCb.isValid();
            view._cullPhase[0]   = bRowEarly ? FrameRendererUtil::kCullPhaseEarly : FrameRendererUtil::kCullPhaseSingle;
            bEarly               = bEarly || bRowEarly;
            if ( bMainView )
            {
                _bLatePhasePending = bRowEarly ? 1u : 0u;
                _bLateLODReset     = bResetState ? 1u : 0u;
            }
        }
        // 상수 버퍼는 묶음 머리 슬롯의 것을 쓴다. 슬롯은 한 묶음에만 들어 버퍼마다 프레임에 한 번 쓴다 — 나눠 쓰면 뒤 업로드가 앞 디스패치가 읽을 내용을 덮어쓴다.
        const RHIConstantBuffer& cullCb = headJob._pRenderView->_cullCb;
        cullCb.update( cmd, &cullParams, sizeof( cullParams ) );

        // 컬링이 쓰는 버퍼(인자 · 가시 목록 · 전환 상태 · 차례 표시)는 그래프 레벨 콜백이 UAV 로 옮겨 두었다(`registerCullResources`).
        // 개수를 GPU 에서 되돌린다 — 슬롯마다 배치마다 0. 나머지 칸(인덱스 수 · 시작 · 정점 시작 · 인스턴스 시작)은 배치 표가 바뀔 때만 CPU 가 올린다.
        // 컬링과 같은 파일의 다른 커널이라 같은 매개변수 표다. 그룹의 y 가 뷰 표의 행이다.
        // 가시 목록은 성긴 칸 · 블록 개수를 비운다.
        const GPUScene&                        scene           = _state._gpuScene;
        ComputeShaderParameters<GPUCullShader> resetParameters = makeCullParameters( scene, cullCb );
        // 앞 단계 행이 있으면 가려진 차례 목록의 머리도 비운다(목록 길이 · 뒤 단계 그룹 수).
        const RHIUnorderedAccessIndex ordersUAV = bEarly ? _occludedOrders._uav : _occludedOrdersPlaceholder._uav;
        resetParameters.set( GPUCullShader::OccludedOrders, ordersUAV );
        // 되돌리기를 걸지 못하면(PSO 가 아직 없는 첫 프레임들) 컬링도 돌리지 않는다 — 돌리면 지난 프레임 칸 위에 더해 블록 개수가 가시 구간을 넘는다.
        if ( resetParameters.apply( cmd, _psoManager.getComputePSO( RenderPassKind::IndirectArgsReset ) ) == false )
            return false;
        cmd.dispatchThreads( GPUCullLayout::computeResetThreadCount( cullParams._visibleSlotCount, cullParams._batchCount ), jobCount, 1 );
        // 비운 성긴 칸 · 블록 개수 위에서 컬링이 적고 센다.
        barrierCullBuffers( graphContext );
        if ( bEarly )
            graphContext.uavBarrier( ViewGraphResource::getOccludedOrders(), 0 );
        // PSO 와 매개변수는 묶음마다 다시 건다. 아래 정렬 패스가 둘 다 교체하므로 다음 묶음이 정렬 PSO 로 컬링을 돌면 안 된다.
        // 인스턴스(칸 순) · 배치 구간 · 차례 → 칸 목록은 슬롯이 공유한다(절두체와 HZB 만 다르다).
        ComputeShaderParameters<GPUCullShader> cullParameters = makeCullParameters( scene, cullCb );
        cullParameters.set( GPUCullShader::Instances, scene.getInstanceBuffer()._srv );
        cullParameters.set( GPUCullShader::HZB, occlusionSRV );
        cullParameters.set( GPUCullShader::InstanceOrder, scene.getInstanceOrderBuffer()._srv );
        // 전환 상태는 크로스페이드가 켜졌을 때만 읽고 쓴다. 없으면 자리표를 건다(셰이더가 진행량 0 이면 건드리지 않는다).
        cullParameters.set( GPUCullShader::LODState, scene.hasLODState( headJob._cullViewIndex ) ? scene.getCullLODState()._uav : _lodStatePlaceholder._uav );
        // 차례 표시는 앞 단계만 쓴다. 한 단계는 자리표를 건다(셰이더가 단계 0 이면 건드리지 않는다).
        cullParameters.set( GPUCullShader::OccludedOrders, ordersUAV );
        cullParameters.set( GPUCullShader::GPUMessages, _state._gpuMessages.getComputeUAV() ); // 메시지 변형 PSO 일 때만 셰이더가 읽는다
        // 슬롯의 그리는 차례마다 스레드 하나를 쓴다(차례의 칸은 차례 목록에서 읽는다). 그래야 보이는 것을 골라 압축할 수 있다.
        if ( cullParameters.apply( cmd, _psoManager.getComputePSO( RenderPassKind::GPUCull ) ) )
            cmd.dispatchThreads( cullParams._instanceCount, jobCount, 1 );
        // 컬링이 채운 성긴 칸을 압축이 바로 읽는다. 상태가 그대로라 전이로는 알 수 없으므로 선언한 UAV 핸들의 UAV 배리어를 따로 건다.
        // 없으면 압축이 아직 채워지지 않은 칸을 읽는다(백엔드마다 결과가 달라 재현이 어렵다).
        barrierCullBuffers( graphContext );
        dispatchVisibleCompact( graphContext, cmd, cullCb, cullParams._batchCount, jobCount );

        // 압축이 끝났으면 투명 배치를 뷰의 정렬 순번으로 정렬하고 차례를 칸으로 바꾼다(instance_sort.hlsl). 주 시점은 압축이 이미 차례 순으로 모았다.
        for ( uint32 row = 0; row < jobCount; ++row )
        {
            const CullJob& job = _listCullJob[firstJob + row];
            dispatchInstanceSort( graphContext, job, instanceCount, cullParams._batchCount );
        }
        dispatchArgsCompact( cmd, cullCb, cullParams._batchCount, jobCount );
        // meshlet 컬링은 주 시점 · 태양 캐스케이드 슬롯의 압축 결과(보이는 인스턴스 · 개수)를 읽는다. 주 시점에 뒤 단계가 남았으면 빠진 수는 그쪽에서 센다.
        for ( uint32 row = 0; row < jobCount; ++row )
        {
            const CullJob&         job         = _listCullJob[firstJob + row];
            const optional<uint32> meshletView = findMeshletView( job._cullViewIndex );
            if ( meshletView.has_value() == false )
                continue;
            const bool             bMain          = *meshletView == 0;
            const FrameViewTarget* pOcclusionView = bMain ? &_state.getMainView() : nullptr;
            barrierCullBuffers( graphContext );
            if ( dispatchMeshletCull( graphContext, *meshletView, job._cullViewIndex, *job._pRenderView, pOcclusionView, _listMeshletCullCb[*meshletView], bMain && bEarly == false ) )
                _meshletArgsReadyMask = static_cast<uint8>( _meshletArgsReadyMask | ( 1u << *meshletView ) );
        }
        return true;
    }

    optional<uint32> FramePassRecorder::findMeshletView( uint32 cullSlot ) const
    {
        const FrameViewTarget& mainView = _state.getMainView();
        if ( _state._cascadeCullCount > 0 )
            return GPUMeshletCulling::findViewIndex( cullSlot, mainView._cullSlot, _state._cascadeCullSlotBase, _state._cascadeCullCount );
        // 합친 그림자 칸은 점 · 스팟 타일이 함께 쓰지 않을 때만 태양 것이다 — 원뿔 판정이 태양 방향이다.
        const bool bSharedWithLocal = _state._localShadowCullCount < static_cast<uint32>( _state._frameShadow._listLocalTile.size() );
        return GPUMeshletCulling::findViewIndex( cullSlot, mainView._cullSlot, mainView._shadowCullSlot, bSharedWithLocal ? 0u : 1u );
    }

    optional<uint32> FramePassRecorder::findMeshletArgsBase( uint32 cullSlot ) const
    {
        const optional<uint32> meshletView = findMeshletView( cullSlot );
        if ( meshletView.has_value() == false || ( _meshletArgsReadyMask & ( 1u << *meshletView ) ) == 0 )
            return nullopt;
        return _state._gpuScene.getMeshletArgsBase( *meshletView );
    }

    bool FramePassRecorder::dispatchMeshletCull( const RenderGraphPassContext& graphContext, uint32 meshletView, uint32 cullViewIndex, const RenderView& renderView,
                                                 const FrameViewTarget* pOcclusionView, const RHIConstantBuffer& constants, bool bCountCulled ) const
    {
        const GPUScene&                  scene   = _state._gpuScene;
        const vector<GPUMeshletDrawJob>& listJob = scene.getMeshletCulling().getJobs();
        if ( listJob.empty() || constants.isValid() == false )
            return false;

        IRHIPassCommandList& cmd = *graphContext.getCommandList();
        GPUMeshletCullParams params{};
        Memory::copy( params._frustumPlanes, renderView._frustum._arrPlane, sizeof( params._frustumPlanes ) );
        params._coneView      = GPUMeshletCulling::makeConeView( renderView._viewProj, renderView._position );
        const uint32 argsBase = scene.getCullLayout().getArgsBase( cullViewIndex );
        params._control[0]    = bCountCulled && _state._passVisibility.isCountingCullReasons() ? 1u : 0u;
        params._control[1]    = argsBase + scene.getCullStatsArgumentIndex();
        params._control[2]    = argsBase;
        // 가림은 인스턴스 컬링의 주 시점 행과 같은 HZB · 행렬 · 치우침을 쓴다(2 단계 가림의 뒤 단계는 이번 프레임 깊이로 다시 지은 것).
        RHIBufferSRVIndex hzbSRV = _occlusion.getPlaceholderSRV();
        if ( pOcclusionView != nullptr )
        {
            GPUCullView row{};
            fillCullParams( cullViewIndex, renderView, pOcclusionView, false, row );
            params._hzbViewProj = row._hzbViewProj;
            params._hzbParams   = row._hzbParams;
            Memory::copy( params._hzbControl, row._hzbControl, sizeof( params._hzbControl ) );
            if ( row._hzbControl[3] != 0u )
                hzbSRV = pOcclusionView->_hzb._srv;
        }
        constants.update( cmd, &params, sizeof( params ) );

        ComputeShaderParameters<MeshletCullShader> parameters;
        parameters.set( MeshletCullShader::MeshletCullParams, constants._index );
        parameters.set( MeshletCullShader::Instances, scene.getInstanceBuffer()._srv );
        parameters.set( MeshletCullShader::Meshlets, scene.getMeshletBuffer()._srv );
        parameters.set( MeshletCullShader::HZB, hzbSRV );
        parameters.set( MeshletCullShader::IndirectArgs, scene.getCullArgs()._uav );
        parameters.set( MeshletCullShader::VisibleInstanceIDs, scene.getCullVisibleInstances()._uav );
        if ( parameters.apply( cmd, _psoManager.getComputePSO( RenderPassKind::MeshletCull ) ) == false )
            return false;
        // 단계마다 모든 배치를 돌고 UAV 배리어를 건다(meshlet_cull.hlsl 머리말). 배치끼리는 인자 구간이 겹치지 않는다.
        constexpr uint32 kSteps[] = { SW_MESHLET_STEP_RESET, SW_MESHLET_STEP_CULL, SW_MESHLET_STEP_OFFSETS, SW_MESHLET_STEP_COMPACT };
        for ( const uint32 step : kSteps )
        {
            for ( const GPUMeshletDrawJob& job : listJob )
            {
                const shadermath::MeshletCullRootConstants rootConstants{ job._batchIndex, job._meshletBase, job._meshletCount, job._capacity,
                                                                          scene.getMeshletArgsBase( meshletView ) + job._argsOffset, job._sectionFirstIndex, step };
                cmd.setComputeRootConstants( sizeof( rootConstants ) / sizeof( uint32 ), &rootConstants, 0 );
                const uint32 threadCount = step == SW_MESHLET_STEP_CULL ? job.getMaxDrawCount() : ( step == SW_MESHLET_STEP_OFFSETS ? 1u : job.getMaskWordCount() );
                cmd.dispatchThreads( threadCount, 1, 1 );
            }
            graphContext.uavBarrier( ViewGraphResource::getCullArgs(), 0 );
        }
        return true;
    }

    void FramePassRecorder::dispatchInstanceSort( const RenderGraphPassContext& graphContext, const CullJob& job, uint32 instanceCount, uint32 batchCount )
    {
        IRHIPassCommandList&   cmd            = *graphContext.getCommandList();
        const RenderView&      renderView     = *job._pRenderView;
        const FrameViewTarget* pView          = job._pView;
        const ComputePipeline  sortPipeline   = _psoManager.getComputePSO( RenderPassKind::InstanceSort );
        const bool             bSortPassReady = sortPipeline.isValid() && renderView._sortCb.isValid() && batchCount > 0;
        if ( bSortPassReady )
        {
            GPUSortParams sortParams{};
            // 셰이더는 인스턴스 번호로 정렬한다(정렬 기준은 CPU 한 곳이며 정렬 레이어와 시선 축을 쓴다). 추가 뷰는 CPU 가 그 뷰의 시점으로 다시 정한 순번(t2)으로 정렬한다.
            // 카메라 위치는 상수 버퍼 레이아웃을 지키려고 그대로 싣는다.
            const bool bViewRank            = pView != nullptr && pView->_bHasTransparentRank == SW_TRUE;
            sortParams._cameraPosition      = float4{ renderView._position, 0.0f };
            sortParams._instanceCount       = instanceCount;
            sortParams._batchCount          = batchCount;
            sortParams._bUseViewRank        = bViewRank ? 1u : 0u;
            sortParams._transparentTailBase = bViewRank ? pView->_transparentTailBase : 0u;
            const GPUCullLayout& layout     = _state._gpuScene.getCullLayout();
            sortParams._segment[0]          = layout.getArgsBase( job._cullViewIndex );
            sortParams._segment[1]          = layout.getVisibleBase( job._cullViewIndex );
            const RHIBufferSRVIndex rankSRV = bViewRank ? pView->_transparentRank._srv : _transparentRankPlaceholder._srv;
            // 정렬 상수 버퍼도 뷰마다 자기 것이다. 뷰마다 다른 값(눈 위치)을 싣으므로 나눠 쓰면 뒤 업로드가 앞 디스패치의 내용을 덮어쓴다.
            renderView._sortCb.update( cmd, &sortParams, sizeof( sortParams ) );

            // 배치마다 워크그룹 하나를 쓴다. 그 배치의 목록을 그룹 공유 메모리 안에서 정렬한다.
            if ( makeSortParameters( _state._gpuScene, renderView, rankSRV ).apply( cmd, sortPipeline ) )
                cmd.dispatchCompute( batchCount, 1, 1 );
            dispatchMultiPassSort( graphContext, renderView, rankSRV );
        }
    }

    void FramePassRecorder::dispatchVisibleCompact( const RenderGraphPassContext& graphContext, IRHIPassCommandList& cmd, const RHIConstantBuffer& cullConstants, uint32 batchCount,
                                                    uint32 viewCount ) const
    {
        // 컬링이 쓴 성긴 칸 · 블록 개수를 읽는다 — 컬링 뒤의 UAV 배리어는 부르는 쪽이 냈다. 블록 시작이 instanceCount 를 쓰고 흩뿌리기가 그리는 칸을 쓴다(gpu_cull.hlsl 머리말).
        // 컬링 묶음과 2 단계 가림의 뒤 단계가 같은 이름(CullArgs · CullVisibleInstances)의 UAV 를 선언했다. 그룹의 y 가 뷰 표의 행이다.
        const GPUScene&                              scene      = _state._gpuScene;
        const ComputeShaderParameters<GPUCullShader> parameters = makeCullParameters( scene, cullConstants );
        if ( parameters.apply( cmd, _psoManager.getComputePSO( RenderPassKind::VisibleInstanceBlockOffsets ) ) )
            cmd.dispatchCompute( batchCount, viewCount, 1 );
        barrierCullBuffers( graphContext );
        if ( parameters.apply( cmd, _psoManager.getComputePSO( RenderPassKind::VisibleInstanceCompact ) ) )
            cmd.dispatchCompute( GPUCullLayout::computeBlockWords( scene.getVisibleSlotCount(), batchCount ), viewCount, 1 );
        graphContext.uavBarrier( ViewGraphResource::getCullVisibleInstances(), 0 );
    }

    void FramePassRecorder::dispatchArgsCompact( IRHIPassCommandList& cmd, const RHIConstantBuffer& cullConstants, uint32 batchCount, uint32 viewCount ) const
    {
        if ( _state._gpuScene.hasCompactSegments() == false )
            return;
        // 컬링이 쓴 개수를 읽는다 — 컬링 뒤의 UAV 배리어는 부르는 쪽이 냈다. 쓰는 구간은 읽는 구간과 겹치지 않는다(gpu_cull.hlsl SW_CULL_COMPACT_ARGS). 그룹의 y 가 뷰 표의 행이다.
        if ( makeCullParameters( _state._gpuScene, cullConstants ).apply( cmd, _psoManager.getComputePSO( RenderPassKind::IndirectArgsCompact ) ) )
            cmd.dispatchThreads( batchCount, viewCount, 1 );
    }

    void FramePassRecorder::dispatchMultiPassSort( const RenderGraphPassContext& graphContext, const RenderView& renderView, RHIBufferSRVIndex rankSRV )
    {
        IRHIPassCommandList&                        cmd       = *graphContext.getCommandList();
        const vector<GPUScene::MultiPassSortBatch>& listBatch = _state._gpuScene.getMultiPassSortBatches();
        const ComputePipeline                       pipeline  = _psoManager.getComputePSO( RenderPassKind::InstanceSortMultiPass );
        const bool                                  bNoSort   = listBatch.empty() || pipeline.isValid() == false;
        if ( bNoSort || makeSortParameters( _state._gpuScene, renderView, rankSRV ).apply( cmd, pipeline ) == false )
            return;
        vector<GPUSortStep>& listStage = _state._listScratchSortStage;
        for ( const GPUScene::MultiPassSortBatch& batch : listBatch )
        {
            GPUScene::collectSortStages( batch._instanceCount, listStage );
            for ( const GPUSortStep& stage : listStage )
            {
                // 앞 단계가 쓴 목록을 다음 단계가 읽는다(상태는 그대로 UAV).
                graphContext.uavBarrier( ViewGraphResource::getCullVisibleInstances(), 0 );
                const shadermath::InstanceSortRootConstants constants{ batch._batchIndex, static_cast<uint32>( stage._kind ), stage._span };
                cmd.setComputeRootConstants( sizeof( constants ) / sizeof( uint32 ), &constants, 0 );
                cmd.dispatchThreads( stage._threadCount, 1, 1 );
            }
        }
    }

    void FramePassRecorder::fillCullHeader( uint32 instanceCount, uint32 viewCount, GPUCullParams& outParams ) const
    {
        SW_ASSERT( viewCount <= FrameRendererUtil::kMaxCullViewsPerDispatch );
        outParams._instanceCount     = instanceCount;
        outParams._batchCount        = _state._gpuScene.getIndirectCommandCount();
        outParams._visibleSlotCount  = _state._gpuScene.getVisibleSlotCount();
        outParams._instanceSlotCount = _state._gpuScene.getInstanceSlotCount();
        outParams._viewCount[0]      = viewCount;
    }

    void FramePassRecorder::fillCullParams( uint32 cullViewIndex, const RenderView& renderView, const FrameViewTarget* pView, bool bResetLODState,
                                            GPUCullView& outParams ) const
    {
        // 패스 · 레이어 판정은 빈 칸 판정 바로 뒤, 절두체 앞이다(gpu_cull.hlsl). 비트가 없는 인스턴스는 이 행에서 세지 않는다.
        const GPUCullSlotVisibility& visibility = _state._gpuScene.getCullSlotVisibility( cullViewIndex );
        outParams._visibility[0]                = static_cast<uint32>( visibility.getPass() );
        outParams._visibility[1]                = visibility.getViewBits();
        // 절두체는 뷰가 이미 가지고 있다. setViewProjection 이 행렬과 함께 갱신한다.
        // 여기서 다시 뽑으면 행렬만 바뀌고 평면이 바뀌지 않는 상태가 생길 수 있다.
        Memory::copy( outParams._frustumPlanes, renderView._frustum._arrPlane, sizeof( outParams._frustumPlanes ) );
        const GPUCullLayout& layout = _state._gpuScene.getCullLayout();
        outParams._segment[0]       = layout.getArgsBase( cullViewIndex );
        outParams._segment[1]       = layout.getVisibleBase( cullViewIndex );
        outParams._segment[2]       = layout.getLODStateBase( cullViewIndex );
        // 인스턴스 LOD 선택은 그 뷰를 그리는 카메라로 한다. 추가 뷰는 자기 카메라, 그림자 슬롯과 주 시점은 주 카메라다(그림자는 가장 고운 단계가 아니라 카메라가 보는 단계로 그린다).
        // 절두체 밖의 가림 물체는 허용 오차가 무한이 아니라 거리에서 나온 값을 받는다. CPU 선택(`LODView::computeAllowedError`)은 그 경우 가장 낮은 단계였다.
        const RenderView&      lodView     = ( pView != nullptr ) ? pView->_cullInput : _state.getMainView()._cullInput;
        const MeshLODSettings& lodSettings = MeshLODSettings::getLoaded( engine::getSubsystem<EngineDefaultAssetsSubsystem>() );
        float32                scaleY      = 0.0f;
        float32                arrDepthRow[4];
        LODView::computeProjectionTerms( lodView._viewProj, arrDepthRow, scaleY );
        outParams._lodDepthRow   = float4{ arrDepthRow };
        outParams._lodView       = float4{ lodView._position, scaleY / lodSettings.computeErrorNDC() }; // 셰이더는 깊이 / w 로 허용 월드 오차를 낸다
        outParams._lodControl[0] = 1u;
        outParams._lodControl[3] = BitUtil::floatToBits( lodSettings._refineHysteresis );
        // 전환 상태 버퍼가 있는 뷰만 크로스페이드한다(없으면 진행량 0 — 단계를 바로 바꾸고 버퍼를 읽지 않는다).
        outParams._lodControl[1] = bResetLODState ? 1u : 0u;
        outParams._lodControl[2] = _state._gpuScene.hasLODState( cullViewIndex ) ? _lodFadeStep : 0u;
        // 화면 크기 문턱. 합친 그림자 칸은 점광 · 스폿 타일이 제 슬롯을 다 갖지 못하면 그 타일(모든 뷰가 함께 쓴다)도 그린다.
        const bool    bMainShadowSlot = cullViewIndex == _state.getMainView()._shadowCullSlot;
        const bool    bDrawsLocalTile = bMainShadowSlot && _state._localShadowCullCount < static_cast<uint32>( _state._frameShadow._listLocalTile.size() );
        const bool    bMainSunSlot    = isMainDirectionalShadowSlot( cullViewIndex, _state.getMainView()._shadowCullSlot, _state._cascadeCullSlotBase, _state._cascadeCullCount );
        const float32 threshold       = selectScreenRadiusThreshold( _state._settings, pView != nullptr, bMainSunSlot, bDrawsLocalTile );
        outParams._sizeCull           = float4{ computeSizeCullFactor( threshold, scaleY ), 0.0f, 0.0f, 0.0f };
        // 가림 판정은 장면을 그리는 뷰의 슬롯만 본다(주 시점 · 추가 뷰). 그림자 슬롯은 빛에서 본 것이라 카메라 깊이로 거르면 그림자가 빠진다.
        if ( pView != nullptr )
            HZBOcclusion::fillCullParams( *pView, _state._occlusionConfig, outParams );
        // 빠진 수 나누기는 읽는 쪽이 요청한 동안만 센다(원자 연산 — `PassVisibilityReadback::requestCullReasons`). 통계는 그 슬롯 구간의 끝 원소에 쌓인다.
        if ( _state._passVisibility.isCountingCullReasons() )
        {
            outParams._cullStats[0] = 1u;
            outParams._cullStats[1] = _state._gpuScene.getCullStatsArgumentIndex();
        }
    }

    bool FramePassRecorder::isTwoPhaseOcclusionEnabled() const
    {
        // 간접 멀티 드로우가 없는 백엔드(WebGPU)는 끈다. 배치마다 따로 내는 간접 드로우에 뒤 단계의 컬링 · 피라미드 재짓기를 더하면 웹의 한 스레드 기록이 이득보다 비싸다(웹 깃발).
        // 타일러도 끈다. 늦은 단계는 깊이를 읽으려고 주 패스를 쪼개 타일 메모리를 한 번 더 내보내고 다시 읽는다(언리얼 모바일도 HZB 2 단계 가림을 쓰지 않는다).
        if ( isOcclusionCullingEnabled() == false || _state._occlusionConfig._bTwoPhase == false )
            return false;
        const RHICapabilities& caps = _pDevice->getCapabilities();
        return caps._bMultiDrawIndirect != SW_FALSE && caps._bTileBasedRenderer == SW_FALSE;
    }

    bool FramePassRecorder::canRunLateOcclusion() const
    {
        // 장면 깊이를 옮길 수 있는지(`canCopySceneDepth`)는 부르는 쪽(`registerViewGraphResources`)이 같은 주 시점으로 이미 본다 — 여기서 풀을 다시 찾지 않는다.
        const FrameViewTarget& mainView = _state.getMainView();
        return _bLatePhasePending != 0 && _pDevice != nullptr && _psoManager.getEnginePSO( RenderPassKind::GPUCull ) != nullptr && isCullViewReady( mainView._cullSlot, mainView._cullInput ) &&
               _occludedOrders._uav != kInvalidDescriptorIndex && _lateCullCb.isValid();
    }

    void FramePassRecorder::registerViewGraphResources( RenderGraphImportedResourceTable& table, const FrameViewTarget& view, bool bBuildsSceneDepthHZB )
    {
        // 뒤 단계는 주 시점에서 앞 단계가 차례를 적은 프레임에만 돈다 — 그 판정이 곧 등록이고 "뒤 단계를 기록했는가" 다(패스 몸통은 판정을 다시 하지 않는다).
        const bool bMainView      = &view == &_state.getMainView();
        const bool bHZBReady      = view._hzb.isValid() && view._occlusionTiles.isValid() && canCopySceneDepth( view );
        const bool bLateOcclusion = bMainView && bHZBReady && canRunLateOcclusion();
        if ( bMainView )
            _bLatePhaseRan = bLateOcclusion ? 1u : 0u;
        // 이번 장면 깊이로 HZB 를 짓는 패스(뒤 단계 · 화면 공간 반사)가 쓰는 깊이 사본 · 피라미드 · 가림 타일 — 짓는 패스가 없는 뷰는 등록하지 않는다(그래프가 쓰지 않는 자원에 전이를 내지 않게).
        // 등록 접근은 프레임 그래프가 남긴 상태다 — 뷰 그래프가 들이고 끝에 되돌린다(`RenderGraph::importResources`).
        const bool bBuildsHZB = bLateOcclusion || bBuildsSceneDepthHZB;
        if ( bBuildsHZB && bHZBReady )
        {
            table.registerTexture( ViewGraphResource::getDepthHistory()._name, 0, view._depthHistory._texture, RenderGraphAccess::UnorderedAccessRead );
            table.registerBuffer( ViewGraphResource::getHZB()._name, 0, view._hzb, RenderGraphAccess::ShaderRead );
            table.registerBuffer( ViewGraphResource::getOcclusionTiles()._name, 0, view._occlusionTiles, RenderGraphAccess::ShaderRead );
        }
        if ( bLateOcclusion == false )
            return;
        // 주 시점 컬링 슬롯(0)의 산출물과 차례 표시 — 뒤 단계가 UAV 로 더하고 그리는 쪽 상태로 돌린다. 장면 깊이는 그 패스 안에서 셰이더 읽기로 갔다가 깊이 쓰기로 돌아온다.
        const uint32    cullViewIndex = view._cullSlot;
        const GPUScene& scene         = _state._gpuScene;
        table.registerBuffer( ViewGraphResource::getCullArgs()._name, 0, scene.getCullArgs(), RenderGraphAccess::IndirectArgs );
        table.registerBuffer( ViewGraphResource::getCullVisibleInstances()._name, 0, scene.getCullVisibleInstances(), RenderGraphAccess::ShaderRead );
        if ( scene.hasLODState( cullViewIndex ) )
            table.registerBuffer( ViewGraphResource::getCullLODState()._name, 0, scene.getCullLODState(), RenderGraphAccess::UnorderedAccess );
        // 칸 1 은 뒤 단계 간접 디스패치 인자다. 그래프는 이름마다 상태가 하나라 등록 접근을 목록과 같게 둔다(패스가 간접 인자로 옮겼다가 UAV 로 되돌린다).
        table.registerBuffer( ViewGraphResource::getOccludedOrders()._name, 0, _occludedOrders, RenderGraphAccess::UnorderedAccess );
        table.registerBuffer( ViewGraphResource::getOccludedOrders()._name, FrameResource::kLateDispatchArgsSlot, _lateCullDispatchArgs, RenderGraphAccess::UnorderedAccess );
        table.registerAttachment( AttachmentNames::getBuiltin()._sceneDepth, view.findSceneDepth()._texture );
    }

    bool FramePassRecorder::recordSceneDepthHZB( const RenderGraphPassContext& graphContext, FrameViewTarget& view ) const
    {
        // 깊이 사본 · 피라미드는 부르는 패스가 선언했고 짓는 뷰만 등록했다(`registerViewGraphResources`). 등록이 없으면 짓지 않는다(뒤 단계는 판정 없이 돈다, 발자국 0).
        const bool bRegistered = graphContext.isRegistered( ViewGraphResource::getDepthHistory() ) && graphContext.isRegistered( ViewGraphResource::getHZB() ) &&
                                 graphContext.isRegistered( ViewGraphResource::getOcclusionTiles() );
        const bool bNoRecorder = graphContext.getCommandList() == nullptr || _pDevice == nullptr;
        if ( bNoRecorder || bRegistered == false )
        {
            view._bHZBValid = SW_FALSE;
            return false;
        }
        // 깊이 히스토리 텍스처를 사본 자리로 다시 쓴다 — 지난 깊이는 프레임 처음 프레임 패스(입자 충돌 · 지난 HZB)가 다 읽었고, 다음 프레임 처음에 다시 채운다.
        // 장면 깊이는 셰이더 읽기, 사본은 렌더 타깃이다(레벨 콜백 · 부르는 패스가 옮겼다). 그린 뒤 사본을 짓기가 읽는 RW 텍스처로 옮긴다.
        drawSceneDepthCopy( *graphContext.getCommandList(), view );
        graphContext.transition( ViewGraphResource::getDepthHistory(), RenderGraphAccess::UnorderedAccessRead );
        // 이번 프레임 사각형만 읽는다(자동 렌더 배율 — 사각형 밖은 옛 깊이다).
        const TransientAttachmentPool::Attachment& depth  = view.findSceneDepth();
        const bool                                 bBuilt = _occlusion.record( graphContext, 0, _psoManager.getComputePSO( RenderPassKind::HZBBuild ), view.scaleToRect( depth, true ),
                                                                               view.scaleToRect( depth, false ), view._cullInput._viewProj, false, view );
        // 컬링(t2) · 화면 공간 반사(t11)가 같은 패스 안에서 읽는다. 쓰기가 끝났음을 알린다(빠지면 DX12 · Vulkan 에서 지난 피라미드를 읽는다).
        graphContext.transition( ViewGraphResource::getHZB(), RenderGraphAccess::ShaderRead );
        graphContext.transition( ViewGraphResource::getOcclusionTiles(), RenderGraphAccess::ShaderRead );
        return bBuilt;
    }

    void FramePassRecorder::recordLateOcclusion( const RenderGraphPassContext& graphContext, FrameViewTarget& view ) const
    {
        // 뒤 단계를 돌리는 프레임 · 뷰에만 차례 표시를 등록했다(`registerViewGraphResources` — 주 시점, 앞 단계가 적은 프레임). 판정을 여기서 다시 하지 않는다.
        if ( graphContext.isRegistered( ViewGraphResource::getOccludedOrders() ) == false || graphContext.getCommandList() == nullptr )
            return;
        IRHIPassCommandList&        cmd = *graphContext.getCommandList();
        const RenderGraphDepthWrite sceneDepth{ AttachmentNames::getBuiltin()._sceneDepth };

        // 1) 이번 프레임 깊이(앞 단계가 그린 것)로 HZB 를 다시 짓는다. 못 지으면 판정 없이(발자국 0) 돌아 적힌 차례를 모두 그린다 — 빠뜨리는 것보다 더 그리는 쪽이다.
        //    장면 깊이는 이 패스가 깊이 쓰기로 선언했다 — 복사 동안만 셰이더 읽기로 옮기고 끝나면 되돌려 그래프가 아는 상태(깊이 쓰기)와 맞춘다. 뒤 단계가 돌지 않는 프레임에는 전이가 없다.
        graphContext.transition( sceneDepth, RenderGraphAccess::ShaderRead );
        std::ignore = recordSceneDepthHZB( graphContext, view );
        graphContext.transition( sceneDepth, RenderGraphAccess::DepthWrite );

        // 2) 적힌 차례만 다시 판정한다. 개수는 되돌리지 않는다 — 앞 단계 개수 위에 InterlockedAdd 로 더해 같은 간접 인자가 둘을 함께 그린다. 정렬은 다시 돌지 않는다(투명은 더하지 않는다).
        //    컬링 인자 · 가시 목록 · LOD 상태 · 차례 표시는 레벨 콜백이 UAV 로 옮겼다(이 패스의 선언).
        const uint32      cullViewIndex = view._cullSlot;
        const RenderView& renderView    = view._cullInput;
        const GPUScene&   scene         = _state._gpuScene;
        const bool        bLOD          = graphContext.isRegistered( ViewGraphResource::getCullLODState() );
        GPUCullParams     params{};
        fillCullHeader( _lateInstanceCount, 1u, params );
        GPUCullView& row = params._views[0];
        fillCullParams( cullViewIndex, renderView, &view, _bLateLODReset != 0, row );
        row._cullPhase[0]              = FrameRendererUtil::kCullPhaseLate;
        const RHIBufferSRVIndex hzbSRV = row._hzbControl[3] != 0u ? view._hzb._srv : _occlusion.getPlaceholderSRV();
        _lateCullCb.update( cmd, &params, sizeof( params ) );
        // 매개변수는 앞 단계와 같은 표다(dispatchCullGroup). 뷰 표는 주 시점 한 행이다.
        ComputeShaderParameters<GPUCullShader> parameters = makeCullParameters( scene, _lateCullCb );
        parameters.set( GPUCullShader::Instances, scene.getInstanceBuffer()._srv );
        parameters.set( GPUCullShader::HZB, hzbSRV );
        parameters.set( GPUCullShader::InstanceOrder, scene.getInstanceOrderBuffer()._srv );
        parameters.set( GPUCullShader::LODState, bLOD ? scene.getCullLODState()._uav : _lodStatePlaceholder._uav );
        parameters.set( GPUCullShader::OccludedOrders, _occludedOrders._uav );
        parameters.set( GPUCullShader::GPUMessages, _state._gpuMessages.getComputeUAV() );
        // 앞 단계가 모은 목록 길이만큼만 돈다(언리얼 FInstanceCullingContext 의 뒤 단계 간접 디스패치 자리). 목록은 컬링이 UAV 로 묶으므로 같은 버퍼를 간접 인자로 읽지 못한다
        // (`_lateCullDispatchArgs` 설명). 되돌리기 커널이 뒤 단계 행이면 목록 머리의 그룹 수를 인자 버퍼로 옮긴다 — 패스 기록 면에는 버퍼 복사가 없다. 끝에 인자를 등록 접근(UAV)으로 되돌린다.
        const RenderGraphBufferUAV orders = ViewGraphResource::getOccludedOrders();
        // 가시 목록: 뒤 단계 행은 칸을 비우지 않는다 — 셰이더가 묶음 칸을 선언해 건다.
        ComputeShaderParameters<GPUCullShader> argsParameters = makeCullParameters( scene, _lateCullCb );
        argsParameters.set( GPUCullShader::IndirectArgs, _lateCullDispatchArgs._uav );
        argsParameters.set( GPUCullShader::OccludedOrders, _occludedOrders._uav );
        if ( argsParameters.apply( cmd, _psoManager.getComputePSO( RenderPassKind::IndirectArgsReset ) ) )
            cmd.dispatchThreads( 1, 1, 1 );
        graphContext.transition( orders, RenderGraphAccess::IndirectArgs, FrameResource::kLateDispatchArgsSlot ); // UAV 쓰기 → 간접 인자 읽기 전이가 기다림을 함께 낸다
        if ( parameters.apply( cmd, _psoManager.getComputePSO( RenderPassKind::GPUCull ) ) )
            cmd.dispatchIndirect( _lateCullDispatchArgs._buffer, 0 );
        graphContext.transition( orders, RenderGraphAccess::UnorderedAccess, FrameResource::kLateDispatchArgsSlot );
        // 합집합을 차례대로 다시 모은다 — 앞 단계가 모은 목록 · 인자는 깊이 프리패스가 이미 그렸다.
        barrierCullBuffers( graphContext );
        dispatchVisibleCompact( graphContext, cmd, _lateCullCb, params._batchCount, 1u );
        dispatchArgsCompact( cmd, _lateCullCb, params._batchCount, 1u );
        // 더해진 인스턴스까지 meshlet 인자를 다시 쓴다(뒤 패스가 그린다). 실패하면 앞 단계가 쓴 인자가 남는다.
        if ( hasMeshletDrawArgs() )
        {
            barrierCullBuffers( graphContext );
            std::ignore = dispatchMeshletCull( graphContext, 0u, cullViewIndex, renderView, &view, _meshletLateCullCb, true );
        }

        // 3) 그리는 쪽이 읽는 상태(등록 접근)로 — 뒤 패스(G버퍼 · 포워드 불투명)가 더한 개수로 그린다. LOD 상태 · 차례 표시는 등록 접근이 UAV 라 그대로 둔다.
        graphContext.transition( ViewGraphResource::getCullArgs(), RenderGraphAccess::IndirectArgs );
        graphContext.transition( ViewGraphResource::getCullVisibleInstances(), RenderGraphAccess::ShaderRead );
    }

    bool FramePassRecorder::shouldUpdateRealtimeProbes() const
    {
        return _state._probeUpdater.isActive() && _state._lightBuffer.findProbeBuffer() != nullptr && _state._lightBuffer.getProbeUAV() != kInvalidDescriptorIndex &&
               _state._probeUpdater.getHistoryBuffer().isValid();
    }

    void FramePassRecorder::dispatchRealtimeProbes( const RenderGraphPassContext& graphContext )
    {
        IRHIPassCommandList& cmd = *graphContext.getCommandList();
        // 두 쓰기 버퍼는 도는 프레임에만 등록했다(`beginFrame` 의 `shouldUpdateRealtimeProbes` — 등록 조건이 곧 실행 조건). 등록이 없으면(2D 씬 · 프로브 없는 씬) 기록하지 않는다.
        const bool bRegistered = graphContext.isRegistered( RenderGraphBufferUAV{ FrameResource::probeIrradiance() } ) &&
                                 graphContext.isRegistered( RenderGraphBufferUAV{ FrameResource::probeHistory() } );
        if ( bRegistered == false )
            return;
        SW_PROFILE_SCOPE( "RT.Probe.Update" );
        _state._probeUpdater.dispatch( cmd, _psoManager.getComputePSO( RenderPassKind::ProbeUpdate ), _state._lightBuffer, _transparentRankPlaceholder._srv );
    }
} // namespace sw
