/**
 * @file AutomationRunPolicy.h
 * @brief 시나리오 실행의 대기 정책(`Config/Dev/DevConfig.json:_scenarioRun`)입니다 — 정지 시한(`_stallFrames` · `_stallWall`) · 반복 실패 차단(`_repeatedFailureLimit`) · 종료 누수 한도(`_maxShutdownLeakBytes`) · 정착 조건의 문턱(`_conditions`).
 * @details 정착 조건의 문턱은 조건을 등록한 기능이 제 문턱을 받는다(`_mapConditionThreshold` → `AutomationBlocker::configureConditions`) — 이 구조체에 칸을 더하지 않는다.
 *          칸이 하나라도 없거나 범위 밖이면 읽기가 오류다(기본값이 없다). 상용 엔진 비교: Gauntlet 의 하트비트 간격 · 테스트 설정 파일 자리.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"

#include "Engine/System/Config/ConfigFileID.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @struct AutomationRunPolicy @brief `Config/Dev/DevConfig.json:_scenarioRun` 의 실행기 칸입니다. */
    REFLECT()
    struct SW_DEV_TOOLS_API AutomationRunPolicy
    {
        REFLECT_BODY();

        static constexpr ConfigFileID<AutomationRunPolicy> kConfigFile{ kDevConfigFile, "_scenarioRun" };

        /**
         * @brief 진행 중인 정착 조건의 진척이 이만큼의 그린 프레임 동안 그대로면 그 단계는 `WaitStalled` 로 진다(1 이상).
         * @details 그린 프레임으로 센다 — 장치를 다시 만드는 동안처럼 그리지 않는 프레임은 조건이 나아갈 기회가 없다.
         */
        PROPERTY( Required, Min = 1 )
        uint32 _stallFrames{ 0 };
        /**
         * @brief 벽시계 감시 값(`SW_AUTOMATION_WALL_WATCH`)을 기다리는 `<WaitUntil timeoutWall>` 는 그 활동 수가 이만큼의 초(컴파일을 뺀 시계 · `gv_scenarioWallScale` 배율) 동안 그대로면 `WaitStalled` 로 진다(1 이상).
         * @details 바깥 일은 프레임이 실시간보다 빨리 돌아 프레임으로 셀 수 없다. 시한(`timeoutWall`)은 나아가고 있는 일의 상한으로만 남는다.
         */
        PROPERTY( Required, Min = 1, Units = s )
        Duration _stallWall{};
        /** @brief 한 체인에서 같은 대기 실패(종류 + 단계 + 감시 값 · 조건 이름)가 이만큼 나오면 체인을 `RepeatedFailure` 로 멈춘다(1 이상). */
        PROPERTY( Required, Min = 1 )
        uint32 _repeatedFailureLimit{ 0 };
        /**
         * @brief `-memory-tracking` 실행이 엔진을 내린 뒤 기동 기준선 뒤로 남겨도 되는 바이트입니다. 넘으면 통과한 시나리오도 진다(1 이상).
         * @details 0 이 아닌 까닭: 엔진보다 오래 사는 개발 도구 · 호스트 범위가 실행 중 잡은 블록이 섞인다.
         *          shortcut: 지금 값(1 MiB)은 재지 않은 초기값이라 그보다 작은 누수를 놓친다. 첫 load 실행의 `[MemoryLeak]` 합계를 보고 낮춘다.
         */
        PROPERTY( Required, Min = 1 )
        uint32 _maxShutdownLeakBytes{ 0 };

        /** @brief 등록된 정착 조건 이름 → 문턱. 뜻 · 범위는 조건을 등록한 기능이 정한다(`AutomationBlocker::configureConditions`). */
        PROPERTY( Required )
        map<string, float64> _mapConditionThreshold;

        /** @brief 프로젝트의 정책 파일을 읽고, 등록된 정착 조건마다 제 문턱을 넘깁니다(`AutomationBlocker::configureConditions`). */
        [[nodiscard]] static expected<AutomationRunPolicy> load();
    };
} // namespace sw
