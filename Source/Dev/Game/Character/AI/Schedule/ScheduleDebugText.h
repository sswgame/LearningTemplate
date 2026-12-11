/**
 * @file ScheduleDebugText.h
 * @brief 일정 시스템의 디버그 설명 글입니다. 일정 시스템의 공개 읽기만 쓴다.
 * @details 설명 글은 개발 전용이라 일정 시스템(런타임) 멤버로 두지 않는다. 개발 명령 · HUD 섹션(GameFrameworkDev)과 에디터 일정 디버그 창(GameFramework 에디터 확장)이 부른다.
 *          언리얼 Gameplay Debugger 카테고리가 대상 형식 밖 개발 모듈에서 공개 상태를 읽어 줄을 적는 자리다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"

#include "Dev/Game/GameFrameworkDevAPI.h"

namespace sw
{
    class ScheduleSimulation;

    /** @struct ScheduleDebugText @brief 일정 NPC 하나의 상태를 사람이 읽는 글로 씁니다. */
    struct SW_DEV_GAME_API ScheduleDebugText
    {
        /**
         * @brief "왜 여기 있나"에 답하는 글을 @p outText 에 씁니다. 지금 구간과 그 출처, 끼어들기 스택, 지금 시각을 덮는 루틴 · 행사 후보의 조건 결과를 담는다.
         * @details 조건은 계획이 후보를 거를 때와 같은 문맥(`ScheduleSimulation::makeContext`)과 확률 열쇠로 다시 판정한다. 카탈로그가 없거나 NPC 번호가 범위 밖이면 빈 글이다.
         */
        static void describeNPC( const ScheduleSimulation& simulation, int32 npcIndex, string& outText );
        /** @brief 오늘 계획의 시간표(출발, 도착, 구간, 출처)를 @p outText 에 씁니다. 카탈로그가 없거나 NPC 번호가 범위 밖이면 빈 글이다. */
        static void describeTimeline( const ScheduleSimulation& simulation, int32 npcIndex, string& outText );
    };
} // namespace sw
