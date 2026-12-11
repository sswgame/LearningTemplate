/**
 * @file EngineDevAPI.h
 * @brief Engine 개발 전용 공유 라이브러리(`EngineDev`)의 내보내기 매크로 `SW_DEV_ENGINE_API` 자리입니다.
 * @details 값은 CMake 가 EngineDev 자신(내보내기)과 링크한 쪽(가져오기)에 준다(`sw_configure_dll_exports( … DEV_ENGINE )`, 정적 모듈 구성은 기본값).
 *          없으면 EngineDev 를 링크하지 않은 타깃(엔진 · 배포 타깃)이라 여기서 컴파일이 멈춘다.
 */
#pragma once
#include "Core/Base/Macros.h"

#if !defined( SW_DEV_ENGINE_API )
    #error "EngineDev headers are only for targets that link EngineDev - the engine and shipping targets do not know the engine dev library"
#endif
