/**
 * @file EngineDevAPI.h
 * @brief Engine 개발 전용 공유 라이브러리(`EngineDev`)의 내보내기 매크로 `SW_DEV_ENGINE_API` 입니다.
 * @details `SW_DEV_ENGINE_EXPORTS`(EngineDev 자신) · `SW_DEV_ENGINE_IMPORTS`(링크한 쪽)는 CMake 가 준다(`sw_configure_dll_exports( … DEV_ENGINE )`).
 *          둘 다 없으면 EngineDev 를 링크하지 않은 타깃(엔진 · 배포 타깃)이라 여기서 컴파일이 멈춘다. 정적 모듈 구성(`SW_STATIC_MODULES`)은 매크로가 빈다.
 */
#pragma once
#include "Core/Base/Macros.h"

#if !defined( SW_DEV_ENGINE_EXPORTS ) && !defined( SW_DEV_ENGINE_IMPORTS )
    #error "EngineDev headers are only for targets that link EngineDev - the engine and shipping targets do not know the engine dev library"
#endif

#if defined( SW_STATIC_MODULES )
    #define SW_DEV_ENGINE_API
#elif defined( SW_DEV_ENGINE_EXPORTS )
    #define SW_DEV_ENGINE_API SW_DLL_EXPORT
#else
    #define SW_DEV_ENGINE_API SW_DLL_IMPORT
#endif
