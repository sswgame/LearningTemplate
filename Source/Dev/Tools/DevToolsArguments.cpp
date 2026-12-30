/**
 * @file DevToolsArguments.cpp
 * @brief 개발 도구의 커맨드라인 인자(`DevToolsArgumentList.xxx`)와 Engine 이 읽는 개발 전용 인자(`DevOnlyArgumentList.xxx`)를 명령줄 표에 올립니다.
 * @details DevTools 는 호스트에 링크돼 정적 초기화가 `main` 보다 앞서고(`CommandLineOptionAutoRegister` 참고), 배포는 DevTools 를 짓지 않아 이 인자가 없다.
 */
#include "pch.h"

#include "Dev/Tools/DevToolsArguments.h"

#include "Core/CommandLine/CommandLine.h"

#include "Engine/System/Config/DevOnlyArguments.h"

#include "sw/config/ConfigConstants.h"

namespace sw
{
    namespace
    {
        const CommandLineOptionAutoRegister s_arrAutoRegister[] = {
/** @brief DevToolsArgumentList.xxx 한 줄을 등록자 하나로 펼칩니다. */
#define SW_REGISTER_ARGUMENT( name, valueSample, ... ) CommandLineOptionAutoRegister{ DevToolsArguments::k##name, valueSample },
#include "Dev/Tools/DevToolsArgumentList.xxx"

#undef SW_REGISTER_ARGUMENT
/** @brief DevOnlyArgumentList.xxx 한 줄을 등록자 하나로 펼칩니다. */
#define SW_REGISTER_ARGUMENT( name, valueSample, ... ) CommandLineOptionAutoRegister{ DevOnlyArguments::k##name, valueSample },
#include "Engine/System/Config/DevOnlyArgumentList.xxx"

#undef SW_REGISTER_ARGUMENT
        };
    } // namespace
} // namespace sw
