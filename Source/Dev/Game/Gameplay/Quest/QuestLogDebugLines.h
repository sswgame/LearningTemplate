/**
 * @file QuestLogDebugLines.h
 * @brief 런타임 퀘스트 디버거(디버그 HUD 섹션 `quest`)의 줄 서식입니다. 일지의 공개 읽기만 쓴다.
 * @details 서식은 개발 전용이라 일지(런타임) 멤버로 두지 않는다 — 배포 GameFramework 에 HUD 글쓴이를 모르는 코드만 남는다(언리얼 Gameplay Debugger 카테고리가 게임 상태를 읽기만 하는 자리).
 */
#pragma once
#include "Core/Base/TypeAliases.h"

namespace sw
{
    class DebugHUDSectionWriter;
    class QuestLog;

    /** @struct QuestLogDebugLines @brief 퀘스트 일지를 HUD 줄로 씁니다. */
    struct QuestLogDebugLines
    {
        /**
         * @brief @p log 의 줄을 @p writer 에 씁니다.
         * @details 받은 퀘스트: 상태 · 단계 · 단계 시간/제한 · 선택 대기, 목표마다 개수/필요(선택 · 끝남). 끝난 · 실패한 퀘스트는 한 줄.
         *          받지 않은 퀘스트: 왜 못 받는지(빠진 선행 퀘스트 · 필요 레벨) 또는 받을 수 있음. 차례는 카탈로그 차례다.
         *          @p playerLevel 은 레벨 조건을 판정할 값이다. 줄은 @p maxLines 에서 끊고 남은 수를 적는다. 카탈로그가 없으면 쓸 것이 없다.
         */
        static void write( DebugHUDSectionWriter& writer, const QuestLog& log, int32 playerLevel, uint32 maxLines );
    };
} // namespace sw
