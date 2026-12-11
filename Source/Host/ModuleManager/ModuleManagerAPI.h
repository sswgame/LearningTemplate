/**
 * @file ModuleManagerAPI.h
 * @brief 모듈 관리 라이브러리의 내보내기 매크로 `SW_MODULEMANAGER_API` 와, 개발 계층을 만드는 함수의 `SW_DEV_TOOLS_API` 입니다.
 * @details 개발 구성의 ModuleManager 는 공유 라이브러리다. 호스트(App · Server)와 개발 도구(DevTools.dll: 핫 리로드 · 호스트 개발 계층)가 같은 한 벌을 쓴다.
 *          정적이면 DevTools 와 호스트가 한 벌씩 들어 정적 등록 · 상태가 둘이 된다(언리얼 Core 의 ModuleManager 가 DLL 이고 HotReload 가 그 위에 서는 자리).
 *          배포는 정적이라 매크로가 비고(`SW_MODULEMANAGER_EXPORTS` · `SW_MODULEMANAGER_IMPORTS` 둘 다 없음), CMake 가 정의를 준다(`sw_configure_dll_exports( … MODULEMANAGER )`).
 *
 *          `SW_DEV_TOOLS_API` 는 DevTools.dll 의 내보내기 매크로다. 여기서는 ModuleManager 헤더에 선언하고 DevTools.dll 이 정의하는 함수 `makeHostDevLayer` 에 붙는다.
 *          배포 호스트는 버려지는 `if constexpr` 갈래에서만 이 이름을 보고 DevTools 를 링크하지 않는다. 그래서 `Dev/Tools/DevToolsAPI.h`(링크하지 않은 타깃이면 멈춘다)를 include 하지 못하고
 *          같은 정의를 여기 한 벌 더 둔다. 두 정의는 조건까지 글자가 같아야 한다(한 TU 가 둘 다 읽으면 다른 정의는 재정의 오류다).
 */
#pragma once
#include "Core/Base/Macros.h"

#if defined( SW_MODULEMANAGER_EXPORTS )
    #define SW_MODULEMANAGER_API SW_DLL_EXPORT
#elif defined( SW_MODULEMANAGER_IMPORTS )
    #define SW_MODULEMANAGER_API SW_DLL_IMPORT
#else
    #define SW_MODULEMANAGER_API SW_DLL_DEFAULT
#endif
// `Dev/Tools/DevToolsAPI.h` 와 글자까지 같은 정의다. 정적 모듈 구성은 DevTools 가 정적 라이브러리라 표지(SW_DEV_TOOLS_*)가 있어도 비고, DevTools 를 링크하지 않는 타깃(배포 호스트)도 빈다.
#if defined( SW_STATIC_MODULES ) || ( !defined( SW_DEV_TOOLS_EXPORTS ) && !defined( SW_DEV_TOOLS_IMPORTS ) )
    #define SW_DEV_TOOLS_API
#elif defined( SW_DEV_TOOLS_EXPORTS )
    #define SW_DEV_TOOLS_API SW_DLL_EXPORT
#else
    #define SW_DEV_TOOLS_API SW_DLL_IMPORT
#endif
