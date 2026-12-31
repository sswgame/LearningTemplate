/**
 * @file FullscreenOverOutputPassExecutor.cpp
 * @brief 출력 위에 그리는 풀스크린 실행 원형입니다(TAA · 화면 왜곡 적용) — 선언 입력을 걸고 첫 컬러 출력 위에(Load) 삼각형 하나를 그린다.
 * @details 이 뷰에서 빠진 패스는 셋업이 출력 이름을 원본에 이었다(`applyViewPassSelection` — 후처리를 끈 뷰의 TAA, 왜곡 없는 뷰의 적용). 기록하지 않고 TAA 기록도 건드리지 않는다.
 *          다시 켠 첫 프레임은 기록을 버린다(`FrameViewHistoryIdleRule::Discard`). 일반 풀스크린 원형과 같은 규칙이다.
 *          TAA 기록(버리는 프레임은 이번 원본)은 실행의 공통 단계가 기록 칸에 걸었고(`FrameGraphExecutor::bindOutputHistory`) 패스 끝에 복사한다(`copyOutputHistories`).
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Renderer/Frame/Execute/FrameGraphExecutor.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"

namespace sw
{
    namespace
    {
        struct FullscreenOverOutputPassExecutor; ///< 이 파일 원형의 열쇠 형식입니다(`PassExecutorBody` 의 특수화 인자 — PassExecutorRegistration.h)
    } // namespace

    /** @brief 출력 위 풀스크린 원형의 몸통입니다. 실행기의 기록 면을 쓴다. */
    template <>
    struct PassExecutorBody<FullscreenOverOutputPassExecutor>
    {
        static void executeFullscreenOverOutputPass( const ViewPassExecuteContext& input )
        {
            FrameGraphExecutor& executor = input._executor;
            if ( input._context._pView->_transientPool.isForwarded( input._listDeclaredColor[0]._attachment ) )
                return;
            // PSO 가 없으면(셋업이 알렸다) 원본을 복사해 넘기지 않고 그리지도 않는다.
            executor.executeFullscreenOverOutput( input, executor._psoManager.getPassPSO( input._passDesc ) );
        }

        static inline const ViewPassExecutorRegistration s_fullscreenOverOutputExecutor{ "FullscreenOverOutput", &PassExecutorBody<FullscreenOverOutputPassExecutor>::executeFullscreenOverOutputPass };
    };
} // namespace sw
