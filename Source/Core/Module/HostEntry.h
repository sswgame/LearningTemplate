/**
 * @file HostEntry.h
 * @brief Windows 호스트 실행 파일(부트스트랩)과 그 코드 이미지(`Bin/Modules/<실행 파일>Main.dll`) 사이의 진입 계약입니다.
 * @details 부트스트랩(cmake/Templates/WindowsHostBootstrap.cpp.in)은 시스템 DLL 과 VC++ 런타임만 import 하므로 이 헤더는 형식 별칭(`TypeAliases.h`) 밖을 include 하지 않는다.
 *          코드 이미지는 `main` 대신 `kSymbolName` 함수를 내보낸다(`Host/App/Main.cpp` · `Host/Server/Main.cpp` · `Programs/OnlineLoadBot/Main.cpp`).
 *          부트스트랩은 올린 코드 이미지의 핸들을 `kCodeImageSymbolName` 변수로 내보내고, 빌드 id(`ModuleBuildID::find( nullptr )`)는 그것으로 실행 파일 대신 코드 이미지를 읽는다.
 *          Windows 배포는 부트스트랩 · 코드 이미지 없이 실행 파일 하나이고, 생성된 `main` 이 같은 함수를 바로 부른다.
 *          Core 에 두는 까닭: `ModuleBuildID`(Core)가 읽고, 부트스트랩은 엔진을 링크하지 않는다. 배치와 고른 까닭은 `sw_add_host_executable`(cmake/Modules/Build/ExecutableTargets.cmake)에 있다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

namespace sw
{
    /** @brief 부트스트랩과 코드 이미지의 진입 계약입니다. */
    struct HostEntry
    {
        /** @brief 진입 함수 형식입니다. 인자는 부트스트랩의 `main` 이 받은 그대로이고 반환값은 프로세스 종료 코드입니다. */
        using Function = int32( int32 argc, utf8* pArgv[] );
        /** @brief 코드 이미지가 내보내는 진입 함수 이름입니다(부트스트랩의 `GetProcAddress`). 정의가 `extern "C"` 라 이 이름 그대로 내보내진다. */
        static constexpr const utf8* kSymbolName = "swHostMain";
        /** @brief 부트스트랩 실행 파일이 내보내는 변수 이름입니다. 값은 올린 코드 이미지의 `HMODULE` 이다. 이 변수가 없는 실행 파일은 자신이 코드 이미지다. */
        static constexpr const utf8* kCodeImageSymbolName = "swHostCodeImage";
    };
} // namespace sw
