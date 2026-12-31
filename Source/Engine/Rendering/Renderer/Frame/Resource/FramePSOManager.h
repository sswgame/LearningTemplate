/**
 * @file FramePSOManager.h
 * @brief 렌더러 하나가 쓰는 PSO 를 만들고 찾는 자리입니다 — 엔진 패스 PSO, 출력(Present · Canvas · RCAS) 포맷 변형, 머티리얼 · 보기 모드 · 컬 반전 변형, 입자 · 쿠키 아틀라스 · 확장 프로그램 PSO.
 * @details `FrameRenderer` 가 소유하고 패스 실행 · 드로우가 조회만 합니다. 만드는 일은 모두 기록 전(셋업)이고, 기록 중에는 찾기만 합니다(패스가 병렬로 기록된다).
 *          저장소는 `RenderPSOCache` 이고, 미리보기 씬 렌더러는 주 렌더러의 저장소를 빌려 씁니다(`shareCache`).
 *          언리얼의 `FGraphicsPipelineStateInitializer` 를 패스 · 머티리얼 · 뷰 모드로 조립하는 `FMeshPassProcessor` 와 PSO 캐시 자리를 한데 모은 것이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineStateDesc.h"
#include "Engine/Rendering/Graphics/View/RenderViewMode.h"
#include "Engine/Rendering/Renderer/Frame/Resource/RenderPSOCache.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct ExtensionProgramDesc;
    struct RenderGraphPassDesc;
    struct RenderPassTypeKey;
    struct RHICapabilities;
    struct ShaderCompileDesc;

    class GPUScene;
    struct RenderFrameSettings;
    class IRHIDevice;
    class Material;
    class MaterialCache;
    struct RHIStructuredBuffer;
    class RenderPipelineAsset;
    class ShaderBindingLayout;

    /**
     * @class FramePSOManager
     * @brief 렌더러 하나의 PSO 를 만드는 정책(셋업에서만 · 비동기 빌더 · 변형 키)과 그 저장소를 가집니다.
     * @details 디바이스 · 파이프라인 에셋(패스 서술 · 첨부 포맷) · GPUScene(퍼뮤테이션 · 배치)은 렌더러의 것을 읽기만 한다.
     */
    REFLECT( DevReflect )
    class SW_API FramePSOManager
    {
    public:
        REFLECT_BODY( DevReflect );
        /**
         * @struct PassPSOEnvironment
         * @brief 패스 PSO 의 목록과 define 을 정하는 진단 정책입니다. 실행 중에 바뀌므로(콘솔 · 시나리오) 저장소는 어느 값으로 지었는지 적어 둔다.
         */
        struct PassPSOEnvironment
        {
            bool _bGPUMessages{ false }; ///< 모든 패스가 셰이더 메시지 변형이다(`GPUMessageChannel::isRequested`) — 바뀌면 패스 PSO 를 모두 다시 짓는다
            bool _bNanCheck{ false };    ///< 진단 패스 `NanCheck` 의 PSO 가 있다 — 바뀌면 빠진 것만 짓는다

            /** @brief 지금 정책입니다(`RenderDiagnostics::get`). */
            [[nodiscard]] static PassPSOEnvironment capture();
            [[nodiscard]] bool                      isSameAs( const PassPSOEnvironment& other ) const { return _bGPUMessages == other._bGPUMessages && _bNanCheck == other._bNanCheck; }
        };
        /** @struct PassPSORequest @brief 미리 지을 패스 PSO 의 범위입니다(`beginPassPSOs`). 저장소에 빠진 것은 늘 든다. */
        struct PassPSORequest
        {
            shared_ptr<const RenderPipelineAsset> _pPipeline{};          ///< 지을 파이프라인(바꾸기면 바꿀 것, 아니면 지금 것)
            vector<string>                        _listShaderPath{};     ///< 다시 컴파일한 셰이더 — 이것을 쓰는 PSO 는 있어도 다시 짓는다
            bool                                  _bRebuildAll{ false }; ///< 있는 것도 모두 짓는다(저장소를 비우고 갈아 끼울 때)
        };
        /** @brief 함께 짓고 함께 갈아 끼우는 패스 PSO 묶음입니다(`FramePSOManager.cpp` 만 안다). */
        struct PassPSOBatch;
        /** @enum PassPSOBatchState @brief 묶음의 앞단이 섰는지입니다(`getPassPSOBatchState`). */
        ENUM()
        enum class PassPSOBatchState : uint8
        {
            Preparing = 0, ///< 워커가 앞단을 짓는 중이다
            Ready,         ///< 모두 섰다 — `createPassPSOs` 에 넘긴다
            Outdated,      ///< 섰지만 그 사이 셰이더 메시지 정책이 바뀌었다 — 버리고 다시 짓는다
        };

        /**
         * @brief 렌더러의 디바이스 변수 · 파이프라인 에셋 · GPUScene 을 읽는 관리자를 만듭니다. 셋은 이 관리자보다 오래 산다(렌더러의 멤버).
         * @details 디바이스는 렌더러의 `_pDevice` 변수를 참조한다(`FrameGraphExecutor` 와 같다) — 렌더러가 디바이스를 바꿀 때 따로 알릴 일이 없다.
         */
        FramePSOManager( IRHIDevice* const& pDevice, const RenderPipelineAsset& pipeline, const GPUScene& gpuScene, const RenderFrameSettings& frameSettings );
        ~FramePSOManager();
        FramePSOManager( const FramePSOManager& )            = delete;
        FramePSOManager& operator=( const FramePSOManager& ) = delete;

        /**
         * @brief @p owner 의 저장소를 빌려 씁니다(미리보기 씬 렌더러). 해제 · 레이아웃 무효화는 소유자만 합니다.
         * @details 미리보기 씬은 주 렌더러와 같은 디바이스 · 파이프라인 XML 로 그리므로 PSO 가 같다. 나눠 두면 창을 열 때마다 엔진 PSO 를 모두 다시 만들어 첫 프레임이 끊긴다.
         */
        void shareCache( FramePSOManager& owner );
        /** @brief 이 관리자가 저장소를 소유하면 true 입니다(빌려 쓰면 false). */
        bool hasOwnCache() const;
        /** @brief 지금 쓰는 저장소입니다(소유하거나 빌린 것). 캔버스 렌더러가 출력 PSO 를 찾을 때 씁니다. */
        RenderPSOCache& getCache();

        /**
         * @brief 엔진 슬롯 PSO(패스 종류 표를 enum 순서로), 파이프라인 패스 PSO(패스 이름이 열쇠), 출력 패스의 포맷별 변형 가운데 저장소에 없는 것을 이 자리에서 짓습니다. 셰이더 컴파일을 기다린다 —
         *        기동과 제 파이프라인을 가진 캡처 렌더러만 쓴다. 렌더 패킷 안에서는 `beginPassPSOs` 로 미리 짓고 옛 PSO 로 그린다.
         * @details 저장소를 빌려 쓰는 관리자(미리보기)는 아무것도 만들지 않고 패스마다의 PSO 주인만 정한다 — 같은 파이프라인일 때만 빌려 쓰고, 소유자가 이미 다 만들었다.
         *          출력 패스 PSO 를 하나라도 못 만들면 멈춘다(`FatalFormat::reportFatalError`) — 화면에 낼 수 없고 다른 PSO 로 대신하지 않는다.
         *          셰이더 핫 리로드 뒤의 다시 만들기는 다르다: 만들지 못한 칸에는 리로드 앞의 PSO 를 되돌려 계속 그리고(`RenderPSOCache::restore*PSO`), 출력 패스도 멈추지 않는다.
         *          그래픽스 · 컴퓨트 패스는 desc 를 먼저 모아 앞단을 워커가 나눠 짓고(`PreparedGraphicsPSO`), PSO 는 이 스레드가 차례로 만든다(백엔드 교체 뒤 셋업이 이 길을 다시 탄다).
         */
        void createPassPSOs();
        /**
         * @brief 패스 PSO 의 서술을 모아 앞단(셰이더 컴파일 · 레이아웃)을 워커에 맡기고 묶음을 돌려줍니다. 기다리지 않는다(결정적 실행과 작업 풀이 없는 곳은 이 자리에서 끝낸다).
         * @details 저장소는 건드리지 않는다 — 묶음이 설 때까지 지금 PSO 로 그린다. 저장소의 소유자만 렌더 스레드에서 부른다. 디바이스나 파이프라인이 없으면 nullptr 이다.
         *          @p request 의 셰이더는 레이아웃 캐시에서 먼저 뺀다 — 워커가 새 레이아웃을 집는다. 디바이스를 놓기 전에 `waitPassPSOs` 로 기다린다.
         */
        [[nodiscard]] shared_ptr<PassPSOBatch> beginPassPSOs( PassPSORequest request );
        /** @brief 묶음의 앞단이 섰는지입니다(기다리지 않는다). */
        [[nodiscard]] PassPSOBatchState getPassPSOBatchState( const PassPSOBatch& batch ) const;
        /** @brief 묶음의 앞단이 모두 설 때까지 기다립니다. 디바이스를 놓거나 기다려야 하는 실행(결정적 실행 · 렌더 스레드 없음)만 부른다. */
        void waitPassPSOs( const PassPSOBatch& batch ) const;
        /** @brief 앞단이 선 묶음으로 저장소의 빈 칸을 채웁니다(드라이버 생성만 — 셰이더를 컴파일하지 않는다). 기록 전에 렌더 스레드가 부르고, 갈아 끼울 칸은 먼저 비운다(`releasePSOs` · `onShaderRecompiled`). */
        void createPassPSOs( PassPSOBatch& batch );
        /**
         * @brief 출력 패스(Present · Canvas · RCAS · 직접 그리는 톤맵)와 HDR 화면 출력 패스의 PSO 를 지금 백버퍼 포맷 · 모니터 능력에 맞춥니다. 있는 것은 그대로 둔다.
         * @details 셋업이 들고 있는 앞단에서 만들어 셰이더를 컴파일하지 않는다 — 백버퍼 포맷은 프레임 사이에 바뀌고 그 프레임에 PSO 가 있어야 한다(`findOutputPSO` 가 멈춘다).
         */
        void createOutputPSOs();
        /** @brief 저장소의 패스 PSO 를 지은 진단 정책입니다. 빌려 쓰는 관리자는 소유자의 값이다. */
        const PassPSOEnvironment& getPassEnvironment() const;
        /** @brief 소유한 저장소의 PSO · 레이아웃을 놓고 빌더 스레드를 합류합니다. 디바이스를 놓기 전에 부른다. 빌린 저장소는 놓지 않습니다(소유자의 몫). 디바이스가 없으면 핸들만 잊습니다. */
        void release();
        /** @brief `release` 와 같되 빌더 스레드를 기다리지 않습니다(`RenderPSOCache::releasePSOs`) — 파이프라인 · 패스 자원을 갈아 끼우는 프레임이 쓴다. */
        void releasePSOs();
        /** @brief 셰이더 핫 리로드 — 소유한 저장소에서 그 셰이더를 쓰는 PSO 만 칸에서 빼 맡아 두고 레이아웃을 버립니다(`RenderPSOCache::invalidatePSOsUsingShader`). 다시 채우기는 `createPassPSOs` 입니다. */
        void onShaderRecompiled( string_view shaderPath );

        /**
         * @brief 패스 타입에 해당하는 PSO 입니다. 없으면 0 입니다. 프레임 패스(`RenderPassTypeInfo::isFramePass`)는 이 파이프라인이 선언하지 않았으면 0 입니다.
         * @details 파이프라인이 선언한 그래픽스 뷰 패스 종류면 그 종류의 첫 패스 PSO 다(`getPassPSO`) — 종류로만 묻는 쪽(비 가림 · 입자 원본 · 셋업 로그)의 자리다.
         *          패스를 실행하는 쪽은 `getPassPSO` 로 자기 패스의 것을 받는다(같은 종류가 여럿이면 둘째 패스의 PSO 가 다르다).
         *          열쇠는 `RenderPassTypeKey` 다 — 글자 상수는 해시가 컴파일 때 정해져 프레임마다 intern 하지 않는다(`getComputePSO` · `findOutputPSO` 도 같다).
         */
        RHIPipelineStateHandle getEnginePSO( RenderPassTypeKey passType ) const;
        /**
         * @brief 파이프라인 그래픽스 패스 @p pass(이 파이프라인 `_listPass` 의 원소)의 PSO 입니다. 없으면(만들지 않은 종류 · 실패 · 다른 파이프라인의 서술) 0 입니다.
         * @details 열쇠는 패스 이름이다(`RenderGraphPassDesc::_name`). 서술 · 머티리얼 필터가 앞 패스와 같으면 그 패스의 PSO 를 함께 쓴다.
         *          컴퓨트 패스는 `findPipelineComputePSO` 다.
         */
        RHIPipelineStateHandle getPassPSO( const RenderGraphPassDesc& pass ) const;
        /**
         * @brief 컴퓨트 패스 타입의 엔진 PSO 와 그 PSO 에서 풀어 둔 매개변수 표입니다(`ComputeShaderParameters::apply` 가 받는다). 없으면 빈 값입니다. 프레임 패스 규칙은 `getEnginePSO` 와 같다.
         */
        ComputePipeline getComputePSO( RenderPassTypeKey passType ) const;
        /** @brief 파이프라인 컴퓨트 패스(`Compute` · 풀스크린 패스의 컴퓨트 구현) @p passName 의 PSO 와 매개변수 표입니다. 없으면 빈 값입니다. */
        ComputePipeline findPipelineComputePSO( const hashed_string& passName ) const;
        /**
         * @brief 주 출력에 그리는 패스(Present, Canvas, RCAS)의 PSO 를 대상 포맷별로 찾습니다.
         * @details 조회만 한다. 패스 실행(태스크 워커) 중에 불리므로 없다고 만들면 안 된다. 셋업에 없는 포맷이면 대신 그리지 않고 멈춘다(`FatalFormat::reportFatalError`) —
         *          돌려준 PSO 는 0 이 아니다. 언리얼이 PSO 초기화자의 RenderTargetFormats 를 바인딩된 타깃에서 뽑아 PSO 캐시 키로 삼는 것과 같다.
         */
        RHIPipelineStateHandle findOutputPSO( RenderPassTypeKey passType, RHIFormat targetFormat ) const;

        /** @brief 서술체 지문 @p descHash(`RHIPipelineStateDesc::computeHash`)의 PSO 상태와 그릴 핸들입니다(조회만, `RenderPSOCache::findGlobalPSO`). */
        [[nodiscard]] RenderPSOCache::PSOLookup findGlobalPSO( uint64 descHash ) const;
        /**
         * @brief 서술 @p desc 의 PSO 를 찾고, 처음 보는 서술이면 빌더 스레드에 생성을 맡깁니다(기다리지 않는다, 키 = 서술체 지문). 서술은 그 기능이 짓는다 — 쿠키 아틀라스
         *        (`LightCookieAtlas::ensurePSO`) · 층 굽기(`TextureLayerBakeRequest::makePSODesc`) · 확장 프로그램(`ExtensionProgramDesc::makePSODesc`). 언리얼처럼 기능이 PSO 서술을 들고 저장소는 서술만 받는다.
         * @details 부르는 쪽은 `_pso` 가 0 이면 이번 프레임에 그리지 않는다. `_state` 가 `Pending` 이면 만드는 중이라 다음 프레임에 다시 청하고, `Failed` 면 까닭은 로그에 남았다. 핫 리로드로
         *          다시 만드는 동안은 `Pending` 이면서 옛 PSO 를 준다. 처음 쓰는 프레임이 비지 않게 하려면 `warmGlobalPSOs` 로 미리 맡긴다.
         *          결정적 실행은 이 자리에서 끝내 `Pending` 을 돌려주지 않는다(프레임 결과가 컴파일 시간에 달리지 않게). 렌더 스레드가 셋업 · 프레임 프리패스에서만 부른다.
         * @param pPurpose 실패 로그에 적을 쓰임(예: "2D light cookie atlas")입니다. 문자열 리터럴만 넘긴다.
         */
        [[nodiscard]] RenderPSOCache::PSOLookup requestGlobalPSO( const RHIPipelineStateDesc& desc, const utf8* pPurpose );
        /**
         * @brief 앞으로 쓸 서술들의 생성을 빌더 스레드에 미리 맡깁니다(셋업 — 언리얼 PSO 프리캐시). 이미 있거나 만드는 중인 것은 건너뛰고, `takePendingGlobalPSOCount` 에 세지 않습니다(이번 프레임의 그림에 빠진 것이 아니다).
         * @param pPurpose 실패 로그에 적을 쓰임입니다(`requestGlobalPSO` 와 같다).
         */
        void warmGlobalPSOs( const vector<RHIPipelineStateDesc>& listDesc, const utf8* pPurpose );
        /** @brief 앞서 부른 뒤로 `Pending` 을 받은 `requestGlobalPSO` 수를 돌려주고 0 으로 되돌립니다. 0 이 아니면 그 프레임은 그릴 것이 빠졌다 — 캡처가 기다린다(`FrameRenderer::getLastPendingPSOBatchCount`). */
        [[nodiscard]] uint32 takePendingGlobalPSOCount();

        /**
         * @brief 이번 프레임의 배치들이 쓸 머티리얼 퍼뮤테이션 PSO 를 기록 시작 전에 모두 만들어 둡니다.
         * @param viewModeMask 이번 프레임에 그리는 뷰들의 보기 모드 비트 집합(`FrameRenderer::collectFrameViewModeMask`)
         */
        void ensureMaterialPSOs( uint32 viewModeMask );
        /**
         * @brief 고정한 머티리얼(`MaterialCache::pinAsset` — 프리로드 세트)의 PSO 를 기록 시작 전에 미리 만듭니다. 주 렌더러만 부릅니다.
         * @details 아직 씬에 없는 머티리얼(다음 레벨 · 컷에 나올 것)만 이 길로 데운다 — 그 머티리얼이 씬에 들어오는 프레임에 DX12 PSO 생성 히치가 없게.
         */
        void warmPinnedMaterialPSOs( MaterialCache& pinnedMaterials, uint32 viewModeMask );
        /** @brief 빌더가 끝낸 머티리얼 변형 · 코드 PSO 를 저장소에 합칩니다(드라이버 생성을 렌더 스레드가 하는 길이면 앞단이 선 것을 이 자리에서 만든다). 프레임 첫머리(핸들을 청하기 전)에 부릅니다. */
        void pollMaterialPSOBuilds();
        /** @brief 결정적 실행이면 이번 프레임에 청한 변형을 기다려 모두 끝냅니다(결과가 컴파일 시간에 달리지 않게). 평소 실행은 아무것도 하지 않는다 — 다음 프레임의 `pollMaterialPSOBuilds` 가 합친다. */
        void finishFrameMaterialPSOs();
        /** @brief 이번 프레임의 (배치 변형 조건, 패스 PSO, 보기 모드) → PSO 표를 짓습니다. `ensureMaterialPSOs` 와 `finishFrameMaterialPSOs` 뒤, 기록 전에 한 번 부릅니다. */
        void populateBatchPSOTable( uint32 viewModeMask );
        /**
         * @brief 그리기 하나의 표 줄을 찾습니다 — 배치 b 의 PSO 는 `pOutPSO[ outListVariant[ b ] ]` 다. 이번 프레임 표에 없는 그리기(엔진 패스 PSO 가 아니거나 모으지 않은 보기 모드)면 false 입니다.
         * @details 기록 전에 풀어 둔 값이라 잠금이 없다 — 드로우가 배치마다 저장소를 물으면 병렬 기록의 스레드가 뮤텍스 하나를 배치 × 패스만큼 다툰다(언리얼은 메시 드로우 커맨드가 PSO 번호를 들고 있다).
         */
        [[nodiscard]] bool tryGetBatchPSORow( RHIPipelineStateHandle passPSO, bool bTransparentBatch, RenderViewMode viewMode, const GPUMeshBatchPSO*& pOutPSO,
                                              span<const uint32>& outListVariant ) const;

    private:
        /** @brief 패스의 렌더 상태를 @p desc 에 정합니다. 서술(@p pPassDesc)이 있으면 XML 값 그대로이고(대신 그리는 슬롯은 깊이를 쓰지 않고 LessEqual 로 견준다), 없으면 표의 값입니다. */
        FUNCTION( TestCallable )
        static void applyPassRenderState( RHIPipelineStateDesc& desc, const hashed_string& passType, const RenderGraphPassDesc* pPassDesc );

    private:
        struct Impl;
        unique_ptr<Impl> _impl; ///< 저장소 · 엔진 패스 PSO · 머티리얼 변형(`MaterialPSOVariantManager`)(이 파일만 안다 — 언리얼 `TPimplPtr`). 데이터와 도움 함수만 숨기고 공개 함수 몸통은 바깥 클래스에 한 번 적는다
    };
} // namespace sw
