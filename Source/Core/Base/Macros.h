/**
 * @file Macros.h
 * @brief Core 공통 매크로(어서션, 디버그 브레이크, SW_API, 인라인 힌트 등)와 단언이 받는 `SourceLocation` 을 정의합니다. 타깃 매크로 검사는 TargetMacroCheck.h 에 있습니다.
 */
#pragma once
#include "Core/Base/TargetMacroCheck.h"
#include "Core/Base/TypeAliases.h"

#include <type_traits> // SW_REQUIRES 의 std::enable_if_t

// ------------------------------------------------------------------------------
// 1) 전처리기 유틸리티 (Pre-processor Utilities)
// ------------------------------------------------------------------------------

#define SW_CONCAT_IMPL( x, y ) x##y
#define SW_CONCAT( x, y )      SW_CONCAT_IMPL( x, y )

/** @brief 구조체/클래스 내 멤버 오프셋을 바이트 단위로 반환합니다. */
#define SW_OFFSET_OF( type, member ) offsetof( type, member )

// ------------------------------------------------------------------------------
// 2) 디버그 브레이크. 어서션이 실패하면 디버거에서 멈춘다.
//    MSVC 확장(`__debugbreak`, `__FUNCSIG__`, `__forceinline`, `__declspec`)을 쓸 수 있는지는 SW_PLATFORM_WINDOWS 로 판단한다.
//    Windows 는 MS ABI 툴체인(cl, clang-cl)만 빌드하고(TargetMacroCheck.h), clang-cl 은 SW_COMPILER_CLANG 이므로 SW_COMPILER_MSVC 로는 판단할 수 없다.
// ------------------------------------------------------------------------------
#if defined( SW_PLATFORM_WINDOWS )
    /** @brief MSVC 확장 디버거 브레이크입니다(cl · clang-cl). */
    #define SW_DEBUG_BREAK() __debugbreak()
#elif defined( SW_PLATFORM_POSIX )
    /** @brief Clang/GCC 트랩입니다. */
    #define SW_DEBUG_BREAK() __builtin_trap()
#else
    #error "Unsupported platform"
#endif

// ------------------------------------------------------------------------------
// 2-1) 정적 분석기 표지. clang 정적 분석기(clang-tidy 의 clang-analyzer-*)는 단언 실패 분기도 이어진다고 보고 그 뒤의 널 역참조를 경고한다.
//      실패 분기 끝에 `markAssertFailed()` 를 두면 분석기는 그 길을 끊고 단언한 식이 참이라고 본다(LLVM `assert` 의 `__assert_fail` 자리).
//      런타임 동작은 그대로다. 가로채기를 건 테스트에서는 실제로 이어 가므로 [[noreturn]] 은 붙일 수 없다.
// ------------------------------------------------------------------------------
#if defined( SW_COMPILER_CLANG )
    /** @brief 분석기에만 돌아오지 않는 함수로 알립니다(`analyzer_noreturn`). 코드 생성은 그대로이고, MSVC 에는 이 속성이 없어 비운다. */
    #define SW_ANALYZER_NO_RETURN __attribute__( ( analyzer_noreturn ) )
#else
    #define SW_ANALYZER_NO_RETURN
#endif

// ------------------------------------------------------------------------------
// 3) 함수 시그니처 — 컴파일러별 pretty name
// ------------------------------------------------------------------------------
#if defined( SW_PLATFORM_WINDOWS )
    /** @brief MSVC 확장 함수 시그니처 문자열입니다(cl · clang-cl). */
    #define SW_FUNCTION_SIGNATURE __FUNCSIG__
#elif defined( SW_PLATFORM_POSIX )
    /** @brief Clang/GCC 의 함수 시그니처 문자열입니다(__PRETTY_FUNCTION__). */
    #define SW_FUNCTION_SIGNATURE __PRETTY_FUNCTION__
#else
    #error "Unsupported platform"
#endif

// ------------------------------------------------------------------------------
// 4) 디버그와 릴리즈. 따로 정하지 않았으면 _DEBUG 로 구분한다.
// ------------------------------------------------------------------------------
#if !defined( SW_DEBUG ) && !defined( SW_RELEASE )

    #if defined( _DEBUG ) || defined( DEBUG )
        /** @brief 디버그 빌드입니다. */
        #define SW_DEBUG 1
    #else
        /** @brief 릴리즈 빌드입니다. */
        #define SW_RELEASE 1
    #endif
#endif

// ------------------------------------------------------------------------------
// 4-1) 검사(SW_DO_CHECKS). 배포(Shipping)가 아니면 켜진다 — Debug 와 Release(개발 · 자동화 테스트 구성)에 단언 · 스레드 소유 · 경합 · 잠금 깊이 ·
//      풀 이중 반납 · 서식 인자 수 같은 우리 불변식 검사를 둔다(언리얼 DO_CHECK 가 Shipping 에서만 꺼지는 것과 같다).
//      그래픽 API 검증 층과 교착 탐지(`sw::mutex` 잠금 추적)도 여기에 컴파일하고 시작할 때 켠다(`-rhi-validation` · `-rhi-dred` · `-rhi-breadcrumbs` · `-deadlock-detection`, 언리얼 `-d3ddebug`).
//      CRT 디버그 힙 · 프로파일 카운터 · 로그 세부 단계는 비용이 커서 SW_DEBUG 에 남는다.
//      Release 의 시나리오 체인이 단언을 지나므로 Debug 에서 같은 체인을 한 번 더 돌지 않는다(2026-11-13, 묶음 검증의 Debug GPU 단계 14.6 분).
//      벤치 구성(`Ninja-Release-NoChecks`, CMake `SW_DISABLE_CHECKS`)은 `SW_NO_CHECKS` 로 검사만 끄고 테스트 실행기는 남긴다. 배포와 같은 컨테이너 코드를
//      `--test` 로 재기 위해서다(언리얼 Test 구성이 check 를 끄고 개발 도구 일부를 남기는 것과 같다).
// ------------------------------------------------------------------------------
#if !defined( SW_SHIPPING ) && !defined( SW_NO_CHECKS ) && !defined( SW_DO_CHECKS )
    /** @brief 우리 불변식 검사(단언 · 스레드 · 경합 …)를 컴파일합니다. 배포와 벤치 구성(`SW_NO_CHECKS`)에서 빠집니다. */
    #define SW_DO_CHECKS 1
#endif

// ------------------------------------------------------------------------------
// 4-2) SW_DEV_ONLY_FUNCTION. 개발 빌드에만 있는 함수(핫 리로드 같은)를 런타임 등록 줄에 넘기는 자리다.
//      배포 빌드는 nullptr 이라 그 함수가 인스턴스화되지도 참조되지도 않는다 — 템플릿은 생기지 않고, 템플릿이 아닌 함수의 본문은 배포가 짓지 않는 자리
//      (테스트 소스 · `Config/Build/DevFolders.json` 의 `Dev/` 폴더 — `SW_DEV_ONLY_SOURCE_PATTERNS`, 또는 개발 전용 모듈 DevTools · GameFrameworkDev)에 둘 수 있다.
//      파일 이름으로는 가르지 않는다. 빌드 스위치는 여기 한 곳이다(쓰는 곳마다 `#if` 를 두지 않는다).
// ------------------------------------------------------------------------------
#if defined( SW_SHIPPING )
    #define SW_DEV_ONLY_FUNCTION( pFunction ) nullptr
    /** @brief 클래스 안에서 개발 빌드에만 있는 선언을 넘긴다(배포는 `;` 로 끝낼 수 있는 빈 선언). `REFLECT_BODY( DevOnly )` 가 쓴다. */
    #define SW_DEV_ONLY_DECL( ... ) static_assert( true )
#else
    #define SW_DEV_ONLY_FUNCTION( pFunction ) pFunction
    #define SW_DEV_ONLY_DECL( ... )           __VA_ARGS__
#endif

// ------------------------------------------------------------------------------
// 5) SW_ASSERT. 논리 불변식을 검사한다(메시지 없음, 자주 도는 경로용).
//    메시지가 필요하면 Logger.h 의 SW_LOG_ASSERT 를 쓴다. 그쪽은 배포본에서도 로그를 남긴다.
// ------------------------------------------------------------------------------
/**
 * 사용 가이드:
 *   SW_ASSERT(expr)        — 논리 불변식 검사(메시지 없음, 자주 도는 경로)
 *   SW_LOG_ASSERT(expr, …) — 실패 원인을 추적해야 하는 곳(로그 + 브레이크, 드물게 도는 경로)
 *
 * 둘은 배포본에서 다르게 동작합니다.
 *   - `SW_ASSERT`     : 배포(Shipping)에서는 통째로 사라집니다. 식도 평가하지 않으므로, 부수 효과가 있는 식을 넣으면
 *                       배포본에서는 그 효과가 없어집니다.
 *   - `SW_LOG_ASSERT` : 검사 구성(배포가 아닌 구성)에서만 멈추고, 그 밖의 빌드에서는 Error 로그를 남깁니다. 배포본에서도 계약이 깨진 순간을
 *                       놓치지 않습니다(Logger.h 의 비-Debug 분기 참고).
 *
 * 배포본에서도 반드시 막아야 하는 조건에는 둘 다 맞지 않습니다. 직접 if 로 검사하고 빠져나가거나, 이어 갈 수 없으면 `reportFatalError`(Logger.h)로 멈추십시오.
 * 로그보다 아래 층(메모리 · 수학 · 컨테이너 등)는 `SW_LOG_ASSERT` · `SW_LOG_*` 를 쓸 수 없으므로 아래 9) 의 `SW_LOW_LEVEL_ASSERT` · `SW_LOW_LEVEL_ERROR` · `SW_LOW_LEVEL_WARNING` 을 씁니다.
 */
#if defined( SW_DO_CHECKS )
    /**
     * @brief 식이 거짓이면 그 식과 위치를 stderr 에 남기고 디버거에서 멈춥니다. 배포(Shipping)에서는 식째 사라집니다.
     * @note 테스트가 단언 가로채기(`test::ScopedAssertCapture`)를 걸어 두었으면 멈추지 않고 개수만 센다(`tryCaptureAssert`).
     *       대화형 에디터 실행이면 App 이 설치한 대화상자가 멈출지 묻는다(`shouldBreakOnAssert`). 선택지는 이번만 무시, 디버거 중단, 이 위치 항상 무시다.
     */
    #define SW_ASSERT( expr )                                                                                                    \
        do                                                                                                                       \
        {                                                                                                                        \
            if ( !( expr ) )                                                                                                     \
            {                                                                                                                    \
                ::sw::internal::AssertUtil::printAssertFailure( #expr, ::sw::SourceLocation::current(), SW_FUNCTION_SIGNATURE ); \
                if ( ::sw::internal::AssertUtil::tryCaptureAssert() == false &&                                                  \
                     ::sw::internal::AssertUtil::shouldBreakOnAssert( #expr, nullptr, ::sw::SourceLocation::current() ) )        \
                    SW_DEBUG_BREAK();                                                                                            \
                ::sw::internal::AssertUtil::markAssertFailed();                                                                  \
            }                                                                                                                    \
        } while ( false )
#else
    /**
     * @brief 배포(Shipping)에서는 어서션을 없앱니다(식도 평가하지 않습니다).
     * @details 식은 평가되지 않는 `sizeof` 안에 남긴다 — 단언에만 쓰는 지역 값이 배포 · Release 에서 "쓰지 않은 변수" 경고가 되지 않고, 식의 이름 오류도 모든 구성에서 잡힌다.
     */
    #define SW_ASSERT( expr )          \
        do                             \
        {                              \
            (void)sizeof( !( expr ) ); \
        } while ( false )
#endif

// ------------------------------------------------------------------------------
// 6) 플랫폼, 아키텍처, 컴파일러. `SW_PLATFORM_*`, `SW_X64` / `SW_ARM64`, `SW_COMPILER_*` 는 CMake 가 정의하고
//    `TargetMacroCheck.h`(이 파일 맨 위에서 포함)가 실제 컴파일러와 대조한다. 여기서 다시 판정하지 않는다.
// ------------------------------------------------------------------------------

// ------------------------------------------------------------------------------
// 7) DLL export / import — Engine.dll 은 SW_API, 게임/에디터 모듈은 SW_MODULE_API
//    플랫폼 갈래는 아래 원시 매크로 넷에만 둔다. 라이브러리마다의 매크로(SW_GAME_API · SW_EDITOR_API · SW_DEV_TOOLS_API …)는 CMake 가 넷 가운데 하나의
//    이름을 값으로 정의한다(`-DSW_GAME_API=SW_DLL_IMPORT`, `sw_configure_dll_exports`). 언리얼 UBT 가 모듈마다 `<MODULE>_API` 를 DLLEXPORT · DLLIMPORT 로 정의하는 자리다.
//    SW_API · SW_MODULE_API 만 여기서 고른다. Core 헤더는 Engine 을 링크하지 않는 도구(리플렉션 파서)도 읽는다.
// ------------------------------------------------------------------------------
#if defined( SW_PLATFORM_WINDOWS )
    /** @brief 이 이미지가 정의를 내보낸다. */
    #define SW_DLL_EXPORT __declspec( dllexport )
    /** @brief 다른 DLL 의 정의를 가져다 쓴다. */
    #define SW_DLL_IMPORT __declspec( dllimport )
    /**
     * @brief 정적 링크(정적 모듈 구성의 라이브러리 매크로 값, Engine 을 링크하지 않는 도구의 SW_API)에는 아무것도 붙이지 않는다.
     * @details 리플렉션 파서에게만 visibility 속성으로 보인다 — 파서는 형식에 모듈 매크로를 적었는지를 속성으로 읽는데(`validateBusBodyExport`),
     *          빈 값이면 정적 구성(Shipping)에서 적은 매크로도 "없음" 으로 읽혀 버스 본문 형식 17 개가 오류였다. POSIX 갈래와 같은 속성이다.
     */
    #if defined( __REFLECT_PARSER__ )
        #define SW_DLL_DEFAULT __attribute__( ( visibility( "default" ) ) )
    #else
        #define SW_DLL_DEFAULT
    #endif
    /**
     * @brief 내보내는 쪽의 `extern template` 선언입니다. 인스턴스화 선언에 dllexport 를 붙이면 clang 이 경고하므로(-Wdllexport-explicit-instantiation-decl) 비운다.
     *        정의 쪽은 `template class SW_API …;` 이고, 가져다 쓰는 쪽 선언은 `SW_DLL_IMPORT` 다.
     */
    #define SW_DLL_EXPORT_EXTERN_TEMPLATE
#elif defined( SW_PLATFORM_POSIX )
// ELF · Mach-O 는 넷 모두 기본 visibility 다. 명시적 인스턴스화 선언도 숨기면 다른 이미지에서 그 참조가 풀리지 않는다.
    #define SW_DLL_EXPORT                 __attribute__( ( visibility( "default" ) ) )
    #define SW_DLL_IMPORT                 __attribute__( ( visibility( "default" ) ) )
    #define SW_DLL_DEFAULT                __attribute__( ( visibility( "default" ) ) )
    #define SW_DLL_EXPORT_EXTERN_TEMPLATE __attribute__( ( visibility( "default" ) ) )
#else
    #error "Unsupported platform"
#endif

#if defined( SW_EXPORTS )
    /** @brief Engine.dll 을 빌드할 때 export 합니다. Core 의 OBJECT 라이브러리도 이 매크로로 내보냅니다. */
    #define SW_API SW_DLL_EXPORT
    /** @brief Engine.dll 이 명시적으로 인스턴스화해 내보내는 클래스 템플릿의 `extern template` 선언에 붙입니다. */
    #define SW_API_EXTERN_TEMPLATE SW_DLL_EXPORT_EXTERN_TEMPLATE
#elif defined( SW_IMPORTS )
    #define SW_API                 SW_DLL_IMPORT
    #define SW_API_EXTERN_TEMPLATE SW_DLL_IMPORT
#else
    #define SW_API                 SW_DLL_DEFAULT
    #define SW_API_EXTERN_TEMPLATE SW_DLL_DEFAULT
#endif

#if defined( SW_MODULE_EXPORTS )
    /** @brief 게임/에디터 모듈 DLL 을 빌드할 때 C-ABI 진입점을 export 합니다. */
    #define SW_MODULE_API SW_DLL_EXPORT
#else
    /** @brief 진입점은 GetProcAddress 로만 찾으므로 import 쪽이 따로 없다. */
    #define SW_MODULE_API SW_DLL_DEFAULT
#endif

// ------------------------------------------------------------------------------
// 8) 서식 검사. 아래 층 보고의 서식은 `printf` 문법이다(`snprintf`). 엔진 `formatInto` 의 `%#` 가 아니다. 어긋남은 컴파일러(`-Wformat`)가 잡는다.
// ------------------------------------------------------------------------------
#if defined( SW_COMPILER_CLANG ) || defined( SW_COMPILER_GCC )
    /** @brief `printf` 식 서식 인자를 컴파일러가 검사하게 합니다(`-Wformat`). @p formatIndex 는 서식 문자열, @p firstArgIndex 는 첫 가변 인자의 위치(1부터)입니다. */
    #define SW_PRINTF_FORMAT( formatIndex, firstArgIndex ) __attribute__( ( format( printf, formatIndex, firstArgIndex ) ) )
#else
    #define SW_PRINTF_FORMAT( formatIndex, firstArgIndex )
#endif

// ------------------------------------------------------------------------------
// 9) 로그보다 아래 층의 보고 매크로. 왜 따로 있는지는 `internal::LowLevelReportUtil`(이 파일 끝)에 적었다.
// ------------------------------------------------------------------------------
/**
 * @brief 단언이 남기는 Error 로그(`SW_LOG_ASSERT` · `SW_LOW_LEVEL_ASSERT` · 가로챈 필수 서비스 부재)의 로그 id 입니다.
 * @details 단언 경로를 일부러 지나는 테스트는 가로채기(`test::ScopedAssertCapture`)와 함께 `SW_EXPECT_LOG( SW_ASSERT_LOG_ID )` 로 그 Error 를 적는다 —
 *          id 가 없으면 테스트 틀이 기대한 로그로 받을 수 없다(부분 문자열로 가리지 않는다). 문자열 리터럴이라 `SW_LOG_ERROR_ID` 에 그대로 넣는다.
 */
#define SW_ASSERT_LOG_ID "Core.Assert"

/**
 * @brief 낮은 층 보고 매크로의 앞부분입니다. 지역 버퍼 `arrLowLevelMessage` 를 만들고 `printf` 문법의 서식과 값으로 채운다(512 자까지).
 * @note 서식은 `snprintf` 문법입니다. 엔진 `formatInto` 의 `%#` 를 쓰면 `-Wformat` 이 막습니다(`SW_PRINTF_FORMAT`).
 */
#define SW_LOW_LEVEL_FORMAT_INTERNAL( ... )                            \
    utf8 arrLowLevelMessage[::sw::internal::kLowLevelMessageCapacity]; \
    ::sw::internal::LowLevelReportUtil::formatLowLevelMessage( arrLowLevelMessage, ::sw::internal::kLowLevelMessageCapacity, __VA_ARGS__ )

/** @brief 로그보다 아래 층이 한 줄을 보고합니다(`SW_LOG_ERROR` · `SW_LOG_WARNING` 에 해당). 로그 id 는 문자열 리터럴 또는 nullptr 입니다. */
#define SW_LOW_LEVEL_INTERNAL_ID( level, pID, ... )                                                                            \
    do                                                                                                                         \
    {                                                                                                                          \
        SW_LOW_LEVEL_FORMAT_INTERNAL( __VA_ARGS__ );                                                                           \
        ::sw::internal::LowLevelReportUtil::reportLowLevel( level, ::sw::SourceLocation::current(), arrLowLevelMessage, pID ); \
    } while ( false )

/** @brief 로그보다 아래 층의 `SW_LOG_ERROR` 입니다. stderr 에 먼저 동기로 쓰고 로그로도 남깁니다. 서식은 `printf` 문법입니다. */
#define SW_LOW_LEVEL_ERROR( ... ) SW_LOW_LEVEL_INTERNAL_ID( ::sw::internal::LowLevelReportLevel::Error, nullptr, __VA_ARGS__ )

/** @brief 로그보다 아래 층의 `SW_LOG_WARNING` 입니다. 서식은 `printf` 문법입니다. */
#define SW_LOW_LEVEL_WARNING( ... ) SW_LOW_LEVEL_INTERNAL_ID( ::sw::internal::LowLevelReportLevel::Warning, nullptr, __VA_ARGS__ )

/** @brief 로그 id 를 붙인 `SW_LOW_LEVEL_WARNING` 입니다(`SW_LOG_WARNING_ID` 에 해당 — 테스트가 `SW_EXPECT_LOG` 로 적는다). id 는 문자열 리터럴입니다. */
#define SW_LOW_LEVEL_WARNING_ID( id, ... ) SW_LOW_LEVEL_INTERNAL_ID( ::sw::internal::LowLevelReportLevel::Warning, "" id, __VA_ARGS__ )

/** @brief 로그 id 를 붙인 `SW_LOW_LEVEL_ERROR` 입니다(`SW_LOG_ERROR_ID` 에 해당). id 는 문자열 리터럴입니다. */
#define SW_LOW_LEVEL_ERROR_ID( id, ... ) SW_LOW_LEVEL_INTERNAL_ID( ::sw::internal::LowLevelReportLevel::Error, "" id, __VA_ARGS__ )

/** @brief 로그보다 아래 층의 `reportFatalError` 입니다. 한 줄을 남기고(stderr 동기 + 로그 · 백엔드 비우기) 멈춥니다. 서식은 `printf` 문법입니다. */
#define SW_LOW_LEVEL_FATAL( ... )                                              \
    do                                                                         \
    {                                                                          \
        SW_LOW_LEVEL_FORMAT_INTERNAL( __VA_ARGS__ );                           \
        ::sw::internal::LowLevelReportUtil::reportFatal( arrLowLevelMessage ); \
    } while ( false )

#if defined( SW_DO_CHECKS )
    /** @brief 검사 구성의 단언 멈춤입니다(가로채기 · 대화상자는 `SW_ASSERT` 와 같다). */
    #define SW_LOW_LEVEL_ASSERT_BREAK_INTERNAL( exprText )                                                                      \
        if ( ::sw::internal::AssertUtil::tryCaptureAssert() == false &&                                                         \
             ::sw::internal::AssertUtil::shouldBreakOnAssert( exprText, arrLowLevelMessage, ::sw::SourceLocation::current() ) ) \
        SW_DEBUG_BREAK()
#else
    /** @brief 배포(Shipping)에서는 멈추지 않고 보고만 합니다(`SW_LOG_ASSERT` 와 같다 — 배포본에서도 계약이 깨진 순간을 남긴다). */
    #define SW_LOW_LEVEL_ASSERT_BREAK_INTERNAL( exprText ) (void)0
#endif

/**
 * @brief 로그보다 아래 층의 `SW_LOG_ASSERT` 입니다. 거짓이면 stderr 에 먼저 쓰고 로그로도 남긴 뒤 검사 구성에서는 멈춥니다.
 *        메시지는 `printf` 문법의 서식입니다(512 자까지).
 */
#define SW_LOW_LEVEL_ASSERT( expr, ... )                                                                                            \
    do                                                                                                                              \
    {                                                                                                                               \
        if ( !( expr ) )                                                                                                            \
        {                                                                                                                           \
            SW_LOW_LEVEL_FORMAT_INTERNAL( __VA_ARGS__ );                                                                            \
            ::sw::internal::LowLevelReportUtil::reportLowLevelAssert( #expr, arrLowLevelMessage, ::sw::SourceLocation::current() ); \
            SW_LOW_LEVEL_ASSERT_BREAK_INTERNAL( #expr );                                                                            \
            ::sw::internal::AssertUtil::markAssertFailed();                                                                         \
        }                                                                                                                           \
    } while ( false )

// ------------------------------------------------------------------------------
// 10) 컨테이너 범위 검사(SW_CHECK_INDEX · SW_CHECK_INDEX_OR_END). 자체 컨테이너의 원소 접근 입구(`operator[]` · `front` · `back` · `pop_*` ·
//       `erase( pos )` · `insert( pos )` · `subspan` …)가 쓴다. 언리얼 `TArray::RangeCheck`(메시지에 인덱스와 크기)와 MSVC `_ITERATOR_DEBUG_LEVEL` 의
//       자리다. `SW_ASSERT` 와 같은 길(검사 구성에서 stderr · 가로채기 · 대화상자 · 멈춤, 배포에서 식째 사라짐)에 인덱스와 크기를 더해 남긴다 —
//       로그를 남기지 않는 것도 `SW_ASSERT` 와 같다(로그보다 아래 층이고, 단언 가로채기 테스트가 기대 로그를 따로 적지 않게).
//       C++17 `constexpr` · `noexcept` 함수 안에서 쓸 수 있다: 실패 분기만 상수 식이 아닌 호출이라, 상수 평가에서 범위를 넘으면 컴파일 오류가 된다.
//       인자는 정수(부호 있는 것도 됨 — 음수는 `size_t` 로 바뀌어 아주 큰 수가 되어 걸린다)와 열거형이며 한 번씩만 평가한다.
// ------------------------------------------------------------------------------
#if defined( SW_DO_CHECKS )
    /** @brief `SW_CHECK_INDEX` · `SW_CHECK_INDEX_OR_END` 의 몸통입니다. @p compare 는 `<` 또는 `<=` 입니다. */
    #define SW_CHECK_INDEX_INTERNAL( index, compare, size )                                                                           \
        do                                                                                                                            \
        {                                                                                                                             \
            const size_t swCheckedIndex = static_cast<size_t>( index );                                                               \
            const size_t swCheckedSize  = static_cast<size_t>( size );                                                                \
            if ( !( swCheckedIndex compare swCheckedSize ) )                                                                          \
            {                                                                                                                         \
                if ( ::sw::internal::AssertUtil::reportIndexOutOfRange( #index " " #compare " " #size, swCheckedIndex, swCheckedSize, \
                                                                        ::sw::SourceLocation::current() ) )                           \
                    SW_DEBUG_BREAK();                                                                                                 \
                ::sw::internal::AssertUtil::markAssertFailed();                                                                       \
            }                                                                                                                         \
        } while ( false )
#else
    /** @brief 배포(Shipping)에서는 범위 검사를 없앱니다(식도 평가하지 않는다 — `SW_ASSERT` 와 같다). */
    #define SW_CHECK_INDEX_INTERNAL( index, compare, size )                                   \
        do                                                                                    \
        {                                                                                     \
            (void)sizeof( static_cast<size_t>( index ) compare static_cast<size_t>( size ) ); \
        } while ( false )
#endif

/** @brief 원소 하나를 가리키는 @p index 가 `[0, size)` 안이어야 합니다(`operator[]` · `front` · `back` · `pop_*` · `erase( pos )`). */
#define SW_CHECK_INDEX( index, size ) SW_CHECK_INDEX_INTERNAL( index, <, size )
/** @brief 끝 자리까지 허용하는 위치 · 개수 @p index 가 `[0, size]` 안이어야 합니다(`insert( pos )` · `first( n )` · `subspan` 의 시작). */
#define SW_CHECK_INDEX_OR_END( index, size ) SW_CHECK_INDEX_INTERNAL( index, <=, size )

/** @brief 코드 블록을 명시적으로 구분할 때 사용합니다 (세미콜론 없이: BLOCK( "..." )). */
#define BLOCK( message )

// ------------------------------------------------------------------------------
// 11) 비트 필드 불리언 값. 1과 0이 개수가 아니라 상태라는 점을 드러낸다.
//        비트 필드에 true/false 를 바로 대입하면 경고가 날 수 있어 SW_TRUE(1) / SW_FALSE(0) 을 쓴다.
// ------------------------------------------------------------------------------
// 형식은 uint8(비트 필드의 바탕 형식)이다 — 정수 1 · 0 이면 `b ? SW_TRUE : SW_FALSE` 가 int 가 되어 uint8 비트 필드의 중괄호 초기화에서 좁히기 오류로 멈췄다(2026-11-21 두 번).
/** @brief 비트 필드에 참(1)을 대입할 때 사용합니다. */
#define SW_TRUE static_cast<unsigned char>( 1 )
/** @brief 비트 필드에 거짓(0)을 대입할 때 사용합니다. */
#define SW_FALSE static_cast<unsigned char>( 0 )

/** @brief 템플릿 제약(SFINAE)을 한 줄로 붙입니다. */
#define SW_REQUIRES( ... ) , std::enable_if_t<( __VA_ARGS__ ), int32> = 0

// ------------------------------------------------------------------------------
// 12) SW_COUNT_OF — 정적 배열의 원소 수
// ------------------------------------------------------------------------------
/** @brief 정적 배열의 원소 개수를 컴파일 타임에 구합니다. */
#define SW_COUNT_OF( array ) ( sizeof( ::sw::ArrayCountUtil::makeCountArray( array ) ) - 1 )

// ------------------------------------------------------------------------------
// 13) 인라인, 노인라인, restrict. 핫패스 최적화 힌트.
// ------------------------------------------------------------------------------
#if defined( SW_PLATFORM_WINDOWS )
    /** @brief 강제 인라인 힌트입니다(MSVC 확장, cl · clang-cl). */
    #define SW_INLINE __forceinline
    /** @brief 인라인 금지 힌트입니다. */
    #define SW_NOINLINE __declspec( noinline )
    /** @brief 이 포인터가 다른 포인터와 겹치지 않는다(no alias)고 컴파일러에 알려 줍니다. */
    #define SW_RESTRICT __restrict
    /** @brief 빈 멤버가 자리를 먹지 않게 합니다(빈 기반 최적화를 멤버로). MS ABI 는 표준 철자를 듣지 않아 `msvc::` 철자를 쓴다(cl 16.9+ · clang 18+). */
    #define SW_NO_UNIQUE_ADDRESS [[msvc::no_unique_address]]
#elif defined( SW_PLATFORM_POSIX )
    /** @brief 강제 인라인 힌트입니다(Clang/GCC). */
    #define SW_INLINE            inline __attribute__( ( always_inline ) )
    /** @brief 인라인 금지 힌트입니다. */
    #define SW_NOINLINE          __attribute__( ( noinline ) )
    /** @brief 이 포인터가 다른 포인터와 겹치지 않는다(no alias)고 컴파일러에 알려 줍니다. */
    #define SW_RESTRICT          __restrict__
    /** @brief 빈 멤버가 자리를 먹지 않게 합니다(Itanium ABI 는 표준 철자를 듣는다). */
    #define SW_NO_UNIQUE_ADDRESS [[no_unique_address]]
#else
    #error "Unsupported platform"
#endif

// ------------------------------------------------------------------------------
// 14) 위 매크로가 부르는 형식과 함수. 이름공간 블록이 하나가 되도록 모든 매크로 정의 뒤에 모아 둔다 — 매크로 몸통은 쓰는 자리에서 펼쳐지므로 앞에 있어도 된다.
// ------------------------------------------------------------------------------
namespace sw
{
    /**
     * @struct SourceLocation
     * @brief 부른 자리(파일 · 줄)를 값으로 받습니다(C++20 `std::source_location` 자리, C++17). 파일이 nullptr 이면 모르는 자리다.
     * @details 함수의 기본 인자에 `SourceLocation::current()` 를 두면 부른 자리가 들어와, `__FILE__` · `__LINE__` 을 넘기려고 매크로로 감싸지 않아도 된다.
     *          `__builtin_FILE` · `__builtin_LINE` 은 clang · MSVC(2019 16.6 부터)가 C++17 에서도 부른 자리로 푼다.
     *          로그 매크로(`SW_LOG_*`)는 이것으로 함수가 되지 못한다. 태그(`SW_LOG_TAG`)가 타깃마다 PCH 뒤에 다시 정의돼 헤더의 기본 인자에는 PCH 의 것이 굳고, 함수 인자는 상세도 검사 전에 평가된다.
     */
    struct SourceLocation
    {
        const utf8* _pFile{ nullptr };
        int32       _line{ 0 };

        /** @brief 부른 자리입니다. 기본 인자로 쓰면 그 함수를 부른 자리다. 인자는 넘기지 않는다. */
        [[nodiscard]] static constexpr SourceLocation current( const utf8* pFile = __builtin_FILE(), int32 line = static_cast<int32>( __builtin_LINE() ) ) noexcept
        {
            return SourceLocation{ pFile, line };
        }
    };

    /**
     * @struct ArrayCountUtil
     * @brief `SW_COUNT_OF` 의 몸통입니다. 포인터를 넘기면 맞는 함수가 없어 컴파일 오류가 납니다.
     */
    struct ArrayCountUtil
    {
#if defined( SW_COMPILER_CLANG )
        /** @brief 배열 참조로부터 크기가 "원소 수 + 1" 인 배열 타입을 추론합니다(Clang). */
        template <typename T SW_REQUIRES( __is_array( T ) )>
        static auto makeCountArray( T& t ) -> utf8 ( & )[sizeof( t ) / sizeof( t[0] ) + 1];
#else
        /** @brief 배열 참조로부터 크기가 "원소 수 + 1" 인 배열 타입을 추론합니다. */
        template <typename T, size_t N>
        static utf8 ( &makeCountArray( const T ( & )[N] ) )[N + 1];
#endif
    };

    namespace internal
    {
        /** @brief 대화상자에서 고른 동작입니다. */
        enum class AssertAction : uint8
        {
            Break,        ///< 디버거로 멈춘다(디버거가 없으면 크래시 리포트가 남는다).
            IgnoreOnce,   ///< 이번만 넘긴다.
            IgnoreAlways, ///< 이 위치(파일과 줄)는 이 실행 동안 계속 넘긴다.
        };

        /** @brief 대화상자 함수입니다. @p pMessage 는 `SW_LOG_ASSERT` 의 메시지이며, 없으면 nullptr 입니다. */
        using AssertDialogFunction = AssertAction ( * )( const utf8* pExpression, const utf8* pMessage, const utf8* pFile, int32 line );

        /**
         * @struct AssertUtil
         * @brief 단언 매크로(`SW_ASSERT` · `SW_CHECK_INDEX` · `SW_LOW_LEVEL_ASSERT` · `SW_LOG_ASSERT`)가 부르는 실패 보고 · 가로채기 · 대화상자입니다. 정의는 `Core/Base/Macros.cpp` 에 있다.
         * @details 가로채기는 테스트가 단언 경로를 지나가게 할 때만 쓴다. 검사 구성의 단언은 멈추므로(`SW_DEBUG_BREAK`) 단언이 걸리는 입력을 테스트하면 프로세스가 죽는다. 가로채기를 건 동안은
         *          멈추지 않고 개수만 센다(유니티의 `LogAssert.Expect`, 언리얼 자동화의 기대 오류와 같은 역할). 대화상자는 대화형 에디터 실행에서만 App 이 설치한다(언리얼의 ensure 대화상자).
         *          설치되지 않았으면(자동 실행, 테스트, 에디터 없는 실행) 단언은 그대로 멈춘다. 대화상자를 거는 함수(등록 토큰)는 `Core/Base/ObserverSlot.h` 의 `LowLevelObserverUtil` 이다.
         */
        struct AssertUtil
        {
            /** @brief 단언 실패 분기의 끝 표지입니다. 하는 일은 없고 분석기가 여기서 길을 끊는다. 실패 뒤를 코드가 다루는 `SW_ENSURE` 에는 두지 않는다. */
            SW_ANALYZER_NO_RETURN static void markAssertFailed() noexcept {}

#if defined( SW_DO_CHECKS )
            // 멈추는 단언(`SW_ASSERT`, 멈추는 `SW_LOG_ASSERT`)은 검사 구성(SW_DO_CHECKS)에만 있으므로 아래도 검사 구성에만 둔다. 배포본에는 테스트가 단언을 끄는 함수가 없다.
            /**
             * @brief `SW_ASSERT` 가 멈추기 전에 무엇이 어디서 어긋났는지 stderr 에 남깁니다.
             * @details 디버거 없이 실행하면(CI, 테스트 자식 프로세스, 다른 사람의 PC) 크래시 리포트의 "EXCEPTION_BREAKPOINT"(리눅스는 SIGILL)와
             *          스택만 남는다. 이 함수가 없으면 어느 식이 어긋났는지 알 수 없다.
             *          그래서 식, 파일, 줄, 함수를 남기고 버퍼를 비운 뒤 멈춘다. 로거는 비동기라 멈추면 메시지를 잃을 수 있기 때문이다.
             */
            SW_API static void printAssertFailure( const utf8* pExpression, SourceLocation location, const utf8* pFunction ) noexcept;
            /**
             * @brief 범위 검사 실패 하나를 stderr 에 남기고(식 · 인덱스 · 크기 · 위치) 멈춰야 하면 true 를 반환합니다.
             * @details 가로채기(`test::ScopedAssertCapture`)가 걸려 있으면 세기만 하고 false, 대화상자가 있으면 묻는다(`shouldBreakOnAssert`).
             *          실패 쪽만 함수로 빼 호출하는 쪽(핫 루프)에는 비교 한 번과 드문 분기만 남긴다.
             */
            [[nodiscard]] SW_API static bool reportIndexOutOfRange( const utf8* pExpression, size_t index, size_t size, SourceLocation location ) noexcept;

            /** @brief 가로채기가 걸려 있으면 단언 하나를 세고 true 를 반환합니다. 부르는 쪽(`SW_ASSERT`, `SW_LOG_ASSERT`)은 멈추지 않습니다. */
            [[nodiscard]] SW_API static bool tryCaptureAssert() noexcept;
            /** @brief 가로채기를 겁니다. 겹쳐 걸 수 있으며, 건 횟수만큼 풀어야 멈춤이 돌아옵니다. 테스트 프레임워크(`ScopedAssertCapture`)가 부르는 DLL 경계의 이음새입니다. */
            SW_API static void beginAssertCapture() noexcept;
            /** @brief 가로채기 하나를 해제합니다. */
            SW_API static void endAssertCapture() noexcept;
            /** @brief 프로세스가 지금까지 가로챈 단언 수입니다. 구간의 수는 시작과 끝의 차로 측정합니다. */
            [[nodiscard]] SW_API static uint32 getCapturedAssertCount() noexcept;

            /** @brief 대화상자가 설치돼 있으면 true 를 반환합니다. */
            [[nodiscard]] SW_API static bool hasAssertDialog() noexcept;
            /** @brief "늘 무시" 로 기억한 자리 수입니다(최대 256). */
            [[nodiscard]] SW_API static uint32 getIgnoredAssertSiteCount() noexcept;
            /** @brief "늘 무시" 로 기억한 자리를 모두 잊습니다. 다음 단언부터 다시 묻습니다. */
            SW_API static void clearIgnoredAssertSites() noexcept;
            /**
             * @brief 단언이 멈춰야 하면 true 를 반환합니다. 이 위치가 "항상 무시"이면 false, 대화상자가 없으면 true(기존 동작), 있으면 대화상자에 묻습니다.
             * @details 대화상자는 한 번에 하나만 뜬다. 떠 있는 동안 다른 스레드의 단언은 잠금에서 기다린다.
             *          대화상자 구현 안에서 난 단언(같은 스레드)은 묻지 않고 true 다. 다시 물으면 이미 쥔 잠금을 또 잡아 교착한다.
             */
            [[nodiscard]] SW_API static bool shouldBreakOnAssert( const utf8* pExpression, const utf8* pMessage, SourceLocation location ) noexcept;
#endif

            // 대화상자의 사용자 설정. 대화상자는 검사 구성(SW_DO_CHECKS)에만 있지만 설정은 모든 구성에 둔다 — 에디터 환경설정이 구성마다 다른 길 없이 입히고 읽는다.
            /**
             * @brief 사용자 설정을 입힙니다(에디터 환경설정 Editor/Diagnostics). 설치와 따로다 — 설치는 App 이 실행 종류로 정하고, 이것은 설치된 대화상자를 띄울지만 정한다.
             * @param bShowDialog false 면 대화상자 없이 멈춘다(설치하지 않은 실행과 같다). 이미 "늘 무시" 로 고른 자리는 계속 넘긴다.
             * @param bRememberIgnoredSites false 면 "늘 무시" 를 이번만 넘기기로 다룬다(같은 자리에서 다시 묻는다).
             * @details 설정을 읽기 전(초기화 구간)은 둘 다 true 다. 배포(Shipping)에서는 단언이 멈추지 않으므로 값만 남는다.
             */
            SW_API static void setAssertDialogParams( bool bShowDialog, bool bRememberIgnoredSites ) noexcept;
            /** @brief 설치된 대화상자를 띄우는 설정이면 true 입니다(`setAssertDialogParams`). */
            [[nodiscard]] SW_API static bool isAssertDialogShown() noexcept;
            /** @brief "늘 무시" 를 기억하는 설정이면 true 입니다. */
            [[nodiscard]] SW_API static bool isIgnoredAssertSiteRemembered() noexcept;
        };

        /** @brief 아래 층 보고의 심각도입니다. 로그 수준 `Warning` · `Error` 와 같은 뜻입니다. */
        enum class LowLevelReportLevel : uint8
        {
            Warning,
            Error,
            Fatal, ///< `reportFatal` 만 쓴다 — Error 처럼 stderr 에 먼저 쓰고, 보고자(로그)는 줄을 남긴 뒤 백엔드를 비운다(곧 멈추므로).
        };

        /** @brief `reportContractViolation` 가 알리는, 부른 쪽이 깨뜨린 계약(전제 조건)의 종류입니다. 보고 글의 머리를 정한다. */
        enum class ContractViolation : uint8
        {
            MissingValue,   ///< 반드시 있어야 하는 값 · 서비스 · 서브시스템 조회가 비었다(읽지 않은 칸, 닫힌 범위 포함)
            DuplicateEntry, ///< 하나만 있어야 하는 등록이 이미 있다
        };

        /** @brief 한 보고의 글 버퍼 크기(널 포함)입니다. 넘치면 글자 경계에서 잘리고 `constant::log::kTruncatedMarker` 가 붙습니다. */
        static constexpr size_t kLowLevelMessageCapacity = 512;

        /**
         * @brief 보고자 함수입니다. @p pFile · @p line 은 보고한 위치(`__FILE__` · `__LINE__`)이고 @p pMessage 는 끝난 글, @p pID 는 로그 id(없으면 nullptr)입니다.
         * @return 로그가 받았으면 true(수준 필터로 버려진 것도 받은 것). 받지 못했으면(백엔드 없음) false 이고, 그러면 `Warning` 은 stderr 로 갑니다.
         */
        using LowLevelReporterFunction = bool ( * )( LowLevelReportLevel level, const utf8* pFile, int32 line, const utf8* pMessage, const utf8* pID ) noexcept;

        /**
         * @struct LowLevelReportUtil
         * @brief 로그보다 아래 층의 보고입니다. `Core/Log` 는 컨테이너 · 메모리 · 수학보다 위라서 그 아래 층은 `SW_LOG_*` 를 쓸 수 없다. 정의는 `Core/Base/Macros.cpp` 에 있다.
         * @details 아래 층은 `SW_LOW_LEVEL_ERROR` · `SW_LOW_LEVEL_WARNING` · `SW_LOW_LEVEL_ASSERT` 로 보고한다(`SW_LOG_*` 와 같은 호출 구조: 수준은 이름에, 호출하는 쪽의 이름은 인자가 아니라
         *          파일에서 자동으로 정해진다). 구조는 Godot 의 `_err_print_error` + `add_error_handler` 와 같다 — `const char*` 만 오가는 동기 통로이고, 로그가 기동 때 거는 보고자
         *          (`LowLevelObserverUtil::registerLowLevelReporter`, `Logger.cpp`)가 로그 줄로 바꾼다. Error · 단언은 보고자가 있어도 stderr 에 먼저 동기로 쓰고 flush 한 뒤 보고자에게 넘긴다
         *          (비동기 로거는 크래시 직전 메시지를 잃는다). Warning 은 보고자가 받아 가면 stderr 에 쓰지 않는다. 보고자가 없거나 받지 못하면(로거 이전 · 로거 없는 도구 · 백엔드 없음) stderr 에 남는다.
         */
        struct LowLevelReportUtil
        {
            /**
             * @brief @p pFormat(`printf` 문법)을 stderr 에 쓰고 비웁니다. 프로세스가 stderr 에 쓰는 자리는 이 함수 하나다(`cpp-style` 규칙 24 강제).
             * @details 로그를 거칠 수 없는 자리(단언 · 로거 이전 · 로거 안 · 크래시 보고)만 부른다. 고정 버퍼를 거치지 않아 긴 글(함수 서명 · 콜 스택)도 잘리지 않고, 힙을 쓰지 않는다.
             */
            SW_API static void writeStandardError( const utf8* pFormat, ... ) noexcept SW_PRINTF_FORMAT( 1, 2 );
            /** @brief @p pFormat(`printf` 문법)을 @p pBuffer 에 씁니다. @p capacity 를 넘기면 고정 버퍼 서식(`FormatString::writeEllipsis`)과 같이 끝을 `constant::log::kTruncatedMarker` 로 바꿔 잘렸음을 드러냅니다. */
            SW_API static void formatLowLevelMessage( utf8* pBuffer, size_t capacity, const utf8* pFormat, ... ) noexcept SW_PRINTF_FORMAT( 3, 4 );
            /** @brief 한 줄을 보고합니다. `Error` 는 stderr 에 먼저 쓰고 보고자에게 넘기며, `Warning` 은 보고자가 받지 못할 때만 stderr 로 갑니다. @p pID 는 로그 id 입니다. */
            SW_API static void reportLowLevel( LowLevelReportLevel level, SourceLocation location, const utf8* pMessage, const utf8* pID = nullptr ) noexcept;
            /** @brief 단언 실패 하나를 `Error` 로 보고합니다(`SW_LOG_ASSERT` 와 같은 모양의 글, 로그 id `SW_ASSERT_LOG_ID`). */
            SW_API static void reportLowLevelAssert( const utf8* pExpression, const utf8* pMessage, SourceLocation location ) noexcept;
            /**
             * @brief 부른 쪽이 전제 조건을 깨뜨렸을 때 부르는 유일한 보고 함수입니다. 모든 구성에서 `Error` 를 stderr 에 먼저 쓰고 로그로 남긴 뒤 `abort` 합니다.
             *        @p pSubject 는 어느 호출이었는지 알리는 글입니다(대개 `SW_FUNCTION_SIGNATURE` 나 타입 이름).
             * @details `SW_ASSERT` 는 Release 에서 사라져 부른 쪽의 `*pFound` 가 조용한 널 역참조가 되고, `SW_LOG_ASSERT` 는 Release 에서 로그만 남기고 이어 가 같은 결과가 된다.
             *          필수 값의 부재 · 중복 등록은 호출 순서의 결함이라 폴백 없이 모든 구성에서 멈춘다(`SubsystemCollection::get` · `addSubsystem` · `engine::getSubsystem` · `AssetHandle` · `TaskFuture` · `DataPath` 가 쓴다).
             *          검사 구성에서 테스트가 단언 가로채기(`test::ScopedAssertCapture`)를 걸었을 때만 멈추지 않고 개수를 세고 반환한다. 가로채기는 검사 구성(SW_DO_CHECKS)에만 있으므로
             *          멈춤을 프로세스 안에서 확인하는 테스트는 `ScopedAssertCapture::kAssertsAreActive` 인 구성에서만 부른다. 반환 뒤의 결과는 읽지 않는다.
             */
            SW_ANALYZER_NO_RETURN SW_API static void reportContractViolation( const utf8* pSubject, ContractViolation violation = ContractViolation::MissingValue ) noexcept;
            /**
             * @brief 반드시 있어야 하는 조회 결과 @p pValue 의 참조입니다. 널이면 `reportContractViolation` 으로 모든 구성에서 멈춥니다(`optional` 판은 `expected::value( pSubject )`).
             * @param pSubject 어느 호출이었는지의 글(대개 `SW_FUNCTION_SIGNATURE`). 호출한 함수의 이름을 알리려면 부르는 쪽에서 넘긴다.
             */
            template <typename T>
            [[nodiscard]] static T& requireNonNull( T* pValue, const utf8* pSubject ) noexcept
            {
                if ( pValue == nullptr )
                    reportContractViolation( pSubject );
                return *pValue;
            }
            /**
             * @brief 치명 오류 한 줄을 남기고 프로세스를 멈춥니다. 엔진에서 `std::abort` 를 부르는 유일한 자리입니다(`reportFatalError` · `SW_LOW_LEVEL_FATAL` 이 부른다).
             * @details stderr 에 먼저 동기로 쓰고(로거 이전 · 정적 초기화 중에도 남는다) 로그 보고자에게 넘긴다. 보고자는 줄을 쓰고 비동기 백엔드를 비운다
             *          (`Logger::flushGlobalForCrash`) — 직접 `std::abort` 를 부르면 이 둘을 빠뜨려 크래시 직전 줄을 잃는다.
             */
            [[noreturn]] SW_API static void reportFatal( const utf8* pMessage, SourceLocation location = SourceLocation::current() ) noexcept;
        };
    } // namespace internal
} // namespace sw
