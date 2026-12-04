/**
 * @file GameSubsystemBinding.h
 * @brief 게임 모듈의 서비스 조회를 App 이 넘긴 호스트 서브시스템 범위에 연결하는 선언과 그 export 매크로입니다.
 * @details 정의는 GameFramework 가 가집니다(`Game/Framework/Runtime/Foundation/Subsystem/GameSubsystems.cpp`).
 *          `Export/GameModuleExports.h` 의 진입점 매크로가 이 선언만 보고 부르므로 ModuleAPI 는 GameFramework 를 include 하지 않습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Subsystem/SubsystemCollection.h"

/**
 * @brief GameFramework.dll(Game 층)의 내보내기 매크로입니다. 빌드는 GameFramework 에 `SW_GAME_EXPORTS` 를, 링크하는 쪽에 `SW_GAME_IMPORTS` 를 준다(`sw_configure_dll_exports` 의 GAME 줄).
 * @details 계약 층(ModuleAPI)은 `Game/Framework/GameFrameworkExports.h` 를 include 하지 못해 같은 정의를 여기 한 벌 더 둔다. 두 정의는 글자까지 같아야 한다
 *          (한 TU 가 둘 다 읽으면 다른 정의는 재정의 오류다).
 */
#if defined( SW_GAME_EXPORTS )
    #define SW_GAME_API SW_DLL_EXPORT
#elif defined( SW_GAME_IMPORTS )
    #define SW_GAME_API SW_DLL_IMPORT
#else
    #define SW_GAME_API SW_DLL_DEFAULT
#endif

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
