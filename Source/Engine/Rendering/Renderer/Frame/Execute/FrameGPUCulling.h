/**
 * @file FrameGPUCulling.h
 * @brief GPU 컬링 하나의 상태와 기록입니다 — 이번 프레임에 돌릴 컬링 슬롯, 컬링 · 정렬 · 압축 디스패치, meshlet 컬링, 2 단계 가림의 뒤 단계, 컬링 결과 되읽기.
 * @details 컬링은 프레임 그래프(`GPUCull` — 모든 슬롯)와 뷰 그래프(`LateOcclusion` — 주 시점의 뒤 단계)가 나눠 기록하고, 드로우가 결과(인자 · 가시 목록 · meshlet 인자)를 읽고, 렌더러가
 *          업로드 전에 "GPU 가 개수를 맡나" 를 묻는다. 넷이 같은 상태를 보므로 렌더러(`FrameRenderer`)가 소유하고 두 실행기(`FrameGraphExecutor` · `FramePassExecutor`)는 참조로 쓴다.
 *          HZB 를 짓는 데 쓰는 깊이 사본은 `FramePassExecutor` 의 일이고, 여기 있는 `HZBOcclusion` 은 지은 피라미드로 판정한다(언리얼 `FInstanceCullingManager` 와 HZB 짓기를 나눈 것과 같다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHIConstantBuffer.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"
#include "Engine/Rendering/Renderer/Frame/Execute/HZBOcclusion.h"
#include "Engine/Rendering/Renderer/Scene/GPUScene.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class FramePSOManager;
    struct FrameRenderState;
    struct FrameViewTarget;
    class IRHICommandList;
    class IRHIDevice;
    class IRHIPassCommandList;
    struct OcclusionCullingSettings;
    class RenderGraphImportedResourceTable;
    struct RenderGraphPassContext;
    struct RenderFrameSettings;
    class RenderPipelineAsset;
    struct RenderView;
    struct RHICapabilities;
    enum class RenderCullViewType : uint8;

    /**
     * @class FrameGPUCulling
     * @brief 이번 프레임의 GPU 컬링입니다. 파일 머리말 참고. 렌더 스레드에서만 쓴다(`getOcclusion().getSnapshot()` 은 어느 스레드든, 기록 워커는 const 조회만).
     */
    REFLECT( DevReflect )
    class FrameGPUCulling
    {
    public:
        REFLECT_BODY( DevReflect );
        /**
         * @brief 디스패치 한 번이 거르는 슬롯 수의 상한입니다. 뷰 표(`shadermath::GPUCullParams::_views`, scene_compute_params.hlsli)가 상수 버퍼라 GL 의 UBO 최소 상한(16 KB) 안에 든다.
         *        그림자 캐스케이드 · 점광 타일 · 비 가림이 보통 이 안에 든다. 넘으면 디스패치를 하나 더 낸다(`dispatchCullAndSort`).
         */
        static constexpr uint32 kMaxCullViewsPerDispatch = SW_MAX_CULL_VIEWS;

        FrameGPUCulling( IRHIDevice* const& pDevice, const RenderPipelineAsset& pipeline, FrameRenderState& state, FramePSOManager& psoManager );
        FrameGPUCulling( const FrameGPUCulling& )            = delete;
        FrameGPUCulling& operator=( const FrameGPUCulling& ) = delete;

        /** @brief 상주 자원(정렬 · 컬링 자리표 · 뒤 단계 · meshlet 컬링 상수)을 만듭니다. 만들지 못한 것은 오류를 남기고 그 몫만 돌지 않는다. */
        void ensureResources();
        /** @brief 상주 자원과 가림 되읽기 · 우편함 · 컬링 결과 되읽기를 놓습니다. */
        void releaseResources();
        /**
         * @brief 이번 프레임의 컬링 · HZB · 가림 타일 표시를 비우고 돌릴 컬링 슬롯을 모읍니다. 자원을 등록하기 전에 부릅니다(준비되지 않은 추가 뷰를 여기서 쉬게 한다 — `_bRenderThisFrame`).
         * @details 표시를 여기서 비우는 까닭: 파이프라인이 그 패스를 선언하지 않으면 패스가 돌지 않아 지난 파이프라인의 값이 남는다.
         */
        void beginFrame();
        /** @brief 모은 컬링 슬롯의 버퍼를 프레임 그래프 표에 등록합니다 — `CullArgs` · `CullVisibleInstances` · `CullLODState`(칸 = 컬링 슬롯), `OccludedOrders`(칸 0). */
        void registerCullResources( RenderGraphImportedResourceTable& table ) const;
        /**
         * @brief 슬롯마다 컬링을 돌리고, 압축된 투명 목록을 CPU 정렬 순서로 되돌립니다(gpu_cull/instance_sort.hlsl).
         * @details 컬링 결과는 절두체에 종속되므로 슬롯(주 시점, 그림자, 캐스케이드 …)마다 자기 구간에 인자와 목록을 만든다. 가림을 보지 않는 슬롯은 디스패치 한 벌로 묶는다(`dispatchCullGroup`).
         *          일감은 `collectCullJobs` 가 모았고 전이는 그래프가 낸다.
         */
        void dispatchCullAndSort( const RenderGraphPassContext& graphContext, uint32 instanceCount );
        /**
         * @brief 뒤 단계가 이번 프레임 @p view 에서 돌면 주 시점 컬링 버퍼 · 차례 표시를 뷰 자원 표 @p table 의 칸 0 으로 등록하고 true 입니다.
         * @details 등록 조건이 곧 실행 조건이다 — 뒤 단계 패스(`LateOcclusion`)는 차례 표시가 등록됐는지만 보고 돈다. 이 판정이 이번 프레임 "뒤 단계를 기록했는가"(`hasLatePhaseRun`)이기도 하다.
         *          장면 깊이로 HZB 를 다시 지을 수 있는지는 부르는 쪽(`FramePassExecutor::registerViewGraphResources`)이 먼저 본다.
         */
        [[nodiscard]] bool registerLatePhaseResources( RenderGraphImportedResourceTable& table, const FrameViewTarget& view );
        /**
         * @brief 2 단계 가림의 뒤 단계 컬링입니다(`LateOcclusion` 패스). 앞 단계에서 가려졌던 차례만 다시 지은 HZB(@p pyramid, 비어 있으면 판정 없이)로 컬링해 이제 보이는 것을 주 시점 간접 인자에 더합니다(gpu_cull.hlsl 머리말).
         *        뒤 패스(G버퍼 · 포워드 불투명)가 더한 것까지 그린다.
         * @details 자원은 모두 이 패스가 선언한 것이다(HZB · 컬링 인자 · 가시 목록 · LOD 상태 · 차례 표시) — 앞 전이는 그래프 레벨 콜백이 내고, 그리는 쪽 상태로 돌리기는 `RenderGraphPassContext::transition` 이다.
         *          이 패스를 선언하지 않은 파이프라인은 2 단계 가림을 쓰지 않는다(`canRunTwoPhaseOcclusion`) — 한 단계 가림이라 드러난 것은 한 프레임 늦게 나온다.
         *          한계: 뒤 단계에서 더한 인스턴스는 깊이 프리패스에 없어 그 프레임의 DBuffer 데칼이 그 자리를 모른다(G버퍼가 깊이를 다시 쓴다) — 드러나는 첫 프레임 한 번이다.
         */
        void recordLateOcclusion( const RenderGraphPassContext& graphContext, const FrameViewTarget& view, const HZBPyramid& pyramid ) const;
        /** @brief 이번 프레임의 컬링 결과가 뷰 그래프에서 완성되는지입니다(2 단계 가림의 뒤 단계). true 면 모든 뷰 뒤에 컬링 결과를 되읽습니다. */
        bool needsCullReadbackAfterViews() const { return _bLatePhasePending != 0; }
        /** @brief 주 시점이 배치마다 그린 수 · 빠진 수의 되읽기 복사를 @p cmd 에 요청합니다. 간접 인자는 등록 접근(간접 인자)이어야 합니다. */
        void requestVisibilityReadback( IRHICommandList& cmd );

        /** @brief 이번 프레임에 컴퓨트로 드로우 커맨드를 만들 예정인지 반환합니다. 업로드 전에 GPUScene 에 알리는 데 씁니다(컬링 PSO 는 파이프라인이 GPUCull 패스를 선언할 때만 있다). */
        bool usesGPUGeneratedCommands() const;
        /** @brief 이번 프레임에 컬링 컴퓨트가 실제로 돌았는지입니다 — 드로우가 가시 목록을 바인딩할지 정한다(돌지 않았는데 묶으면 갱신되지 않은 목록을 읽는다). */
        bool isGPUCullingActive() const { return _bGPUCullingActive != 0; }
        /** @brief 이번 프레임 meshlet 간접 인자를 쓴 뷰(주 시점 · 태양 캐스케이드)가 있는지입니다. */
        bool hasMeshletDrawArgs() const { return _meshletArgsReadyMask != 0; }
        /** @brief 컬링 슬롯 @p cullSlot 의 meshlet 간접 인자 구간 시작 원소입니다. 이번 프레임에 컴퓨트가 쓰지 않았으면 비었습니다 — 그 배치들은 배치 단위 인자로 그린다. */
        [[nodiscard]] optional<uint32> findMeshletArgsBase( uint32 cullSlot ) const;
        /** @brief 가림 판정을 켰고(프레임 설정 사본) 백엔드에 GPU 컬링이 있는지입니다. 컬링이 없는 백엔드(DX11)는 피라미드를 읽을 쪽이 없다. */
        bool isOcclusionCullingEnabled() const;
        /** @brief 2 단계 가림을 이번 프레임에 쓸 수 있는지입니다: 가림 판정 켬 · `canRunTwoPhaseOcclusion`. */
        bool isTwoPhaseOcclusionEnabled() const;
        /** @brief 이번 프레임에 2 단계 가림의 뒤 단계 컬링을 기록했는지입니다(감시 값 `Render.OcclusionLatePhase`). */
        bool hasLatePhaseRun() const { return _bLatePhaseRan != 0; }
        /** @brief 가림 판정(HZB 짓기 · 주 시점 가림 타일 되읽기)입니다. 타일의 가장 최근 사본은 `getSnapshot` 이다(가림 판정이 꺼졌거나 기록을 버린 프레임 뒤면 nullptr). */
        HZBOcclusion&       getOcclusion() { return _occlusion; }
        const HZBOcclusion& getOcclusion() const { return _occlusion; }

    private:
        /** @brief 이번 프레임에 돌릴 컬링 슬롯 하나입니다(`dispatchCullAndSort` 가 모으고 한꺼번에 전이 · 디스패치한다). */
        struct CullJob
        {
            uint32                 _cullViewIndex{ 0 };
            const RenderView*      _pRenderView{ nullptr };
            const FrameViewTarget* _pView{ nullptr };
            RenderCullViewType     _type{}; ///< 무엇을 위한 시점인지와 그 번호(시점마다의 컬링 수에 적는다)
            uint32                 _typeIndex{ 0 };
        };
        /**
         * @brief 이번 프레임에 돌릴 컬링 슬롯(`_listCullJob`)과 2 단계 가림 차례 표시를 프레임 시작에 갖춥니다(`beginFrame`). 컬링을 돌릴 수 없으면 목록이 빈다.
         * @details 표 등록(`registerCullResources`)과 디스패치가 같은 목록을 본다. 준비되지 않은 추가 뷰는 여기서 쉬게 한다(`_bRenderThisFrame`).
         */
        void collectCullJobs( uint32 instanceCount );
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
         * @param pyramid 가림을 보는 뷰(주 시점)의 피라미드, 비어 있으면 가림을 보지 않는다
         * @param constants 이 디스패치의 상수 버퍼(뷰 · 단계마다 따로 — 한 버퍼는 프레임에 한 번 쓴다)
         * @param bCountCulled 빠진 meshlet 수를 통계 원소에 더할지입니다(그 프레임의 마지막 주 시점 디스패치만).
         * @return 인자를 썼으면 true 입니다.
         */
        [[nodiscard]] bool dispatchMeshletCull( const RenderGraphPassContext& graphContext, uint32 meshletView, uint32 cullViewIndex, const RenderView& renderView,
                                                const HZBPyramid& pyramid, const RHIConstantBuffer& constants, bool bCountCulled ) const;
        /** @brief 이번 프레임의 LOD 전환 진행량(`_lodFadeStep`)을 렌더러 시계의 프레임 간격(`FrameRenderState::_frameClock`)에서 정합니다. 컬링 디스패치 앞에서 한 번 부른다. */
        void computeLODFadeStep();
        /** @brief 이번 프레임 2 단계 가림의 뒤 단계가 돌 수 있는지입니다(앞 단계가 차례를 적었다 · PSO · 슬롯 · 차례 표시 · 상수 버퍼). 장면 깊이 복사(`canCopySceneDepth`)는 부르는 등록(`registerViewGraphResources`)이 본다. */
        bool canRunLateOcclusion() const;
        /** @brief 컬링 상수의 앞 칸(장면 크기 · 표의 행 수 @p viewCount)을 채웁니다. 앞 단계(`dispatchCullGroup`)와 뒤 단계(`recordLateOcclusion`)가 같은 식을 쓴다. */
        void fillCullHeader( uint32 instanceCount, uint32 viewCount, shadermath::GPUCullParams& outParams ) const;
        /**
         * @brief 컬링 슬롯 @p cullViewIndex 의 뷰 표 행을 채웁니다(절두체 · 슬롯 구간 · LOD. 가림은 부르는 쪽이 `HZBOcclusion::fillCullParams` 로 채운다). 앞 단계(`dispatchCullGroup`)와 뒤 단계(`recordLateOcclusion`)가 같은 식을 쓴다.
         * @param bResetLODState 전환 상태를 비울지입니다(뒤 단계는 앞 단계가 정한 값을 그대로 받는다 — 비우기 신호를 두 번 꺼내지 않는다).
         * @details 행의 패스 · 레이어(`GPUCullView::_visibility`, scene_compute_params.hlsli)는 슬롯을 나눌 때 정한 값(`GPUScene::getCullSlotVisibility`)이고, 컬링이 없는 길도 같은 값으로 거른다.
         */
        void fillCullParams( uint32 cullViewIndex, const RenderView& renderView, const FrameViewTarget* pView, bool bResetLODState, shadermath::GPUCullView& outParams ) const;
        /** @brief 설정 `_bTwoPhase` · 파이프라인의 뒤 단계 패스(`LateOcclusion`) · 백엔드 능력(간접 멀티 드로우가 있고 타일러가 아니다)으로 2 단계 가림을 쓸 수 있는지입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool canRunTwoPhaseOcclusion( const RHICapabilities& caps, const OcclusionCullingSettings& config, const RenderPipelineAsset& pipeline );
        /**
         * @brief GPU 가 간접 인자의 개수를 맡아도 되는지 정합니다(`usesGPUGeneratedCommands` 의 판정).
         * @details 설정 · 컬링 PSO 에 더해 주 시점의 시점 · 그림자 컬링 상수 버퍼가 있어야 한다. 하나라도 없으면 그 프레임 컬링이 주 시점을 돌지 못해
         *          인자에 지난 프레임의 GPU 개수가 남는다. 그런 프레임은 업로드 앞에서 CPU 개수 길로 보낸다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool canGenerateCommandsOnGPU( bool bGPUCullingSetting, bool bCullPSOsReady, const FrameViewTarget& mainView );
        /**
         * @brief 컬링 슬롯 하나에 거는 화면 크기 문턱(경계 구 NDC 반지름)입니다. 0 이면 빼지 않습니다.
         * @details 시점 슬롯은 `_viewRadiusThreshold` 입니다. 그림자는 그 슬롯의 LOD 카메라(주 카메라)로 재는 주 시점 방향광 슬롯(합친 칸 · 캐스케이드)만 `_shadowRadiusThreshold` 이고,
         *          점광 · 스폿 타일 · 비 가림 · 추가 뷰의 그림자 슬롯은 0 입니다(타일은 모든 뷰가 함께 쓰고 캐시되며, 추가 뷰 그림자의 LOD 카메라는 그 뷰가 아니다).
         * @param bDrawsLocalTile 이 슬롯이 점광 · 스폿 타일도 그리면 true 입니다(제 슬롯을 못 받은 타일) — 타일과 같은 0 입니다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static float32 selectScreenRadiusThreshold( const RenderFrameSettings& settings, bool bCameraSlot, bool bMainDirectionalShadowSlot, bool bDrawsLocalTile );
        /** @brief @p cullViewIndex 가 주 시점 방향광 그림자 슬롯(합친 칸 @p mainShadowSlot 또는 캐스케이드 구간)이면 true 입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool isMainDirectionalShadowSlot( uint32 cullViewIndex, uint32 mainShadowSlot, uint32 cascadeSlotBase, uint32 cascadeCount );
        /** @brief 문턱 @p threshold 를 셰이더의 `_sizeCullFactor`(반지름 < 값 × 거리면 뺀다)로 바꿉니다. @p projectionScaleY 가 0 이하이면 0(끔)입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static float32 computeSizeCullFactor( float32 threshold, float32 projectionScaleY );

    private:
        IRHIDevice* const&         _pDevice;          ///< 렌더러의 `_pDevice` 변수를 참조합니다
        const RenderPipelineAsset& _pipelineResource; ///< 렌더러의 파이프라인(교체하면 같은 객체의 내용이 바뀐다)
        FrameRenderState&          _state;
        FramePSOManager&           _psoManager;
        /// @brief 순번 테이블이 없는 뷰(주 시점, 그림자)의 정렬 디스패치가 t2 에 바인딩하는 원소 하나짜리 자리 표시 버퍼입니다. 셰이더는 플래그(`g_UseViewRank`)가 0 이면 읽지 않습니다.
        RHIStructuredBuffer _transparentRankPlaceholder{};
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
        /// @brief 이번 프레임의 컬링 일감입니다. 프레임마다 다시 쓰고 용량은 지닌다.
        vector<CullJob> _listCullJob;
        /// @brief 이번 프레임의 LOD 전환 진행량(0 ~ 255)입니다. 0 이면 크로스페이드 없이 바로 바꾼다(`dispatchCullAndSort` 가 정하고 `dispatchCullGroup` 이 컬링 상수로 싣는다).
        uint32 _lodFadeStep{ 0 };
        /// @brief 이번 프레임에 컬링 컴퓨트가 실제로 돌았는지입니다(`isGPUCullingActive`).
        uint8 _bGPUCullingActive{ 0 };
        /// @brief 이번 프레임 컬링 일감이 그려야 할 슬롯을 모두 덮는지입니다(`collectCullJobs` — 빠진 슬롯이 있으면 CPU 개수로 그린다).
        uint8 _bCullJobsCoverAllViews{ 0 };
        /// @brief 이번 프레임 2 단계 가림 차례 표시 버퍼를 갖췄는지입니다(`collectCullJobs` — 표 등록이 본다).
        uint8 _bOccludedOrdersReady{ 0 };
        /// @brief 이번 프레임에 meshlet 인자를 쓴 뷰의 비트(비트 번호 = meshlet 뷰 번호, `findMeshletArgsBase`)입니다.
        uint8 _meshletArgsReadyMask{ 0 };
        /// @brief 뷰마다의 다단 정렬 단계입니다(`dispatchMultiPassSort`). 프레임마다 다시 쓰고 용량은 지닌다.
        vector<GPUSortStep> _listScratchSortStage;
    };
} // namespace sw
