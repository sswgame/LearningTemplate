/**
 * @file EngineDevArguments.h
 * @brief Engine 층 코드가 읽는 개발 전용 커맨드라인 인자의 선언입니다(`EngineDevArgumentList.xxx` 의 줄마다 상수 하나).
 * @details 읽는 쪽(Engine · App · Editor)이 철자를 상수로 쥔다 — 핵심 표(`CommandLineArgument`)에는 배포에도 있는 인자만 둔다(언리얼 `FParse::Param` 을 쓰는 곳이 이름을 아는 것과 같다).
 *          등록은 EngineDev(`Dev/Engine/System/Config/EngineDevArguments.cpp`)가 한다. 배포는 EngineDev 를 링크하지 않아 이 인자들을 "알 수 없는 인자" 로 거절하고,
 *          읽는 코드는 "주지 않음" 을 본다.
 */
#pragma once
#include "Core/CommandLine/CommandLine.h"

namespace sw
{
    /**
     * @struct EngineDevArguments
     * @brief Engine 이 읽는 개발 전용 인자의 철자 · 범위 상수 모음입니다.
     */
    struct EngineDevArguments
    {
/** @brief EngineDevArgumentList.xxx 한 줄을 상수 하나로 펼칩니다. */
#define SW_REGISTER_ARGUMENT( name, valueSample, ... ) static constexpr CommandLineOption k##name{ __VA_ARGS__ };
#include "Engine/System/Subsystem/EngineDevArgumentList.xxx"

#undef SW_REGISTER_ARGUMENT
    };
} // namespace sw
