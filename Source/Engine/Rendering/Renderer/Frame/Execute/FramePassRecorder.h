/**
 * @file FramePassRecorder.h
 * @brief 프레임 패스(파이프라인 XML 의 `_listFramePass`)의 실행입니다 — 깊이 히스토리 · HZB · GPU 입자 · 인스턴스 애니메이션 · 메시 모프 · 메시 스킨 ·
 *        GPU 컬링(+ 인스턴스 정렬) · 라이트 그리드 · 볼륨 안개 · 실시간 프로브 · 화면 마커 투영.
 * @details 무엇이 어떤 순서로 도는지는 코드가 아니라 파이프라인 XML 이 정한다. 프레임 그래프(`FrameRenderState::_frameGraph`)가 패스의 읽기 · 쓰기 선언
 *          (`_listResource` 의 이름)으로 순서를 정하고, 패스마다 `executePass` 가 그 종류의 일을 기록한다. 뷰 그래프(`_listPass`)와 달리 프레임에 한 번
 *          돌고 모든 뷰의 몫(컬링 슬롯 · 라이트 그리드 · 깊이 히스토리)을 한꺼번에 기록한다 — 뷰 그래프보다 먼저 큐에 낸다(인다이렉트 인자 준비가 앞선다).
 *          언리얼 RDG 는 한 그래프에 뷰 패스와 컴퓨트 패스를 함께 넣지만, 이 엔진의 뷰 그래프는 뷰마다 다시 돌아 프레임 범위 일을 따로 둔다.
 *          패스 실행기(`FrameRecorder`)가 소유한다. 렌더러는 업로드 전에 `usesGPUGeneratedCommands` · `prepareMeshMorphPool` · `makeVFXSimulationInput` 을 묻는다.
 *          뷰 그래프 쪽에서 부르는 일이 둘 있다 — 깊이 프리패스 뒤의 2 단계 가림 뒤 단계(`recordLateOcclusion`)와 화면 공간 반사 앞의 HZB 짓기(`recordSceneDepthHZB`).
 *          둘 다 이번 프레임 장면 깊이를 읽어 그 패스 안에서만 할 수 있고, 컬링 슬롯 · HZB 를 이 객체가 가져서 여기 둔다(언리얼 `FDeferredShadingSceneRenderer` 가
 *          프리패스 뒤 HZB · 가림을 렌더러 안에서 부르는 자리와 같다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/RHI/RHIConstantBuffer.h"
#include "Engine/Rendering/Graphics/RHI/RHIStructuredBuffer.h"
#include "Engine/Rendering/Renderer/Frame/Execute/HZBOcclusion.h"
#include "Engine/Rendering/Renderer/Frame/FrameMeshDeformState.h"
#include "Engine/Rendering/Renderer/Frame/FrameRendererUtil.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderGraphPassDesc.h"
#include "Engine/Rendering/Renderer/VFX/VFXGPUSimulation.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class RenderGraphImportedResourceTable;
    struct RenderGraphPassContext;
    class FramePSOManager;
    class IRHICommandList;
    class IRHIPassCommandList;
    class IRHIDevice;
    class RHIUploadPhase;
    struct FrameRenderState;
    struct RenderFrameSettings;
    struct FrameViewTarget;
    struct RenderView;
    struct RHITextureSlot;
    enum class RenderCullViewKind : uint8;

    /**
     * @class FramePassRecorder
     * @brief 프레임 패스 종류(`RenderPassKindInfo::isFramePass`)마다의 실행입니다. 파일 머리말 참고. 렌더 스레드에서만 쓴다.
     */
    REFLECT( DevOnly )
    class FramePassRecorder
    {
    public:
        REFLECT_BODY( DevOnly );
        /** @brief 프레임 패스 종류 하나의 실행 함수입니다(종류 → 실행 함수 표의 칸). */
        using PassExecutor = void ( FramePassRecorder::* )( const RenderGraphPassContext& );

        FramePassRecorder( IRHIDevice* const& pDevice, FrameRenderState& state, FramePSOManager& psoManager );
        FramePassRecorder( const FramePassRecorder& )            = delete;
        FramePassRecorder& operator=( const FramePassRecorder& ) = delete;

        /** @brief 상주 자원(GPU assert 링 · 정렬 · 컬링 자리표 · 뒤 단계 컬링 상수)과 가림 판정 설정(엔진 설정 `_render._occlusionCulling`)을 준비합니다. assert 링을 만들지 못하거나 설정이 틀리면 멈춥니다. */
        void ensureResources();
        /** @brief 상주 자원과 가림 되읽기 · 우편함을 놓습니다. */
        void releaseResources();
        /**
         * @brief 프레임 그래프를 돌리기 전에 부릅니다 — 앞 프레임들의 셰이더 메시지 기록이 도착했으면 로그로 내고, 이번 프레임의 컬링 · HZB · 가림 타일 표시를 비우고,
         *        그래프가 전이를 낼 자원(지금은 HZB · 가림 타일 — 짓는 뷰만)을 @p table 에 등록합니다(뷰 칸 = 뷰 번호 `FrameRenderState::_listView`).
         * @details 표시를 여기서 비우는 까닭: 파이프라인이 그 패스를 선언하지 않으면 패스가 돌지 않아 지난 파이프라인의 값이 남는다.
         *          짓지 않는 뷰는 등록하지 않는다 — 등록하면 그래프가 쓰지 않는 버퍼에 전이를 낸다(가림 판정은 기본 끔).
         * @param cmd 프레임 그래프를 기록할 리스트입니다 — 셰이더 메시지 링의 UAV 전이를 그래프 앞에 넣는다.
         */
        void beginFrame( IRHICommandList& cmd, RenderGraphImportedResourceTable& table );
        /** @brief 이번 프레임의 셰이더 메시지 선택(`gpu.inspect` · `gpu.thread`)과 로그 예산을 링의 머리 칸에 올립니다. 렌더러의 준비 단계가 `beginFrame` 앞에 부릅니다. */
        void prepareGPUMessageControl( const RHIUploadPhase& phase );
        /**
         * @brief 프레임 패스 하나를 그래프 문맥 @p graphContext 의 리스트에 기록합니다(리스트는 부르는 쪽이 열고 닫는다. 없으면 기록하지 않는다). @p type 은 `RenderPassKindInfo::isFramePass` 이어야 합니다(로드 검증이 막는다).
         * @details 같은 종류를 두 번 선언할 수 없다(검증) — 컬링 · 그리드는 프레임에 한 번 모든 뷰를 돈다. 등록한 자원은 문맥의 접근 핸들로 받는다(`RenderGraphPassContext::getBuffer`).
         */
        void executePass( RenderPassKind type, const RenderGraphPassContext& graphContext );
        /** @brief 프레임 그래프가 끝난 뒤 부릅니다. 되읽기 복사(메시지가 켜진 디스패치의 링 · 주 시점 가림 타일 · 뒤 단계가 없는 프레임의 컬링 결과)를 @p cmd 에 요청합니다. */
        void endFrame( IRHICommandList& cmd );
        /** @brief 이번 프레임의 컬링 결과가 뷰 그래프에서 완성되는지입니다(2 단계 가림의 뒤 단계). true 면 모든 뷰 뒤에 `requestCullResultReadback` 을 부릅니다. */
        bool needsCullReadbackAfterViews() const { return _bLatePhasePending != 0; }
        /** @brief 주 시점 컬링 결과(배치마다 그린 수 · 빠진 수 · GPU 메시 입자)의 되읽기 복사를 @p cmd 에 요청합니다. 간접 인자는 등록 접근(간접 인자)이어야 합니다. */
        void requestCullResultReadback( IRHICommandList& cmd );
        /** @brief 이번 프레임에 그린 뷰마다 그 뷰-투영과 눈 위치를 적어 둡니다(다음 프레임의 깊이 히스토리가 짝이 된다). 모든 뷰를 그린 뒤 부릅니다. */
        void rememberDepthHistoryViews();
        /**
         * @brief 뷰 그래프가 이 뷰 @p view 에서 쓰는 엔진 자원(깊이 사본 · HZB · 가림 타일: 이번 장면 깊이로 짓는 패스가 있을 때, 주 시점 컬링 버퍼 · 차례 표시 · 장면 깊이: 2 단계 가림의
         *        뒤 단계가 도는 프레임)을 뷰 자원 표 @p table 의 칸 0 으로 등록합니다(`ViewGraphResource`). 뷰 그래프를 돌리기 전에 뷰마다 부른다.
         * @details 등록 조건이 곧 실행 조건이다 — 뒤 단계 패스(`LateOcclusion`)는 차례 표시가 등록됐는지만 보고 돈다. 이 판정이 이번 프레임 "뒤 단계를 기록했는가"(`hasLatePhaseRun`)이기도 하다.
         * @param bBuildsSceneDepthHZB 이 뷰에서 이번 장면 깊이로 HZB 를 짓는 패스(화면 공간 반사)가 켜져 있는지입니다.
         */
        void registerViewGraphResources( RenderGraphImportedResourceTable& table, const FrameViewTarget& view, bool bBuildsSceneDepthHZB );
        /**
         * @brief 2 단계 가림의 뒤 단계 패스(`RenderPassKind::LateOcclusion` — 깊이 프리패스 뒤)입니다. 그 깊이로 HZB 를 다시 짓고, 앞 단계에서 가려졌던 차례만 다시 컬링해
         *        이제 보이는 것을 주 시점 간접 인자에 더합니다(gpu_cull.hlsl 머리말). 뒤 패스(G버퍼 · 포워드 불투명)가 더한 것까지 그린다.
         * @details 자원은 모두 이 패스가 선언한 것이다(장면 깊이 · 깊이 사본 · HZB · 가림 타일 · 컬링 인자 · 가시 목록 · LOD 상태 · 차례 표시) — 앞 전이는 그래프 레벨 콜백이 내고,
         *          패스 안 왕복(장면 깊이 셰이더 읽기 ↔ 깊이 쓰기, 깊이 사본 UAV, 그리는 쪽 상태로 돌리기)은 `RenderGraphPassContext::transition` 이다. 실행기 멤버를 쓰지 않는다.
         *          뒤 단계가 도는 프레임에만 차례 표시를 등록했다(`registerViewGraphResources`) — 등록이 없으면 돌지 않는다(주 시점 밖 · 앞 단계가 적지 않은 프레임).
         *          깊이 프리패스가 없는 파이프라인은 뒤 단계가 없다 — 앞 단계에서 빠진 것은 한 단계 가림처럼 한 프레임 늦게 나온다.
         *          한계: 뒤 단계에서 더한 인스턴스는 깊이 프리패스에 없어 그 프레임의 DBuffer 데칼이 그 자리를 모른다(G버퍼가 깊이를 다시 쓴다) — 드러나는 첫 프레임 한 번이다.
         */
        void recordLateOcclusion( const RenderGraphPassContext& graphContext, FrameViewTarget& view ) const;
        /**
         * @brief 뷰 @p view 의 이번 프레임 장면 깊이로 HZB 를 짓습니다(화면 공간 반사의 hi-z trace 앞 · 2 단계 가림의 뒤 단계). 지었으면 true 입니다.
         * @details 깊이 히스토리 텍스처에 장면 깊이를 옮긴 뒤 짓는다 — 그 텍스처는 프레임 처음 프레임 패스(입자 · HZB)가 다 읽었고 다음 프레임 처음에 다시 채운다.
         *          깊이 사본 · HZB · 가림 타일은 부르는 패스가 선언했고 장면 깊이는 셰이더 읽기다(`ViewGraphResource`) — 등록이 없으면 짓지 않는다.
         *          깊이 사본은 패스 안에서 렌더 타깃 → RW 텍스처로, 피라미드는 끝에 셰이더 읽기로 옮긴다(`RenderGraphPassContext::transition`).
         */
        [[nodiscard]] bool recordSceneDepthHZB( const RenderGraphPassContext& graphContext, FrameViewTarget& view ) const;
        /** @brief 2 단계 가림을 이번 프레임에 쓸 수 있는지입니다: 가림 판정 켬 · 설정 `_bTwoPhase` · 간접 멀티 드로우 능력(WebGPU 는 없다, 웹 깃발). */
        bool isTwoPhaseOcclusionEnabled() const;
        /** @brief 이번 프레임에 2 단계 가림의 뒤 단계 컬링을 기록했는지입니다(감시 값 `Render.OcclusionLatePhase`). */
        bool hasLatePhaseRun() const { return _bLatePhaseRan != 0; }
        /** @brief 이번 프레임에 컬링 컴퓨트가 실제로 돌았는지입니다 — 드로우가 가시 목록을 바인딩할지 정한다(돌지 않았는데 묶으면 갱신되지 않은 목록을 읽는다). */
        bool isGPUCullingActive() const { return _bGPUCullingActive != 0; }
        /** @brief 이번 프레임 meshlet 간접 인자를 쓴 뷰(주 시점 · 태양 캐스케이드)가 있는지입니다. */
        bool hasMeshletDrawArgs() const { return _meshletArgsReadyMask != 0; }
        /** @brief 컬링 슬롯 @p cullSlot 의 meshlet 간접 인자 구간 시작 원소입니다. 이번 프레임에 컴퓨트가 쓰지 않았으면 비었습니다 — 그 배치들은 배치 단위 인자로 그린다. */
        [[nodiscard]] optional<uint32> findMeshletArgsBase( uint32 cullSlot ) const;
        /**
         * @brief 프레임 그래프 바로 뒤의 그리기가 선언 없이 읽는 자원입니다(`RenderGraph::setReadsAfterGraph`). `beginFrame` 뒤에 부릅니다.
         * @details 인스턴스 · 변형 정점(메시 드로우)은 늘, 라이트 버퍼(그림자 · 비 가림 맵)는 입자 라이트가 쓰는 프레임에만 든다 — 읽기만 하는 프레임의 라이트 그리드는 겹쳐 돈다.
         */
        [[nodiscard]] const vector<hashed_string>& getReadsAfterFrameGraph() const;
        /** @brief 주 시점 가림 타일을 몇 프레임 늦게 되읽은 가장 최근 사본입니다. 어느 스레드에서 불러도 됩니다. */
        shared_ptr<const OcclusionTileSnapshot> getOcclusionSnapshot() const { return _occlusion.getSnapshot(); }

        /** @brief 이번 프레임에 컴퓨트로 드로우 커맨드를 만들 예정인지 반환합니다. 업로드 전에 GPUScene 에 알리는 데 씁니다(컬링 PSO 는 파이프라인이 GPUCull 패스를 선언할 때만 있다). */
        bool usesGPUGeneratedCommands() const;
        /**
         * @brief GPU 가 간접 인자의 개수를 맡아도 되는지 정합니다(`usesGPUGeneratedCommands` 의 판정).
         * @details 설정 · 컬링 PSO 에 더해 주 시점의 시점 · 그림자 컬링 상수 버퍼가 있어야 한다. 하나라도 없으면 그 프레임 컬링이 주 시점을 돌지 못해
         *          인자에 지난 프레임의 GPU 개수가 남는다. 그런 프레임은 업로드 앞에서 CPU 개수 길로 보낸다.
         */
        [[nodiscard]] static bool canGenerateCommandsOnGPU( bool bGPUCullingSetting, bool bCullPSOsReady, const FrameViewTarget& mainView );
        /**
         * @brief 컬링 슬롯 하나에 거는 화면 크기 문턱(경계 구 NDC 반지름)입니다. 0 이면 빼지 않습니다.
         * @details 시점 슬롯은 `_viewRadiusThreshold` 입니다. 그림자는 그 슬롯의 LOD 카메라(주 카메라)로 재는 주 시점 방향광 슬롯(합친 칸 · 캐스케이드)만 `_shadowRadiusThreshold` 이고,
         *          점광 · 스폿 타일 · 비 가림 · 추가 뷰의 그림자 슬롯은 0 입니다(타일은 모든 뷰가 함께 쓰고 캐시되며, 추가 뷰 그림자의 LOD 카메라는 그 뷰가 아니다).
         * @param bDrawsLocalTile 이 슬롯이 점광 · 스폿 타일도 그리면 true 입니다(제 슬롯을 못 받은 타일) — 타일과 같은 0 입니다.
         */
        [[nodiscard]] static float32 selectScreenRadiusThreshold( const RenderFrameSettings& settings, bool bCameraSlot, bool bMainDirectionalShadowSlot, bool bDrawsLocalTile );
        /** @brief @p cullViewIndex 가 주 시점 방향광 그림자 슬롯(합친 칸 @p mainShadowSlot 또는 캐스케이드 구간)이면 true 입니다. */
        [[nodiscard]] static bool isMainDirectionalShadowSlot( uint32 cullViewIndex, uint32 mainShadowSlot, uint32 cascadeSlotBase, uint32 cascadeCount );
        /** @brief 문턱 @p threshold 를 셰이더의 `_sizeCull.x`(반지름 < 값 × 거리면 뺀다)로 바꿉니다. @p projectionScaleY 가 0 이하이면 0(끔)입니다. */
        [[nodiscard]] static float32 computeSizeCullFactor( float32 threshold, float32 projectionScaleY );
        /** @brief @p mode(`-gv_meshMorphDebugMode` 의 사본)가 모드 열거자인지 봅니다. 에디터 · 콘솔이 숫자로 넣은 범위 밖 값이면 오류를 남기고 false 입니다(`initialize` 가 멈춘다). */
        [[nodiscard]] static bool isMeshMorphDiagValid( MeshMorphDiagMode mode );
        /**
         * @brief 모프 풀을 이번 프레임의 배치 메시에 맞추고 배치에 풀 오프셋을 기록합니다. 업로드 전에 부릅니다.
         * @details 오프셋은 배치 테이블(g_SwBatches)에 실려 upload() 가 올리므로 테이블은 업로드 시점에 완성되어 있어야 한다. 디스패치는 프레임 그래프의 MeshMorph · MeshSkin 패스다.
         *          파이프라인이 두 패스 중 하나도 선언하지 않으면 백엔드가 못 하는 때와 같이 풀을 만들지 않는다(결과 버퍼를 채울 쪽이 없다).
         */
        void prepareMeshMorphPool( const RHIUploadPhase& phase );
        /**
         * @brief 이번 프레임 스킨 인스턴스(칸 · 메시)를 팔레트에서 모읍니다 — 인스턴스가 그리는 칸만(숨은 유닛은 스키닝하지 않는다). 순서는 팔레트 순서 그대로다.
         * @details 스킨 결과는 메시가 아니라 칸마다라 배치의 메시로는 모을 수 없다(같은 메시를 캐릭터 여럿이 그린다). 팔레트가 메시 소유권을 싣는다.
         */
        void collectSkinInstances();
        /** @brief 진단 SkipDispatch 의 결과 버퍼 채우기입니다 — 모프 메시의 레스트를 결과 배치로 올립니다(준비 단계). */
        void uploadRestAsMorphResult( const RHIUploadPhase& phase );
        /** @brief GPU 입자 시뮬레이션의 이번 프레임 입력(PSO · 주 시점 깊이 히스토리 · 인스턴스 버퍼)입니다. GPUScene 을 올린 뒤 부릅니다. */
        VFXSimulationFrameInput makeVFXSimulationInput() const;

    private:
        /** @brief 종류 @p type 의 실행 함수입니다(배열 칸 하나). 프레임 패스 종류가 아니면 nullptr 입니다. */
        FUNCTION( DevOnly )
        static PassExecutor findPassExecutor( RenderPassKind type );
        /** @brief GPU 입자 시뮬레이션을 기록합니다(`VFXGPUSimulation::recordSimulation`). */
        void recordVFXSimulation( const RenderGraphPassContext& graphContext );
        /** @brief GPU 입자 정렬을 기록합니다(`VFXGPUSimulation::recordSort`). */
        void recordVFXParticleSort( const RenderGraphPassContext& graphContext );
        /** @brief 메시 입자의 인스턴스 쓰기를 기록합니다(`VFXGPUSimulation::recordMeshInstances`). */
        void recordVFXMeshInstances( const RenderGraphPassContext& graphContext );
        /** @brief 프레임 패스 `GPUCull` 입니다. 이번 프레임 차례 수로 `dispatchCullAndSort` 를 부른다. */
        void dispatchGPUCull( const RenderGraphPassContext& graphContext );
        /** @brief 장면 복셀 칠하기를 기록합니다. 칠하는 프레임에만 버퍼를 등록했다(`beginFrame`). */
        void dispatchSceneVoxelize( const RenderGraphPassContext& graphContext );
        /** @brief 화면 마커 투영을 기록합니다. 마커가 있는 프레임에만 버퍼를 등록했다(`beginFrame`). */
        void dispatchCanvasMarkers( const RenderGraphPassContext& graphContext );
        /**
         * @brief 인스턴스 애니메이션 컴퓨트를 기록합니다(instance_animation.hlsl).
         * @details 컬링보다 먼저여야 한다 — XML 에서 둘 다 `InstanceBuffer` 를 쓰고(애니메이션) 읽어(컬링) 그래프가 순서를 정한다. 회전을 요청한 인스턴스가 없으면 통째로 건너뛴다.
         */
        void dispatchInstanceAnimation( const RenderGraphPassContext& graphContext );
        /** @brief 이번 프레임 인스턴스 애니메이션이 도는지입니다(회전 인스턴스 · PSO · 상수 버퍼 · UAV). `InstanceBuffer` 등록과 디스패치가 같은 판정을 본다. */
        bool shouldAnimateInstances() const;
        /** @brief 모프를 요청한 메시들의 정점을 GPU 가 변형합니다(레스트에서 결과로). 컬링 앞이다(XML: `DeformVertices` 를 쓰고 컬링이 읽는다). 전이는 그래프가 낸다. */
        void dispatchMeshMorph( const RenderGraphPassContext& graphContext );
        /** @brief 스킨드 메시들의 정점을 GPU 가 본 팔레트로 블렌딩합니다(바인드 포즈에서 모프 풀의 스킨 구간으로). 디스패치 하나가 모든 스킨드 메시를 처리한다. */
        void dispatchMeshSkin( const RenderGraphPassContext& graphContext );
        /** @brief 메시 변형(모프 · 스킨) 컴퓨트를 쓸 수 있는지입니다 — 백엔드 능력이 있거나 진단 모드가 켜졌다. 장치가 있을 때만 부른다. */
        bool canRunGPUDeform( MeshMorphDiagMode morphDiag ) const;
        /** @brief 파이프라인이 메시 변형 패스(MeshMorph · MeshSkin)를 하나라도 선언했는지 — 그 PSO 는 선언했을 때만 있다(`FramePSOManager::createPassPSOs`). */
        bool isDeformPassDeclared() const;
        /** @brief 이번 프레임에 돌릴 컬링 슬롯 하나입니다(`dispatchCullAndSort` 가 모으고 한꺼번에 전이 · 디스패치한다). */
        struct CullJob
        {
            uint32                 _cullViewIndex{ 0 };
            const RenderView*      _pRenderView{ nullptr };
            const FrameViewTarget* _pView{ nullptr };
            RenderCullViewKind     _kind{}; ///< 무엇을 위한 시점인지와 그 번호(시점마다의 컬링 수에 적는다)
            uint32                 _kindIndex{ 0 };
        };
        /**
         * @brief 슬롯마다 컬링을 돌리고, 압축된 투명 목록을 CPU 정렬 순서로 되돌립니다(gpu_cull/instance_sort.hlsl).
         * @details 컬링 결과는 절두체에 종속되므로 슬롯(주 시점, 그림자, 캐스케이드 …)마다 자기 구간에 인자와 목록을 만든다. 가림을 보지 않는 슬롯은 디스패치 한 벌로 묶는다(`dispatchCullGroup`).
         *          일감은 `collectCullJobs` 가 모았고 전이는 그래프가 낸다.
         */
        void dispatchCullAndSort( const RenderGraphPassContext& graphContext, uint32 instanceCount );
        /**
         * @brief 이번 프레임에 돌릴 컬링 슬롯(`_listCullJob`)과 2 단계 가림 차례 표시를 프레임 시작에 갖춥니다(`beginFrame`). 컬링을 돌릴 수 없으면 목록이 빈다.
         * @details 표 등록(`registerCullResources`)과 디스패치가 같은 목록을 본다. 준비되지 않은 추가 뷰는 여기서 쉬게 한다(`_bRenderThisFrame`).
         */
        void collectCullJobs( uint32 instanceCount );
        /** @brief 모은 컬링 슬롯의 버퍼를 표에 등록합니다 — `CullArgs` · `CullVisibleInstances` · `CullLODState`(칸 = 컬링 슬롯), `OccludedOrders`(칸 0). */
        void registerCullResources( RenderGraphImportedResourceTable& table ) const;
        /** @brief 컬링 슬롯 @p cullViewIndex 를 @p renderView 로 돌릴 수 있으면 true 입니다(슬롯 · 인자 · 가시 목록 UAV · 컬링 상수 버퍼가 있다). */
        bool isCullViewReady( uint32 cullViewIndex, const RenderView& renderView ) const;
        /**
         * @brief 돌 수 있는 컬링 슬롯이면 일감 목록(`_listCullJob`)에 넣고 true 입니다. 전이는 그래프가, 디스패치는 `dispatchCullAndSort` 가 목록을 따라 낸다.
         * @details 일감의 `_pView` 는 뷰의 시점 슬롯이면 그 뷰(LOD 카메라 · 가림 · 투명 순번 테이블), 그림자 슬롯이면 nullptr 입니다(LOD 는 주 카메라, 가림은 보지 않는다).
         */
        bool enqueueCullView( const CullJob& job );
        /**
         * @brief 일감 [@p firstJob, +@p jobCount) 를 디스패치 한 벌(되돌리기 → 컬링 → 정렬 → 인자 압축)로 거릅니다. 스레드 = 차례 × 슬롯이고 슬롯마다 뷰 표의 한 행이다.
         * @details 상수 버퍼는 머리 일감의 것을 쓴다(슬롯은 한 묶음에만 든다). 버퍼는 이미 UAV 상태다 — 앞 · 뒤 전이는 그래프가 낸다. 단계 사이는 선언한 UAV 핸들의 `uavBarrier` 다.
         *          가림을 보는 슬롯은 자기 피라미드를 걸어야 해 혼자(@p jobCount 1) 온다.
         * @return 개수 되돌리기를 걸지 못해(PSO 가 아직 없다) 컬링을 돌리지 않았으면 false 입니다.
         */
        [[nodiscard]] bool dispatchCullGroup( const RenderGraphPassContext& graphContext, uint32 firstJob, uint32 jobCount, uint32 instanceCount );
        /** @brief 일감 @p job 의 슬롯 구간에서 투명 배치를 정렬합니다(instance_sort.hlsl). 정렬 상수 버퍼가 없는 슬롯(그림자)은 건너뛴다. 컬링 뒤의 UAV 배리어는 부르는 쪽이 냈다. */
        void dispatchInstanceSort( const RenderGraphPassContext& graphContext, const CullJob& job, uint32 instanceCount, uint32 batchCount );
        /**
         * @brief 뷰 표 @p cullConstants 의 슬롯 @p viewCount 개의 성긴 칸을 차례를 지켜 그리는 칸으로 모으고 배치마다 개수를 씁니다(gpu_cull.hlsl 블록 시작 → 흩뿌리기).
         * @details 컬링 뒤의 UAV 배리어는 부르는 쪽이 냈고, 끝에 가시 목록의 UAV 배리어를 낸다(정렬 · 인자 압축 · 그리기가 읽는다).
         */
        void dispatchVisibleCompact( const RenderGraphPassContext& graphContext, IRHIPassCommandList& cmd, const RHIConstantBuffer& cullConstants, uint32 batchCount, uint32 viewCount ) const;
        /** @brief 뷰 표 @p cullConstants 의 슬롯 @p viewCount 개의 간접 인자를 구간마다 모읍니다(`GPUScene::collectCompactSegments`). 구간이 없으면 아무것도 하지 않습니다. */
        void dispatchArgsCompact( IRHIPassCommandList& cmd, const RHIConstantBuffer& cullConstants, uint32 batchCount, uint32 viewCount ) const;
        /** @brief 워크그룹 하나에 담기지 않는 투명 배치(`GPUScene::getMultiPassSortBatches`)를 배치마다 여러 디스패치로 정렬합니다. 보통 할 일이 없다. 슬롯 구간은 @p renderView 의 정렬 상수에 있다. */
        void dispatchMultiPassSort( const RenderGraphPassContext& graphContext, const RenderView& renderView, RHIBufferSRVIndex rankSRV );
        /** @brief 컬링 슬롯 @p cullSlot 의 meshlet 뷰 번호입니다(`GPUMeshletCulling::findViewIndex` 에 이번 프레임의 태양 슬롯을 넣는다). */
        [[nodiscard]] optional<uint32> findMeshletView( uint32 cullSlot ) const;
        /**
         * @brief 컬링 뷰 하나의 meshlet 컬링입니다(meshlet_cull.hlsl) — 배치 컬링이 낸 보이는 인스턴스마다 meshlet 을 절두체 · 원뿔 · (주 시점) HZB 로 거르고
         *        살아남은 것을 그 뷰의 meshlet 인자에 차례대로 모읍니다.
         * @details 부르는 쪽이 배치 컬링 · 압축 뒤의 UAV 배리어를 냈다. 단계 사이의 UAV 배리어는 안에서 낸다.
         * @param meshletView 뷰 번호(`GPUMeshletCulling::findViewIndex`), @p cullViewIndex 그 뷰의 컬링 슬롯, @p renderView 절두체 · 행렬 · 눈
         * @param pOcclusionView 가림을 보는 뷰(주 시점)면 그 뷰, 아니면 nullptr
         * @param constants 이 디스패치의 상수 버퍼(뷰 · 단계마다 따로 — 한 버퍼는 프레임에 한 번 쓴다)
         * @param bCountCulled 빠진 meshlet 수를 통계 원소에 더할지입니다(그 프레임의 마지막 주 시점 디스패치만).
         * @return 인자를 썼으면 true 입니다.
         */
        [[nodiscard]] bool dispatchMeshletCull( const RenderGraphPassContext& graphContext, uint32 meshletView, uint32 cullViewIndex, const RenderView& renderView,
                                                const FrameViewTarget* pOcclusionView, const RHIConstantBuffer& constants, bool bCountCulled ) const;
        /** @brief 이번 프레임의 LOD 전환 진행량(`_lodFadeStep`)을 렌더러 시계의 프레임 간격(`FrameRenderState::_frameClock`)에서 정합니다. 컬링 디스패치 앞에서 한 번 부른다. */
        void computeLODFadeStep();
        /** @brief GPU 생산자로 뷰마다의 라이트 그리드를 채웁니다(light_grid.hlsl, 그룹 하나 = 뷰 하나). 생산자가 GPU 가 아니면 아무것도 하지 않습니다. */
        void dispatchLightGrid( const RenderGraphPassContext& graphContext );
        /** @brief 이번 프레임에 실시간 프로브를 갱신하는가 — 버퍼 등록(`beginFrame`)의 판정이고, 패스 몸통은 등록만 본다(`RenderGraphPassContext::isRegistered`). */
        [[nodiscard]] bool shouldUpdateRealtimeProbes() const;
        /** @brief 실시간 프로브 갱신 컴퓨트를 기록합니다. `prepareRealtimeProbes` 가 켠 프레임에만 돕니다. */
        void dispatchRealtimeProbes( const RenderGraphPassContext& graphContext );
        /** @brief 뷰 @p view 의 지난 깊이를 이번 프레임에 히스토리로 옮길 수 있으면 true 입니다(지난 깊이 · 히스토리 · PSO 가 모두 있다). */
        bool canCopyDepthHistory( const FrameViewTarget& view ) const;
        /** @brief 뷰 @p view 의 장면 깊이 첨부를 깊이 히스토리 텍스처에 옮길 수 있으면 true 입니다(히스토리 · 복사 PSO · 장면 깊이가 있다 — 지난 깊이인지는 묻지 않는다). */
        bool canCopySceneDepth( const FrameViewTarget& view ) const;
        /** @brief 뷰마다 지난 장면 깊이를 깊이 히스토리로 옮기는 풀스크린을 기록합니다(depth_history.hlsl). 프레임 패스 `DepthHistory` 의 일입니다. */
        void recordDepthHistories( const RenderGraphPassContext& graphContext );
        /** @brief 이번 프레임에 깊이 히스토리를 옮기는 뷰의 지난 장면 깊이 · 히스토리를 @p table 에 등록합니다(`PreviousSceneDepth` · `DepthHistory`, 칸은 HZB 와 같다). */
        void registerDepthHistoryResources( RenderGraphImportedResourceTable& table ) const;
        /**
         * @brief 뷰 @p target 하나의 깊이 히스토리 복사를 기록합니다(`recordDepthHistories` 가 뷰마다 부른다).
         * @details 끝에 히스토리를 RW 텍스처 상태로 둔다 — 읽는 쪽(가림 타일 · GPU 입자)은 둘 다 RW 텍스처로 읽고, 비동기 컴퓨트 큐에서 돌면 그래픽스 상태(렌더 타깃)에서
         *          옮기는 배리어를 기록할 수 없다(D3D12 컴퓨트 리스트는 렌더 타깃 상태를 모른다). 생산자가 소비자의 상태로 넘겨 주는 자리다.
         *          앞 전이(지난 장면 깊이 셰이더 읽기 · 히스토리 렌더 타깃)는 레벨 콜백이, 끝의 RW 텍스처 전이는 이 패스가 쓰기로 선언한 핸들의 `transition` 이 낸다(칸 @p slot).
         */
        void recordDepthHistory( const RenderGraphPassContext& graphContext, FrameViewTarget& target, uint32 slot );
        /**
         * @brief 뷰 @p target 의 장면 깊이 첨부를 깊이 히스토리 텍스처에 옮기는 풀스크린 렌더 패스를 @p cmd 에 기록합니다(depth_history.hlsl). 전이는 하지 않는다 —
         *        부르는 쪽이 장면 깊이를 셰이더 읽기, 히스토리를 렌더 타깃으로 두고, 끝나면 히스토리를 읽는 쪽 상태(RW 텍스처)로 넘긴다.
         */
        void drawSceneDepthCopy( IRHIPassCommandList& cmd, const FrameViewTarget& target ) const;
        /** @brief 깊이 @p sourceSRV 를 같은 크기의 R32 실수 텍스처 @p target 에 옮기는 풀스크린 렌더 패스를 기록합니다(장면 깊이 · 비 가림 맵이 함께 쓴다). 전이는 하지 않습니다. */
        void drawDepthCopy( IRHIPassCommandList& cmd, RHITextureSRVIndex sourceSRV, const RHITextureSlot& target ) const;
        /** @brief 이번 프레임에 지난 비 가림 맵을 강수의 사본으로 옮길 수 있는지입니다 — 등록 · 복사 · 강수 입력이 같은 판정을 본다. */
        [[nodiscard]] bool canCopyRainOcclusion() const;
        /**
         * @brief 뷰마다 깊이 히스토리(지난 장면 깊이)에서 HZB 를 짓고 주 시점 가림 타일 되읽기를 요청합니다(hzb_build.hlsl). 프레임 패스 `HZBBuild` 의 일입니다.
         * @details 가림 판정을 켠 프레임에 컬링이 있는 백엔드에서만 짓는다(화면 공간 반사는 이번 프레임 깊이로 따로 짓는다 — `recordSceneDepthHZB`). 기록을 버리는 프레임(처음 · 컷)은
         *          지난 깊이가 다른 장면이라 짓지 않는다. 쉬는 추가 뷰는 컬링하지 않으므로 짓지 않는다.
         */
        void recordFrameHZBs( const RenderGraphPassContext& graphContext );
        /** @brief 프레임 패스 `HZBBuild` 가 이번 프레임에 뷰 @p view 의 피라미드를 짓는지입니다(가림 판정 켬 · 컬링 능력 · 기록을 버리지 않는 프레임 · 깊이 히스토리 복사). 등록과 짓기가 같은 판정을 본다. */
        bool shouldBuildFrameHZB( const FrameViewTarget& view ) const;
        /** @brief 가림 판정을 켰고(프레임 설정 사본) 백엔드에 GPU 컬링이 있는지입니다. 컬링이 없는 백엔드(DX11)는 피라미드를 읽을 쪽이 없다. */
        bool isOcclusionCullingEnabled() const;
        /** @brief 이번 프레임 2 단계 가림의 뒤 단계가 돌 수 있는지입니다(앞 단계가 차례를 적었다 · PSO · 슬롯 · 차례 표시 · 상수 버퍼). 장면 깊이 복사(`canCopySceneDepth`)는 부르는 등록(`registerViewGraphResources`)이 본다. */
        bool canRunLateOcclusion() const;
        /** @brief 컬링 상수의 앞 칸(장면 크기 · 표의 행 수 @p viewCount)을 채웁니다. 앞 단계(`dispatchCullGroup`)와 뒤 단계(`recordLateOcclusion`)가 같은 식을 쓴다. */
        void fillCullHeader( uint32 instanceCount, uint32 viewCount, GPUCullParams& outParams ) const;
        /**
         * @brief 컬링 슬롯 @p cullViewIndex 의 뷰 표 행을 채웁니다(절두체 · 슬롯 구간 · LOD · 가림). 앞 단계(`dispatchCullGroup`)와 뒤 단계(`recordLateOcclusion`)가 같은 식을 쓴다.
         * @param bResetLODState 전환 상태를 비울지입니다(뒤 단계는 앞 단계가 정한 값을 그대로 받는다 — 비우기 신호를 두 번 꺼내지 않는다).
         * @details 행의 패스 · 레이어(`GPUCullView::_visibility`, scene_compute_params.hlsli)는 슬롯을 나눌 때 정한 값(`GPUScene::getCullSlotVisibility`)이고, 컬링이 없는 길도 같은 값으로 거른다.
         */
        void fillCullParams( uint32 cullViewIndex, const RenderView& renderView, const FrameViewTarget* pView, bool bResetLODState, GPUCullView& outParams ) const;

    private:
        IRHIDevice* const& _pDevice; ///< 렌더러의 `_pDevice` 변수를 참조합니다
        FrameRenderState&  _state;
        FramePSOManager&   _psoManager;
        /// @brief 순번 테이블이 없는 뷰(주 시점, 그림자)의 정렬 디스패치가 t2 에 바인딩하는 원소 하나짜리 자리 표시 버퍼입니다. 셰이더는 플래그(`g_UseViewRank`)가 0 이면 읽지 않습니다.
        RHIStructuredBuffer _transparentRankPlaceholder{};
        /// @brief 인스턴스 칸을 읽는 마커가 없는 프레임의 마커 투영이 바인딩하는 원소 하나짜리 자리 표시 버퍼입니다. 원소 크기가 셰이더의 `InstanceData` 와 같아야 DX11 이 받는다.
        RHIStructuredBuffer _instancePlaceholder{};
        /// @brief GPU 컬링의 가림 판정(HZB 짓기 · 가림 타일 되읽기 · 자리표)입니다.
        HZBOcclusion _occlusion;
        /// @brief 2 단계 가림 뒤 단계의 컬링 상수입니다 — 주 시점 슬롯의 상수 버퍼는 앞 단계가 이미 이번 프레임에 썼다(한 버퍼는 프레임에 한 번만 쓴다).
        RHIConstantBuffer _lateCullCb{};
        /// @brief meshlet 컬링 상수입니다(뷰마다 — 0 주 시점, 1.. 캐스케이드). 주 시점의 뒤 단계는 따로 쓴다(한 버퍼는 프레임에 한 번).
        vector<RHIConstantBuffer> _listMeshletCullCb;
        RHIConstantBuffer         _meshletLateCullCb{};
        /// @brief 2 단계 가림의 가려진 차례 목록(uint — 머리 넷 + 앞 단계가 가려 빠뜨린 차례, gpu_cull.hlsl u3 · binding_slots.hlsli SW_OCCLUDED_ORDERS_*)입니다. 주 시점 하나만 쓴다.
        RHIStructuredBuffer _occludedOrders{};
        /// @brief 뒤 단계 간접 디스패치 인자(되돌리기 커널이 목록 머리의 그룹 수를 옮겨 받는다)입니다. 뒤 단계 커널이 목록을 UAV 로 묶으므로 같은 버퍼를 간접 인자로 읽을 수 없다
        ///        (D3D12 는 UAV 와 INDIRECT_ARGUMENT 상태를 겹치지 못하고, WebGPU 는 한 디스패치에서 storage 쓰기와 indirect 를 겹치지 못한다). 뷰 그래프 `OccludedOrders` 의 칸 1 이다.
        RHIStructuredBuffer _lateCullDispatchArgs{};
        /// @brief 컬링이 LOD 전환 상태(u2) · 차례 표시(u3)를 쓰지 않을 때 그 칸에 거는 uint 하나짜리 자리표입니다. 셰이더는 진행량 · 단계가 0 이면 건드리지 않는다.
        ///        칸마다 따로 둔다. D3D11 은 한 버퍼를 UAV 두 칸에 걸 수 없어 가시 목록을 자리표로 겹쳐 걸면 런타임이 가시 목록 칸을 NULL 로 뗀다(언리얼의 빈 UAV 자리표와 같은 자리).
        RHIStructuredBuffer _lodStatePlaceholder{};
        RHIStructuredBuffer _occludedOrdersPlaceholder{};
        /// @brief 앞 단계가 이번 프레임에 차례를 적어 뒤 단계가 남았다(프레임 그래프의 컬링이 정한다 — 뷰 그래프 패스는 읽기만 한다).
        uint8 _bLatePhasePending{ 0 };
        /// @brief 이번 프레임에 뒤 단계 컬링을 기록한다(`hasLatePhaseRun` — 뒤 단계 자원을 등록한 판정, `registerViewGraphResources`).
        uint8 _bLatePhaseRan{ 0 };
        /// @brief 앞 단계가 쓴 전환 상태 비우기 신호입니다(뒤 단계가 같은 값을 쓴다).
        uint8 _bLateLODReset{ 0 };
        /// @brief 앞 단계의 차례 수입니다(뒤 단계 목록이 가리키는 차례의 범위).
        uint32 _lateInstanceCount{ 0 };
        /// @brief 이번 프레임의 LOD 전환 진행량(0 ~ 255)입니다. 0 이면 크로스페이드 없이 바로 바꾼다(`dispatchCullAndSort` 가 정하고 `dispatchCullGroup` 이 컬링 상수로 싣는다).
        uint32 _lodFadeStep{ 0 };
        /// @brief 이번 프레임의 컬링 일감입니다. 프레임마다 다시 쓰고 용량은 지닌다.
        vector<CullJob> _listCullJob;
        /// @brief GPU 메시 입자 되읽기의 이번 프레임 출처입니다(`endFrame`). 프레임마다 다시 쓰고 용량은 지닌다.
        vector<VFXGPUSimulation::MeshProbeSource> _listScratchMeshProbeSource;
        /// @brief 이번 프레임에 컬링 컴퓨트가 실제로 돌았는지입니다(`isGPUCullingActive`).
        uint8 _bGPUCullingActive{ 0 };
        /// @brief 이번 프레임 컬링 일감이 그려야 할 슬롯을 모두 덮는지입니다(`collectCullJobs` — 빠진 슬롯이 있으면 CPU 개수로 그린다).
        uint8 _bCullJobsCoverAllViews{ 0 };
        /// @brief 이번 프레임 2 단계 가림 차례 표시 버퍼를 갖췄는지입니다(`collectCullJobs` — 표 등록이 본다).
        uint8 _bOccludedOrdersReady{ 0 };
        /// @brief 이번 프레임에 meshlet 인자를 쓴 뷰의 비트(비트 번호 = meshlet 뷰 번호, `findMeshletArgsBase`)입니다.
        uint8 _meshletArgsReadyMask{ 0 };
    };
} // namespace sw
