# ==============================================================================
# @file cmake/Modules/Config/BuildOptions.cmake
# @brief SW Engine 전역 기능 빌드 옵션(SW_*) 및 워크스페이스 메타데이터 정의
#
# [CMake 이름 규칙] — 정본은 docs/agents/NamingCpp.md CMake 절:
# - sw_snake_case     : 우리 function()(매크로는 쓰지 않는다) · 내부 INTERFACE 타깃 (예: sw_add_module_library, sw_global_options)
# - SW_UPPER_SNAKE    : option() · 캐시 · 전역 변수 · C++ 컴파일 정의 (예: SW_ENABLE_PCH, SW_FLAG_LIBRARIES)
# - snake_case        : 함수 지역 · 파일 임시 변수(sw 접두 없음), cmake_parse_arguments 접두는 ARG
# 이 파일은 project() 앞에 정해지는 것만 둔다: 상수 기본값 옵션(SW_*) · 메타데이터 · 이 구성의 낱말(플랫폼 · 구성 · 빌드 타깃 — 2-2).
# 컴파일러 · 대상 OS 를 알아야 푸는 옵션은 DerivedOptions.cmake(project() 뒤)다 — 타깃 함수는 cmake/Modules/Build/, 찾은 도구 경로 캐시는 찾는 파일이 둔다.
# ==============================================================================

include("${CMAKE_CURRENT_LIST_DIR}/Log.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/AutoOption.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/TargetPlatform.cmake")

# ------------------------------------------------------------------------------
# 1) 워크스페이스 메타데이터(C++ 표준은 17 하나 — cmake/Toolchain/CppStandard.cmake)
# ------------------------------------------------------------------------------
set(SW_WORKSPACE_NAME "Workspace")
set(SW_PROJECT_VERSION "1.0.0")

# ------------------------------------------------------------------------------
# 2) 핵심 빌드 및 아키텍처 기능 옵션 (SW_* / option) — 논리 그룹별 알파벳 정렬
# ------------------------------------------------------------------------------
# 2-1) 빌드 모드 및 엔진 기능 옵션(GameFramework · 게임 · 리플렉션은 늘 짓는다 — 끄는 옵션을 두지 않는다)
# 아래 옵션들의 기본값이 이 값에 따라 갈리므로 가장 먼저 선언한다.
option(SW_SHIPPING_BUILD "배포용 단일 실행 파일 정적 링크 빌드 (Editor 모듈 제외 및 최고 성능 최적화)" OFF)

# 모듈(Engine · GameHost · RHI 백엔드 하나 · GameFramework · 키트 · 활성 게임 · DevTools)을 한 실행 파일에 정적으로 링크한다(언리얼 `IS_MONOLITHIC`).
# 배포는 늘 켜고(아래), 개발 구성 중에는 모듈을 동적으로 올리지 못하는 플랫폼(웹 · Android — 프리셋 Web-Release · Android-Release)이 켠다.
# 켜면 동적 로딩을 전제한 것(핫 리로드 `Dev/Tools/Module/HotReload` · 에디터 모듈 · RHI 백엔드 DLL · 모듈 매니페스트 해석)을 짓지 않고, 그 코드는 `SW_WITH_DYNAMIC_MODULES`
# (Core/Base/BuildConfig.h)로 컴파일에서 빠진다. 배포인지(진단 · 개발 도구 · 테스트 · 자동화 실행기)는 `SW_SHIPPING_BUILD` 가 따로 정한다 — 정적 개발 구성은
# DevTools(자동화 실행기 · 콘솔)와 테스트를 담는다(감사 P-9, 언리얼 Development + Gauntlet).
option(SW_STATIC_MODULES "모듈을 한 실행 파일에 정적 링크 — 배포는 늘 켠다, 웹 · Android 개발 구성(Web-Release · Android-Release)도 켠다. 핫 리로드 · 에디터 없음" OFF)
if(SW_SHIPPING_BUILD AND NOT SW_STATIC_MODULES)
	set(SW_STATIC_MODULES ON) # 캐시 값은 그대로 두고 같은 이름의 보통 변수로 가린다(AutoOption.cmake 와 같은 방식)
endif()

# 리눅스 클라이언트의 Wayland 창 계층(`Engine/Platform/Window/Linux/Wayland`). 켜면 wayland-client · wayland-cursor · xkbcommon · wayland-protocols ·
# wayland-scanner 가 모두 있어야 한다(없으면 구성이 선다). 실행에서 고르는 것은 환경 변수 `SW_WINDOW_BACKEND=wayland` 이다(기본은 X11).
# 확인은 헤드리스 weston 이 있는 리눅스 환경에서만 한다 — 이 PC 에서는 리눅스 빌드를 하지 않는다.
option(SW_ENABLE_WAYLAND "리눅스 클라이언트에 Wayland 창 계층을 짓는다" OFF)

# 리눅스 클라이언트의 AT-SPI 스크린 리더 브리지(`Engine/UI/Accessibility/Linux`). 켜면 libdbus-1(pkg-config `dbus-1`)이 있어야 한다(없으면 구성이 선다).
# 확인은 Orca + at-spi2 를 올린 세션에서만 한다. 확인 전이라 기본은 끈다.
option(SW_ENABLE_ATSPI "리눅스 클라이언트에 AT-SPI 접근성 브리지를 짓는다" OFF)

# 리눅스 X11 입력 주입기(`Dev/Tools/Client/Input/Linux/XTestInputInjectorSubsystem`, 개발 명령 `input.xtest`). 선택 의존이다 — 켰는데 libxtst(pkg-config `xtst`)가 없으면
# 구성을 세우지 않고 기능만 끈 채 "XTest 주입기 없음"을 알린다(`XTestInputInjectorSubsystem::open()` 이 Unsupported). 패키지: libxtst-dev.
option(SW_ENABLE_XTEST "리눅스 클라이언트에 XTest 입력 주입기를 짓는다(libxtst 가 없으면 기능을 끈다)" OFF)

# 끄면 활성 게임(과 그 밖의 켜진 비키트 모듈)이 의존으로 닿지 않는 키트를 짓지 않는다. 기본은 끈다 — 언리얼이 프로젝트가 켠 플러그인만 짓는 것과 같다(일상 빌드 시간).
# 모든 키트가 컴파일되는지는 켜 두는 Ninja-Release 프리셋이 본다.
option(SW_BUILD_UNUSED_KITS "활성 게임이 쓰지 않는 장르 키트도 빌드(끄면 게임 의존으로 닿는 키트만)" OFF)
option(SW_ENABLE_PCH "빌드 속도 단축을 위한 프리컴파일드 헤더(PCH) 사용" ON)

# 배포 빌드가 팩을 굽는가. 끄면 호스트 개발 빌드(SW_HOST_BUILD_DIR)를 요구하지 않고 CookAssets 를 만들지 않는다 — 다른 기계에서 구운 팩을 받는
# `build-package --packs` 가 끈다(ARM64 서버 장비, docs/agents/Platform.md). 교차 빌드는 호스트의 ReflectionParser 가 들어 끌 수 없다. 개발 구성은 이 값을 보지 않는다.
option(SW_COOK_PACKS "배포 빌드가 호스트 개발 빌드로 팩을 굽는다 — 끄면 build-package --packs 로 받은 팩만 담는다" ON)

option(SW_ENABLE_SANITIZER "Address/UB Sanitizer 컴파일러 플래그 모듈 활성화" OFF)

# 어떤 새니타이저인가. address(ASan+UBSan, 기본) 와 thread(TSan)는 함께 켤 수 없다 — 런타임이 서로 다른 섀도 메모리를 쓴다.
# TSan 은 GNU/Clang(리눅스)만 된다(clang-cl 은 지원하지 않는다).
set(SW_SANITIZER_TYPE "address" CACHE STRING "SW_ENABLE_SANITIZER 가 켤 새니타이저: address | thread")
set_property(CACHE SW_SANITIZER_TYPE PROPERTY STRINGS address thread)

# 커버리지 안내 퍼징(libFuzzer) — 엔진에 커버리지 계측(`-fsanitize=fuzzer-no-link`)을 건다(프리셋 Linux-Fuzz, 퍼저 대상은 `sw_add_fuzz_target`). 리눅스 clang + ASan 만
# (Windows 의 clang_rt.fuzzer 는 정적 CRT 뿐이라 엔진과 링크되지 않는다).
option(SW_ENABLE_FUZZING "리눅스 clang + ASan 에서 엔진 커버리지 계측(libFuzzer)" OFF)

# Windows 프리셋은 모두 유니티 빌드를 켠다(사용자 2026-12-15, 빌드 시간). 묶은 TU 는 앞 소스의 include 를 빌려 빠진 include 를 가리므로, 묶음 검증은
# 바뀐 소스를 묶음 밖에서 하나씩 더 컴파일해 본다(Scripts/verify/separate_compile.py). 켜면 라이브러리 · 모듈 타깃 모두를 같은 크기로 묶는다(`sw_set_unity_build`).
option(SW_ENABLE_UNITY_BUILD "라이브러리 · 모듈 타깃에 CMake UNITY_BUILD(여러 소스를 합쳐 컴파일) 사용 — Windows 프리셋과 Linux Release 가 켠다. Debug 구성에서는 무시한다" OFF)
set(SW_UNITY_BATCH_SIZE 12 CACHE STRING "유니티 파일 하나에 묶는 소스 수(모든 타깃 한 값)")

# 2-2) 이 구성의 낱말 — 플랫폼 · 구성 · 빌드 타깃. project() 앞에 정한다: configure 생성기 한 프로세스(run-generators)가 이 값으로 모듈을 해석한다
#      (GenerateConfigConstants.cmake). 매니페스트(`_listExcludedPlatform` · `_listConfiguration` · `_listTarget`) · 런타임 ModuleCatalog 와 같은 낱말이다.
# 빌드 타깃 종류 — 언리얼 TargetType(Game · Client · Server)과 같은 자리. 코드 상수(`sw::build::kWithClientCode` · `kWithServerCode` — `SW_TARGET_NAME`,
# cmake/Modules/Build/OutputLayout.cmake)가 이 값을 따른다.
# Game   — 클라이언트 + 서버 코드 전부(개발 · 에디터 · 한 프로세스 서버/클라 테스트 · 리슨 서버). App 과 Server 를 짓는다.
# Client — 서버 전용 모듈이 없는 플레이어 배포본. App 만 짓는다.
# Server — 클라이언트 전용 모듈(에디터 · RHI 백엔드)과 창 · GPU · 오디오 장치 코드가 없는 전용 서버. Server 만 짓는다.
# auto 는 정적 모듈 구성(Shipping · 웹 · Android 개발)이면 Client, 그 밖은 Game 이다.
set(derived_option "Game")
if(SW_STATIC_MODULES)
	set(derived_option "Client")
endif()
sw_resolve_auto_option(SW_TARGET_TYPE "${derived_option}" "빌드 타깃 종류: auto(정적 모듈 구성=Client, 그 밖=Game) | Game | Client | Server" Game Client Server)
unset(derived_option)

if(SW_SHIPPING_BUILD)
	set(SW_CONFIGURATION_NAME "Shipping")
else()
	set(SW_CONFIGURATION_NAME "Dev")
endif()

# 대상 플랫폼 — project() 앞이라 CMAKE_SYSTEM_NAME 이 없다. 교차 프리셋이 준 vcpkg triplet, 없으면 호스트로 정하고 project() 뒤에 CMAKE_SYSTEM_NAME 으로
# 다시 찾아 같은지 본다(OutputLayout.cmake). 정적 모듈 구성의 앞선 조건도 여기서 본다 — 어긋나면 생성기를 돌리기 전에 멈춘다.
set(host_system_name "${CMAKE_HOST_SYSTEM_NAME}")
if(CMAKE_HOST_WIN32)
	set(host_system_name "Windows")
endif()
sw_get_target_platform("" "${VCPKG_TARGET_TRIPLET}" "${host_system_name}" SW_PLATFORM_NAME platform_loads_modules)
if(NOT platform_loads_modules AND NOT SW_STATIC_MODULES)
	sw_log(Config FATAL_ERROR "BuildConfig: ${SW_PLATFORM_NAME} cannot load modules dynamically - configure with SW_STATIC_MODULES=ON (presets ${SW_PLATFORM_NAME}-Release or ${SW_PLATFORM_NAME}-Shipping)")
endif()
unset(host_system_name)
unset(platform_loads_modules)

# 정적 모듈 구성이 Engine 에 정적으로 넣는 RHI 백엔드 하나 — 쿠킹 표(Config/Build/CookContract.json rhi_backends)의 이름 그대로(별칭 · 소문자는 구성 실패).
# 캐시에는 auto(또는 사람이 고른 이름)만 두고, 푼 값은 모듈 해석(Scripts/generators/resolve_modules.py)이 같은 이름의 보통 변수로 가린다(ModuleResolution.cmake).
# auto 는 쿠킹 표 `platform_rhi_backends` 의 이 플랫폼 기본(default)이다 — 플랫폼마다의 기본을 CMake 에 다시 적지 않는다. Dev 는 백엔드를 모두 모듈로 짓고 이 값을 읽지 않는다.
set(SW_SHIPPING_RHI_BACKEND "auto" CACHE STRING "정적 모듈 구성이 Engine 에 정적 링크할 RHI 백엔드: auto | 쿠킹 표 이름")

# 2-3) 도구 및 vcpkg 부트스트랩 옵션
option(SW_LLVM_AUTO_BOOTSTRAP "LLVM이 없을 때 Llvm.py를 통해 Tools/LLVM에 최소 clang-cl+libclang 키트 자동 다운로드 허용" ON)
option(SW_VCPKG_AUTO_BOOTSTRAP "vcpkg가 없을 때 Scripts/environment_setup/tool_install.py를 통해 Tools/vcpkg로 자동 git clone 허용" ON)
option(SW_VCPKG_FORCE_INSTALL "설치 트리 및 스탬프가 일치해도 vcpkg manifest install 강제 실행" OFF)

# ------------------------------------------------------------------------------
# 3) 디버깅 및 진단 도구 옵션
# ------------------------------------------------------------------------------
option(SW_ENABLE_LTO "Shipping 배포 빌드 시 ThinLTO(링크 타임 최적화) 활성화" ON)
option(SW_ENABLE_STL_CONTAINER "std 짝이 있는 컨테이너와 기본 할당자를 std 로 바꾼다(sw::pair · vector · string · deque · array · map · set · unordered_map · unordered_set 과 unique_ptr · shared_ptr · weak_ptr 가 std 형식의 별칭)" OFF)
option(SW_ENABLE_STL_SOURCE_LOCATION "sw::source_location 을 std::source_location 별칭으로 바꾼다(C++20 형식이라 켠 구성은 C++20 으로 짓는다)" OFF)
option(SW_ENABLE_STL_MUTEX "sw::mutex · sw::unique_lock · sw::condition_variable(_any) 을 std 별칭으로 바꾼다(std::mutex 는 쥔 잠금 목록 · 교착 검출에 들지 않고, std 형식에는 잠금 계약 표시가 없어 -Wthread-safety 를 끈다)" OFF)
option(SW_DISABLE_CHECKS "배포가 아닌 구성에서 불변식 검사(SW_DO_CHECKS)를 끈다 — 벤치 구성(Ninja-Release-NoChecks)이 배포와 같은 코드를 테스트 실행기로 잰다" OFF)

# Release · Shipping 의 디버그 정보 — lines(함수 · 줄 표만: 크래시 스택이 이름 · 줄을 낸다) | full(지역 변수까지, 오브젝트 · 캐시 · 링크가 크게 는다) | none.
# 링크는 어느 값이든 서명(Windows RSDS · 리눅스 build-id)을 적는다 — 덤프를 그 빌드의 심볼과 짝짓는 열쇠다.
set(SW_RELEASE_DEBUG_INFO "lines" CACHE STRING "Release/Shipping debug info: lines | full | none")
set_property(CACHE SW_RELEASE_DEBUG_INFO PROPERTY STRINGS lines full none)

if(NOT SW_RELEASE_DEBUG_INFO MATCHES "^(lines|full|none)$")
	sw_log(Config FATAL_ERROR "SW_RELEASE_DEBUG_INFO must be lines, full or none (got '${SW_RELEASE_DEBUG_INFO}')")
endif()

# 구성은 Debug · Release 둘이다(프리셋, Ninja 단일 구성). Release 판정(SW_RELEASE · AVX2 수준 · 디버그 정보 · LTO)은 파일마다 `Release` 하나로 쓰므로
# 다른 이름(RelWithDebInfo · MinSizeRel)은 받지 않는다 — 받으면 한 파일은 Release 로, 다른 파일은 아니라고 갈라 읽는다. 디버그 정보는 SW_RELEASE_DEBUG_INFO 로 고른다.
if(NOT CMAKE_BUILD_TYPE MATCHES "^(Debug|Release)$")
	sw_log(Config FATAL_ERROR "CMAKE_BUILD_TYPE must be Debug or Release (got '${CMAKE_BUILD_TYPE}') - pick a preset; Release debug info is SW_RELEASE_DEBUG_INFO")
endif()

# 복합 문자 셰이핑 — HarfBuzz(셰이퍼, MIT) + SheenBidi(전체 UAX #9 수준, Apache 2.0). 엔진 인터페이스(ITextShaper · TextBidi) 뒤에 있고
# 헤더는 Source/Engine/Text/Backend 에서만 include 한다. 켜면 두 패키지가 필수다(못 찾으면 구성이 선다). 어느 구현 파일을 짓는지는 Source/Engine/CMakeLists.txt 가 이 옵션으로 고른다.
# 기본 꺼짐: vcpkg 설치 트리를 워크트리끼리 나눠 쓰므로 패키지는 main 에서 먼저 설치한다. 설치한 뒤 ON 으로 바꾼다.
option(SW_ENABLE_COMPLEX_TEXT "HarfBuzz + SheenBidi 복합 문자 셰이핑(아랍어 연결형 · 전체 양방향). 끄면 단순 셰이퍼 · 단순 양방향" OFF)
# 두 패키지는 vcpkg.json 의 선택 기능 `complex-text` 에 있다 — 기능 목록은 아래에서 이 옵션으로 채운다.

# vcpkg 선택 기능은 위 옵션에서 유도한다 — 옵션과 VCPKG_MANIFEST_FEATURES 를 둘 다 손으로 맞추면 어긋난 구성(옵션은 켜졌는데 패키지가 없다)이 생겼다.
# vcpkg.json 의 선택 기능은 이것뿐이고 정본은 옵션이다 — 손으로 준 값은 덮는다. 툴체인(vcpkg)이 project() 에서 읽으므로 그 전인 여기서 정한다.
# 힙 백엔드는 선택 기능이 아니다 — 프리셋이 설치 트리를 나눠 쓰는데 crt 구성(ASan)이 기능을 빼고 설치하면 다른 구성의 mimalloc 을 지운다.
set(list_manifest_feature "")
if(SW_ENABLE_COMPLEX_TEXT)
	list(APPEND list_manifest_feature "complex-text")
endif()
set(VCPKG_MANIFEST_FEATURES "${list_manifest_feature}" CACHE STRING "vcpkg 선택 기능 — SW_ENABLE_COMPLEX_TEXT 에서 유도(손으로 정하지 않는다)" FORCE)

# ------------------------------------------------------------------------------
# 4) 컴파일 PDB · compile_commands.json · 플래그 INTERFACE 초기화
# ------------------------------------------------------------------------------
set(CMAKE_COMPILE_PDB_NAME "compile")
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

unset(CMAKE_BUILD_PARALLEL_LEVEL CACHE)
set(SW_FLAG_LIBRARIES "")

# 이 구성이 ThinLTO 로 링크하는가 — 링크 풀 크기(아래)와 IPO(cmake/Modules/Build/Lto.cmake)가 이 값 하나를 읽는다.
# 배포 빌드만이다 — 개발 Release 에 걸면 엔진 .cpp 하나를 고쳐도 Engine.dll 링크가 코드 생성을 다시 해 75 초였다(Debug 4.7 초).
# 언리얼도 LTO 는 Shipping 만 한다(Development 는 끈다). 개발 Release 의 성능은 LTO 없는 값이다 — 배포 성능은 Ninja-Shipping 으로 잰다.
set(SW_SHIPPING_LTO OFF)
if(SW_ENABLE_LTO AND SW_SHIPPING_BUILD AND CMAKE_BUILD_TYPE STREQUAL "Release")
	set(SW_SHIPPING_LTO ON)
endif()

# ------------------------------------------------------------------------------
# 5) Ninja 빌드 작업 풀(Job Pools) — 컴파일(CPU 풀가동) vs 링크(메모리/디스크 제한) 분리
# ------------------------------------------------------------------------------
if(CMAKE_GENERATOR MATCHES "Ninja")
	cmake_host_system_information(RESULT cpu_count QUERY NUMBER_OF_LOGICAL_CORES)

	if(NOT cpu_count OR cpu_count LESS 2)
		set(cpu_count 4)
	endif()

	# 링크 동시 실행 개수 — ThinLTO 로 링크하는 구성은 하나씩이다(AutoOption.cmake). 두 수는 Lto.cmake 가 링크 하나의 스레드 수를 나눌 때도 읽는다.
	set(SW_COMPILE_JOB_COUNT ${cpu_count})
	sw_get_link_pool_size(${SW_COMPILE_JOB_COUNT} ${SW_SHIPPING_LTO} SW_LINK_JOB_COUNT)
	unset(cpu_count)
	# 작은 리플렉션 단계(키트)의 동시 실행 개수 — 코어의 3/4(16 스레드에서 12). 나머지는 Engine · GameFramework 처럼 안에서 여러 스레드로 파싱하는 큰 단계의 자리다.
	math(EXPR reflection_job_count "(${SW_COMPILE_JOB_COUNT} * 3 + 3) / 4")

	set_property(GLOBAL PROPERTY JOB_POOLS compile_job_pool=${SW_COMPILE_JOB_COUNT} link_job_pool=${SW_LINK_JOB_COUNT} reflection_job_pool=${reflection_job_count})
	unset(reflection_job_count)
	set(CMAKE_JOB_POOL_COMPILE compile_job_pool)
	set(CMAKE_JOB_POOL_LINK link_job_pool)
	set(SW_REFLECTION_JOB_POOL reflection_job_pool) # `sw_add_reflection_step` 이 읽는다
endif()
