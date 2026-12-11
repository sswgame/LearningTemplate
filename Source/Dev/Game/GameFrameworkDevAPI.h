/**
 * @file GameFrameworkDevAPI.h
 * @brief GameFramework 개발 전용 공유 모듈(`GameFrameworkDev`)의 내보내기 매크로 `SW_DEV_GAME_API` 입니다.
 * @details `SW_DEV_GAME_EXPORTS`(GameFrameworkDev 자신) · `SW_DEV_GAME_IMPORTS`(링크한 쪽 — GameFramework 에디터 확장)는 CMake 가 준다(`sw_configure_dll_exports( … DEV_GAME )`).
 *          둘 다 없으면 GameFrameworkDev 를 링크하지 않은 타깃(런타임 · 키트 · 게임 · 배포)이라 여기서 컴파일이 멈춘다. 정적 모듈 구성(`SW_STATIC_MODULES`)은 매크로가 빈다.
 *          짝 규칙은 `EngineDevAPI.h` 와 같다(언리얼 `<MODULE>_API`, DLL 하나에 매크로 하나).
 */
#pragma once
#include "Core/Base/Macros.h"

#if !defined( SW_DEV_GAME_EXPORTS ) && !defined( SW_DEV_GAME_IMPORTS )
    #error "GameFrameworkDev headers are only for targets that link GameFrameworkDev - runtime, kit, game and shipping targets do not know the game dev module"
#endif

#if defined( SW_STATIC_MODULES )
    #define SW_DEV_GAME_API
#elif defined( SW_DEV_GAME_EXPORTS )
    #define SW_DEV_GAME_API SW_DLL_EXPORT
#else
    #define SW_DEV_GAME_API SW_DLL_IMPORT
#endif
