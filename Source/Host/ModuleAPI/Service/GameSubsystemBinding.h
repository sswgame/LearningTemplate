/**
 * @file GameSubsystemBinding.h
 * @brief 게임 모듈의 서비스 조회를 App 이 넘긴 호스트 서브시스템 범위에 연결하는 선언입니다.
 * @details 정의는 GameFramework 가 가집니다(`Game/Framework/Runtime/Base/Subsystem/GameSubsystems.cpp`).
 *          `Export/GameModuleExports.h` 의 진입점 매크로가 이 선언만 보고 부르므로 ModuleAPI 는 GameFramework 를 include 하지 않습니다.
 *          `SW_GAME_API` 는 CMake 가 GameFramework 와 그것을 링크한 타깃에 준다(`sw_configure_dll_exports` 의 GAME).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Subsystem/SubsystemCollection.h"

namespace sw
{
    namespace game
    {
        // 진입점 매크로(ModuleAPI)가 부르는 경계 함수라 ModuleAPI 의 다른 경계처럼 C 링크다(이름이 컴파일러 맹글링에 묶이지 않는다).
        extern "C"
        {
            /** @brief App 이 넘긴 호스트 서브시스템 범위를 게임 서비스 조회에 연결합니다. 범위는 `unlinkGameSubsystems` 까지 살아 있어야 합니다(호스트가 소유). */
            SW_GAME_API void linkGameSubsystems( const ISubsystemLocator& hostServices );
            /** @brief 게임 서비스 로케이터의 연결을 끊습니다. 모듈을 언로드하기 전에 부릅니다. */
            SW_GAME_API void unlinkGameSubsystems();
        }
    } // namespace game
} // namespace sw
