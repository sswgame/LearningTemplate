# ==============================================================================
# @file cmake/Modules/Build/HostTools.cmake
# @brief 교차 빌드(웹 · Android)와 배포 빌드가 빌드 중에 쓰는 호스트 쪽 것(쿠킹하는 App · Server, 교차 빌드는 ReflectionParser · 쿠커 도구 판 기록도)을 호스트 개발 빌드에서 가져온다
# @details 대상 툴체인으로 지은 도구는 이 기계에서 돌지 않고, 배포 구성에는 쿠커(DevTools)가 없다 — 호스트 프리셋 빌드의 실행 파일을 쓴다
#          (CMake 공식 교차 빌드 모양, 언리얼 UHT · 쿡 커맨드렛 · 유니티 IL2CPP 도 호스트 · 에디터 도구다). 반사 단계 앞에 호스트 빌드의 그 타깃을 다시 지어
#          (`SwHostReflectionParser`) 파서 소스 · 틀이 바뀌어도 낡은 파서로 돌지 않는다(언리얼 UBT 가 UHT 를 먼저 짓는 것과 같다).
#          호스트 빌드가 구성되지 않았으면 구성이 멈춘다(폴백 없음).
# ==============================================================================

include("${CMAKE_CURRENT_LIST_DIR}/../Config/Log.cmake")

# 전용 서버 팩은 서버 구성의 쿠커(Server)가 굽는다 — 서버가 모르는 형식은 그 이미지가 안다(`ClientOnlyTypeNames.gen.h`). 그래서 서버 배포의 호스트는 서버 개발 빌드다.
# 그 프리셋은 호스트 OS 마다 다르다 — Windows 것은 clang-cl · 유니티 빌드를 물려받아 Linux 장비(x64 · ARM64)에 맞지 않는다(이름은 Scripts/common/project_constants.py).
if(SW_TARGET_TYPE STREQUAL "Server")
	if(CMAKE_HOST_WIN32)
		set(default_host_preset "${SW_RELEASE_SERVER_PRESET}")
	elseif(CMAKE_HOST_UNIX)
		set(default_host_preset "${SW_LINUX_RELEASE_SERVER_PRESET}")
	else()
		sw_log(Build FATAL_ERROR "HostTools: no dedicated server host preset for host '${CMAKE_HOST_SYSTEM_NAME}'")
	endif()
elseif(CMAKE_HOST_WIN32)
	set(default_host_preset "Ninja-Release")
else()
	set(default_host_preset "Linux-Release")
endif()
sw_resolve_auto_option(SW_HOST_BUILD_DIR "${CMAKE_SOURCE_DIR}/build/${default_host_preset}"
	"Host development build folder (absolute path) that cooks shipping packs (and whose ReflectionParser and vcpkg record cross builds use): auto | path")

if(NOT EXISTS "${SW_HOST_BUILD_DIR}/CMakeCache.txt")
	sw_log(Build FATAL_ERROR "HostTools: cross and shipping builds need a configured host development build at '${SW_HOST_BUILD_DIR}'.\n"
		"  Configure it first: cmake --preset ${default_host_preset}   (or set SW_HOST_BUILD_DIR to another host build folder)")
endif()
unset(default_host_preset)

# 쿠커 도구 판(셰이더 컴파일러)은 쿠킹하는 호스트의 vcpkg 기록이 답이다 — 대상(arm64-android · wasm32)에는 dxc 가 없고, 배포도 호스트가 굽는다.
file(STRINGS "${SW_HOST_BUILD_DIR}/CMakeCache.txt" host_installed_line REGEX "^VCPKG_INSTALLED_DIR:")
string(REGEX REPLACE "^VCPKG_INSTALLED_DIR:[A-Z]+=" "" host_installed_dir "${host_installed_line}")
if(NOT host_installed_dir OR NOT EXISTS "${host_installed_dir}/vcpkg/status")
	sw_log(Build FATAL_ERROR "HostTools: host build '${SW_HOST_BUILD_DIR}' has no vcpkg install record (VCPKG_INSTALLED_DIR='${host_installed_dir}')")
endif()
set(SW_HOST_VCPKG_STATUS "${host_installed_dir}/vcpkg/status" CACHE INTERNAL "Host vcpkg install record (cook tool versions)")
# 설치 기록은 트리플릿 여럿을 한 파일에 담는다 — 호스트 트리플릿의 줄만 쿠커 도구 판이다.
file(STRINGS "${SW_HOST_BUILD_DIR}/CMakeCache.txt" host_triplet_line REGEX "^VCPKG_TARGET_TRIPLET:")
string(REGEX REPLACE "^VCPKG_TARGET_TRIPLET:[A-Z]+=" "" host_triplet "${host_triplet_line}")
if(NOT host_triplet)
	sw_log(Build FATAL_ERROR "HostTools: host build '${SW_HOST_BUILD_DIR}' has no VCPKG_TARGET_TRIPLET in its cache")
endif()
set(SW_HOST_VCPKG_TRIPLET "${host_triplet}" CACHE INTERNAL "Host vcpkg triplet (cook tool versions)")
unset(host_installed_line)
unset(host_installed_dir)
unset(host_triplet_line)
unset(host_triplet)

# 배포 빌드(교차 아님)의 ReflectionParser 는 이 빌드의 것이다.
if(NOT CMAKE_CROSSCOMPILING)
	return()
endif()

set(host_reflection_parser "${SW_HOST_BUILD_DIR}/${SW_BUILD_TOOL_SUBDIR}/ReflectionParser${CMAKE_HOST_EXECUTABLE_SUFFIX}")
add_custom_target(SwHostReflectionParser
	COMMAND "${CMAKE_COMMAND}" --build "${SW_HOST_BUILD_DIR}" --target ReflectionParser
	BYPRODUCTS "${host_reflection_parser}"
	COMMENT "[HostTools] Building the host ReflectionParser (${SW_HOST_BUILD_DIR})"
	USES_TERMINAL
	VERBATIM)
add_executable(ReflectionParser IMPORTED GLOBAL)
set_target_properties(ReflectionParser PROPERTIES IMPORTED_LOCATION "${host_reflection_parser}")

sw_log(Build STATUS "HostTools: ReflectionParser: ${host_reflection_parser} (rebuilt by SwHostReflectionParser)")
unset(host_reflection_parser)
