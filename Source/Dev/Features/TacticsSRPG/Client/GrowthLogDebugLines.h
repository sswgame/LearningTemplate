/**
 * @file GrowthLogDebugLines.h
 * @brief 성장 기록(`GrowthLog`)의 디버그 HUD 줄 서식입니다. 기록의 공개 읽기만 쓴다.
 * @details 서식은 개발 전용이라 기록(런타임) 멤버로 두지 않는다. 지금 성장 섹션을 내는 쪽이 이 키트뿐이라 이 키트의 개발 기능 DLL 에 둔다.
 *          다른 키트가 같은 줄을 내게 되면 GameFrameworkDev 로 올린다(기록 `GrowthLog` 가 GameFramework 형식이다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"

namespace sw
{
    class DebugHUDSectionWriter;
    class GrowthLog;

    /** @struct GrowthLogDebugLines @brief 성장 기록을 HUD 줄로 씁니다. */
    struct GrowthLogDebugLines
    {
        /** @brief 최근 것부터 줄을 씁니다(`<대상>: <종류> <무엇> <값> from <출처>`, 출처가 없으면 `(no source)`). @p maxLines 에서 끊는다. 비었으면 그렇다고 한 줄. */
        static void write( DebugHUDSectionWriter& writer, const GrowthLog& log, uint32 maxLines );
    };
} // namespace sw
