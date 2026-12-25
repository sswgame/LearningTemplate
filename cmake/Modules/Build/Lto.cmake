# ==============================================================================
# @file cmake/Modules/Build/Lto.cmake
# @brief 배포 구성의 ThinLTO — 전역 IPO 를 켜고 링크 캐시 · 링크당 스레드 수를 정한다. 켤지는 `SW_SHIPPING_LTO`(BuildOptions.cmake) 하나가 정한다
# @note sw_global_options 에 링크 옵션을 더하므로 OutputLayout.cmake 뒤, 타깃을 만들기 전에 include 한다
# ==============================================================================

include("${CMAKE_CURRENT_LIST_DIR}/../Config/Log.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../Environment/ToolchainBinaries.cmake")

if(NOT SW_SHIPPING_LTO)
	return()
endif()

sw_check_ipo_support(ipo_supported ipo_error)
if(NOT ipo_supported)
	# 배포 LTO 를 켰는데 툴체인이 못 하면 멈춘다 — 조용히 끄면 배포본이 LTO 없이 나가고 아무도 모른다(아카이버 짝이 어긋난 때, ToolchainBinaries.cmake 머리말).
	sw_log(Build FATAL_ERROR "BuildConfig: SW_ENABLE_LTO=ON for this shipping build but the toolchain cannot do IPO: '${ipo_error}' (CMAKE_AR=${CMAKE_AR}) - "
		"put llvm-ar/llvm-lib next to the compiler (py -3 -m Scripts setup --install) or configure with -DSW_ENABLE_LTO=OFF")
endif()
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION TRUE)
sw_log(Build STATUS "BuildConfig: IPO enabled globally (opt-out for Tools/Tests/Editor)")

# ThinLTO 링크 캐시 — 링크마다 최적화·코드 생성을 처음부터 다시 돌지 않고, 입력 비트코드와 옵션이 같은 모듈의 결과를 재사용한다(lld 가 모듈별 해시로 찾는다).
# 실행 파일 · DLL 여덟 개가 같은 엔진 정적 라이브러리를 링크하므로 한 폴더를 같이 쓴다(lld 의 캐시 쓰기는 원자적이라 동시 링크가 안전하다).
# 폴더는 빌드 폴더 아래라 `.gitignore`(/build/)가 가린다. 빌드 폴더를 지우면 같이 사라지지만 `ninja clean` 은 지우지 않는다.
# 크기 상한 · 만료는 아래 정책이 정한다(lld 기본은 남은 디스크의 75 % · 만료 1 주일 · 정리 간격 1 시간 — 크기만 8 GB 로 조인다).
set(lto_cache_dir "${SW_INTERMEDIATE_DIR}/LTOCache")
set(lto_cache_policy "cache_size_bytes=8g:prune_after=168h")
if(MSVC)
	target_link_options(sw_global_options INTERFACE "/lldltocache:${lto_cache_dir}" "/lldltocachepolicy:${lto_cache_policy}")
	set(lto_jobs_option "/opt:lldltojobs=")
else()
	target_link_options(sw_global_options INTERFACE "LINKER:--thinlto-cache-dir=${lto_cache_dir}" "LINKER:--thinlto-cache-policy=${lto_cache_policy}")
	set(lto_jobs_option "LINKER:--thinlto-jobs=")
endif()

# 링크 풀(`BuildOptions.cmake` 5 — 코어 수 / 4, 2 ~ 4 개)이 동시에 여는 링크 수를 정한다. ThinLTO 백엔드는 링크마다 코어 수만큼 스레드를 띄우므로
# 풀이 가득 차면 코어 수 × 풀 크기 스레드가 동시에 코드 생성을 해 풀이 막으려던 메모리 압박이 그대로 온다. 링크 하나의 스레드를 코어 수 / 풀 크기로 나눠
# 합이 코어 수에 맞게 한다. 풀이 없는 생성기(Ninja 가 아님)는 상한을 두지 않는다(lld 기본).
set(lto_job_count "")
if(SW_LINK_JOB_COUNT)
	math(EXPR lto_job_count "${SW_COMPILE_JOB_COUNT} / ${SW_LINK_JOB_COUNT}")
	if(lto_job_count LESS 2)
		set(lto_job_count 2)
	endif()
	target_link_options(sw_global_options INTERFACE "${lto_jobs_option}${lto_job_count}")
endif()
sw_log(Build STATUS "BuildConfig: ThinLTO link cache: ${lto_cache_dir} (${lto_cache_policy}, backend jobs per link: ${lto_job_count})")
