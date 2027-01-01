/**
 * @file IRenderFrameValidator.h
 * @brief 렌더 스레드의 개발 검사를 실행기(`FrameGraphExecutor`)에 붙이는 인터페이스입니다 — 패스 출력 NaN 감시, 주 렌더러는 메시 정점 대조 · RHI 계약 · 그래프 밖 버퍼 읽기까지입니다.
 * @details 장치 자원(카운터 버퍼 · 되읽기)을 쥐어 실행기마다 하나씩 만든다. 이미지에 하나만 거는 `DevCallTable` 이 아니라 만들기 함수를 거는 까닭이다.
 *          프레임 기록 · 통계는 자원이 없어 표의 `IRenderFrameSink` 로 간다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    class GPUScene;
    class FramePSOManager;
    class IRHICommandList;
    class IRHIDevice;
    class RenderGraphImportedResourceTable;
    class RenderPSOCache;
    class TransientAttachmentPool;
    struct ComputePipeline;
    struct RenderGraphExecutionContext;
    struct RenderGraphPassDesc;
    struct RenderTargetInfo;

    /**
     * @class IRenderFrameValidator
     * @brief 실행기 하나가 드는 개발 검사입니다. 렌더 스레드에서만 부른다.
     * @details 구현은 개발 도구(`Dev/Tools/Client/Render`)가 정적 등록자(`AutoRegister`)로 만들기 함수를 건다. 배포 구성 · 전용 서버는 그 소스를 짓지 않아 `create` 가 nullptr 이고,
     *          실행기는 아무것도 부르지 않는다. 언리얼 Gameplay Debugger 처럼 디버그 구현이 따로 된 모듈에 있다.
     */
    class SW_API IRenderFrameValidator
    {
    public:
        virtual ~IRenderFrameValidator() = default;

        /** @brief 프레임 업로드 단계 바로 뒤(렌더 패스 · 병렬 기록 밖)입니다. 정점 대조 · RHI 계약 검사가 요청을 꺼내 @p cmd 에 기록한다. 주 렌더러만 부른다. */
        virtual void recordAfterFrameUploads( IRHICommandList& cmd, IRHIDevice& device, const GPUScene& scene ) = 0;
        /** @brief 모든 뷰를 낸 뒤, 비동기 컴퓨트를 조인한 다음의 프레임 끝입니다. 버퍼 보기가 프레임 그래프가 둔 접근에서 읽고 되돌린다. 주 렌더러만 부른다. */
        virtual void recordAfterFrameGraph( IRHICommandList& cmd, IRHIDevice* pDevice, const RenderGraphImportedResourceTable& table, const RenderGraphExecutionContext& context, RenderPSOCache& psoCache ) = 0;
        /**
         * @brief 패스 출력 NaN · Inf 감시(`-gv_nanCheck`, 언리얼 `r.CheckNaN`)의 카운터 · 되읽기를 만듭니다(렌더러가 장치 자원을 만들 때와 정책이 바뀔 때). 정책이 끄면 만든 것을 놓고 true 다.
         * @return 켜졌고 쓸 수 있는 백엔드인데 만들지 못하면 false 입니다(이유는 로그).
         */
        [[nodiscard]] virtual bool initializeNanCheck( IRHIDevice* pDevice ) = 0;
        /** @brief NaN 감시가 켜져 카운터가 갖춰졌는가. */
        [[nodiscard]] virtual bool isNanCheckActive() const = 0;
        /** @brief 그래프가 끝난 뒤 @p listPass 의 부동소수 컬러 출력(@p pool 의 첨부)을 @p pipeline(`NanCheck`)으로 훑고 카운터 되읽기를 요청합니다. 자기 명령 리스트로 낸다. */
        virtual void recordNanCheck( IRHIDevice& device, const vector<RenderGraphPassDesc>& listPass, const TransientAttachmentPool& pool, const ComputePipeline& pipeline ) = 0;
        /** @brief 도착한 NaN 카운터 사본을 읽어 늘어난 출력을 로그로 냅니다(프레임 그래프 앞). */
        virtual void pollNanCheck() = 0;
        /**
         * @brief 주 시점을 기록하기 바로 앞(렌더 스레드)입니다. @p pPass 의 컬러 출력(@p pool 의 첨부)과 스텐실을 담을 사본을 갖춥니다. 스텐실을 옮기는 PSO 는 @p psoManager 에 청한다. nullptr 이면(고른 패스가 없거나 이번 프레임에 돌지 않는다) 앞 사본을 놓습니다.
         * @details 프레임 끝의 첨부는 뒤 패스가 덧그렸거나 나눠 쓰는 다른 첨부가 덮었다. 패스가 낸 그대로를 보려면 패스 직후에 떠야 한다(RenderDoc 의 패스별 출력, 언리얼 VisualizeTexture 의 `이름@번호`).
         */
        virtual void preparePassCapture( IRHIDevice& device, FramePSOManager& psoManager, const RenderGraphPassDesc* pPass, const TransientAttachmentPool& pool ) = 0;
        /** @brief 그 패스를 기록한 바로 뒤입니다. 렌더 패스를 닫고 부른다. 기록 워커가 부르므로 갖춘 사본을 읽기만 한다. */
        virtual void recordPassCapture( IRHICommandList& cmd ) const = 0;
        /**
         * @brief 주 시점 첨부 목록을 렌더 타깃 창 우편함에 싣습니다 — 패스의 생산자 · 소비자 · 수명을 붙이고 이름순으로 정렬한다. 주 렌더러가 첨부를 만들거나 다시 가리킬 때만 부른다.
         * @param listPassDisabled @p listPass 순서로 이번 프레임에 비활성이면 1(`FrameViewTarget::_listPassDisabled`)
         * @param presented 화면에 나가는 첨부(꺼진 효과의 출력이면 그 원본으로 푼 이름)
         * @param listExtraTarget 패스가 아닌 그래프 밖 출력(HDR 표시 인코딩의 장면 · UI RT) — 그대로 싣는다
         */
        virtual void publishRenderTargets( const TransientAttachmentPool& pool, const vector<RenderGraphPassDesc>& listPass, const vector<uint8>& listPassDisabled, const hashed_string& presented,
                                           vector<RenderTargetInfo> listExtraTarget ) = 0;
        /** @brief 실은 목록을 비웁니다. 주 렌더러가 첨부를 놓기 바로 앞에 부른다 — 놓는 도중에 UI 가 죽은 핸들을 집어 가면 안 된다. */
        virtual void clearRenderTargets() = 0;
        /**
         * @brief 렌더 스레드 프레임 끝(endFrame 뒤 — 그 프레임이 그린 내용이 들어 있다)입니다. 렌더 타깃 창의 CPU 읽기 요청과 `gpu.inspect` 의 첨부 값 덤프를 처리한다.
         * @details 렌더 타깃 읽기는 기다리지 않는 전송(다음 프레임들이 폴링), 픽셀 덤프는 개발 명령 한 번에 한 번 GPU 를 기다린다.
         */
        virtual void serviceAfterFrameEnd( IRHIDevice& device ) = 0;
        /** @brief 진행 중인 렌더 타깃 읽기의 전송 티켓을 버립니다 — 장치보다 오래 살지 않게 렌더 스레드를 멈출 때 부른다. */
        virtual void discardRenderTargetRead() = 0;
        /** @brief 장치 자원을 놓습니다(렌더러가 장치 자원을 놓을 때). 여러 번 불러도 된다. */
        virtual void release( IRHIDevice* pDevice ) = 0;

        /** @brief 만드는 함수입니다(등록 칸에 거는 값). */
        using Factory = unique_ptr<IRenderFrameValidator> ( * )();
        /** @brief 걸린 만들기 함수로 하나 만듭니다. 걸린 것이 없으면(배포 · 전용 서버) nullptr 입니다. */
        [[nodiscard]] static unique_ptr<IRenderFrameValidator> create();

        /** @brief 개발 도구가 정적 객체로 만들기 함수를 겁니다 — 공통 틀 `StaticAutoRegister` 라 건 이미지가 내려가면 뗀다. */
        using AutoRegister = SubscribeAutoRegister<IRenderFrameValidator, Factory>;

    private:
        friend AutoRegister;

        /** @brief 만들기 함수를 걸고 그 걸기를 소유하는 구독을 돌려줍니다(정적 등록자가 든다). 이미 다른 것이 걸려 있으면 공용 거절 로그를 남기고 빈 구독입니다(이미지에 하나다). */
        [[nodiscard]] static Subscription subscribe( Factory factory );
    };
} // namespace sw
