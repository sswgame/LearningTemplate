/**
 * @file Engine/Renderer/Frame/FrameRendererSubsystem.h
 * @brief 기동 순서에서 FrameRenderer 를 맡는 서브시스템입니다. 렌더러와 GT 쪽 패킷 빌더(씬 스냅샷, 업로드 큐)를 RHI 디바이스에 연결하고 둘을 소유합니다.
 * @details 백엔드 교체로 다시 만들 때는 있는 객체를 그대로 쓰고 디바이스에 매인 설정만 새로 건다. GT 쪽 GPUScene 도 스냅샷의 소유(머티리얼, 인스턴스)를
 *          보관하고 있어 렌더러와 같은 시점에, 디바이스가 살아 있을 때(종료) 해제한다. 소멸은 패킷 빌더(해제 `destroy` 뒤) → 렌더러 순이다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Foundation/Macros.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Asset/Cache/AssetReloadWatch.h"

namespace sw
{
    class FrameRenderer;
    class RenderPipelineAsset;
    struct RenderPipelineRequest;
    class OffscreenSceneRenderers;
    struct GlobalVariableInfo;
    class RenderPacketBuilder;
    class RHISubsystem;

    /**
     * @class FrameRendererSubsystem
     * @brief 렌더러와 패킷 빌더를 디바이스에 연결하는 서브시스템입니다.
     */
    class SW_API FrameRendererSubsystem final : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다(다른 선언의 의존 항목이 이 상수를 가리킨다). */
        static constexpr const utf8* kSubsystemName      = "FrameRenderer";
        static constexpr MemoryTag   kSubsystemMemoryTag = MemoryTag::RenderCPU;

        /** @brief @p frameRenderer 를 넘겨받고(서비스 목록에는 호스트가 이미 등록했다) 패킷 빌더를 만듭니다. @p rhiSubsystem 은 이것보다 오래 산다. */
        FrameRendererSubsystem( unique_ptr<FrameRenderer> frameRenderer, const RHISubsystem& rhiSubsystem );
        ~FrameRendererSubsystem() override;

        FrameRendererSubsystem( const FrameRendererSubsystem& )            = delete;
        FrameRendererSubsystem& operator=( const FrameRendererSubsystem& ) = delete;

        SubsystemInitResult     initializeSubsystem() override;
        void                    shutdownSubsystem() override;
        const utf8*             getSubsystemName() const override { return kSubsystemName; }
        span<const utf8* const> getSubsystemDependencies() const override;
        SubsystemHostMask       getSubsystemHost() const override;
        /** @brief 씬 뷰 보기 모드(씬 뷰 툴바가 바꾼다)를 새 렌더러의 값 Lit 으로 둡니다. 주 출력 모드는 `gv_viewMode` 라 세션이 되돌린다. */
        void resetToolState() override;

        FrameRenderer& getFrameRenderer() const { return *_frameRenderer; }
        /** @brief 화면 밖 씬(미리보기 · 캡처)마다의 렌더러입니다. 주 렌더러의 PSO 캐시를 빌려 쓰므로 주 렌더러보다 먼저 내린다. 렌더 스레드 객체다. */
        OffscreenSceneRenderers& getOffscreenRenderers() const { return *_offscreenRenderers; }
        RenderPacketBuilder&     getPacketBuilder() const { return *_packetBuilder; }
        /**
         * @brief (게임 스레드, 프레임마다) 파이프라인 XML 이 다시 읽혔으면(에디터 핫 리로드 — 공유 캐시의 다시 읽기 횟수) 지금 고른 파이프라인을 새 판으로 다시 고릅니다.
         * @details `_base` 부모를 고쳐도 자식이 함께 다시 읽힌다(에디터의 연쇄 리로드). 렌더 패스 묶음(`_listRenderFeatureRef`)만 고친 것은 파이프라인 파일을 다시 저장해야 따라온다.
         */
        void refreshReloadedPipeline();

    private:
        /** @brief 파이프라인을 고르는 변수(`gv_renderPipeline` · `gv_deferredShading`)가 바뀌면 렌더 스레드에 다시 고르기를 맡깁니다(기다리지 않는다 — `RenderThread::enqueueCommand`). */
        void onPipelineVariableChanged( GlobalVariableInfo* pVariable );
        /** @brief 엔진 설정을 다시 읽었으면(품질 단계 바꾸기) 고른 파이프라인이 달라졌을 때만 다시 고르기를 맡깁니다. */
        void onConfigReloaded( const hashed_string& configTypeName );
        /** @brief (게임 스레드) 읽은 파이프라인 @p pipeline 으로 바꾸기를 렌더 스레드에 맡깁니다(기다리지 않는다). @p change 는 로그에 적을 까닭입니다. */
        void requestPipelineChange( const string& change, const RenderPipelineRequest& pipeline );
        /** @brief (패킷을 실행하는 스레드, 프레임 기록 전) 화면 밖 렌더러를 내리고 주 렌더러의 파이프라인을 @p pipeline(게임 스레드가 읽은 것)으로 바꿉니다. @p change 는 로그에 적을 "변수=값" 입니다. */
        void applyPipelineChange( const string& change, const RenderPipelineRequest& pipeline );

    private:
        unique_ptr<FrameRenderer>           _frameRenderer;
        unique_ptr<OffscreenSceneRenderers> _offscreenRenderers;
        unique_ptr<RenderPacketBuilder>     _packetBuilder;
        const RHISubsystem&                 _rhiSubsystem;
        /** @brief 파이프라인 변수(`gv_renderPipeline` · `gv_deferredShading`) 변경 훅의 구독입니다. 백엔드 교체로 내렸다 세울 때 다시 건다. */
        Subscription _arrPipelineVariableSubscription[2];
        Subscription _configReloadedSubscription; ///< 엔진 설정 다시 읽기(품질 단계) 구독
        /// @brief 게임 스레드가 마지막으로 고른 파이프라인 경로입니다 — 품질 단계가 바뀌었을 때 고른 결과가 달라졌는지 본다(렌더러의 경로는 렌더 스레드가 바꾼다).
        string _chosenPipelinePath;
        /// @brief 파이프라인 공유 캐시의 다시 읽기 횟수를 본 값입니다(`refreshReloadedPipeline`).
        AssetReloadWatch<RenderPipelineAsset> _pipelineReload;
    };
} // namespace sw
