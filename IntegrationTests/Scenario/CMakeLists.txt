# ==============================================================================
# @file IntegrationTests/Scenario/CMakeLists.txt
# @brief 시나리오를 CTest 항목으로 — 이 구성이 짓는 게임마다(활성 게임 `SW_ACTIVE_GAME` + 함께 짓는 게임 `SW_GAMES`) 그 게임의 `Content/game/<팩>/automation/` 바로 아래
#        `*.scenario.xml` 모두를 체인 하나(`Scenario.<팩>` — `App -scenario=a,b,c -scenario-keep-going -scenario-backends=all -unattended`, 라벨 hostgpu — 창과 GPU 가 있는 PC 에서)로 돌린다.
#        엔진 시나리오(`Content/engine/automation/`)는 활성 게임의 체인에 든다. 활성 게임이 아닌 게임은 `-game=<게임>` 을 붙인다(App 이 그 게임 팩 `Bin/Games/<게임>` 을 싣는다).
#        목록이 없다 — 폴더를 훑는다. 팩 이름은 게임 프리셋(`Config/Game/<게임>.json` 의 `_packRoot`)이 정한다.
#        그 App 은 창 · GPU 없이 백엔드마다 자식 App 을 하나씩 동시에 띄우고 결과를 모은다(`AutomationPerBackend` — 언리얼 Gauntlet 의 컨트롤러 자리).
#        자식 하나가 시나리오를 차례로 돌고, 단계마다 전역 변수를 되돌리고 `<Launch>` 값을 건 뒤 게임을 처음부터 다시 세운다(`AutomationSessionSubsystem::startStage` — 언리얼 PIE 가
#        플레이마다 새 GameInstance 를 만들고 CVar 를 되돌리는 것과 같다). 첫 씬을 정하는 것은 게임의 기동 흐름이라 벤치(`gv_stressTest*`)도 체인에 든다. 프로세스는 백엔드 수 + 부모 하나다. 시나리오 하나만 돌리려면 `App -scenario=<경로>` 를 직접 띄운다.
#        골든이 백엔드별이라 자식마다 제 골든과 견준다. 이 PC 에서 못 도는 백엔드는 그 백엔드만 건너뛴다.
# @details 종료 코드는 표 하나(`Config/Engine/ProcessExitCodes.json` → `SW_EXIT_CODE_<이름>`)다 — 건너뜀(`SW_EXIT_CODE_Skipped`)은 CTest 의 건너뜀이다. 행렬은 첫 실패 백엔드의 코드를 낸다.
#          단계별 결과는 `<빌드>/Testing/Logs/Scenario.<팩>.<백엔드>.log` 의 `chain stage i/n` 줄에 있다.
#          하위 폴더는 조건이 붙은 시나리오라 체인이 줍지 않고 폴더마다 제 항목이 있다(`rhiswap/` — 네 백엔드가 있는 Windows, `netpair/` — 여러 프로세스, IntegrationTests/Net).
#          어느 항목도 띄우지 않는 시나리오가 있으면 구성이 선다(이 파일 끝) — 돌릴 수 없는 것(디버거 · 브라우저)만 까닭과 함께 `Config/Rules/TestSelection/ManualScenarios.json` 에 둔다.
#          게임의 하위 폴더 다섯은 게임마다 같은 `-game=` 규칙으로 따로 항목이 된다: `showcase/`(쇼케이스 체인 `Scenario.<팩>.showcase`), `desktop/`(혼자 도는 데스크톱 시나리오),
#          `sequence/`(두 번 기동 쌍), `editor/`(그 게임의 편집기 체인 `Scenario.<팩>.editor`), `load/`(부하 측정 — 라벨 load, 엔진 폴더도).
#          항목이 GPU 자식을 백엔드 수만큼 띄우므로 그 수를 슬롯으로 선언한다(`PROCESSORS`) — `ctest -j` 의 다른 항목(단위 테스트)과 겹쳐도 GPU 자식이 늘지 않는다.
# ==============================================================================

if(NOT TARGET App)
	return()   # 전용 서버 타깃은 App 을 짓지 않는다
endif()

if(NOT DEFINED SW_RHI_SCENARIO_BACKENDS_${SW_PLATFORM_NAME})
	message(FATAL_ERROR "[Scenario] Config/Engine/CookContract.json platform_rhi_backends has no scenario_backends for '${SW_PLATFORM_NAME}'")
endif()
list(LENGTH SW_RHI_SCENARIO_BACKENDS_${SW_PLATFORM_NAME} scenario_backend_count) # `-scenario-backends=all` 이 이 플랫폼에서 띄우는 자식 수(쿠킹 표 scenario_backends)

set(scenario_root "${CMAKE_SOURCE_DIR}/Content")
sw_add_source_tree_root("${scenario_root}/engine/automation") # 시나리오 폴더만 뿌리로 훑는다(`Content/` 전체는 에셋 — cmake/Modules/Build/SourceTree.cmake)
# 시나리오의 `<Launch>` 를 명령줄 인자(`-이름=값` 목록)로 읽는다.
function(sw_read_scenario_launch scenario_path out)
	file(STRINGS "${scenario_root}/${scenario_path}" list_launch_line REGEX "^[ 	]*<Launch ")
	set(list_argument "")
	foreach(launch_line IN LISTS list_launch_line)
		if(NOT launch_line MATCHES "variable=\"([^\"]+)\"[ 	]+value=\"([^\"]*)\"")
			message(FATAL_ERROR "${scenario_path}: <Launch> must be <Launch variable=\"…\" value=\"…\"/> on one line — ${launch_line}")
		endif()
		list(APPEND list_argument "-${CMAKE_MATCH_1}=${CMAKE_MATCH_2}")
	endforeach()
	set(${out} "${list_argument}" PARENT_SCOPE)
endfunction()

# 체인 항목 하나 — 시나리오 모두를 백엔드마다 한 프로세스로. 모듈 리로드(이름 `*modulereload`)는 코드 이미지를 갈아 끼우므로 맨 뒤에 둔다 — 그 단계가 무엇을 남겨도 다른 단계에 닿지 않는다.
# 첫 단계의 `<Launch>` 는 부모 App 이 자식마다 그 자식의 첫 시나리오에서 읽어 명령줄로 준다(`AutomationPerBackend::makeLaunchArguments` — 게임이 기동하며 그 값을 읽는다). 다음 단계의 값은 세션이 단계를 시작할 때 건다. ARGS 는 App 에 더 줄 인자(`-game=` · `-EnableEditor` …)다.
function(sw_add_scenario_chain test_name stage_seconds)
	cmake_parse_arguments(PARSE_ARGV 2 ARG "" "SLOTS;SPLIT" "SCENARIOS;ARGS")
	set(list_scenario ${ARG_SCENARIOS})
	if(NOT list_scenario)
		return()
	endif()
	list(SORT list_scenario)
	set(list_reload_scenario ${list_scenario})
	list(FILTER list_reload_scenario INCLUDE REGEX "modulereload\\.scenario\\.xml$")
	list(FILTER list_scenario EXCLUDE REGEX "modulereload\\.scenario\\.xml$")
	list(APPEND list_scenario ${list_reload_scenario})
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
	set(list_split_argument "")
	if(CMAKE_BUILD_TYPE STREQUAL "Debug")
		set(list_split_argument -scenario-backend-split=all)
	elseif(ARG_SPLIT)
		set(list_split_argument -scenario-backend-split=${ARG_SPLIT})
	endif()
	math(EXPR wave_count "(${scenario_backend_count} + ${slot_count} - 1) / ${slot_count}")
	math(EXPR chain_timeout "${stage_seconds} * ${stage_count} * ${wave_count}")
	# 체인은 구성과 무관하게 bindless 죽은 번호를 검사한다 — 변수 기본값은 Debug 만 켜는데(Release 는 성능 측정 빌드) 묶음 검증은 Debug 를 짓지 않는다(사용자 결정 2026-11-18).
	# 검사는 드로우마다 읽기 잠금 하나라 판정 그림을 바꾸지 않는다. 부하 시나리오(`sw_add_load_scenario`)는 측정 경로라 켜지 않는다. 자식 App 에는 넘김 인자로 간다.
	# 언리얼 자동화도 검증을 시작 인자로 켠다(`-d3ddebug`). 변수는 DevTools 의 테스트용 변수(SW_TEST_GLOBAL_VARIABLE)라 배포본에는 이름도 없다(shipping-check).
	# 같은 까닭으로 그래픽 API 검증 층(`-rhi-validation` — D3D12 · D3D11 디버그 레이어, Vulkan Khronos 검증 레이어, GL 디버그 출력)과 교착 탐지(`-deadlock-detection` — `sw::mutex`
	# 잠금 순서 추적)를 켠다. 설정 기본값(`_rhi._validationLayer` = DebugBuildOnly)은 사람이 Release 로 재는 실행을 위해 그대로 두고, 자동화만 인자로 켠다(언리얼 Development 에서 Gauntlet 이
	# `-d3ddebug` · `-vulkandebug` 를 주는 것과 같은 자리). 검증 층 오류는 로그 오류라 판정의 로그 게이트에서 진다. 배포 구성에는 검증 층 · 교착 탐지가 컴파일되지 않는다.
	# 셰이더 요청 기록(`-shader-request-log` — 자식마다 `<체인>.<백엔드>.shaderrequests`): 다음 묶음 검증의 cpu 단계가 이 폴더의 요청만 컴파일해 셰이더 DDC 를 데운다
	# (Scripts/verify/preflight.sh 의 shader warm — 언리얼 Shader Pipeline Cache 기록 · 유니티 ShaderVariantCollection). 셰이더를 고친 묶음도 시간을 재는 이 체인이 컴파일을 떠안지 않는다.
	add_test(NAME ${test_name}
		COMMAND $<TARGET_FILE:App> ${ARG_ARGS} -scenario=${scenario_list} -scenario-keep-going -scenario-backends=all ${list_split_argument} ${list_slot_argument} -unattended
			-gv_validateBindlessIndex=DeadIndex -rhi-validation -deadlock-detection -log-file=${CMAKE_BINARY_DIR}/Testing/Logs/${test_name}.log
			-shader-request-log=${CMAKE_BINARY_DIR}/Testing/ShaderRequests/${test_name}.shaderrequests
		WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/Bin")
	set_tests_properties(${test_name} PROPERTIES LABELS hostgpu TIMEOUT ${chain_timeout} SKIP_RETURN_CODE ${SW_EXIT_CODE_Skipped} PROCESSORS ${slot_count})
	message(STATUS "[Scenario] ${test_name}: ${stage_count} scenario(s)")
endfunction()

# 부하 시나리오 하나 — 측정 창(`<Load durationSeconds="N"/>`)이 끝내는 성능 측정이라 체인에 넣지 않고 기본 백엔드 한 프로세스로 혼자 돈다
# (RUN_SERIAL — 다른 항목이 CPU · GPU 를 나눠 쓰면 잰 값이 흔들린다). 라벨은 `load` 하나라 기본 실행(`-L hostgpu` · `-L nogpu`)에 들지 않고
# `ctest -L load` 로 돈다 — 묶음 검증의 gpu-release 에서 빠지고 Linux 와 함께 모아서 돈다(preflight.sh load — 언리얼 Gauntlet 의 성능 테스트가 따로 도는 것과 같다). 시한은 측정 창 + 기동 여유다. 이름은 Scenario.<팩>.load.<이름> · Scenario.engine.load.<이름>.
function(sw_add_load_scenario load_path)
	file(STRINGS "${scenario_root}/${load_path}" list_load_line REGEX "<Load ")
	if(NOT list_load_line MATCHES "durationSeconds=\"([0-9]+)\"")
		message(FATAL_ERROR "${load_path}: a load scenario needs <Load durationSeconds=\"N\"/> (whole seconds) on one line")
	endif()
	math(EXPR load_timeout "${CMAKE_MATCH_1} + 300")
	# `<팩>/automation/[editor/]load/<이름>` → `<팩>.[editor.]load.<이름>`(편집기 부하는 `engine/automation/editor/load/` — ARGN 에 -EnableEditor)
	string(REGEX REPLACE "^(engine|game/[^/]+)/automation/(.+)\\.scenario\\.xml$" "\\1/\\2" load_name "${load_path}")
	string(REPLACE "game/" "" load_name "${load_name}")
	string(REPLACE "/" "." load_name "${load_name}")
	sw_read_scenario_launch("${load_path}" list_load_launch)
	set(load_test_name Scenario.${load_name})
	sw_register_scenarios("${load_path}")
	add_test(NAME ${load_test_name}
		COMMAND $<TARGET_FILE:App> ${ARGN} -scenario=${load_path} -unattended -log-file=${CMAKE_BINARY_DIR}/Testing/Logs/${load_test_name}.log ${list_load_launch}
		WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/Bin")
	set_tests_properties(${load_test_name} PROPERTIES LABELS load TIMEOUT ${load_timeout} RUN_SERIAL TRUE SKIP_RETURN_CODE ${SW_EXIT_CODE_Skipped})
endfunction()

sw_glob_source_tree(list_engine_load_scenario RELATIVE "${scenario_root}" "${scenario_root}/engine/automation/load/*.scenario.xml")
foreach(load_path IN LISTS list_engine_load_scenario)
	sw_add_load_scenario("${load_path}")
endforeach()

# 편집기 부하(첫 패널 · Hierarchy 8000). 편집기 체인(`Scenario.editor`)은 바로 아래만 줍고 이 하위 폴더는 혼자 돈다.
if(TARGET EditorModule)
	sw_glob_source_tree(list_editor_load_scenario RELATIVE "${scenario_root}" "${scenario_root}/engine/automation/editor/load/*.scenario.xml")
	foreach(load_path IN LISTS list_editor_load_scenario)
		sw_add_load_scenario("${load_path}" -EnableEditor)
	endforeach()
endif()

# 이 구성이 짓는 게임 — 활성 게임은 그 게임 모듈 타깃(`SW_ACTIVE_GAME_TARGET`)이 있을 때, 함께 짓는 게임은 `SW_GAME_PACKS`(`sw_select_game_packs`)다.
get_property(active_game_target GLOBAL PROPERTY SW_ACTIVE_GAME_TARGET)
set(list_built_game "")
if(active_game_target)
	get_property(list_built_game GLOBAL PROPERTY SW_GAME_PACKS)
	list(PREPEND list_built_game ${SW_ACTIVE_GAME})
endif()

set(sequential_scenario_prefixes shooter3d) # 백엔드를 차례로 돌릴 미니게임의 시나리오 이름 앞붙이(`<앞붙이>_*`) — 게임 체인에서 떼어 제 체인 `Scenario.<팩>.<앞붙이>` 로(아래)
foreach(game IN LISTS list_built_game)
	# Debug 가 함께 짓는 게임은 키트가 컴파일되는지와 단위 테스트(`UnitTests.<게임>`)를 보려는 것이다 - 시나리오 체인은 Release 가 돈다(텍스처 임포트가 Debug 보다 훨씬 빠르다).
	if(CMAKE_BUILD_TYPE STREQUAL "Debug" AND NOT game STREQUAL SW_ACTIVE_GAME)
		continue()
	endif()
	sw_require_json_value(game_pack_root "${CMAKE_SOURCE_DIR}/${SW_DIR_RUNTIME_GAME_PRESET}/${game}.json" _packRoot) # `game/<팩>`
	get_filename_component(pack "${game_pack_root}" NAME)
	set(game_argument "")
	if(NOT game STREQUAL SW_ACTIVE_GAME)
		set(game_argument "-game=${game}")
	endif()
	set(automation_dir "${scenario_root}/${game_pack_root}/automation")
	sw_add_source_tree_root("${automation_dir}")

	# 게임 체인 — 활성 게임의 체인에는 엔진 시나리오도 든다(엔진 시나리오는 게임 하나로 한 번 돈다).
	set(list_chain_glob "${automation_dir}/*.scenario.xml")
	if(game STREQUAL SW_ACTIVE_GAME)
		list(APPEND list_chain_glob "${scenario_root}/engine/automation/*.scenario.xml" "${scenario_root}/engine/automation/render/*.scenario.xml") # render/ — 렌더 출력 시나리오(HDR 출력 떨어짐 등)
	endif()
	sw_glob_source_tree(list_scenario RELATIVE "${scenario_root}" ${list_chain_glob})
	# GPU 가 무거운 미니게임의 시나리오는 제 체인에서 백엔드를 차례로 돌린다 — 넷을 함께 돌려도 빨라지지 않고(사격장 225 초 대 차례로 227 초) 프레임만 7 → 100 ms 로 느려져
	# 시한(crowd 150 초)에 닿고 골든이 흔들렸다(2026-11-02 측정). 다른 시나리오는 함께 도는 편이 기동을 겹쳐 빠르다.
	# SPLIT independent: 그린 화소 · 기록 · 렌더러 값을 판정하지 않는 시나리오(게임 규칙 · UI 흐름)는 백엔드를 날마다 돌아가며 하나에서만 돈다 — 언리얼은 기능 테스트를 RHI 하나에서, 스크린샷
	# 테스트만 RHI 마다 돈다(유니티 PlayMode 대 Graphics Test Framework 도 같다). 허브 게임 하나가 모든 시나리오를 안으면서 체인이 길이 × 백엔드 수로 자랐다.
	# 체인을 샤드로 더 쪼개지 않는다 — 항목이 슬롯을 백엔드 수만큼 쥐어(`PROCESSORS`) 한 기계에서는 샤드가 겹쳐 돌지 못한다(나눌 러너가 있을 때의 일이다).
	foreach(prefix IN LISTS sequential_scenario_prefixes)
		set(list_sequential_scenario ${list_scenario})
		list(FILTER list_sequential_scenario INCLUDE REGEX "/${prefix}_[^/]*$")
		list(FILTER list_scenario EXCLUDE REGEX "/${prefix}_[^/]*$")
		sw_add_scenario_chain(Scenario.${pack}.${prefix} 300 SLOTS 1 SPLIT independent SCENARIOS ${list_sequential_scenario} ARGS ${game_argument})
	endforeach()
	sw_add_scenario_chain(Scenario.${pack} 300 SPLIT independent SCENARIOS ${list_scenario} ARGS ${game_argument})

	# 쇼케이스 — 쇼케이스 씬 하나를 정해진 시각에 찍는 시나리오. 게임 체인과 같은 길(백엔드 넷)이되 제 씬 · 제 골든(`showcase/golden/`)을 두는 묶음이라 따로 항목이 된다.
	sw_glob_source_tree(list_showcase_scenario RELATIVE "${scenario_root}" "${automation_dir}/showcase/*.scenario.xml")
	sw_add_scenario_chain(Scenario.${pack}.showcase 300 SCENARIOS ${list_showcase_scenario} ARGS ${game_argument})

	# 데스크톱 시나리오 — OS 전역 상태(커서 클립 · 전경)를 쓰거나 프로세스를 끝내므로 체인에 넣지 못하고(백엔드 넷이 동시에 돈다)
	# 하나씩 기본 백엔드 한 프로세스로 혼자 돈다(RUN_SERIAL — 다른 항목의 창이 전경을 빼앗지 않게). 언리얼 Gauntlet 이 데스크톱 테스트를 따로 도는 것과 같다.
	sw_glob_source_tree(list_desktop_scenario RELATIVE "${scenario_root}" "${automation_dir}/desktop/*.scenario.xml")
	foreach(desktop_path IN LISTS list_desktop_scenario)
		get_filename_component(desktop_name "${desktop_path}" NAME)
		string(REGEX REPLACE "\\.scenario\\.xml$" "" desktop_name "${desktop_name}")
		sw_read_scenario_launch("${desktop_path}" list_desktop_launch)
		set(desktop_test_name Scenario.${pack}.desktop.${desktop_name})
		sw_register_scenarios("${desktop_path}")
		add_test(NAME ${desktop_test_name}
			COMMAND $<TARGET_FILE:App> ${game_argument} -scenario=${desktop_path} -unattended -log-file=${CMAKE_BINARY_DIR}/Testing/Logs/${desktop_test_name}.log ${list_desktop_launch}
			WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/Bin")
		set_tests_properties(${desktop_test_name} PROPERTIES LABELS hostgpu TIMEOUT 300 RUN_SERIAL TRUE SKIP_RETURN_CODE ${SW_EXIT_CODE_Skipped})
	endforeach()
	# 편집기를 켠 데스크톱 시나리오 — 프로세스 밖 상태(빌드 트리의 모듈 판 머리 · 다시 지은 모듈 · Config/Editor)를 바꾸므로 백엔드 넷이 함께 도는 체인에 넣지 못한다.
	# 하나씩 기본 백엔드 한 프로세스로 혼자 돈다(RUN_SERIAL). 모듈을 다시 짓는 동안을 담아 시한이 길다. 예: 플레이 중 리로드(`playreload`).
	if(TARGET EditorModule)
		sw_glob_source_tree(list_desktop_editor_scenario RELATIVE "${scenario_root}" "${automation_dir}/desktop/editor/*.scenario.xml")
		foreach(desktop_path IN LISTS list_desktop_editor_scenario)
			get_filename_component(desktop_name "${desktop_path}" NAME)
			string(REGEX REPLACE "\\.scenario\\.xml$" "" desktop_name "${desktop_name}")
			sw_read_scenario_launch("${desktop_path}" list_desktop_launch)
			set(desktop_test_name Scenario.${pack}.desktop.editor.${desktop_name})
			sw_register_scenarios("${desktop_path}")
			add_test(NAME ${desktop_test_name}
				COMMAND $<TARGET_FILE:App> ${game_argument} -EnableEditor -scenario=${desktop_path} -unattended -log-file=${CMAKE_BINARY_DIR}/Testing/Logs/${desktop_test_name}.log ${list_desktop_launch}
				WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/Bin")
			set_tests_properties(${desktop_test_name} PROPERTIES LABELS hostgpu TIMEOUT 900 RUN_SERIAL TRUE SKIP_RETURN_CODE ${SW_EXIT_CODE_Skipped})
		endforeach()
	endif()

	sw_glob_source_tree(list_game_load_scenario RELATIVE "${scenario_root}" "${automation_dir}/load/*.scenario.xml")
	foreach(load_path IN LISTS list_game_load_scenario)
		sw_add_load_scenario("${load_path}" ${game_argument})
	endforeach()

	# 두 번 기동 쌍 — `sequence/<묶음>.1` · `.2`. 빈 폴더의 사용자 설정 파일로 .1 을 돌려 남기고 같은 파일로 .2 를 띄워 남았는지 본다
	# (편집기 상태 쌍과 같은 실행기 — 프로세스를 다시 띄우는 것 자체가 검사 대상이다). 설정 파일을 같이 쓰므로 기본 백엔드 하나다.
	sw_glob_source_tree(list_sequence_first RELATIVE "${scenario_root}" "${automation_dir}/sequence/*.1.scenario.xml")
	foreach(first_path IN LISTS list_sequence_first)
		string(REGEX REPLACE "\\.1\\.scenario\\.xml$" "" pair_path "${first_path}")
		get_filename_component(pair_name "${pair_path}" NAME)
		set(sequence_test_name Scenario.${pack}.sequence.${pair_name})
		sw_register_scenarios("${pair_path}.1.scenario.xml" "${pair_path}.2.scenario.xml")
		set(sequence_state_dir "${CMAKE_BINARY_DIR}/Testing/StateDir/${pack}.${pair_name}")
		add_test(NAME ${sequence_test_name}
			COMMAND ${CMAKE_COMMAND} -DAPP=$<TARGET_FILE:App> -DSCENARIO_ROOT=${scenario_root} -DPAIR=${pair_path} -DSTATE_DIR=${sequence_state_dir} "-DSTATE_ARG=-gv_userSettingsFile=${sequence_state_dir}/usersettings.json"
				-DUSER_DATA_DIR=$<TARGET_FILE_DIR:App>/Saved/Automation/UserData/sequence.${pack}.${pair_name}
				"-DGAME_ARG=${game_argument}" -DLOG_NAME=${sequence_test_name} -DLOG_DIR=${CMAKE_BINARY_DIR}/Testing/Logs -DSKIP_CODE=${SW_EXIT_CODE_Skipped} -P ${CMAKE_CURRENT_SOURCE_DIR}/RunStateDirPair.cmake
			WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/Bin")
		set_tests_properties(${sequence_test_name} PROPERTIES LABELS hostgpu TIMEOUT 600 SKIP_RETURN_CODE ${SW_EXIT_CODE_Skipped})
	endforeach()

	# 게임의 편집기 시나리오 — 그 게임의 데이터를 편집기로 다루는 흐름이라 그 게임을 싣는 편집기 체인(`Scenario.<팩>.editor`)으로 돈다. 플래그는 엔진 편집기 체인(아래)과 같다.
	if(TARGET EditorModule)
		sw_glob_source_tree(list_game_editor_scenario RELATIVE "${scenario_root}" "${automation_dir}/editor/*.scenario.xml")
		sw_add_scenario_chain(Scenario.${pack}.editor 120 SPLIT independent SCENARIOS ${list_game_editor_scenario} ARGS ${game_argument} -EnableEditor)
	endif()
endforeach()

# 엔진 편집기 시나리오 — `Content/engine/automation/editor/` 바로 아래 `*.scenario.xml` 을 편집기를 켠 체인 하나(`Scenario.editor`, 활성 게임)로 돌린다. 하위 폴더 `statedir/`
# (두 프로세스가 같은 상태 폴더를 이어 쓰는 쌍)는 아래에서 쌍마다 항목 하나로 돈다. 게임 체인처럼 백엔드마다 자식 App 하나가
# 동시에 돌고(`-scenario-backends=all`) 저마다 제 백엔드 골든(씬 · 게임 뷰)과 견준다 — 편집기 상태 폴더가 프로세스마다라 자식끼리 겹치지 않는다.
# 그린 화소를 판정하지 않는 시나리오(UI 로직 · 문턱 없는 캡처)는 백엔드를 돌아가며 하나에서만 돈다(`-scenario-backend-split=independent`, Debug 는 `all`) — 전부 네 번 돌면 백엔드당 약 1000 초였다.
if(TARGET EditorModule)
	sw_glob_source_tree(list_editor_scenario RELATIVE "${scenario_root}" "${scenario_root}/engine/automation/editor/*.scenario.xml")
	# 편집기 시나리오는 모두 editortest 를 작업 씬으로 가정한다(골든 · 선택 · 게임 뷰) — 그 가정을 여기 한 곳에 적는다. 게임의 첫 씬(gv_firstScene)으로 준다:
	# 편집기 시작 씬이 비면 게임의 첫 씬을 열고, 단계 사이 초기화도 게임의 첫 씬을 다시 연다 — 편집기 시작 씬(gv_editorStartupScene)만 주면 둘째 단계부터
	# 팩 시작 맵(지금은 마을 maps/hub)으로 돌아갔다. 시작 맵을 바꾸자 체인 전체가 다른 씬을 봤다(2026-11-21).
	sw_add_scenario_chain(Scenario.editor 120 SPLIT independent SCENARIOS ${list_editor_scenario} ARGS -EnableEditor -gv_firstScene=game/playground/maps/editortest.scene.xml)
	# 저장된 상태 쌍(`statedir/<묶음>.1` · `.2`) — 끄고 다시 켜면 상태가 돌아오는지가 검사 대상이라 프로세스를 다시 띄우는 것 자체가 필요하다.
	# 빈 상태 폴더로 .1 을, 같은 폴더로 .2 를 잇는다(언리얼이 설정 저장을 에디터 재시작으로 보는 것과 같다). 상태 폴더를 같이 쓰므로 기본 백엔드 하나다.
	sw_glob_source_tree(list_state_dir_first RELATIVE "${scenario_root}" "${scenario_root}/engine/automation/editor/statedir/*.1.scenario.xml")
	foreach(first_path IN LISTS list_state_dir_first)
		string(REGEX REPLACE "\\.1\\.scenario\\.xml$" "" pair_path "${first_path}")
		get_filename_component(pair_name "${pair_path}" NAME)
		sw_register_scenarios("${pair_path}.1.scenario.xml" "${pair_path}.2.scenario.xml")
		add_test(NAME Scenario.editor.statedir.${pair_name}
			COMMAND ${CMAKE_COMMAND} -DAPP=$<TARGET_FILE:App> -DSCENARIO_ROOT=${scenario_root} -DPAIR=${pair_path} -DSTATE_DIR=${CMAKE_BINARY_DIR}/Testing/StateDir/${pair_name}
				"-DSTATE_ARG=-gv_editorStateDir=${CMAKE_BINARY_DIR}/Testing/StateDir/${pair_name}" -DUSER_DATA_DIR=$<TARGET_FILE_DIR:App>/Saved/Automation/UserData/statedir.${pair_name} -DEDITOR=ON -DLOG_NAME=Scenario.editor.statedir.${pair_name} -DLOG_DIR=${CMAKE_BINARY_DIR}/Testing/Logs -DSKIP_CODE=${SW_EXIT_CODE_Skipped} -P ${CMAKE_CURRENT_SOURCE_DIR}/RunStateDirPair.cmake
			WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/Bin")
		set_tests_properties(Scenario.editor.statedir.${pair_name} PROPERTIES LABELS hostgpu TIMEOUT 600 SKIP_RETURN_CODE ${SW_EXIT_CODE_Skipped})
	endforeach()
endif()

# 백엔드 교체 — 한 프로세스가 네 백엔드를 차례로 건넌다. 넷이 모두 있는 Windows 에서만 통과하므로 체인(백엔드마다 자식)에 넣지 않고 혼자 돈다.
if(WIN32)
	sw_glob_source_tree(list_swap_scenario RELATIVE "${scenario_root}" "${scenario_root}/engine/automation/rhiswap/*.scenario.xml")
	foreach(swap_path IN LISTS list_swap_scenario)
		get_filename_component(swap_name "${swap_path}" NAME)
		string(REGEX REPLACE "\\.scenario\\.xml$" "" swap_name "${swap_name}")
		sw_register_scenarios("${swap_path}")
		add_test(NAME Scenario.engine.rhiswap.${swap_name}
			COMMAND $<TARGET_FILE:App> -scenario=${swap_path} -unattended -log-file=${CMAKE_BINARY_DIR}/Testing/Logs/Scenario.engine.rhiswap.${swap_name}.log
			WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/Bin")
		set_tests_properties(Scenario.engine.rhiswap.${swap_name} PROPERTIES LABELS hostgpu TIMEOUT 600 RUN_SERIAL TRUE SKIP_RETURN_CODE ${SW_EXIT_CODE_Skipped})
	endforeach()
endif()

# 어느 항목도 띄우지 않는 시나리오 — 새 하위 폴더 · 새 이름 규칙을 만들고 등록을 잊으면 아무도 돌리지 않아 썩는다(여러 프로세스 시나리오가 그랬다). 모든 항목이 서는 구성
# (Windows Release, 편집기 포함)에서 폴더 전체와 등록한 것을 견주어, 남은 것이 `ManualScenarios.json`(돌릴 수 없는 까닭)에 없으면 구성을 세운다. 낡은 줄(가리키는 시나리오가 없다)도 세운다.
if(WIN32 AND TARGET EditorModule AND TARGET Server AND CMAKE_BUILD_TYPE STREQUAL "Release" AND NOT SW_ENABLE_SANITIZER)
	set(list_all_scenario_glob "${scenario_root}/engine/automation/*.scenario.xml")
	foreach(game IN LISTS list_built_game)
		sw_require_json_value(game_pack_root "${CMAKE_SOURCE_DIR}/${SW_DIR_RUNTIME_GAME_PRESET}/${game}.json" _packRoot)
		list(APPEND list_all_scenario_glob "${scenario_root}/${game_pack_root}/automation/*.scenario.xml")
	endforeach()
	sw_glob_source_tree(list_unregistered RECURSE RELATIVE "${scenario_root}" ${list_all_scenario_glob})
	get_property(list_registered GLOBAL PROPERTY SW_REGISTERED_SCENARIOS)
	list(REMOVE_ITEM list_unregistered ${list_registered})
	set(manual_scenarios_file "${CMAKE_SOURCE_DIR}/Config/Rules/TestSelection/ManualScenarios.json")
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${manual_scenarios_file}")
	sw_require_json_value(manual_count "${manual_scenarios_file}" LENGTH _scenarios)
	if(manual_count GREATER 0)
		math(EXPR manual_last "${manual_count} - 1")
		foreach(manual_index RANGE ${manual_last})
			sw_require_json_value(manual_path "${manual_scenarios_file}" _scenarios ${manual_index} path)
			sw_require_json_value(manual_reason "${manual_scenarios_file}" _scenarios ${manual_index} reason)
			sw_require_json_value(manual_command "${manual_scenarios_file}" _scenarios ${manual_index} command)
			if(manual_path IN_LIST list_registered OR NOT EXISTS "${scenario_root}/${manual_path}")
				message(FATAL_ERROR "[Scenario] ${manual_scenarios_file}: '${manual_path}' is run by a ctest item (or does not exist) - drop the line")
			endif()
			list(REMOVE_ITEM list_unregistered "${manual_path}")
		endforeach()
	endif()
	if(list_unregistered)
		list(JOIN list_unregistered "\n  " unregistered_text)
		message(FATAL_ERROR "[Scenario] no ctest item runs these scenarios - put them in a folder the items pick up, add an item, or give the reason in ${manual_scenarios_file}:\n  ${unregistered_text}")
	endif()
endif()

# 모든 시나리오가 임포트한 산출물을 요구한다(IntegrationTests/CMakeLists.txt 의 `Import.*`).
get_property(all_scenario_test DIRECTORY PROPERTY TESTS)
set_tests_properties(${all_scenario_test} PROPERTIES FIXTURES_REQUIRED ImportedAssets)
if(SW_CPU_HEAVY_TEST)
	set_tests_properties(${all_scenario_test} PROPERTIES DEPENDS ${SW_CPU_HEAVY_TEST}) # 시간 판정이 있는 시나리오는 CPU 를 다 쓰는 항목 뒤에 돈다(IntegrationTests/CMakeLists.txt 의 SW_CPU_HEAVY_TEST)
endif()
