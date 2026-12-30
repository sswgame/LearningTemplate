# ==============================================================================
# @file Test/Integration/Scenario/CMakeLists.txt
# @brief 시나리오를 CTest 항목으로 — 게임(`SW_GAME_NAME`, Hub 하나)이 시나리오 묶음들(`Content/<도메인>/dev/automation/<묶음>/`) 바로 아래
#        `*.scenario.xml` 모두를 체인 하나(`Scenario.<게임>` — `App -scenario=a,b,c -scenario-keep-going -scenario-backends=all -unattended`, 라벨 hostgpu — 창과 GPU 가 있는 PC 에서)로 돌린다.
#        엔진 시나리오(`automation/engine/`)도 그 체인에 든다.
#        목록이 없다 — 도메인마다 폴더를 훑는다. `automation/` 아래 `engine` 밖의 모든 묶음(허브 · 미니게임 · testbed)을 고른다. 체인 이름은 게임 이름(소문자)이다.
#        그 App 은 창 · GPU 없이 백엔드마다 자식 App 을 하나씩 동시에 띄우고 결과를 모은다(`AutomationPerBackend` — 언리얼 Gauntlet 의 컨트롤러 자리).
#        자식 하나가 시나리오를 차례로 돌고, 단계마다 전역 변수를 되돌리고 `<Launch>` 값을 건 뒤 게임을 처음부터 다시 세운다(`AutomationSessionSubsystem::startStage` — 언리얼 PIE 가
#        플레이마다 새 GameInstance 를 만들고 CVar 를 되돌리는 것과 같다). 첫 씬을 정하는 것은 게임의 기동 흐름이라 벤치(`gv_stressTest*`)도 체인에 든다. 프로세스는 백엔드 수 + 부모 하나다. 시나리오 하나만 돌리려면 `App -scenario=<경로>` 를 직접 띄운다.
#        골든이 백엔드별이라 자식마다 제 골든과 견준다. 이 PC 에서 못 도는 백엔드는 그 백엔드만 건너뛴다.
# @details 종료 코드는 표 하나(`Config/Build/ProcessExitCodes.json` → `SW_EXIT_CODE_<이름>`)다 — 건너뜀(`SW_EXIT_CODE_Skipped`)은 CTest 의 건너뜀이다. 행렬은 첫 실패 백엔드의 코드를 낸다.
#          단계별 결과는 `<빌드>/Testing/Logs/Scenario.<게임>.<백엔드>.log` 의 `chain stage i/n` 줄에 있다.
#          하위 폴더는 조건이 붙은 시나리오라 체인이 줍지 않고 폴더마다 제 항목이 있다(`rhi_swap/` — 네 백엔드가 있는 Windows, `net_pair/` — 여러 프로세스, Test/Integration/Network).
#          어느 항목도 띄우지 않는 시나리오가 있으면 구성이 선다(이 파일 끝) — 돌릴 수 없는 것(디버거 · 브라우저)만 까닭과 함께 `Config/Verify/ManualScenarios.json` 에 둔다.
#          게임의 하위 폴더 다섯은 자리가 따로다: `showcase/`(Windows 는 게임 체인에 들고, 골든이 없는 Linux 는 `Scenario.<게임>.showcase`), `desktop/`(혼자 도는 데스크톱 시나리오),
#          `sequence/`(두 번 기동 쌍), `editor/`(편집기 체인 `Scenario.editor`), `load/`(부하 측정 — 라벨 load, 엔진 폴더도).
#          항목은 프로세스 인자가 다를 때만 나눈다 — 전역 변수 · 첫 씬 · 부하 규모처럼 단계마다 다시 걸 수 있는 값은 시나리오의 `<Launch>` · `<Load>` 에 적어 한 프로세스에서 잇는다(사용자 결정 2026-12-27).
#          항목이 GPU 자식을 백엔드 수만큼 띄우므로 그 수를 슬롯으로 선언한다(`PROCESSORS`) — `ctest -j` 의 다른 항목(단위 테스트)과 겹쳐도 GPU 자식이 늘지 않는다.
# ==============================================================================

if(NOT TARGET App)
	return()   # 전용 서버 타깃은 App 을 짓지 않는다
endif()

if(NOT DEFINED SW_RHI_SCENARIO_BACKENDS_${SW_PLATFORM_NAME})
	sw_log(Test FATAL_ERROR "Scenario: Config/Build/CookContract.json platform_rhi_backends has no scenario_backends for '${SW_PLATFORM_NAME}'")
endif()
list(LENGTH SW_RHI_SCENARIO_BACKENDS_${SW_PLATFORM_NAME} scenario_backend_count) # `-scenario-backends=all` 이 이 플랫폼에서 띄우는 자식 수(쿠킹 표 scenario_backends)

sw_list_content_folders(development list_scenario_domain list_scenario_root) # 도메인마다 개발 전용 폴더. 에셋 id 는 `<도메인>/<이 폴더 아래 경로>` 다(`dev/engine/automation/…`)
foreach(scenario_root IN LISTS list_scenario_root)
	sw_add_source_tree_root("${scenario_root}/automation") # 시나리오 폴더만 뿌리로 훑는다(나머지는 에셋 — cmake/Modules/Build/SourceTree.cmake)
endforeach()

include("${CMAKE_CURRENT_LIST_DIR}/ScenarioLaunch.cmake") # sw_read_scenario_launch — 두 번 기동 쌍(RunStateDirPair.cmake)과 함께 쓴다

# 개발 전용 폴더 기준 패턴(`automation/…`)에 맞는 파일의 에셋 id 목록이다(모든 도메인). RECURSE 는 하위 폴더까지 본다.
function(sw_glob_scenarios_internal out)
	cmake_parse_arguments(PARSE_ARGV 1 ARG "RECURSE" "" "")
	set(list_mode "")
	if(ARG_RECURSE)
		set(list_mode RECURSE)
	endif()
	set(list_scenario_id "")
	foreach(domain root IN ZIP_LISTS list_scenario_domain list_scenario_root)
		list(TRANSFORM ARG_UNPARSED_ARGUMENTS PREPEND "${root}/" OUTPUT_VARIABLE list_pattern)
		sw_glob_source_tree(list_domain_scenario ${list_mode} RELATIVE "${root}" ${list_pattern})
		list(TRANSFORM list_domain_scenario PREPEND "${domain}/")
		list(APPEND list_scenario_id ${list_domain_scenario})
	endforeach()
	set(${out} "${list_scenario_id}" PARENT_SCOPE)
endfunction()

# 시나리오 에셋 id 의 디스크 파일이다.
function(sw_get_scenario_file_internal scenario_id out)
	foreach(domain root IN ZIP_LISTS list_scenario_domain list_scenario_root)
		string(FIND "${scenario_id}" "${domain}/" domain_position)
		if(domain_position EQUAL 0)
			string(LENGTH "${domain}" domain_length)
			string(SUBSTRING "${scenario_id}" ${domain_length} -1 relative_path)
			set(${out} "${root}${relative_path}" PARENT_SCOPE)
			return()
		endif()
	endforeach()
	sw_log(Test FATAL_ERROR "Scenario: '${scenario_id}' is not a dev/<domain>/… asset id (domains: ${list_scenario_domain})")
endfunction()

# 체인 구성의 선언 표 — 맨 뒤에 둘 시나리오(`_runLast`) · 혼자 도는 항목 가운데 겹쳐 돌아도 되는 것(`_overlap`). 차례로 도는 체인의 소속은 시나리오 머리의 `chain` 이다(아래 게임 체인).
# 이름 · 접두로 고르면 이름을 바꾼 시나리오가 조용히 다른 체인 · 다른 차례로 간다.
set(scenario_chains_file "${CMAKE_SOURCE_DIR}/Config/Verify/ScenarioChains.json")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${scenario_chains_file}")

# 선언 표의 시나리오 목록 @p key 를 읽는다. 가리키는 시나리오가 없으면 구성을 세운다.
function(sw_read_scenario_list_internal key out)
	sw_require_json_value(entry_count "${scenario_chains_file}" LENGTH ${key})
	set(list_entry "")
	if(entry_count GREATER 0)
		math(EXPR entry_index_last "${entry_count} - 1")
		foreach(entry_index RANGE ${entry_index_last})
			sw_require_json_value(entry_path "${scenario_chains_file}" ${key} ${entry_index})
			sw_get_scenario_file_internal("${entry_path}" entry_file)
			if(NOT EXISTS "${entry_file}")
				sw_log(Test FATAL_ERROR "Scenario: ${scenario_chains_file}: ${key} '${entry_path}' does not exist - drop or fix the line")
			endif()
			list(APPEND list_entry "${entry_path}")
		endforeach()
	endif()
	set(${out} "${list_entry}" PARENT_SCOPE)
endfunction()

sw_read_scenario_list_internal(_runLast list_run_last_scenario)
sw_read_scenario_list_internal(_overlap list_overlap_scenario)
# 백엔드 하나에서만 도는 몫(SPLIT all 체인 전체 · SPLIT independent 체인의 돌아가며 도는 시나리오)이 함께 띄우는 자식 수. 이 플랫폼의 백엔드 수 이상이면 몫을 떼지 않는다.
sw_require_json_value(one_backend_slots "${scenario_chains_file}" _oneBackendSlots)
if(NOT one_backend_slots MATCHES "^[1-9][0-9]*$")
	sw_log(Test FATAL_ERROR "Scenario: ${scenario_chains_file}: _oneBackendSlots '${one_backend_slots}' is not a whole number from 1")
endif()

# 체인 항목 하나 — 시나리오 모두를 백엔드마다 한 프로세스로. 모듈 리로드(선언 표 `_runLast`)는 코드 이미지를 갈아 끼우므로 맨 뒤에 둔다 — 그 단계가 무엇을 남겨도 다른 단계에 닿지 않는다.
# 첫 단계의 `<Launch>` 는 부모 App 이 자식마다 그 자식의 첫 시나리오에서 읽어 명령줄로 준다(`AutomationPerBackend::makeLaunchArguments` — 게임이 기동하며 그 값을 읽는다). 다음 단계의 값은 세션이 단계를 시작할 때 건다. ARGS 는 App 에 더 줄 인자(`-EnableEditor` …)다.
# LINUX: Linux 검증(`linux-verify all`)이 도는 체인이다(라벨 `linux-chain`). Linux 골든이 없는 체인(쇼케이스)은 붙이지 않는다.
function(sw_add_scenario_chain_internal test_name stage_seconds)
	cmake_parse_arguments(PARSE_ARGV 2 ARG "LINUX" "SLOTS;SPLIT" "SCENARIOS;ARGS")
	set(list_scenario ${ARG_SCENARIOS})
	if(NOT list_scenario)
		return()
	endif()
	list(SORT list_scenario)
	set(list_last_scenario "")
	foreach(scenario IN LISTS list_scenario)
		if(scenario IN_LIST list_run_last_scenario)
			list(APPEND list_last_scenario "${scenario}")
		endif()
	endforeach()
	if(list_last_scenario)
		list(REMOVE_ITEM list_scenario ${list_last_scenario})
		list(APPEND list_scenario ${list_last_scenario})
	endif()
	set(list_label hostgpu)
	if(ARG_LINUX)
		list(APPEND list_label linux-chain)
	endif()
	sw_register_scenarios(${list_scenario})
	list(LENGTH list_scenario stage_count)
	list(JOIN list_scenario "," scenario_list)
	# SLOTS: 동시에 도는 백엔드 수(`-scenario-backend-slots`). 비우면 모두 함께. 슬롯이 적으면 자식이 차례로 돌아 시한 · 쓰는 코어도 그만큼이다.
	set(slot_count ${scenario_backend_count})
	set(list_slot_argument "")
	if(ARG_SLOTS)
		set(slot_count ${ARG_SLOTS})
		set(list_slot_argument -scenario-backend-slots=${ARG_SLOTS})
	endif()
	# SPLIT: 시나리오를 백엔드에 나눠 주는 방식(`-scenario-backend-split`). 그림 · 골든 · 기록 · 렌더러 값 대조의 정본은 Release(모든 게임 · 네 백엔드)다 — Debug 는 Release 가 못 잡는
	# 단언(`SW_ASSERT` 는 Debug 에만 있다) · 검사를 시나리오마다 한 번 지나면 되므로 모든 시나리오를 백엔드에 하나씩 나눈다(`all`, 날마다 배정이 돌아 나흘이면 모든 조합).
	# 같은 체인을 두 구성에서 네 백엔드로 다 돌던 것이 묶음 검증 Debug ctest 29 분의 대부분이었다(2026-11-13).
	set(split_value "")
	if(CMAKE_BUILD_TYPE STREQUAL "Debug")
		set(split_value all)
	elseif(ARG_SPLIT)
		set(split_value ${ARG_SPLIT})
	endif()
	# 백엔드 하나에서만 도는 시나리오는 자식 넷을 겹칠 까닭이 없다 — 넷을 쥔 체인은 `ctest -j`(Scripts/verify/Verify.json `_ctestJobs`)의 자리가 넷 날 때까지 밀린다.
	# 그 몫을 `_oneBackendSlots` 개만 쥐는 항목으로 돌리면 다른 체인이 슬롯 넷을 쥔 동안 남는 슬롯에서 돈다. `all` 체인은 통째로 그 몫이고,
	# `independent` 체인은 같은 목록을 두 항목이 한 몫씩 돈다: 이 항목이 둘 이상의 백엔드 몫(`every-backend`), `<이름>.onebackend` 가 돌아가며 하나에서 도는 몫(`one-backend`)이다.
	# 어느 시나리오가 어느 몫인지는 부모 App 이 정한다(`AutomationPerBackend::assignScenarios` — 두 몫을 합치면 `independent` 의 배정이라 빠지는 시나리오가 없다).
	# SLOTS 를 적은 체인(GPU 가 무거워 차례로 도는 묶음)과 백엔드가 그 수 이하인 플랫폼(Linux 둘)은 그대로 한 항목이다.
	set(one_backend_test "")
	if(NOT ARG_SLOTS AND one_backend_slots LESS scenario_backend_count)
		if(split_value STREQUAL "all")
			set(slot_count ${one_backend_slots})
			set(list_slot_argument -scenario-backend-slots=${one_backend_slots})
		elseif(split_value STREQUAL "independent")
			set(split_value every-backend)
			set(one_backend_test ${test_name}.onebackend)
		endif()
	endif()
	set(list_split_argument "")
	if(split_value)
		set(list_split_argument -scenario-backend-split=${split_value})
	endif()
	math(EXPR wave_count "(${scenario_backend_count} + ${slot_count} - 1) / ${slot_count}")
	math(EXPR chain_timeout "${stage_seconds} * ${stage_count} * ${wave_count}")
	# 체인은 구성과 무관하게 bindless 죽은 번호를 검사한다 — 변수 기본값은 Debug 만 켜는데(Release 는 성능 측정 빌드) 묶음 검증은 Debug 를 짓기만 하고 테스트하지 않는다(사용자 결정 2026-12-18).
	# 검사는 드로우마다 읽기 잠금 하나라 판정 그림을 바꾸지 않는다. 부하 시나리오(`sw_add_load_scenario_internal`)는 측정 경로라 켜지 않는다. 자식 App 에는 넘김 인자로 간다.
	# 언리얼 자동화도 검증을 시작 인자로 켠다(`-d3ddebug`). 변수는 DevTools 의 테스트용 변수(SW_TEST_GLOBAL_VARIABLE)라 배포본에는 이름도 없다(shipping-check).
	# 같은 까닭으로 그래픽 API 검증 층(`-rhi-validation` — D3D12 · D3D11 디버그 레이어, Vulkan Khronos 검증 레이어, GL 디버그 출력)과 교착 탐지(`-deadlock-detection` — `sw::mutex`
	# 잠금 순서 추적)를 켠다. 설정 기본값(`_rhi._validationLayer` = DebugBuildOnly)은 사람이 Release 로 재는 실행을 위해 그대로 두고, 자동화만 인자로 켠다(언리얼 Development 에서 Gauntlet 이
	# `-d3ddebug` · `-vulkandebug` 를 주는 것과 같은 자리). 검증 층 오류는 로그 오류라 판정의 로그 게이트에서 진다. 배포 구성에는 검증 층 · 교착 탐지가 컴파일되지 않는다.
	# 체인은 셰이더를 컴파일하지 않는다. 구워 두지 않은 요청은 오류이고 기록에 남아 다음 굽기(묶음 검증의 build 단계)가 네 백엔드 모두 굽는다(`ShaderRequestLog`).
	# 목록은 응답 파일(`@파일`)로 준다. 명령줄에 두면 `Scenario.hub` 가 Windows 한도(32,767 글자)를 넘어 ctest 가 띄우지 못한다. 내용이 같으면 다시 쓰지 않는다.
	set(scenario_list_file "${CMAKE_BINARY_DIR}/Testing/ScenarioLists/${test_name}.args")
	file(CONFIGURE OUTPUT "${scenario_list_file}" CONTENT "-scenario=${scenario_list}\n" @ONLY)
	set(list_chain_argument ${ARG_ARGS} @${scenario_list_file} -scenario-keep-going -scenario-backends=all)
	set(list_check_argument -gv_validateBindlessIndex=DeadIndex -rhi-validation -deadlock-detection)
	sw_add_app_test(${test_name} LABEL ${list_label} TIMEOUT ${chain_timeout}
		ARGS ${list_chain_argument} ${list_split_argument} ${list_slot_argument} ${list_check_argument}
		PROPERTIES SKIP_RETURN_CODE ${SW_EXIT_CODE_Skipped} PROCESSORS ${slot_count})
	if(one_backend_test)
		# 이 항목 뒤에 등록한다 — 시나리오로 체인 항목을 찾는 스크립트(`changed_tests._find_chain_item`)가 먼저 나온 항목을 고르고, 단계 묶음은 두 몫을 한 프로세스로 돈다(`app_run.make_stage_run_command`).
		# 시한은 체인 전체 길이로 넉넉히 잡는다(자식마다의 시한은 부모 App 이 제 목록으로 잰다).
		math(EXPR one_backend_wave_count "(${scenario_backend_count} + ${one_backend_slots} - 1) / ${one_backend_slots}")
		math(EXPR one_backend_timeout "${stage_seconds} * ${stage_count} * ${one_backend_wave_count}")
		sw_add_app_test(${one_backend_test} LABEL ${list_label} TIMEOUT ${one_backend_timeout}
			ARGS ${list_chain_argument} -scenario-backend-split=one-backend -scenario-backend-slots=${one_backend_slots} ${list_check_argument}
			PROPERTIES SKIP_RETURN_CODE ${SW_EXIT_CODE_Skipped} PROCESSORS ${one_backend_slots})
	endif()
	sw_log(Test STATUS "Scenario: ${test_name}: ${stage_count} scenario(s)")
endfunction()

# 긴 부하 실행의 선언 표 — `_soak` 의 부하 시나리오는 `_soakFrames` 프레임을 도는 항목(라벨 soak)이 하나 더 선다. 부하 시나리오 자리(`…/load/`)의 파일이 아니면 구성을 세운다.
sw_require_json_value(soak_frames "${scenario_chains_file}" _soakFrames)
sw_require_json_value(soak_count "${scenario_chains_file}" LENGTH _soak)
set(list_soak_scenario "")
if(soak_count GREATER 0)
	math(EXPR soak_index_last "${soak_count} - 1")
	foreach(soak_index RANGE ${soak_index_last})
		sw_require_json_value(soak_path "${scenario_chains_file}" _soak ${soak_index})
		sw_get_scenario_file_internal("${soak_path}" soak_file)
		if(NOT EXISTS "${soak_file}" OR NOT soak_path MATCHES "^dev/.+/automation/.+/load/[^/]+\\.scenario\\.xml$")
			sw_log(Test FATAL_ERROR "Scenario: ${scenario_chains_file}: _soak '${soak_path}' is not a load scenario (…/load/<name>.scenario.xml) - drop or fix the line")
		endif()
		list(APPEND list_soak_scenario "${soak_path}")
	endforeach()
endif()

# 부하 시나리오 하나 — 항목 `Scenario.<묶음>.[editor.]load.<이름>` 하나(라벨 load)가 `<Load frames="N" scales="a,b" scope="…"/>` 의 규모를 한 프로세스에서 작은 값부터 잰다
# (`AutomationLoad::collectRemainingScales` — 규모 사이에 게임을 처음부터 다시 세우고 최고치를 다시 센다). 큰 규모가 작은 규모를 품어 앞 규모가 데운 풀 · 캐시가 뒤 규모의 최고치를 넘지 않고,
# 프로세스 메모리는 예산이 가장 작은 규모(첫 창)만 본다. 다른 부하 시나리오와는 프로세스를 나누지 않는다 — 앞 시나리오의 잔재가 예산 값에 섞이고, 몫이 돌지 않는 날에 값이 달라진다.
# 성능 측정이라 체인에 넣지 않고 기본 백엔드 한 프로세스로 혼자 돈다(RUN_SERIAL — 다른 항목이 CPU · GPU 를 나눠 쓰면 잰 값이 흔들린다). 라벨이 `load` 하나라
# 기본 실행(`-L hostgpu` · `-L nogpu`)에 들지 않고 `ctest -L ^load$` 로 돈다. 묶음 검증의 gpu-release 에서 빠지고 load 단계(성능 최적화 때 골라 돈다)가 따로 돌려 보고를
# 예산(Scripts/verify/LoadBudgets.json)과 견준다. `-memory-tracking` 은 할당 추적을 기동부터 켠다(측정 창에서야 켜면 그 앞에 잡힌 블록을 세지 않는다).
# `<Launch>` 값의 `{scale}` · `{scale*K}` 는 여기서 첫 규모로 바꿔 명령줄로 준다(뒤 규모의 값은 세션이 건다). 시한은 규모마다 `300 + frames / 10` 초다(큰 규모에서 평균 100 ms 프레임까지 담는다).
# 선언 표 `_soak` 의 시나리오는 첫 규모로 `_soakFrames` 프레임을 도는 `….soak`(라벨 soak)이 더 선다. 묶음 검증에 없고 `py -3 -m Scripts load-budget soak` 가 돌려 메모리만 본다.
# 같은 파일의 결함 판정(검증 층 · 교착 탐지)은 아래 체인 `Scenario.load_check` 몫이다. ARGN 은 App 에 더 줄 인자(`-EnableEditor`)다.
function(sw_add_load_scenario_internal load_path)
	sw_get_scenario_file_internal("${load_path}" load_file)
	file(STRINGS "${load_file}" list_load_line REGEX "<Load ")
	if(NOT list_load_line MATCHES "frames=\"([1-9][0-9]*)\"")
		sw_log(Test FATAL_ERROR "${load_path}: a load scenario needs <Load frames=\"N\" scales=\"a,b\" scope=\"…\"/> on one line")
	endif()
	set(load_frames ${CMAKE_MATCH_1})
	if(NOT list_load_line MATCHES "scales=\"([1-9][0-9]*(,[1-9][0-9]*)*)\"")
		sw_log(Test FATAL_ERROR "${load_path}: a load scenario needs <Load frames=\"N\" scales=\"a,b\" scope=\"…\"/> on one line (scales: whole numbers from 1, ascending)")
	endif()
	string(REPLACE "," ";" list_load_scale "${CMAKE_MATCH_1}")
	list(LENGTH list_load_scale load_scale_count)
	list(GET list_load_scale 0 first_scale)
	math(EXPR load_timeout "${load_scale_count} * (300 + ${load_frames} / 10)")
	# `dev/<도메인>/automation/<묶음>/[editor/]load/<이름>` → `<묶음>.[editor.]load.<이름>`(편집기 부하는 `engine/editor/load/` — ARGN 에 -EnableEditor)
	string(REGEX REPLACE "^.+/automation/(.+)\\.scenario\\.xml$" "\\1" load_name "${load_path}")
	string(REPLACE "/" "." load_name "${load_name}")
	sw_add_serial_scenario_internal(Scenario.${load_name} load ${load_timeout} "${load_path}" SCALE ${first_scale} ${ARGN} -memory-tracking -scenario-keep-going)
	if(load_path IN_LIST list_soak_scenario)
		math(EXPR soak_timeout "300 + ${soak_frames} / 10")
		sw_add_serial_scenario_internal(Scenario.${load_name}.soak soak ${soak_timeout} "${load_path}" SCALE ${first_scale} ${ARGN} -memory-tracking -scenario-scale=${first_scale} -scenario-load-frames=${soak_frames})
	endif()
endfunction()

# 혼자 도는 시나리오 항목 하나 — 기본 백엔드 한 프로세스. App 인자는 나머지 인자(`-EnableEditor` …) · `-scenario=` · 그 시나리오의 `<Launch>` 차례다.
# SCALE <규모>: 부하 시나리오의 규모. `<Launch>` 값의 `{scale}` 을 그 수로 바꾼다(ScenarioLaunch.cmake).
# RUN_SERIAL 을 건다. 선언 표 `_overlap` 에 적은 것(프로세스 밖 상태를 쓰지 않고 시간도 재지 않는다)만 빼서 다른 항목과 겹쳐 돈다(슬롯 하나).
function(sw_add_serial_scenario_internal test_name label timeout scenario_path)
	cmake_parse_arguments(PARSE_ARGV 4 ARG "" "SCALE" "")
	sw_get_scenario_file_internal("${scenario_path}" scenario_file)
	sw_read_scenario_launch(list_launch "${scenario_file}" ${ARG_SCALE})
	sw_register_scenarios("${scenario_path}")
	set(list_serial_property RUN_SERIAL TRUE)
	if(scenario_path IN_LIST list_overlap_scenario)
		set(list_serial_property "")
	endif()
	sw_add_app_test(${test_name} LABEL ${label} TIMEOUT ${timeout}
		ARGS ${ARG_UNPARSED_ARGUMENTS} -scenario=${scenario_path} ${list_launch}
		PROPERTIES ${list_serial_property} SKIP_RETURN_CODE ${SW_EXIT_CODE_Skipped})
endfunction()

# 혼자 도는 시나리오 묶음 — SCENARIOS(에셋 id)마다 `hostgpu` 항목 `<test_prefix>.<파일 줄기>` 하나. ARGS 는 App 에 더 줄 인자다.
function(sw_add_serial_scenarios_internal test_prefix timeout)
	cmake_parse_arguments(PARSE_ARGV 2 ARG "" "" "SCENARIOS;ARGS")
	foreach(scenario_path IN LISTS ARG_SCENARIOS)
		get_filename_component(scenario_name "${scenario_path}" NAME)
		string(REGEX REPLACE "\\.scenario\\.xml$" "" scenario_name "${scenario_name}")
		sw_add_serial_scenario_internal(${test_prefix}.${scenario_name} hostgpu ${timeout} "${scenario_path}" ${ARG_ARGS})
	endforeach()
endfunction()

# 두 번 기동 쌍 — FIRST_PATHS(`<묶음>.1.scenario.xml`)마다 항목 `<test_prefix>.<묶음>` 하나. 빈 상태 폴더로 .1 을, 같은 폴더로 .2 를 RunStateDirPair.cmake 가 잇는다.
#   상태 폴더는 `Testing/StateDir/<STATE_PREFIX><묶음>`(STATE_PREFIX 는 없어도 된다), 사용자 데이터 뿌리는 `<App 폴더>/Automation/UserData/<USER_DATA_PREFIX><묶음>` 이다.
#   STATE_ARG 는 상태 자리를 가리키는 App 인자이고 `{state}` 가 상태 폴더로 바뀐다. EDITOR 면 편집기를 켠다. 상태를 같이 쓰므로 기본 백엔드 하나다.
function(sw_add_state_dir_pairs_internal test_prefix)
	cmake_parse_arguments(PARSE_ARGV 1 ARG "EDITOR" "STATE_PREFIX;USER_DATA_PREFIX;STATE_ARG" "FIRST_PATHS")
	set(list_editor_define "")
	if(ARG_EDITOR)
		set(list_editor_define -DEDITOR=ON)
	endif()
	foreach(first_path IN LISTS ARG_FIRST_PATHS)
		string(REGEX REPLACE "\\.1\\.scenario\\.xml$" "" pair_path "${first_path}")
		get_filename_component(pair_name "${pair_path}" NAME)
		set(pair_test_name ${test_prefix}.${pair_name})
		set(state_dir "${CMAKE_BINARY_DIR}/Testing/StateDir/${ARG_STATE_PREFIX}${pair_name}")
		string(REPLACE "{state}" "${state_dir}" state_arg "${ARG_STATE_ARG}")
		sw_register_scenarios("${pair_path}.1.scenario.xml" "${pair_path}.2.scenario.xml")
		sw_get_scenario_file_internal("${pair_path}" pair_file)
		sw_add_test(${pair_test_name} LABEL hostgpu TIMEOUT 600
			COMMAND ${CMAKE_COMMAND} -DAPP=$<TARGET_FILE:App> "-DSCENARIO_FILES=${pair_file}.1.scenario.xml,${pair_file}.2.scenario.xml" "-DSCENARIOS=${pair_path}.1.scenario.xml,${pair_path}.2.scenario.xml" -DSTATE_DIR=${state_dir} "-DSTATE_ARG=${state_arg}"
				-DUSER_DATA_DIR=$<TARGET_FILE_DIR:App>/${SW_DIR_AUTOMATION}/UserData/${ARG_USER_DATA_PREFIX}${pair_name} ${list_editor_define}
				-DLOG_NAME=${pair_test_name} -DLOG_DIR=${CMAKE_BINARY_DIR}/Testing/Logs -DSKIP_CODE=${SW_EXIT_CODE_Skipped} -P ${CMAKE_CURRENT_SOURCE_DIR}/RunStateDirPair.cmake
			PROPERTIES SKIP_RETURN_CODE ${SW_EXIT_CODE_Skipped})
	endforeach()
endfunction()

sw_glob_scenarios_internal(list_engine_load_scenario "automation/engine/load/*.scenario.xml")
foreach(load_path IN LISTS list_engine_load_scenario)
	sw_add_load_scenario_internal("${load_path}")
endforeach()

# 편집기 부하(패널 · Hierarchy). 편집기 체인(`Scenario.editor`)은 바로 아래만 줍고 이 하위 폴더는 시나리오마다 혼자 돈다.
set(list_editor_load_scenario "")
set(list_game_load_scenario "")
set(list_game_editor_scenario "") # 게임의 편집기 시나리오 — 아래 게임 갈래가 모으고 편집기 체인이 엔진 것과 함께 돈다
if(TARGET EditorModule)
	sw_glob_scenarios_internal(list_editor_load_scenario "automation/engine/editor/load/*.scenario.xml")
	foreach(load_path IN LISTS list_editor_load_scenario)
		sw_add_load_scenario_internal("${load_path}" -EnableEditor)
	endforeach()
endif()

# 게임 시나리오 — 게임 모듈 타깃(`SW_ACTIVE_GAME_TARGET`)이 있는 구성에서. 게임은 Hub 하나다(`cmake/Modules/Config/GenerateConfigConstants.cmake`).
get_property(active_game_target GLOBAL PROPERTY SW_ACTIVE_GAME_TARGET)
if(active_game_target)
	string(TOLOWER "${SW_GAME_NAME}" pack) # 체인 이름(`Scenario.hub`) — 격리 표 · 로그 이름이 이 이름을 쓴다
	# 게임 묶음 — `automation/` 바로 아래 폴더 가운데 엔진 묶음 밖의 전부. 묶음이 늘면 그 폴더가 바뀌어 다시 구성한다.
	set(list_automation_dir "")
	foreach(scenario_root IN LISTS list_scenario_root)
		if(IS_DIRECTORY "${scenario_root}/automation")
			file(GLOB list_domain_dir LIST_DIRECTORIES true RELATIVE "${scenario_root}" "${scenario_root}/automation/*")
			list(APPEND list_automation_dir ${list_domain_dir})
			set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${scenario_root}/automation")
		endif()
	endforeach()
	list(FILTER list_automation_dir EXCLUDE REGEX "^automation/(engine$|[^/]*\\.)")
	list(REMOVE_DUPLICATES list_automation_dir)
	list(SORT list_automation_dir)

	# 게임 체인 — 엔진 시나리오도 든다(엔진 시나리오는 게임 하나로 한 번 돈다).
	list(TRANSFORM list_automation_dir APPEND "/*.scenario.xml" OUTPUT_VARIABLE list_chain_glob)
	list(APPEND list_chain_glob "automation/engine/*.scenario.xml" "automation/engine/render/*.scenario.xml") # render/ — 렌더 출력 시나리오(HDR 출력 떨어짐 등)
	sw_glob_scenarios_internal(list_scenario ${list_chain_glob})
	# GPU 가 무거운 미니게임의 시나리오는 제 체인에서 백엔드를 차례로 돌린다 — 넷을 함께 돌려도 빨라지지 않고(사격장 225 초 대 차례로 227 초) 프레임만 7 → 100 ms 로 느려져
	# 시한(crowd 150 초)에 닿고 골든이 흔들렸다(2026-11-02 측정). 다른 시나리오는 함께 도는 편이 기동을 겹쳐 빠르다.
	# SPLIT independent: 그린 화소 · 기록 · 렌더러 값을 판정하지 않는 시나리오(게임 규칙 · UI 흐름)는 백엔드를 날마다 돌아가며 하나에서만 돈다 — 언리얼은 기능 테스트를 RHI 하나에서, 스크린샷
	# 테스트만 RHI 마다 돈다(유니티 PlayMode 대 Graphics Test Framework 도 같다). 허브 게임 하나가 모든 시나리오를 안으면서 체인이 길이 × 백엔드 수로 자랐다.
	# 체인을 샤드로 더 쪼개지 않는다 — 항목이 슬롯을 백엔드 수만큼 쥐어(`PROCESSORS`) 한 기계에서는 샤드가 겹쳐 돌지 못한다(나눌 러너가 있을 때의 일이다).
	# 차례로 도는 묶음은 시나리오 머리의 `chain="<이름>"`(`AutomationScenarioRoot::_chain`)이 정하고 항목은 `Scenario.<팩>.<이름>` 이다. 게임 체인이 줍지 않는 시나리오에 적으면 아무 일도 하지 않으므로 구성을 세운다.
	# 소속을 옮기면 다시 구성하게 모든 시나리오 파일에 기댄다. 머리는 한 줄이다(`<Launch>` 처럼 줄 단위로 읽는다).
	sw_glob_scenarios_internal(list_every_scenario RECURSE "automation/*.scenario.xml")
	set(list_sequential_name "")
	foreach(scenario IN LISTS list_every_scenario)
		sw_get_scenario_file_internal("${scenario}" scenario_file)
		set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${scenario_file}")
		file(STRINGS "${scenario_file}" root_line REGEX "^<Scenario ")
		if(NOT root_line MATCHES " chain=\"([^\"]*)\"")
			continue()
		endif()
		set(sequential_name "${CMAKE_MATCH_1}")
		if(NOT sequential_name MATCHES "^[a-z0-9_]+$" OR NOT scenario IN_LIST list_scenario)
			sw_log(Test FATAL_ERROR "Scenario: '${scenario}': chain=\"${sequential_name}\" needs a lower-case name (a-z, 0-9, _) and a scenario the game chain picks up (automation/<group>/<name>.scenario.xml)")
		endif()
		list(APPEND list_sequential_name "${sequential_name}")
		list(APPEND list_chain_member_${sequential_name} "${scenario}")
	endforeach()
	list(REMOVE_DUPLICATES list_sequential_name)
	foreach(sequential_name IN LISTS list_sequential_name)
		list(REMOVE_ITEM list_scenario ${list_chain_member_${sequential_name}})
		sw_add_scenario_chain_internal(Scenario.${pack}.${sequential_name} 300 LINUX SLOTS 1 SPLIT independent SCENARIOS ${list_chain_member_${sequential_name}})
	endforeach()
	# 쇼케이스 — 쇼케이스 씬 하나를 정해진 시각에 찍는 시나리오. 제 씬을 `<Launch>` 로 열어 게임 체인에 든다. Linux 골든은 없으므로 그 플랫폼의 게임 체인(라벨 linux-chain)에는 넣지 않고 따로 둔다.
	list(TRANSFORM list_automation_dir APPEND "/showcase/*.scenario.xml" OUTPUT_VARIABLE list_showcase_glob)
	sw_glob_scenarios_internal(list_showcase_scenario ${list_showcase_glob})
	if(WIN32)
		list(APPEND list_scenario ${list_showcase_scenario})
	else()
		sw_add_scenario_chain_internal(Scenario.${pack}.showcase 300 SCENARIOS ${list_showcase_scenario})
	endif()
	sw_add_scenario_chain_internal(Scenario.${pack} 300 LINUX SPLIT independent SCENARIOS ${list_scenario})

	# 데스크톱 시나리오 — OS 전역 상태(커서 클립 · 전경)를 쓰거나, 프로세스를 끝내거나, 다시 시작해야 반영되는 설정을 보므로 체인에 넣지 못하고(백엔드 넷이 동시에 돈다)
	# 기본 백엔드 한 프로세스로 따로 돈다. 다른 항목의 창이 전경을 빼앗지 않게 RUN_SERIAL 이고, 그럴 것이 없는 것만 `_overlap` 에 적어 겹쳐 돈다. 언리얼 Gauntlet 이 데스크톱 테스트를 따로 도는 것과 같다.
	list(TRANSFORM list_automation_dir APPEND "/desktop/*.scenario.xml" OUTPUT_VARIABLE list_desktop_glob)
	sw_glob_scenarios_internal(list_desktop_scenario ${list_desktop_glob})
	sw_add_serial_scenarios_internal(Scenario.${pack}.desktop 300 SCENARIOS ${list_desktop_scenario})
	# 편집기를 켠 데스크톱 시나리오 — 프로세스 밖 상태(빌드 트리의 모듈 판 머리 · 다시 지은 모듈 · Config/Editor)를 바꾸므로 백엔드 넷이 함께 도는 체인에 넣지 못한다.
	# 기본 백엔드 한 프로세스로 따로 돈다(RUN_SERIAL, 실행 폴더에만 쓰는 것은 `_overlap`). 모듈을 다시 짓는 동안을 담아 시한이 길다. 예: 플레이 중 리로드(`play_reload`).
	if(TARGET EditorModule)
		list(TRANSFORM list_automation_dir APPEND "/desktop/editor/*.scenario.xml" OUTPUT_VARIABLE list_desktop_editor_glob)
		sw_glob_scenarios_internal(list_desktop_editor_scenario ${list_desktop_editor_glob})
		sw_add_serial_scenarios_internal(Scenario.${pack}.desktop.editor 900 SCENARIOS ${list_desktop_editor_scenario} ARGS -EnableEditor)
	endif()

	list(TRANSFORM list_automation_dir APPEND "/load/*.scenario.xml" OUTPUT_VARIABLE list_load_glob)
	sw_glob_scenarios_internal(list_game_load_scenario ${list_load_glob})
	foreach(load_path IN LISTS list_game_load_scenario)
		sw_add_load_scenario_internal("${load_path}")
	endforeach()

	# 두 번 기동 쌍 — `sequence/<묶음>.1` · `.2`. 빈 폴더의 사용자 설정 파일로 .1 을 돌려 남기고 같은 파일로 .2 를 띄워 남았는지 본다
	# (편집기 상태 쌍과 같은 실행기 — 프로세스를 다시 띄우는 것 자체가 검사 대상이다). 설정 파일을 같이 쓰므로 기본 백엔드 하나다.
	list(TRANSFORM list_automation_dir APPEND "/sequence/*.1.scenario.xml" OUTPUT_VARIABLE list_sequence_glob)
	sw_glob_scenarios_internal(list_sequence_first ${list_sequence_glob})
	sw_add_state_dir_pairs_internal(Scenario.${pack}.sequence STATE_PREFIX "${pack}." USER_DATA_PREFIX "sequence.${pack}."
		STATE_ARG "-gv_userSettingsFile={state}/usersettings.json" FIRST_PATHS ${list_sequence_first})

	# 게임의 편집기 시나리오 — 그 게임의 데이터를 편집기로 다루는 흐름. 프로세스 인자가 엔진 편집기 체인(아래 `Scenario.editor`)과 같아 그 체인에 든다.
	if(TARGET EditorModule)
		list(TRANSFORM list_automation_dir APPEND "/editor/*.scenario.xml" OUTPUT_VARIABLE list_editor_glob)
		sw_glob_scenarios_internal(list_game_editor_scenario ${list_editor_glob})
	endif()
endif()

# 부하 시나리오의 결함 판정 — 위의 측정 항목은 검증 층 없이 재기만 한다. 같은 파일을 체인 하나로 묶어 그래픽 API 검증 층 · 교착 탐지 · bindless 죽은 번호 검사
# (`sw_add_scenario_chain_internal` 이 늘 켠다)와 함께 돈다. 언리얼도 `-d3ddebug` · `-vulkandebug` 를 성능 테스트와 따로 준다.
# `-scenario-load-check` 면 실행기가 측정 창과 보고를 열지 않고 단계만 배속으로 돈다(창의 남은 프레임도 채우지 않는다). 규모는 `<Load scales>` 의 첫 값이다. 프레임 시간을 재지 않으므로 백엔드 넷을 함께 돌리고, 그림을 판정하지 않으므로 시나리오마다 백엔드 하나에서만 돈다
# (SPLIT all — 배정이 날마다 돌아 나흘이면 넷을 다 지난다). `-memory-tracking` 은 단계가 `Memory.LiveBytes` 를 단언해서다(추적이 없으면 값이 없다). 라벨이 hostgpu 라 묶음 검증의 gpu-release · changed 가 줍는다.
sw_add_scenario_chain_internal(Scenario.load_check 300 SPLIT all SCENARIOS ${list_engine_load_scenario} ${list_game_load_scenario} ARGS -scenario-load-check -memory-tracking)
sw_add_scenario_chain_internal(Scenario.editor.load_check 300 SPLIT all SCENARIOS ${list_editor_load_scenario} ARGS -EnableEditor -scenario-load-check -memory-tracking)

# 편집기 시나리오 — `automation/engine/editor/` 바로 아래와 게임 묶음의 `editor/` 를 편집기를 켠 체인 하나(`Scenario.editor`, 활성 게임)로 돌린다. 하위 폴더 `statedir/`
# (두 프로세스가 같은 상태 폴더를 이어 쓰는 쌍)는 아래에서 쌍마다 항목 하나로 돈다. 게임 체인처럼 백엔드마다 자식 App 하나가
# 동시에 돌고(`-scenario-backends=all`) 저마다 제 백엔드 골든(씬 · 게임 뷰)과 견준다 — 편집기 상태 폴더가 프로세스마다라 자식끼리 겹치지 않는다.
# 그린 화소를 판정하지 않는 시나리오(UI 로직 · 문턱 없는 캡처)는 백엔드를 돌아가며 하나에서만 돈다(`-scenario-backend-split=independent`, Debug 는 `all`) — 전부 네 번 돌면 백엔드당 약 1000 초였다.
if(TARGET EditorModule)
	sw_glob_scenarios_internal(list_editor_scenario "automation/engine/editor/*.scenario.xml")
	# 첫 씬을 적지 않은 편집기 시나리오는 editortest 를 작업 씬으로 가정한다(골든 · 선택 · 게임 뷰) — 그 가정을 여기 한 곳에 적는다. 게임의 편집기 시나리오는 제 첫 씬(`<Launch gv_firstScene>` · `gv_firstMinigame`)을 적는다. 게임의 첫 씬(gv_firstScene)으로 준다:
	# 편집기 시작 씬이 비면 게임의 첫 씬을 열고, 단계 사이 초기화도 게임의 첫 씬을 다시 연다 — 편집기 시작 씬(gv_editorStartupScene)만 주면 둘째 단계부터
	# 팩 시작 맵(지금은 마을 maps/hub)으로 돌아갔다. 시작 맵을 바꾸자 체인 전체가 다른 씬을 봤다(2026-11-21).
	sw_add_scenario_chain_internal(Scenario.editor 120 LINUX SPLIT independent SCENARIOS ${list_editor_scenario} ${list_game_editor_scenario} ARGS -EnableEditor -gv_firstScene=dev/engine/maps/world/editor_test.scene.xml)
	# 저장된 상태 쌍(`statedir/<묶음>.1` · `.2`) — 끄고 다시 켜면 상태가 돌아오는지가 검사 대상이라 프로세스를 다시 띄우는 것 자체가 필요하다.
	# 빈 상태 폴더로 .1 을, 같은 폴더로 .2 를 잇는다(언리얼이 설정 저장을 에디터 재시작으로 보는 것과 같다). 상태 폴더를 같이 쓰므로 기본 백엔드 하나다.
	sw_glob_scenarios_internal(list_state_dir_first "automation/engine/editor/state_dir/*.1.scenario.xml")
	sw_add_state_dir_pairs_internal(Scenario.editor.statedir EDITOR USER_DATA_PREFIX "statedir."
		STATE_ARG "-gv_editorStateDir={state}" FIRST_PATHS ${list_state_dir_first})
endif()

# 백엔드 교체 — 한 프로세스가 네 백엔드를 차례로 건넌다. 넷이 모두 있는 Windows 에서만 통과하므로 체인(백엔드마다 자식)에 넣지 않고 제 항목으로 돈다.
# 장치와 스왑 체인만 갈아 끼우고 프로세스 밖 상태를 쓰지 않으므로 다른 항목과 겹쳐 돈다(`_overlap`) — 혼자 돌던 때는 88 초(2026-12-27, 창을 보인 실행) 동안 슬롯 여섯이 모두 섰다.
if(WIN32)
	sw_glob_scenarios_internal(list_swap_scenario "automation/engine/rhi_swap/*.scenario.xml")
	sw_add_serial_scenarios_internal(Scenario.engine.rhiswap 600 SCENARIOS ${list_swap_scenario})
	# 음성 시나리오: 일부러 지는 판정을 본다. 종료 코드는 보지 않고 실패 이유 글(실행기가 로그 · 표준 출력에 남긴다)이 나와야 통과다(언리얼 AddExpectedError 자리).
	# 이유 글이 없으면(다른 까닭으로 졌다 · 통과했다) 진다. 창 최소화가 OS 에 달려 Windows 만 돈다. 제 창을 내리고 이유 글로 판정해 전경이 필요 없으므로 다른 항목과 겹쳐 돈다.
	sw_register_scenarios("dev/engine/automation/engine/negative/capture_window_minimized.scenario.xml")
	sw_add_app_test(Scenario.engine.negative.capturewindowminimized LABEL hostgpu TIMEOUT 300
		ARGS -scenario=dev/engine/automation/engine/negative/capture_window_minimized.scenario.xml
		PROPERTIES SKIP_RETURN_CODE ${SW_EXIT_CODE_Skipped} PASS_REGULAR_EXPRESSION "<CaptureWindow> #[0-9]+: the window is not in front")
endif()

# 모든 항목이 서는 구성(Windows Release, 편집기 · 서버 포함) — 아래 두 검사(먼저 띄울 항목의 이름 · 띄우지 않는 시나리오)는 여기서만 견준다(다른 구성은 항목이 빠진다).
set(is_every_item_configuration FALSE)
if(WIN32 AND TARGET EditorModule AND TARGET Server AND CMAKE_BUILD_TYPE STREQUAL "Release" AND NOT SW_ENABLE_SANITIZER)
	set(is_every_item_configuration TRUE)
endif()

# 먼저 띄울 항목(선언 표 `_startFirst`) — 긴 체인이 맨 뒤에 남으면 그 하나가 혼자 돌며 전체 시간을 늘린다. 적은 차례대로 큰 `COST` 를 준다: `ctest -j` 는 같은 의존 깊이 안에서
# COST 가 큰 것부터 띄우고, 구성이 준 COST 는 비용 기록(`Testing/Temporary/CTestCostData.txt`)의 평균보다 앞선다(기록은 COST 가 0 인 항목에만 읽힌다). 지난 실행에서 진 항목은
# ctest 가 COST 와 무관하게 먼저 띄운다. 1000000 은 기록에 남는 초 단위 평균보다 늘 크게 하려는 바닥이다. ctest 는 이 값을 실행 시간과 평균해 기록에 남기므로
# 표에서 뺀 항목은 그 빌드 폴더의 `CTestCostData.txt` 를 지울 때까지 앞에 남는다.
sw_require_json_value(start_first_count "${scenario_chains_file}" LENGTH _startFirst)
if(start_first_count GREATER 0)
	math(EXPR start_first_last "${start_first_count} - 1")
	foreach(start_first_index RANGE ${start_first_last})
		sw_require_json_value(start_first_test "${scenario_chains_file}" _startFirst ${start_first_index})
		if(TEST ${start_first_test})
			math(EXPR start_first_cost "1000000 - ${start_first_index}")
			set_tests_properties(${start_first_test} PROPERTIES COST ${start_first_cost})
		elseif(is_every_item_configuration)
			sw_log(Test FATAL_ERROR "Scenario: ${scenario_chains_file}: _startFirst '${start_first_test}' is not a ctest item - drop or fix the line")
		endif()
	endforeach()
endif()

# 어느 항목도 띄우지 않는 시나리오 — 새 하위 폴더 · 새 이름 규칙을 만들고 등록을 잊으면 아무도 돌리지 않아 썩는다(여러 프로세스 시나리오가 그랬다). 모든 항목이 서는 구성에서
# 폴더 전체와 등록한 것을 견주어, 남은 것이 `ManualScenarios.json`(돌릴 수 없는 까닭)에 없으면 구성을 세운다. 낡은 줄(가리키는 시나리오가 없다)도 세운다.
if(is_every_item_configuration)
	set(list_all_scenario_glob "automation/engine/*.scenario.xml")
	if(active_game_target)
		list(TRANSFORM list_automation_dir APPEND "/*.scenario.xml" OUTPUT_VARIABLE list_game_scenario_glob)
		list(APPEND list_all_scenario_glob ${list_game_scenario_glob})
	endif()
	sw_glob_scenarios_internal(list_unregistered RECURSE ${list_all_scenario_glob})
	get_property(list_registered GLOBAL PROPERTY SW_REGISTERED_SCENARIOS)
	list(REMOVE_ITEM list_unregistered ${list_registered})
	set(manual_scenarios_file "${CMAKE_SOURCE_DIR}/Config/Verify/ManualScenarios.json")
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${manual_scenarios_file}")
	sw_require_json_value(manual_count "${manual_scenarios_file}" LENGTH _scenarios)
	if(manual_count GREATER 0)
		math(EXPR manual_last "${manual_count} - 1")
		foreach(manual_index RANGE ${manual_last})
			sw_require_json_value(manual_path "${manual_scenarios_file}" _scenarios ${manual_index} path)
			sw_require_json_value(manual_reason "${manual_scenarios_file}" _scenarios ${manual_index} reason)
			sw_require_json_value(manual_command "${manual_scenarios_file}" _scenarios ${manual_index} command)
			sw_get_scenario_file_internal("${manual_path}" manual_file)
			if(manual_path IN_LIST list_registered OR NOT EXISTS "${manual_file}")
				sw_log(Test FATAL_ERROR "Scenario: ${manual_scenarios_file}: '${manual_path}' is run by a ctest item (or does not exist) - drop the line")
			endif()
			list(REMOVE_ITEM list_unregistered "${manual_path}")
		endforeach()
	endif()
	if(list_unregistered)
		list(JOIN list_unregistered "\n  " unregistered_text)
		sw_log(Test FATAL_ERROR "Scenario: no ctest item runs these scenarios - put them in a folder the items pick up, add an item, or give the reason in ${manual_scenarios_file}:\n  ${unregistered_text}")
	endif()
endif()

# 모든 시나리오가 임포트한 산출물을 요구한다(Test/Integration/CMakeLists.txt 의 `Import.*`).
get_property(all_scenario_test DIRECTORY PROPERTY TESTS)
set_tests_properties(${all_scenario_test} PROPERTIES FIXTURES_REQUIRED ImportedAssets)
if(SW_CPU_HEAVY_TEST)
	set_tests_properties(${all_scenario_test} PROPERTIES DEPENDS ${SW_CPU_HEAVY_TEST}) # 시간 판정이 있는 시나리오는 CPU 를 다 쓰는 항목 뒤에 돈다(Test/Integration/CMakeLists.txt 의 SW_CPU_HEAVY_TEST)
endif()
