/**
 * @file DevToolsArguments.h
 * @brief 개발 도구(쿠킹 · 임포트 · 단위 테스트 · 자동화 시나리오)가 읽는 커맨드라인 인자의 선언입니다(`DevToolsArgumentList.xxx` 의 줄마다 상수 하나).
 * @details 읽는 쪽(DevTools · 에디터 모듈)이 철자를 상수로 쥔다. 등록은 DevTools(`DevToolsArguments.cpp`)가 한다 — 배포는 DevTools 를 링크하지 않아 이 인자들을
 *          "알 수 없는 인자" 로 거절한다. Engine 이 읽는 개발 인자는 `EngineDevArguments` 다.
 */
#pragma once
#include "Core/CommandLine/CommandLine.h"

namespace sw
{
    /**
     * @struct DevToolsArguments
     * @brief 개발 도구가 읽는 인자의 철자 · 범위 상수 모음입니다.
     */
    struct DevToolsArguments
    {
/** @brief DevToolsArgumentList.xxx 한 줄을 상수 하나로 펼칩니다. */
#define SW_REGISTER_ARGUMENT( name, valueSample, ... ) static constexpr CommandLineOption k##name{ __VA_ARGS__ };
#include "Dev/Tools/DevToolsArgumentList.xxx"

#undef SW_REGISTER_ARGUMENT
    };
} // namespace sw
