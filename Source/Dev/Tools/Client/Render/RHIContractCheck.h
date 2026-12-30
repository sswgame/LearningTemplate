/**
 * @file RHIContractCheck.h
 * @brief RHI 공통 입구의 계약을 살아 있는 장치에서 확인하는 개발 전용 검사입니다(`RHIContractCheck`). 개발 명령 `gpu.rhicontract` 가 요청한다(`request`).
 * @details 같은 시나리오를 백엔드마다 돌려(`-scenario-backends=all`) 다섯 백엔드가 같은 답을 내는지 본다. 두 몫이다.
 *          - 거절: 틀린 텍스처 모양 · 배열 텍스처 등록 · UAV 로 만들지 않은 텍스처 · 페이지 밖 구간 · 내용 없는 정점 버퍼 · 이중 해제 · 루트 상수 넘침이 같은 로그 ID 로 남는다.
 *          - 그림: 6x1 대상에 그려 되읽는다 — 가위 뒤의 뷰포트가 가위를 되돌리는가, 넘친 루트 상수가 앞 값을 건드리지 않는가, 파이프라인을 바꾼 뒤 같은 번호를 다시 걸면 걸리는가,
 *            64 번째 뒤의 텍스처 칸(에뮬 백엔드의 t64)이 걸리는가.
 *          주 렌더러가 `IRenderFrameValidator` 로 부른다(배포 구성은 짓지 않는다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIPipelineState.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIStructuredBuffer.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureSlot.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHITransferUtil.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IRHICommandList;
    class IRHIDevice;
    class RenderDebugRegistrySubsystem;
    struct RHICompiledGraphicsStages;

    /**
     * @class RHIContractCheck
     * @brief 파일 머리말 참고. `request` 만 게임 스레드가 부르고 나머지는 렌더 스레드에서만 쓴다.
     */
    class RHIContractCheck
    {
    public:
        /**
         * @brief 검사 셰이더를 지금 이 스레드(게임)에서 컴파일해 @p registry 에 요청으로 싣습니다. 컴파일하지 못하면 요청하지 않고 false 입니다(이유는 앞단이 남긴다).
         * @details 렌더 스레드는 실린 스테이지로 PSO 만 만든다 — 렌더 패킷 안에서는 셰이더를 읽거나 컴파일하지 않는다.
         */
        [[nodiscard]] static bool request( const IRHIDevice& device, RenderDebugRegistrySubsystem& registry );
        /** @brief 도착한 그림을 견주어 로그로 남기고, 요청이 있으면 검사 하나를 @p cmd 에 기록합니다. 프레임 업로드 단계 바로 뒤(렌더 패스 · 병렬 기록 밖)에 부른다. */
        void update( IRHICommandList& cmd, IRHIDevice& device, RenderDebugRegistrySubsystem& registry );
        /** @brief 자원을 놓습니다(렌더러가 장치 자원을 놓을 때). 여러 번 불러도 된다. */
        void release( IRHIDevice* pDevice );

    private:
        /** @brief 검사 하나의 진행입니다. */
        ENUM()
        enum class Step : uint8
        {
            Idle,
            Recorded, ///< 그리기를 기록했다 — 그 프레임을 낸 뒤 되읽는다
            Reading,  ///< 되읽기가 도착하기를 기다린다
        };

        [[nodiscard]] bool ensureResources( IRHIDevice& device, const RHICompiledGraphicsStages& stages );
        /** @brief 공통 입구가 거절해야 하는 호출들을 부릅니다. */
        void expectRejections( IRHIDevice& device );
        void recordDraws( IRHICommandList& cmd ) const;
        /** @brief 되읽은 픽셀(RGBA8)을 기대값과 견줍니다. */
        void comparePixels( const vector<uint8>& listByte );
        /** @brief 어긋난 항목이면 오류로 남기고 셉니다. */
        void expect( bool bPassed, const utf8* pWhat );

    private:
        RHITextureSlot                   _target{};
        RHITextureSlot                   _roleTexture{}; ///< 엔진 텍스처 칸에 거는 1x1 텍스처(그릴 때마다 한 색으로 지운다)
        RHIStructuredBuffer              _firstValues{};
        RHIStructuredBuffer              _secondValues{};
        RHIPipelineState                 _firstPipeline{};
        RHIPipelineState                 _secondPipeline{};
        RHITransferUtil::PendingReadback _readback{};
        uint64                           _recordedFrame{ 0 };
        uint32                           _expectCount{ 0 };
        uint32                           _failureCount{ 0 };
        Step                             _step{ Step::Idle };
    };
} // namespace sw
