/**
 * @file DevToolsAPI.h
 * @brief 개발 도구 공유 라이브러리(`DevTools.dll`)의 내보내기 매크로 `SW_DEV_TOOLS_API` 자리입니다.
 * @details 호스트(App · Server)와 EditorModule · GameFramework 가 같은 라이브러리 하나를 쓴다. 정적 링크면 정적 등록(개발 명령 · HUD 섹션)이 이미지마다 한 번씩 돈다.
 *          값은 CMake 가 DevTools 자신(내보내기)과 링크한 쪽(가져오기)에 준다(`sw_configure_dll_exports( … DEV_TOOLS )`, 정적 모듈 구성은 기본값).
 *          없으면 DevTools 를 링크하지 않은 타깃(엔진 · 배포 타깃)이다. 그 타깃이 개발 도구 헤더를 include 하면 링크가 아니라 컴파일에서 여기서 멈춘다.
 */
#pragma once
#include "Core/Base/Macros.h"

#if !defined( SW_DEV_TOOLS_API )
    #error "DevTools headers are only for targets that link DevTools - the engine and shipping targets do not know the dev tools"
#endif
