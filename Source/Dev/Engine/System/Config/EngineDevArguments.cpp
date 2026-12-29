/**
 * @file EngineDevArguments.cpp
 * @brief Engine 이 읽는 개발 전용 인자(`EngineDevArgumentList.xxx`)를 명령줄 표에 올립니다.
 * @details EngineDev 는 호스트에 링크돼 정적 초기화가 `main` 보다 앞서고(`CommandLineOptionAutoRegister` 참고), 배포는 EngineDev 를 짓지 않아 이 인자가 없다.
 */
#include "pch.h"

#include "Engine/System/Subsystem/EngineDevArguments.h"

#include "Core/CommandLine/CommandLine.h"

#include "sw/config/ConfigConstants.h"

namespace sw
{
    namespace
    {
        const CommandLineOptionAutoRegister s_arrAutoRegister[] = {
/** @brief EngineDevArgumentList.xxx 한 줄을 등록자 하나로 펼칩니다. */
#define SW_REGISTER_ARGUMENT( name, valueSample, ... ) CommandLineOptionAutoRegister{ EngineDevArguments::k##name, valueSample },
#include "Engine/System/Subsystem/EngineDevArgumentList.xxx"

#undef SW_REGISTER_ARGUMENT
        };
    } // namespace
} // namespace sw
