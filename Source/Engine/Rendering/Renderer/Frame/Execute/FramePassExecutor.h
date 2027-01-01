/**
 * @file FramePassExecutor.h
 * @brief 프레임 패스(파이프라인 XML 의 `_listFramePass`)의 실행입니다 — 프레임 시작의 자원 등록, 원형이 함께 쓰는 깊이 사본 · 장면 깊이 HZB · 입자 입력, 프레임 끝의 되읽기.
 * @details 종류마다의 기록 함수(실행 원형)는 `<원형>PassExecutor.cpp` 에 있고 이 클래스는 원형들이 함께 쓰는 상태 · 도움 함수와 프레임의 처음 · 끝을 맡는다.
 *          무엇이 어떤 순서로 도는지는 코드가 아니라 파이프라인 XML 이 정한다. 프레임 그래프(`FrameRenderState::_frameGraph`)가 패스의 읽기 · 쓰기 선언
 *          (`_listResource` 의 이름)으로 순서를 정하고, 패스마다 `executePass` 가 그 종류의 일을 기록한다. 뷰 그래프(`_listPass`)와 달리 프레임에 한 번
 *          돌고 모든 뷰의 몫(컬링 슬롯 · 라이트 그리드 · 깊이 히스토리)을 한꺼번에 기록한다 — 뷰 그래프보다 먼저 큐에 낸다(인다이렉트 인자 준비가 앞선다).
 *          언리얼 RDG 는 한 그래프에 뷰 패스와 컴퓨트 패스를 함께 넣지만, 이 엔진의 뷰 그래프는 뷰마다 다시 돌아 프레임 범위 일을 따로 둔다.
 *          패스 실행기(`FrameGraphExecutor`)가 소유한다. GPU 컬링은 `FrameGPUCulling`, 메시 변형은 `FrameMeshDeformState` 의 일이고 여기서는 프레임의 처음 · 끝에 부르기만 한다.
 *          뷰 그래프 쪽에서 부르는 일이 하나 있다 — 이번 프레임 장면 깊이로 HZB 를 짓기(`recordSceneDepthHZB`, 2 단계 가림의 뒤 단계 · 화면 공간 반사 앞). 깊이 사본을 이 객체가 다뤄서 여기 둔다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderGraphPassDesc.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class RenderGraphImportedResourceTable;
    struct RenderGraphPassContext;
    class FrameGPUCulling;
    class FramePSOManager;
    class IRHICommandList;
    class IRHIPassCommandList;
    class IRHIDevice;
    class RHIUploadPhase;
    struct FramePassExecuteContext;
    template <typename TPass>
    struct PassExecutorBody;
    struct FrameRenderState;
    struct FrameViewTarget;
    struct HZBPyramid;
    struct RHITextureSlot;
    struct VFXSimulationFrameInput;

    /**
     * @class FramePassExecutor
     * @brief 프레임 패스 종류(`RenderPassTypeInfo::isFramePass`)마다의 실행입니다. 파일 머리말 참고. 렌더 스레드에서만 쓴다.
     */
    REFLECT( DevReflect )
    class FramePassExecutor
    {
    public:
        REFLECT_BODY( DevReflect );
        /** @brief 실행 원형의 기록 함수입니다(`FramePassExecutorRegistration::Function` 과 같은 형식 — PassExecutorRegistration.h). */
        using PassExecutor = void ( * )( const FramePassExecuteContext& );

        FramePassExecutor( IRHIDevice* const& pDevice, FrameRenderState& state, FramePSOManager& psoManager, FrameGPUCulling& gpuCulling );
        FramePassExecutor( const FramePassExecutor& )            = delete;
        FramePassExecutor& operator=( const FramePassExecutor& ) = delete;

        /** @brief 상주 자원(셰이더 메시지 링 · 마커 투영의 인스턴스 자리표)을 준비합니다. 메시지 링을 만들지 못하면 멈춥니다. */
        void ensureResources();
        /** @brief 상주 자원과 셰이더 메시지 · GPU 메시 입자 되읽기를 놓습니다. */
        void releaseResources();
        /**
         * @brief 프레임 그래프를 돌리기 전에 부릅니다 — 앞 프레임들의 셰이더 메시지 기록이 도착했으면 로그로 내고, 이번 프레임의 컬링을 시작하고(`FrameGPUCulling::beginFrame`),
         *        그래프가 전이를 낼 자원을 @p table 에 등록합니다(뷰 칸 = 뷰 번호 `FrameRenderState::_listView`).
         * @details 짓지 않는 뷰는 등록하지 않는다 — 등록하면 그래프가 쓰지 않는 버퍼에 전이를 낸다(가림 판정은 기본 끔).
         * @param cmd 프레임 그래프를 기록할 리스트입니다 — 셰이더 메시지 링의 UAV 전이를 그래프 앞에 넣는다.
         */
        void beginFrame( IRHICommandList& cmd, RenderGraphImportedResourceTable& table );
        /** @brief 이번 프레임의 셰이더 메시지 선택(`GPUMessageSelection`)과 로그 예산을 링의 머리 칸에 올립니다. 렌더러의 준비 단계가 `beginFrame` 앞에 부릅니다. */
        void prepareGPUMessageControl( const RHIUploadPhase& phase );
        /**
         * @brief 프레임 패스 하나를 그래프 문맥 @p graphContext 의 리스트에 기록합니다(리스트는 부르는 쪽이 열고 닫는다. 없으면 기록하지 않는다). @p type 은 `RenderPassTypeInfo::isFramePass` 이어야 합니다(로드 검증이 막는다).
         * @details 같은 종류를 두 번 선언할 수 없다(검증) — 컬링 · 그리드는 프레임에 한 번 모든 뷰를 돈다. 등록한 자원은 문맥의 접근 핸들로 받는다(`RenderGraphPassContext::getBuffer`).
         */
        void executePass( const hashed_string& type, const RenderGraphPassContext& graphContext );
        /** @brief 프레임 그래프가 끝난 뒤 부릅니다. 되읽기 복사(메시지가 켜진 디스패치의 링 · 주 시점 가림 타일 · 뒤 단계가 없는 프레임의 컬링 결과)를 @p cmd 에 요청합니다. */
        void endFrame( IRHICommandList& cmd );
        /** @brief 주 시점 컬링 결과(배치마다 그린 수 · 빠진 수 · GPU 메시 입자)의 되읽기 복사를 @p cmd 에 요청합니다. 간접 인자는 등록 접근(간접 인자)이어야 합니다. */
        void requestCullResultReadback( IRHICommandList& cmd );
        /** @brief `endFrame` 이 컬링 결과 되읽기를 모든 뷰 뒤(비동기 묶음을 조인한 뒤)로 미뤘는지입니다. */
        bool needsCullReadbackAfterViews() const { return _bCullReadbackAfterViews != SW_FALSE; }
        /** @brief 이번 프레임에 그린 뷰마다 그 뷰-투영과 눈 위치를 적어 둡니다(다음 프레임의 깊이 히스토리가 짝이 된다). 모든 뷰를 그린 뒤 부릅니다. */
        void rememberDepthHistoryViews();
        /**
         * @brief 뷰 그래프가 이 뷰 @p view 에서 쓰는 엔진 자원(깊이 사본 · HZB · 가림 타일: 이번 장면 깊이로 짓는 패스가 있을 때, 주 시점 컬링 버퍼 · 차례 표시 · 장면 깊이: 2 단계 가림의
         *        뒤 단계가 도는 프레임)을 뷰 자원 표 @p table 의 칸 0 으로 등록합니다(`ViewGraphResource`). 뷰 그래프를 돌리기 전에 뷰마다 부른다.
         * @details 등록 조건이 곧 실행 조건이다 — 뒤 단계 패스(`LateOcclusion`)는 차례 표시가 등록됐는지만 보고 돈다. 이 판정이 이번 프레임 "뒤 단계를 기록했는가"(`FrameGPUCulling::hasLatePhaseRun`)이기도 하다.
         * @param bBuildsSceneDepthHZB 이 뷰에서 이번 장면 깊이로 HZB 를 짓는 패스(화면 공간 반사)가 켜져 있는지입니다.
         * @return 뒤 단계 자원을 등록했으면 true 입니다. false 인 뷰는 뒤 단계 패스를 뷰 계획에서 뺀다(`FrameViewResources::applyRecordPassSelection`).
         */
        [[nodiscard]] bool registerViewGraphResources( RenderGraphImportedResourceTable& table, const FrameViewTarget& view, bool bBuildsSceneDepthHZB );
        /**
         * @brief 뷰 @p view 의 이번 프레임 장면 깊이로 HZB 를 짓습니다(화면 공간 반사의 hi-z trace 앞 · 2 단계 가림의 뒤 단계). 지은 피라미드를 돌려주고, 못 지었으면 비어 있습니다.
         * @details 깊이 히스토리 텍스처에 장면 깊이를 옮긴 뒤 짓는다 — 그 텍스처는 프레임 처음 프레임 패스(입자 · HZB)가 다 읽었고 다음 프레임 처음에 다시 채운다.
         *          깊이 사본 · HZB · 가림 타일은 부르는 패스가 선언했고 장면 깊이는 셰이더 읽기다(`ViewGraphResource`) — 등록이 없으면 짓지 않는다.
         *          깊이 사본은 패스 안에서 렌더 타깃 → RW 텍스처로, 피라미드는 끝에 셰이더 읽기로 옮긴다(`RenderGraphPassContext::transition`).
         */
        [[nodiscard]] HZBPyramid recordSceneDepthHZB( const RenderGraphPassContext& graphContext, const FrameViewTarget& view ) const;
        /**
         * @brief 프레임 그래프 바로 뒤의 그리기가 선언 없이 읽는 자원입니다(`RenderGraph::setReadsAfterGraph`). `beginFrame` 뒤에 부릅니다.
         * @details 인스턴스 · 변형 정점(메시 드로우)은 늘, 라이트 버퍼(그림자 · 비 가림 맵)는 입자 라이트가 쓰는 프레임에만 든다 — 읽기만 하는 프레임의 라이트 그리드는 겹쳐 돈다.
         */
        [[nodiscard]] const vector<hashed_string>& getReadsAfterFrameGraph() const;
        /** @brief GPU 입자 시뮬레이션의 이번 프레임 입력(PSO · 주 시점 깊이 히스토리 · 인스턴스 버퍼)입니다. GPUScene 을 올린 뒤 부릅니다. */
        VFXSimulationFrameInput makeVFXSimulationInput() const;

    private:
        /** @brief 종류 @p type 의 실행 원형입니다 — 줄이 적은 이름(`_executor`)을 등록부(`FramePassExecutorRegistration`)에서 찾는다. 프레임 패스 종류가 아니거나 등록되지 않은 이름이면 nullptr 입니다. */
        FUNCTION( TestCallable )
        static PassExecutor findPassExecutor( const hashed_string& type );
        /// @brief 실행 원형의 몸통(`<원형>PassExecutor.cpp` 의 특수화 — PassExecutorRegistration.h)만 아래 상태 · 도움 함수를 쓴다. 원형을 더해도 이 헤더는 고치지 않는다.
        template <typename TPass>
        friend struct PassExecutorBody;
        /** @brief 이번 프레임 인스턴스 애니메이션이 도는지입니다(회전 인스턴스 · PSO · 상수 버퍼 · UAV). `InstanceBuffer` 등록과 디스패치가 같은 판정을 본다. */
        bool shouldAnimateInstances() const;
        /** @brief 이번 프레임에 실시간 프로브를 갱신하는가 — 버퍼 등록(`beginFrame`)의 판정이고, 패스 몸통은 등록만 본다(`RenderGraphPassContext::isRegistered`). */
        [[nodiscard]] bool shouldUpdateRealtimeProbes() const;
        /** @brief 뷰 @p view 의 지난 깊이를 이번 프레임에 히스토리로 옮기면 true 입니다(지난 깊이 · 히스토리 · PSO 가 모두 있고 읽는 쪽 — 프레임 HZB · 깊이 충돌 GPU 입자 — 이 있다). */
        bool canCopyDepthHistory( const FrameViewTarget& view ) const;
        /** @brief 뷰 @p view 의 장면 깊이 첨부를 깊이 히스토리 텍스처에 옮길 수 있으면 true 입니다(히스토리 · 복사 PSO · 장면 깊이가 있다 — 지난 깊이인지는 묻지 않는다). */
        bool canCopySceneDepth( const FrameViewTarget& view ) const;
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
        /** @brief 프레임 패스 `HZBBuild` 가 이번 프레임에 뷰 @p view 의 피라미드를 짓는지입니다(가림 판정 켬 · 컬링 능력 · 기록을 버리지 않는 프레임 · 깊이 히스토리 복사). 등록과 짓기가 같은 판정을 본다. */
        bool shouldBuildFrameHZB( const FrameViewTarget& view ) const;

    private:
        IRHIDevice* const& _pDevice; ///< 렌더러의 `_pDevice` 변수를 참조합니다
        FrameRenderState&  _state;
        FramePSOManager&   _psoManager;
        FrameGPUCulling&   _gpuCulling; ///< 이번 프레임의 GPU 컬링 — 자원 등록 · 되읽기를 프레임의 처음 · 끝에서 부르고, 지은 HZB 를 넘긴다
        uint8              _bCullReadbackAfterViews{ SW_FALSE };
        /// @brief 인스턴스 칸을 읽는 마커가 없는 프레임의 마커 투영이 바인딩하는 원소 하나짜리 자리 표시 버퍼입니다. 원소 크기가 셰이더의 `InstanceData` 와 같아야 DX11 이 받는다.
        ///        라이트 버퍼가 없는 프레임의 프로브 갱신도 라이트 칸에 이것을 건다(라이트 수 0 이라 읽지 않는다).
        RHIStructuredBuffer _instancePlaceholder{};
    };
} // namespace sw
