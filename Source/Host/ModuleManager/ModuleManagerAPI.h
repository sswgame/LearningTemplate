/**
 * @file ModuleManagerAPI.h
 * @brief 모듈 관리 라이브러리의 내보내기 매크로 `SW_MODULEMANAGER_API` 자리입니다.
 * @details 개발 구성의 ModuleManager 는 공유 라이브러리다. 호스트(App · Server)와 개발 도구(DevTools.dll: 핫 리로드 · 호스트 개발 계층)가 같은 한 벌을 쓴다.
 *          정적이면 DevTools 와 호스트가 한 벌씩 들어 정적 등록 · 상태가 둘이 된다(언리얼 Core 의 ModuleManager 가 DLL 이고 HotReload 가 그 위에 서는 자리).
 *          값은 CMake 가 준다(`sw_configure_dll_exports( … MODULEMANAGER )`). 짓는 쪽은 내보내기, 링크한 쪽은 가져오기, 배포(정적)는 기본값이다.
 */
#pragma once
#include "Core/Base/Macros.h"

#if !defined( SW_MODULEMANAGER_API )
    #error "ModuleManager headers are only for targets that link ModuleManager (the hosts, DevTools and the tools that start the engine)"
#endif
