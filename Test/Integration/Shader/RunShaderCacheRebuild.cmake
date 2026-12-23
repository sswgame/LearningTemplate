# 셰이더 캐시 두 폴더 — 이 테스트의 셰이더 DDC(DDC_DIR — `-ddc-dir` 로 넘긴다, 빌드 폴더가 함께 쓰는 DDC 는 건드리지 않는다)와 쿠킹 스테이징(COOKED_DIR) — 를 지우고 굽은 뒤 판정한다.
# 캐시가 비어도 굽기가 소스에서 다시 만들고(`App --cook-shaders`, 종료 코드 = `ShaderCookSummary::isClean`), 만든 바이너리가 소스와 맞는지
# 판정(`App --verify-shaders`)이 통과해야 한다. 지운 두 폴더가 다시 채워졌는지도 본다(캐시를 지운 채 다른 곳에 쓰면 다음 실행이 매번 다시 굽는다).
# 형식마다 굽는다(FORMATS — DXIL · DXBC · SPIR-V(Vulkan · GL) · WGSL). 형식마다 컴파일러 · 후처리가 다르다(FXC, DXC, GL 패치, Tint). 개발 빌드는 실행 중 컴파일로 지나가고
# 배포 · 웹만 쿠킹본을 쓰므로, 한 형식만 구우면 나머지 형식의 쿠킹 오류(Tint 변환 실패 · 경고 목록 밖 경고)를 배포에서야 본다. 웹은 자동 체인이 없어 이 굽기가 WGSL 의 유일한 문이다.
# 요청은 표본만 굽는다(`-cook-shaders-sample` — 규칙 `Config/Dev/DevConfig.json:_shaderCookSample`): 소스 · 진입점 · 스테이지 · 퍼뮤테이션 define 의 값마다 한 번이라 굽기 경로의 갈래
# (그래픽 · 컴퓨트 · 지오메트리 · 테셀레이션, 퍼뮤테이션 유무, 도메인 · 머티리얼 그래프 생성물)를 모두 지난다. Tint 변환이 까다로운 컴퓨트(vfx_simulate · mesh_morph · scene_voxelize)도 소스 축에 든다.
# 네 형식 모든 요청을 빈 캐시에서 굽기는 Debug 에서 한 시간을 넘었다(2026-11-09). 모든 요청의 컴파일은 배포 쿠킹(CookAssets — 팩마다 굽고 판정한다, shipping-check)이 본다.
# 형식을 모두 한 프로세스에 넘긴다(`-dx12 -vk …`): 요청 열거(7 만 8 천 요청, ASan 51 초)를 굽기 · 판정에 한 번씩만 한다. 형식마다 굽고 판정하면 열 번이었다.
# 한 번에 구우므로 스테이징도 하나다(표본은 빈 스테이징에만 굽는다 — 형식 폴더 `<도메인>/shaders/bin/<rhi>` 는 형식마다 따로다). 형식 폴더가 비었는지는 판정이 본다(`was never cooked`).
# 입력: APP · DDC_DIR · COOKED_DIR · LOG_DIR(모두 절대 경로), FORMATS(쉼표로 나눈 명령줄 백엔드 이름 — `dx12,vk,gl,wgpu,dx11`, CookContract.json 의 command_line_name).

include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Modules/Config/Log.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/Modules/Config/ScriptArgs.cmake")
sw_require_script_args(SCRIPT RunShaderCacheRebuild NON_EMPTY FORMATS)
string(REPLACE "," ";" FORMATS "${FORMATS}")
list(TRANSFORM FORMATS PREPEND "-" OUTPUT_VARIABLE list_backend_argument)
file(REMOVE_RECURSE "${DDC_DIR}" "${COOKED_DIR}")
set(stage_argument_cook -cook-shaders-sample)
set(stage_argument_verify "")
foreach(stage cook verify)
	set(log_file "${LOG_DIR}/ShaderCacheSubsystem.${stage}.log")
	execute_process(
		COMMAND "${APP}" --${stage}-shaders ${stage_argument_${stage}} ${list_backend_argument} "--cooked-dir=${COOKED_DIR}" "-ddc-dir=${DDC_DIR}" -unattended "-log-file=${log_file}"
		RESULT_VARIABLE exit_code)
	if(NOT exit_code EQUAL 0)
		sw_log(Test FATAL_ERROR "--${stage}-shaders ${list_backend_argument} exited ${exit_code} after both shader caches were removed - see ${log_file}")
	endif()
endforeach()
foreach(cache_dir IN ITEMS "${COOKED_DIR}" "${DDC_DIR}")
	file(GLOB_RECURSE list_file "${cache_dir}/*")
	if(NOT list_file)
		sw_log(Test FATAL_ERROR "the shader cache ${cache_dir} is still empty after cooking")
	endif()
endforeach()
