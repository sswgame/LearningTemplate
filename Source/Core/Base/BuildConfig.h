/**
 * @file BuildConfig.h
 * @brief 빌드 구성 깃발과 이름 상수입니다. 배포 · 검사 · Debug · 정적 모듈 깃발(`SW_SHIPPING` · `SW_DO_CHECKS` · `SW_DEBUG` · `SW_STATIC_MODULES`)의 C++ 짝,
 *        DLL 모듈 스위치 `SW_WITH_DYNAMIC_MODULES`, 그 깃발로 고르는 진단 기본값, CMake 가 정한 구성 · 플랫폼 · 타깃 이름을 한 곳에 둔다(언리얼 `Build.h` 자리).
 * @details 깃발 쪽은 CMake 이름 매크로 없이도 컴파일된다. 리플렉션 파서의 libclang 해석은 플랫폼 매크로만 받으므로(`ReflectionCodeGen.cmake`) 이 헤더를 포함하는
 *          기반 헤더(`MemoryTag.h` 등)도 읽힌다. 이름 상수(`kConfigName` · `kPlatformName` · `kTargetName`)는 세 매크로가 모두 있을 때만 생기고,
 *          sw_global_options 를 링크하지 않은 타깃에서 쓰면 그 자리가 컴파일 오류다(값을 지어내지 않는다).
 *          이름의 원본은 CMake 한 곳이다. `SW_BUILD_CONFIG_NAME` · `SW_TARGET_NAME` 은 `cmake/Modules/Build/OutputLayout.cmake`,
 *          `SW_PLATFORM_NAME` 은 `cmake/Toolchain/Platform*.cmake` 의 플랫폼 파일이 정의한다. 코드에서 `#if` 사슬로 다시 만들지 않는다.
 *          클라이언트 · 서버 코드를 담는지는 타깃 이름에서 만든 상수라 전처리 갈래(`#if`)로 클라이언트 구역을 두지 못한다(`TargetMacroCheck.h`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

/**
 * @brief DLL 모듈을 올리고 내리는가입니다. 모듈을 정적으로 한 실행 파일에 링크하는 구성(`SW_STATIC_MODULES` — 배포 전부, 웹 · Android 개발 구성
 *        Web-Release · Android-Release)은 0 이다(언리얼 `IS_MONOLITHIC`). CMake 옵션 `SW_STATIC_MODULES` 가 정의한다(cmake/Modules/Build/OutputLayout.cmake).
 * @details 0 이면 모듈 언로드 장치(언로드 · 섀도 복사 · 미룬 언로드), RHI 백엔드 DLL 로드, 핫 리로드(DevTools `Module/HotReload/` — `IDevToolsModule` 의 리로드 창구는 리로드가 없다고 답한다),
 *          에디터 모듈 올리기가 빠진다. 쓰는 코드가 남으면 그 구성이 컴파일에서 멈춘다. 배포인지(`SW_SHIPPING`: 진단 · 개발 도구 · 테스트)와는 따로다.
 *          값만 다른 갈래는 `build::kStaticModules` 를, 헤더 · 함수가 없는 갈래는 이 매크로를 쓴다.
 */
#if defined( SW_STATIC_MODULES )
    #define SW_WITH_DYNAMIC_MODULES 0
#else
    #define SW_WITH_DYNAMIC_MODULES 1
#endif

#if defined( SW_SHIPPING ) && SW_WITH_DYNAMIC_MODULES
    #error "A shipping build links its modules statically - SW_SHIPPING needs SW_STATIC_MODULES (cmake/Modules/Config/BuildOptions.cmake)"
#endif

// 플랫폼의 열거자(`build::Platform` · 사용자 설정의 `UserSettingPlatform`) · 데이터 이름(`build::kArrPlatformID`) · 이 빌드의 플랫폼(`build::kPlatform`)을 한 목록에서 낸다.
// 셋째 칸은 그 플랫폼의 툴체인 파일(`cmake/Toolchain/Platform*.cmake`)이 정의하는 매크로다. 플랫폼을 더하면 여기 한 줄이다(그 플랫폼의 컴파일러 대조는 `TargetMacroCheck.h` 에 적는다).
#define SW_BUILD_PLATFORM_LIST( X )              \
    X( Windows, "windows", SW_PLATFORM_WINDOWS ) \
    X( Linux, "linux", SW_PLATFORM_LINUX )       \
    X( Android, "android", SW_PLATFORM_ANDROID ) \
    X( Web, "web", SW_PLATFORM_WEB )

namespace sw::build
{
    template <typename T>
    struct AbsentInShipping;

#if defined( SW_SHIPPING )
    /**
     * @brief 배포 구성이면 true 입니다. 개발 · 배포 차이가 값뿐이면 이 상수를 `if` · `if constexpr` 로 읽는다 — 두 갈래가 모든 구성에서 컴파일된다.
     * @details 갈래 하나가 다른 구성에 없는 헤더 · 모듈을 쓰면 그 자리만 `#if defined( SW_SHIPPING )`, 기능 전체가 배포에 없으면 그 기능이 스스로 등록하고 호스트는 찾기만 한다
     *          (빈 구현 파일 없이 기능이 스스로 등록). 규칙은 `docs/agents/CppStyle.md "Build configuration switches"`.
     */
    inline constexpr bool kShipping = true;
    /** @brief 개발 도구만 쓰는 형식입니다 — 배포는 빈 자리(`AbsentInShipping`), 그 밖의 구성은 @p T 그대로입니다. */
    template <typename T>
    using PresentInDev = AbsentInShipping<T>;
    /** @brief 배포의 개발 전용 칸 형식입니다(`SW_DEV_MEMBER` 만 씁니다). 담을 것이 없어 대입은 버립니다. */
    template <typename T>
    class DevMemberStatic final : public T
    {
    public:
        constexpr DevMemberStatic() noexcept {}
        template <typename TValue>
        const DevMemberStatic& operator=( TValue&& ) const noexcept { return *this; }
    };
    /**
     * @brief 배포에서 비는 형식의 멤버 선언입니다(`SW_DEV_MEMBER( DevCounter ) _x;`). 개발 구성은 그 형식의 비정적 멤버, 배포는 객체 크기에 들지 않는 static 칸입니다.
     * @details 배포의 칸은 static 이라 생성자 초기화 목록과 멤버 포인터(`&C::_x`)를 쓰지 않는다. 초기값은 선언의 `{}` 로 적는다.
     */
    #define SW_DEV_MEMBER( ... ) static inline ::sw::build::DevMemberStatic<__VA_ARGS__>
    /**
     * @brief 배포에서 비는 형식의 몸통에 적습니다(`SW_DEV_MEMBER_GUARD( 형식 )`). 배포의 기본 생성을 `protected` 로 막아 `SW_DEV_MEMBER` 만 만든다 —
     *        직접 둔 비정적 멤버는 배포 컴파일에서 진다. 개발 구성에서는 아무것도 아니다.
     * @details 생성자는 `= default` 가 아니라 `{}` 다. `= default` 면 C++17 집합체가 되어 선언의 `{}` 가 막힌 생성자를 거치지 않는다.
     */
    #define SW_DEV_MEMBER_GUARD( TypeName ) \
    protected:                              \
        constexpr TypeName() noexcept       \
        {                                   \
        }                                   \
                                            \
    public:
#else
    inline constexpr bool kShipping = false;
    template <typename T>
    using PresentInDev = T;
    #define SW_DEV_MEMBER_GUARD( TypeName )
    // 형식 글과 멤버 이름이 소스에 그대로 남는다(리플렉션 파서가 선언에서 읽는다). 칸을 두는 곳은 모두 `sw` 안이다.
    #define SW_DEV_MEMBER( ... ) __VA_ARGS__
#endif

    /**
     * @struct AbsentInShipping
     * @brief 배포에 없는 것의 자리입니다(`PresentInDev` 가 배포에서 고릅니다). 상태가 없다.
     * @details 개발 도구만 거는 칸 · 목록 · 대리자 · 값은 호출처에 조건 갈래를 두지 않고 형식으로 뺀다. 칸 · 목록 · 대리자(`Subscription::Target` · `RegistrationList` ·
     *          `Delegate`)는 원소 형식에 씌우고(`Subscription::Target<build::PresentInDev<T>, Subscription::Capacity::Single>`), 값 멤버는 통째로 씌운다(`build::PresentInDev<T*>`). 각 틀은 이 표지를 받는 특수화를 자기 헤더에 두어
     *          저장 없는 빈 것이 되고, `get` · `isBound` 가 컴파일 때 nullptr · false 라 부르는 갈래가 사라진다(언리얼 `ENABLE_RHI_VALIDATION` 자리).
     *          빈 것도 비정적 멤버면 객체마다 1 바이트 이상이 남으므로 멤버는 `SW_DEV_MEMBER` 로 선언한다.
     */
    template <typename T>
    struct AbsentInShipping
    {
        SW_DEV_MEMBER_GUARD( AbsentInShipping )
    };

    /** @brief 배포에 없는 포인터입니다. 컴파일 때 nullptr 로 읽힌다(대입은 `DevMemberStatic` 이 버린다). */
    template <typename T>
    struct AbsentInShipping<T*>
    {
        SW_DEV_MEMBER_GUARD( AbsentInShipping )
        // NOLINTNEXTLINE(misc-explicit-constructor): 개발 구성의 포인터 칸과 같은 식으로 읽히려면 암시 변환이어야 한다
        constexpr operator T*() const noexcept { return nullptr; }
    };

    /** @brief @p T 가 배포에 없는 것(`AbsentInShipping`)인지입니다. */
    template <typename T>
    struct IsAbsentInShipping
    {
        static constexpr bool kValue = false;
    };
    template <typename T>
    struct IsAbsentInShipping<AbsentInShipping<T>>
    {
        static constexpr bool kValue = true;
    };

#if defined( SW_DO_CHECKS )
    /**
     * @brief 우리 불변식 검사(단언 · 스레드 소유 · 잠금 깊이 …)를 컴파일한 구성이면 true 입니다 — `SW_DO_CHECKS` 의 C++ 짝(배포가 아니면 켜진다).
     * @details 검사 결과를 값으로만 읽는 자리(테스트의 기대 수 등)는 `#if` 대신 이 상수를 쓴다. 검사 코드 자체(배포에 없는 함수 · 멤버)는 그대로 `SW_DO_CHECKS` 로 가른다.
     */
    inline constexpr bool kDoChecks = true;
#else
    inline constexpr bool kDoChecks = false;
#endif
#if defined( SW_DEBUG )
    /**
     * @brief Debug 구성이면 true 입니다. 비용이 커서 Debug 에만 켜는 진단(프로파일 카운터 · 셰이더 라이브 리로드 · 경고 한 줄)을 `if constexpr` 로 가른다 —
     *        두 갈래가 모든 구성에서 컴파일되어 묶음 검증이 짓지 않는 Debug 갈래가 썩지 않는다. 단언 · 검사는 이것이 아니라 `kDoChecks`(`SW_DO_CHECKS`, 배포가 아니면 켜진다)다.
     */
    inline constexpr bool kDebug = true;
#else
    inline constexpr bool kDebug = false;
#endif
#if defined( SW_STATIC_MODULES )
    /**
     * @brief 모듈(엔진 · RHI 백엔드 · GameFramework · 키트 · 게임)을 한 실행 파일에 정적으로 링크한 구성이면 true 입니다 — 배포 전부와 웹 · Android 개발 구성.
     * @details 정적 구성은 게임 하나를 굽고(`config::kGameName`), 설정을 디스크의 프로젝트 폴더가 아니라 구운 JSON 으로 읽는다
     *          (기기에는 프로젝트 폴더가 없다). 에디터 모듈 · 핫 리로드가 없다. 값만 다른 갈래는 이 상수를, 헤더 · 함수가 없는 갈래는 `SW_WITH_DYNAMIC_MODULES` 를 쓴다.
     */
    inline constexpr bool kStaticModules = true;
#else
    inline constexpr bool kStaticModules = false;
#endif
    /** @brief 빌드하는 플랫폼입니다. 값은 `kArrPlatformID` 의 줄 번호이고, 사용자 설정의 `UserSettingPlatform` 이 같은 목록에서 나온다. */
    enum class Platform : uint8
    {
#define SW_BUILD_PLATFORM_ENUMERATOR( id, text, macro ) id,
        SW_BUILD_PLATFORM_LIST( SW_BUILD_PLATFORM_ENUMERATOR )
#undef SW_BUILD_PLATFORM_ENUMERATOR
        Count,
    };
    /** @brief 데이터에 적는 플랫폼 이름입니다(에셋 태그 `platform` 축 · 계정 서버). `kPlatformName` 의 소문자이고 `Platform` 순서다. */
    inline constexpr const utf8* kArrPlatformID[] = {
#define SW_BUILD_PLATFORM_ID( id, text, macro ) text,
        SW_BUILD_PLATFORM_LIST( SW_BUILD_PLATFORM_ID )
#undef SW_BUILD_PLATFORM_ID
    };
// 목록의 줄에서는 `defined()` 를 쓸 수 없어(전처리 줄 전용) 매크로를 펼친 글로 본다 — 정의된 매크로는 펼친 글이 제 이름과 다르고, 정의되지 않은 이름은 펼쳐도 그대로다.
// 이름 글(`#macro`)은 줄 매크로 안에서 바로 뜬다. 다른 매크로에 인자로 넘기면 넘기기 전에 펼쳐진다.
#define SW_BUILD_PLATFORM_MACRO_TEXT( macro )       #macro
#define SW_BUILD_PLATFORM_IS_DEFINED( macro, name ) ( string_view( SW_BUILD_PLATFORM_MACRO_TEXT( macro ) ) != ( name ) )
// `0 +( … ) +( … )` 로 줄을 세는 목록 매크로다
#define SW_BUILD_PLATFORM_COUNT( id, text, macro )  +( SW_BUILD_PLATFORM_IS_DEFINED( macro, #macro ) ? 1 : 0 )
#define SW_BUILD_PLATFORM_SELECT( id, text, macro ) SW_BUILD_PLATFORM_IS_DEFINED( macro, #macro ) ? Platform::id:
    static_assert( ( 0 SW_BUILD_PLATFORM_LIST( SW_BUILD_PLATFORM_COUNT ) ) == 1,
                   "Exactly one platform macro of SW_BUILD_PLATFORM_LIST must be defined (cmake/Toolchain/Platform*.cmake via sw_global_options)." );
    /** @brief 이 빌드의 플랫폼입니다. 플랫폼 갈래는 이름 글(`kPlatformName`)을 견주지 않고 이 상수로 고른다. */
    inline constexpr Platform kPlatform = SW_BUILD_PLATFORM_LIST( SW_BUILD_PLATFORM_SELECT ) Platform::Count;
#undef SW_BUILD_PLATFORM_SELECT
#undef SW_BUILD_PLATFORM_COUNT
#undef SW_BUILD_PLATFORM_IS_DEFINED
#undef SW_BUILD_PLATFORM_MACRO_TEXT
    /** @brief 데이터에 적는 이 빌드의 플랫폼 이름입니다. */
    inline constexpr const utf8* kPlatformID = kArrPlatformID[static_cast<size_t>( kPlatform )];
    /** @brief Android 빌드면 true 입니다. */
    inline constexpr bool kAndroid = kPlatform == Platform::Android;

    // 진단 기본값. 구성마다 켜고 끄는 진단을 파일마다 따로 고르지 않고 여기서 정한다(언리얼 `Build.h` 의 `STATS` · `ENABLE_LOW_LEVEL_MEM_TRACKER` 자리).
    /**
     * @brief 메모리 진단(CRT 누수 검사 · 메모리 태그 추적 · 누수 창)을 켜는 구성이면 true 입니다. 할당마다 추적 비용이 붙어 Debug 만 켠다.
     * @details ASan 구성은 Release 라 여기서 꺼진다. Windows ASan 은 CRT 디버그 힙을 쓸 수 없고 힙 오용은 ASan 이 직접 잡는다(언리얼 -EnableASan 도 메모리 추적을 더하지 않는다).
     */
    inline constexpr bool kMemoryDiagnostics = kDebug;
    /** @brief 기동 때 진단을 켜는 시작 인자(`-deadlock-detection` 의 `sw::mutex` 잠금 추적 · `-memory-tracking` 의 할당 추적)를 받는 구성이면 true 입니다. 배포는 둘 다 짓지 않는다. */
    inline constexpr bool kDiagnosticArguments = kShipping == false;
    /**
     * @brief 그래픽 API 의 개발 진단 확장(Vulkan `VK_EXT_device_fault` — 장치 소실 때 결함 주소 · 공급사 코드)을 켜는 구성이면 true 입니다. 배포는 확장을 켜지 않는다.
     * @details 장치 소실 브레드크럼(DRED · GPU 표지)은 배포에서도 시작 인자로 켜는 런타임 스위치라(`RHIDiagnosticSwitch`) 여기 들지 않는다.
     */
    inline constexpr bool kGraphicsDeviceFaultReport = kShipping == false;
    /** @brief 비싼 프로파일 카운터(`SW_PROFILE_COUNT_VERBOSE`, 항목마다 세는 값)를 세는 구성이면 true 입니다. 언리얼 stat 의 verbose 단계 자리다. */
    inline constexpr bool kVerboseProfileCounters = kDebug;

#if defined( SW_BUILD_CONFIG_NAME ) && defined( SW_PLATFORM_NAME ) && defined( SW_TARGET_NAME )
    /** @brief 빌드 구성 이름입니다("Debug" · "Release" · "Shipping"). */
    inline constexpr const utf8* kConfigName = SW_BUILD_CONFIG_NAME;
    /** @brief 플랫폼 이름입니다("Windows" · "Linux" · "Android" · "Web"). */
    inline constexpr const utf8* kPlatformName = SW_PLATFORM_NAME;
    /** @brief 빌드 타깃 종류 이름입니다("Game" · "Client" · "Server"). CMake `SW_TARGET_TYPE` 이 정합니다. */
    inline constexpr const utf8* kTargetName = SW_TARGET_NAME;
    /** @brief 이 빌드에 클라이언트 코드(창 · 렌더 · 입력 장치 · 오디오 장치)가 들어 있으면 true 입니다(Game · Client). */
    inline constexpr bool kWithClientCode = string_view( kTargetName ) != "Server";
    /** @brief 이 빌드에 서버 코드가 들어 있으면 true 입니다(Game · Server). */
    inline constexpr bool kWithServerCode = string_view( kTargetName ) != "Client";
    static_assert( string_view( kTargetName ) == "Game" || string_view( kTargetName ) == "Client" || string_view( kTargetName ) == "Server",
                   "SW_TARGET_NAME must be Game, Client or Server (SW_TARGET_TYPE via sw_global_options)" );
#endif
} // namespace sw::build
