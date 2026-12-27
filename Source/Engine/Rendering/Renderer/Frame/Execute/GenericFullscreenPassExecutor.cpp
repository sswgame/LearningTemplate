/**
 * @file GenericFullscreenPassExecutor.cpp
 * @brief 일반 풀스크린 실행 원형입니다 — 원형 이름을 적지 않은 `GenericFullscreen` 종류(SSAO · 블룸 · 외곽선 · 대기 LUT 등)가 모두 이 원형으로 돈다.
 * @details 선언이 곧 바인딩이다. 입력은 역할 이름으로 모두 걸고 타깃은 선언한 첫 컬러 출력이다(계약 `RenderPassInputSignature` 가 로드 때 같은 목록을 검사했다).
 *          새 포스트 패스는 패스 종류 표의 한 줄로 여기를 탄다. 이 뷰에서 빠진 패스 · 컴퓨트 구현은 앞 단계가 거른다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/Renderer/Frame/Execute/FrameRecorder.h"
#include "Engine/Rendering/Renderer/Frame/Execute/PassExecutorRegistration.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"

namespace sw
{
    namespace
    {
        struct GenericFullscreenPassExecutor; ///< 이 파일 원형의 열쇠 형식입니다(`PassExecutorBody` 의 특수화 인자 — PassExecutorRegistration.h)
    } // namespace

    /** @brief 일반 풀스크린 원형의 몸통입니다. 실행기의 기록 면을 쓴다. */
    template <>
    struct PassExecutorBody<GenericFullscreenPassExecutor>
    {
        static void executeGenericFullscreenPass( const ViewPassExecuteContext& input )
        {
            FrameRecorder& recorder = input._recorder;
            if ( recorder.prepareGenericFullscreenPass( input ) == false )
                return;
            // PSO 가 0 이어도 첫 사용의 Clear 로 출력을 연다. 클리어 색은 타깃 첨부의 선언이다(SSAO 의 흰색 = 가림 없음도 AOColor 선언에 있다).
            recorder.executeFullscreenInto( input._context, recorder._psoManager.getPassPSO( input._passDesc ), input._listDeclaredColor[0]._attachment );
        }
    };

    namespace
    {
        const ViewPassExecutorRegistration s_genericFullscreenExecutor{ ViewPassExecuteContext::kGenericFullscreenExecutor._pName, &PassExecutorBody<GenericFullscreenPassExecutor>::executeGenericFullscreenPass };
    } // namespace
} // namespace sw
