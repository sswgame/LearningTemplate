/**
 * @file GimmickDebugLines.h
 * @brief 런타임 기믹 디버거(디버그 HUD 섹션 `circuit`)의 줄 서식입니다. 회로의 공개 읽기만 쓴다.
 * @details 서식은 개발 전용이라 회로(런타임) 멤버로 두지 않는다 — 배포 GameFramework 에 HUD 글쓴이를 모르는 코드만 남는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

namespace sw
{
    class DebugHUDSectionWriter;
    class Gimmick;

    /** @struct GimmickDebugLines @brief 기믹 회로를 HUD 줄로 씁니다. */
    struct GimmickDebugLines
    {
        /** @brief 스텝 번호, 노드마다 켜진 출력 · 지난 입력(포트 이름) · 트리거 · 값, 최근 출력 바뀜(새 것부터)을 씁니다. 줄은 @p maxLines 에서 끊는다. */
        static void write( DebugHUDSectionWriter& writer, const Gimmick& circuit, uint32 maxLines );
    };
} // namespace sw
