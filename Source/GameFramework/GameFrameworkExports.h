/**
 * @file GameFrameworkExports.h
 * @brief GameFramework DLL(`SW_GF_API`)과 키트 모듈(`SW_KIT_API` · `SW_KIT_SERVER_API` · `SW_KIT_CLIENT_API` · `SW_ONLINE_CORE_SERVER_API`)의 내보내기 매크로입니다.
 * @details 정의는 이 층이 가진다 — 계약 층(ModuleAPI)은 위층 이름을 모른다(예전 `ModuleAPI/Export/GameFrameworkAPI.h`).
 */
#pragma once
#include "Core/Foundation/Macros.h"

// 플랫폼 갈래는 `Core/Foundation/Macros.h` 의 원시 매크로(SW_DLL_*)에 있다. 여기서는 정의로 하나를 고른다.
#if defined( SW_GF_EXPORTS )
    #define SW_GF_API SW_DLL_EXPORT
    /** @brief GameFramework.dll 이 명시적으로 인스턴스화해 내보내는 클래스 템플릿의 `extern template` 선언에 붙입니다(`SW_API_EXTERN_TEMPLATE` 와 같다). */
    #define SW_GF_API_EXTERN_TEMPLATE SW_DLL_EXPORT_EXTERN_TEMPLATE
#elif defined( SW_GF_IMPORTS )
    #define SW_GF_API                 SW_DLL_IMPORT
    #define SW_GF_API_EXTERN_TEMPLATE SW_DLL_IMPORT
#else
    #define SW_GF_API                 SW_DLL_DEFAULT
    #define SW_GF_API_EXTERN_TEMPLATE SW_DLL_DEFAULT
#endif

#if defined( SW_KIT_EXPORTS )
    #define SW_KIT_API SW_DLL_EXPORT
    /** @brief 키트가 명시적으로 인스턴스화해 내보내는 클래스 템플릿(공유 캐시)의 `extern template` 선언에 붙입니다(`SW_GF_API_EXTERN_TEMPLATE` 와 같다). */
    #define SW_KIT_API_EXTERN_TEMPLATE SW_DLL_EXPORT_EXTERN_TEMPLATE
#elif defined( SW_KIT_IMPORTS )
    #define SW_KIT_API                 SW_DLL_IMPORT
    #define SW_KIT_API_EXTERN_TEMPLATE SW_DLL_IMPORT
#else
    #define SW_KIT_API                 SW_DLL_DEFAULT
    #define SW_KIT_API_EXTERN_TEMPLATE SW_DLL_DEFAULT
#endif
#if defined( SW_KIT_CLIENT_EXPORTS )
    #define SW_KIT_CLIENT_API SW_DLL_EXPORT
#elif defined( SW_KIT_IMPORTS )
    #define SW_KIT_CLIENT_API SW_DLL_IMPORT
#else
    #define SW_KIT_CLIENT_API SW_DLL_DEFAULT
#endif
#if defined( SW_KIT_SERVER_EXPORTS )
    #define SW_KIT_SERVER_API                 SW_DLL_EXPORT
    #define SW_KIT_SERVER_API_EXTERN_TEMPLATE SW_DLL_EXPORT_EXTERN_TEMPLATE
#elif defined( SW_KIT_IMPORTS )
    #define SW_KIT_SERVER_API                 SW_DLL_IMPORT
    #define SW_KIT_SERVER_API_EXTERN_TEMPLATE SW_DLL_IMPORT
#else
    #define SW_KIT_SERVER_API                 SW_DLL_DEFAULT
    #define SW_KIT_SERVER_API_EXTERN_TEMPLATE SW_DLL_DEFAULT
#endif
// 다른 서버 키트가 링크하는 공용 서버 모듈(`GF_Server_OnlineCore`)은 따로 둔다. `SW_KIT_SERVER_API` 를 같이 쓰면 그것을 include 한 서버 키트 TU 에서도 dllexport 로 풀린다.
#if defined( SW_ONLINE_CORE_SERVER_EXPORTS )
    #define SW_ONLINE_CORE_SERVER_API SW_DLL_EXPORT
#elif defined( SW_KIT_IMPORTS )
    #define SW_ONLINE_CORE_SERVER_API SW_DLL_IMPORT
#else
    #define SW_ONLINE_CORE_SERVER_API SW_DLL_DEFAULT
#endif

// `registerGameFrameworkTypes()` 는 두지 않는다. GameFramework 의 리플렉션 타입은
// 동적 구성은 공용 모듈을 올리는 쪽(`ModuleHotReloadManager::loadSharedModule` → `ModuleLibrary::registerTypes`)이,
// 정적 구성은 리플렉션 단계(`engine::registerHostLibraryTypes`)가 등록한다. 그것이 실제로 도는 유일한 경로다. 같은 일을 하는 함수를 여기 하나 더
// export 하지 말 것 — 등록 자리가 둘이면 어느 쪽이 도는지 알 수 없다.
