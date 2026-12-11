/**
 * @file DevToolsAPI.h
 * @brief 개발 도구 공유 라이브러리(`DevTools.dll`)의 내보내기 매크로 `SW_DEV_TOOLS_API` 입니다.
 * @details 호스트(App · Server)와 EditorModule · GameFramework 가 같은 라이브러리 하나를 쓴다 — 정적 링크면 정적 등록(개발 명령 · HUD 섹션)이 이미지마다 한 번씩 돈다.
 *          `SW_DEV_TOOLS_EXPORTS`(DevTools 자신) · `SW_DEV_TOOLS_IMPORTS`(링크한 쪽)는 CMake 가 준다(`sw_configure_dll_exports( … DEV_TOOLS )`).
 *          둘 다 없으면 DevTools 를 링크하지 않은 타깃(엔진 · 배포 타깃)이다 — 그 타깃이 개발 도구 헤더를 include 하면 여기서 멈춘다(링크할 때가 아니라 컴파일에서).
 *          정적 모듈 구성(`SW_STATIC_MODULES` — Web-Release · Android-Release)은 DevTools 가 정적 라이브러리라 매크로가 빈다(정의 둘은 표지로만 남는다).
 */
#pragma once
#include "Core/Base/Macros.h"

#if !defined( SW_DEV_TOOLS_EXPORTS ) && !defined( SW_DEV_TOOLS_IMPORTS )
    #error "DevTools headers are only for targets that link DevTools - the engine and shipping targets do not know the dev tools"
#endif

// `Host/ModuleManager/ModuleManagerAPI.h` 에 글자까지 같은 정의가 한 벌 더 있다(`makeHostDevLayer` 선언용). 에디터 타깃은 Host 헤더를 못 읽고(TargetLayers.toml)
// 배포 호스트는 위 검사에 멈춰 한 곳으로 모으지 못한다. 고치면 둘 다 고친다(CMake 가 정의를 주게 하는 일은 NEXT 의 내보내기 매크로 줄).
#if defined( SW_STATIC_MODULES ) || ( !defined( SW_DEV_TOOLS_EXPORTS ) && !defined( SW_DEV_TOOLS_IMPORTS ) )
    #define SW_DEV_TOOLS_API
#elif defined( SW_DEV_TOOLS_EXPORTS )
    #define SW_DEV_TOOLS_API SW_DLL_EXPORT
#else
    #define SW_DEV_TOOLS_API SW_DLL_IMPORT
#endif
