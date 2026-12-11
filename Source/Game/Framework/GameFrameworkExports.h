/**
 * @file GameFrameworkExports.h
 * @brief GameFramework DLL(`SW_GAME_API`)과 키트 모듈(`SW_KIT_API` · `SW_KIT_SERVER_API` · `SW_KIT_CLIENT_API` · `SW_ONLINE_CORE_SERVER_API`)의 내보내기 매크로 자리입니다.
 * @details 값은 CMake 가 준다(`sw_configure_dll_exports` 의 GAME, 키트는 `sw_configure_kit_module_compile`). 짓는 쪽은 내보내기, 링크한 쪽은 가져오기, 정적 구성은 기본값이다.
 *          `_EXTERN_TEMPLATE` 짝은 그 DLL 이 명시적으로 인스턴스화해 내보내는 클래스 템플릿(공유 캐시)의 `extern template` 선언에 붙는다.
 *          키트 매크로는 키트를 링크한 타깃만 가진다(GameFramework 자신은 없다). `Game_Server_OnlineCore` 는 다른 서버 키트가 링크하므로 자기 매크로를 쓴다.
 *          `SW_KIT_SERVER_API` 를 같이 쓰면 그것을 include 한 서버 키트 TU 에서도 dllexport 로 풀린다.
 */
#pragma once
#include "Core/Base/Macros.h"

#if !defined( SW_GAME_API ) || !defined( SW_GAME_API_EXTERN_TEMPLATE )
    #error "GameFramework headers are only for targets that link GameFramework - CMake defines SW_GAME_API for them (sw_configure_dll_exports)"
#endif

// `registerGameFrameworkTypes()` 는 두지 않는다. GameFramework 의 리플렉션 타입은
// 동적 구성은 공용 모듈을 올리는 쪽(`ModuleHotReloadManager::loadSharedModule` → `ModuleLibrary::registerTypes`)이,
// 정적 구성은 리플렉션 단계(`engine::registerHostLibraryTypes`)가 등록한다. 그것이 실제로 도는 유일한 경로다. 같은 일을 하는 함수를 여기 하나 더
// export 하지 말 것 — 등록 자리가 둘이면 어느 쪽이 도는지 알 수 없다.
