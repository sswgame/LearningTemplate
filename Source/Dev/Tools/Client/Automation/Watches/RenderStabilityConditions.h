/**
 * @file RenderStabilityConditions.h
 * @brief 사진 앞 렌더 정착 조건의 판정입니다 — 주 렌더러가 올린 정착 값(`RenderConvergenceSample`)과 문턱을 견줘 해당 없음 · 준비됨 · 진행 중을 가릅니다.
 * @details 조건 등록과 문턱은 `RenderStabilityWatches.cpp` 가 든다. 여기는 표본과 문턱만 보는 순수 함수라 단위 테스트가 바로 부른다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    struct RenderConvergenceSample;

    class AutomationReadiness;

    /** @struct RenderStabilityConditions @brief 렌더 정착 조건 다섯의 판정입니다(파일 머리말). 상태가 없다. */
    struct SW_DEV_TOOLS_API RenderStabilityConditions
    {
        /**
         * @brief TAA 정착 조건(`RenderTemporalAccumulation`)입니다 — TAA 를 돌리지 않으면 해당 없음, 카메라 정지 프레임이 @p minStillFrames 이상이고 지터가 바퀴의 처음(위상 0)이면 준비됨,
         *        아니면 진행 중(진척은 정지 프레임 수).
         * @details 카메라가 계속 움직이면 진척이 0 에 머물러 정지 시한(`_stallFrames`)에 진다 — 움직이는 카메라는 `stability="Assets"` 로 찍는다.
         *          위상을 맞추는 까닭: 수렴한 TAA 출력도 마지막 몇 표본의 자리에 따라 가장자리가 조금씩 다르다. 다른 조건(에셋 · 노출)이 늦게 서서 놓는 프레임이 밀려도
         *          사진은 늘 같은 위상에서 찍힌다(언리얼 자동화 스크린샷은 `r.Test.FreezeTemporalSequences` 로 지터를 멈춘다 — 여기서는 TAA 를 그대로 두고 위상을 맞춘다).
         */
        [[nodiscard]] static AutomationReadiness evaluateTemporalAccumulation( const RenderConvergenceSample& sample, uint32 minStillFrames );
        /** @brief 노출 정착 조건(`RenderAutoExposure`)입니다 — 노출을 재지 않으면 해당 없음, 오차 상한이 @p maxErrorEv 이하면 준비됨, 아니면 진행 중(진척은 오차 상한의 비트). */
        [[nodiscard]] static AutomationReadiness evaluateAutoExposure( const RenderConvergenceSample& sample, float32 maxErrorEv );
        /** @brief 실시간 GI 정착 조건(`RenderRealtimeGI`)입니다 — 실시간 볼륨을 갱신하지 않으면 해당 없음, 오차가 @p maxError 이하면 준비됨, 아니면 진행 중(진척은 쌓인 프레임 수). */
        [[nodiscard]] static AutomationReadiness evaluateRealtimeGI( const RenderConvergenceSample& sample, float32 maxError );
        /**
         * @brief 기록 수렴 조건(`RenderHistoryConvergence`)입니다 — 고정 비율 기록을 쌓지 않으면 해당 없음, 첫 표본의 남은 몫(최대)이 @p maxShare 이하면 준비됨, 아니면 진행 중(진척은 쌓은 프레임 수).
         * @details 렌더 정착이 기록을 버리므로(`restartViewHistory`) 사진 앞에 볼륨 구름(비율 0.93) · froxel(0.9) 기록이 다시 모일 때까지 기다린다. TAA 조건의 정지 프레임 16 으로는 첫 표본이 31 % · 18 % 남는다.
         *          기법마다 조건을 두지 않는다 — 기록 비율만 기록에 적으면 이 조건이 본다(`FrameGraphExecutor::declarePassHistoryWeight`).
         */
        [[nodiscard]] static AutomationReadiness evaluateHistoryConvergence( const RenderConvergenceSample& sample, float32 maxShare );
        /**
         * @brief 추가 뷰 정착 조건(`RenderExtraViewDraw`)입니다 — 그리라는 요청을 받은 추가 뷰가 모두 그려졌으면 준비됨, 아니면 진행 중(진척은 밀린 뷰 수). 문턱이 없다.
         * @details 갱신 주기를 낮춘 뷰는 시간 누적이 없어 TAA 조건이 보지 않는다. 기록을 버린 뒤(`restartViewHistory`) 첫 요청 프레임에 렌더 텍스처가 아직 없으면 다음 주기까지 그리지 않으므로
         *          이 조건이 없으면 사진에 버리기 전 그림이 남는다.
         */
        [[nodiscard]] static AutomationReadiness evaluateExtraViewDraw( const RenderConvergenceSample& sample );
    };
} // namespace sw
