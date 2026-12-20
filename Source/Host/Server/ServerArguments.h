/**
 * @file ServerArguments.h
 * @brief 전용 서버 호스트가 읽는 커맨드라인 인자의 선언입니다(`ServerArgumentList.xxx` 의 줄마다 상수 하나).
 * @details 서버 타깃만 이 인자를 안다 — 등록은 `ServerApp.cpp` 가 하고, 클라이언트 · 게임 타깃은 읽는 코드가 없어 철자를 거절한다.
 *          서비스 호스트(`WindowsServiceHost`)는 엔진이 서기 전에 `CommandLine::isFlagGivenBeforeParse` 로 같은 상수를 읽는다.
 */
#pragma once
#include "Core/CommandLine/CommandLine.h"

namespace sw
{
    /**
     * @struct ServerArguments
     * @brief 전용 서버가 읽는 인자의 철자 상수 모음입니다.
     */
    struct ServerArguments
    {
/** @brief ServerArgumentList.xxx 한 줄을 상수 하나로 펼칩니다. */
#define SW_REGISTER_ARGUMENT( name, valueSample, ... ) static constexpr CommandLineOption k##name{ __VA_ARGS__ };
#include "Host/Server/ServerArgumentList.xxx"

#undef SW_REGISTER_ARGUMENT
    };
} // namespace sw
