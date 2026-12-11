/**
 * @file GameFrameworkDevAPI.h
 * @brief GameFramework 개발 전용 공유 모듈(`GameFrameworkDev`)의 내보내기 매크로 `SW_DEV_GAME_API` 자리입니다.
 * @details 값은 CMake 가 GameFrameworkDev 자신(내보내기)과 링크한 쪽(가져오기 — GameFramework 에디터 확장)에 준다(`sw_configure_dll_exports( … DEV_GAME )`, 정적 모듈 구성은 기본값).
 *          없으면 GameFrameworkDev 를 링크하지 않은 타깃(런타임 · 키트 · 게임 · 배포)이라 여기서 컴파일이 멈춘다. 짝 규칙은 `EngineDevAPI.h` 와 같다.
 */
#pragma once
#include "Core/Base/Macros.h"

#if !defined( SW_DEV_GAME_API )
    #error "GameFrameworkDev headers are only for targets that link GameFrameworkDev - runtime, kit, game and shipping targets do not know the game dev module"
#endif
