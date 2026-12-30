# ==============================================================================
# @file Test/Integration/CMakeLists.txt
# @brief CTest 항목 등록 · 실행 파일을 띄워 보는 항목의 드라이버 · 픽스처. 단위 테스트 코드는 여기 없다 — `Test/Unit/<모듈 경로>/`(`SW_TEST_CASE`)에 있고 `App --test` 한 번이 모두 돈다.
#        시나리오는 `Content/<도메인>/dev/automation/<묶음>/**/*.scenario.xml` 이고 `Test/Integration/Scenario/` 가 하나씩 올린다. 쓰는 법은 Test/Integration/README.md(단위 테스트) · Test/Integration/Scenario/README.md(시나리오).
#        이름: 단위 테스트(`Test/Unit/`)와 갈라 프로세스를 띄워 보는 테스트 자리다(LLVM `test/` 대 `unittests/`, 언리얼 Gauntlet 자리).
# ==============================================================================

if(NOT TARGET App)
	return()   # 전용 서버 타깃은 App 을 짓지 않는다
endif()

include("${CMAKE_CURRENT_LIST_DIR}/TestRegistration.cmake") # sw_add_test · sw_add_app_test — 이 폴더 아래 CMakeLists 가 모두 쓴다

# 에셋 임포트 — 테스트는 임포트한 산출물(`.mesh` · `.dds` · 높이장)을 읽는다. 형식 · 임포터 버전을 올리면 스탬프가 낡아 다시 임포트해야 하는데,
# 손으로 돌리지 않으면 테스트가 낡은 산출물을 거절하며 돈다(2026-11-02 — `.mesh` 5 판에서 모델이 모두 빠진 채 시나리오가 돌았다). 그래서 ctest 가 먼저
# 낡은 것만 임포트한다(스탬프가 맞으면 곧바로 끝난다). 모든 테스트가 이 고정 단계를 요구한다(`ImportedAssets` — 이 파일과 Scenario 의 맨 아래).
# 라벨로 거른 실행(`-L hostgpu`)도 ctest 가 고정 단계를 함께 넣는다.
# 세 종류를 한 프로세스가 차례로 돈다 — 무변경 임포트는 일보다 기동 · 종료(모듈 전부 올리고 내리기)가 크다. 어느 종류가 졌는지는 로그의 종류별 요약(`AssetImportEntry.SourcesImportedProblems`)이 말한다.
sw_add_app_test(Import.assets LABEL import TIMEOUT 7200
	ARGS --import-textures --import-models --import-heightfields
	PROPERTIES RUN_SERIAL TRUE FIXTURES_SETUP ImportedAssets)

# 단위 테스트 — 헤드리스(창 · GPU 없음)라 nogpu. 순서는 매번 섞이고 씨앗을 찍는다. JSON 보고(판 번호 `TestRunner::kReportSchemaVersion` · 케이스 이름 · 파일 · 줄 · 결과 · 시간 · 실패 위치)는
# 항목마다 빌드 폴더의 고정 경로 `Testing/Reports/<항목>.json` 에 통과한 실행도 남는다 — 실패 추적과 케이스 시간 추세(샤드 균형을 정할 자료)를 남긴다.
# 몫(SW_UNIT_TEST_SHARDS)이 1 보다 크면 케이스를 이름 해시로 나눠 몫마다 프로세스 하나(`UnitTests.<i>`)가 돈다 — `ctest -j` 가 나란히 돌린다.
# 몫마다 엔진 기동(약 1 초)이 붙는다. 케이스가 5 천 개를 넘어 한 프로세스 합계가 ASan 에서 약 4 분(2026-11-21, 247 초)이 되자, 묶음 검증이 CPU 일을 겹쳐 돌 때
# 600 초 시한을 넘겼다 — 시한을 늘리지 않고 몫으로 나눠 `ctest -j` 가 나란히 돌게 한다(GoogleTest 샤딩). 값은 프리셋(base-vcpkg)이 준다 — 캐시 기본값만 바꾸면 이미 있는 빌드 폴더는 옛 1 을 쥔다.
set(SW_UNIT_TEST_SHARDS 4 CACHE STRING "단위 테스트를 나눠 돌릴 프로세스 수(App --test --test-shard=i/n)")
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/Testing/Reports")
if(SW_UNIT_TEST_SHARDS LESS_EQUAL 1)
	sw_add_app_test(UnitTests LABEL nogpu unit TIMEOUT 600 REPORT ARGS --test)
else()
	math(EXPR last_shard "${SW_UNIT_TEST_SHARDS} - 1")
	foreach(shard_index RANGE ${last_shard})
		sw_add_app_test(UnitTests.${shard_index} LABEL nogpu unit TIMEOUT 600 REPORT ARGS --test --test-shard=${shard_index}/${SW_UNIT_TEST_SHARDS})
	endforeach()
endif()

# 작업 폴더에 기대지 않는다(R5) — 루트는 실행 파일 위치로 정하고(`ProcessRoots`), 상대 경로 인자는 기동 때의 작업 폴더로 한 번 절대화한다.
# 그래서 `Bin` 이 아닌 폴더에서 상대 `-log-file` 로 띄워도 같은 테스트가 돈다(예전에는 작업 폴더에서 위로 `Content` 를 찾았다).
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/Testing/Logs")
sw_add_test(UnitTests.OtherWorkingFolder LABEL nogpu unit TIMEOUT 300
	COMMAND $<TARGET_FILE:App> --test -unattended --test-filter=FileSystemTest.*,AbsolutePathTest.* -log-file=Logs/UnitTests.OtherWorkingFolder.log
	WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/Testing")

# 작업 폴더를 바꿔도 같은 자리를 가리키는 상대 경로 인자의 산출물은 같은 자리에 생기고, 빈 작업 폴더에는 아무것도 생기지 않는다(R5 — 스크립트 머리말).
sw_add_test(CommandLine.WorkingFolderPair LABEL nogpu TIMEOUT 300
	COMMAND ${CMAKE_COMMAND} -DAPP=$<TARGET_FILE:App> "-DBIN_DIR=${CMAKE_BINARY_DIR}/Bin" "-DOTHER_DIR=${CMAKE_BINARY_DIR}/Testing/WorkingFolder/Empty"
		"-DOUT_DIR=${CMAKE_BINARY_DIR}/Testing/WorkingFolder/Out" "-DFILTER=FileSystemTest.*,AbsolutePathTest.*"
		-P "${CMAKE_CURRENT_SOURCE_DIR}/CommandLine/RunWorkingFolderPair.cmake"
	WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")

# 틀린 명령줄은 기동을 멈춘다(값을 0 · false 로 바꿔 계속하던 폴백을 없앴다) — 모르는 인자 · 정수 아닌 정수 · 빈 경로 · 비우면 범위가 "전부" 로 넓어지는 인자의 빈 값.
# Windows 의 드라이브 상대(`C:foo`) · 루트 상대(`\foo`) 경로는 절대도 상대도 아니라 디스크 경로 인자가 거절한다(`AbsolutePath::tryResolve`). POSIX 에서 `\foo` 는 이름일 뿐이다.
set(list_bad_argument "--no-such-argument" "-W=abc" "-log-file=" "--cook-dlc=" "--cook-platform=" "--pack-build=" "--loc-project="
	"--test-filter=" "--test-shard=" "--test-child-role=" "--test-isolated-case=" "--test-source=")
if(WIN32)
	list(APPEND list_bad_argument "--test-report=C:foo.json" "--test-report=\\foo.json")
endif()
foreach(bad_argument IN LISTS list_bad_argument)
	string(MAKE_C_IDENTIFIER "${bad_argument}" bad_argument_name)
	sw_add_test(CommandLine.Rejects${bad_argument_name} LABEL nogpu TIMEOUT 120
		COMMAND $<TARGET_FILE:App> --test -unattended ${bad_argument}
		PROPERTIES WILL_FAIL TRUE)
endforeach()

# 편집기 자체 테스트(`SW_EDITOR_SELF_TEST`)는 따로 된 항목이 없다 — 시나리오 단계 `<EditorSelfTest>`(`dev/editor/automation/engine/editor/self_tests.scenario.xml`)로
# `Scenario.editor` 체인 안에서 돌아 백엔드 넷과 로그 게이트를 함께 받는다(예전 EditorTests 는 기본 백엔드에서 케이스 성패만 봐 로그로만 드러나는 결함을 놓쳤다).
set(list_portrait_test "")
if(TARGET EditorModule)
	# 에디터 단위 테스트 — 창 · GPU 없이 에디터 인스턴스를 세워 `/Editor/` 소스의 케이스를 한 번 돈다(예전에는 편집기 체인이 백엔드 넷에서 되풀이했다).
	# 에디터 화면이 필요한 케이스(태그 `editorApp`)는 빠지고 편집기 체인의 `<EditorSelfTest>` 가 자체 테스트와 함께 돈다.
	sw_add_app_test(UnitTests.Editor LABEL nogpu unit-editor TIMEOUT 600 REPORT ARGS --test-editor)

	# 헤드리스 도구 명령 하나 — 현지화 표가 코드 · 데이터와 맞는지 보고, 도구 실행의 기동 · 종료 길을 지난다(모듈이 내려갈 때 서비스를 찾다 죽던 결함이
	# 모든 도구 명령에 있었는데 위 항목들은 도구 명령을 돌리지 않아 숨었다).
	sw_add_app_test(ToolCheckText LABEL nogpu TIMEOUT 300 ARGS --check-text)

	# 에셋 참조 — 글 에셋 · 이 파일의 경로 칸이 모두 있는 것을 가리키는지, 리플렉션 `AssetPath` 프로퍼티가 모두
	# 칸 목록(`Config/Dev/AssetReferenceFields.json`)에 있는지 본다. 커밋 전 검사(`Scripts/assets/asset_reference_scan.py`)와 같은 목록이다. 임포트 산출물을 보므로 임포트 뒤에 돈다.
	sw_add_app_test(ToolCheckAssetRefs LABEL nogpu TIMEOUT 300 ARGS --check-asset-refs)

	# 임포트 검사 — 원본과 임포트 산출물(`.dds` · `.mesh` · `.heightfield`)이 맞는지 보기만 한다(고정 단계 `Import.*` 뒤라 새 체크아웃에서도 맞아야 한다).
	# 임포트가 산출물을 쓰고 검사가 다른 판정(스탬프 · 판 번호)을 하면 여기서 갈린다. 형식 변형 검사(`--check-texture-variants`)는 넣지 않는다 — 모든 텍스처를
	# ASTC · ETC2 로 먼저 구워야 해(`--cook-texture-variants`, 교차 빌드의 CookAssets 몫) 묶음마다 돌 크기가 아니다.
	sw_add_app_test(ToolCheck.imports LABEL nogpu TIMEOUT 300 ARGS --check-textures --check-models --check-heightfields)

	# 머티리얼 그래프 생성물 검사 — 저장소의 모든 그래프가 커밋된 `shaders/material_graph` · `*.gen.material` 과 맞는지 보기만 한다(쓰지 않는다).
	# 단위 테스트 `SampleGeneratedAssetsAreCurrent` 는 견본 셋만 본다.
	sw_add_app_test(ToolCheck.materialGraphs LABEL nogpu TIMEOUT 300 ARGS --check-material-graphs)

	# 초상화 굽기 — 스튜디오 씬 → 패킷(게임 스레드)과 그리기 · 읽기(렌더 스레드 명령 `RenderThread::executeAndWait`)를 한 번 지난다.
	# 예전에는 게임 스레드가 렌더 스레드를 세우고 직접 그렸고, 그 길을 도는 테스트가 없었다. 창 · GPU 가 필요해 hostgpu 다.
	# 백엔드마다 돈다 — 기본 백엔드(DX12)만 돌 때 DX11 에서 머티리얼 PSO 가 만드는 중인 프레임을 읽어 빈 사진이 되던 결함이 숨었다.
	# 백엔드 목록은 시나리오 체인과 같은 표(`Config/Build/CookContract.json` 의 scenario_backends)다.
	foreach(backend IN LISTS SW_RHI_SCENARIO_BACKENDS_${SW_PLATFORM_NAME})
		list(APPEND list_portrait_test Bake.Portraits.${backend})
		sw_add_app_test(Bake.Portraits.${backend} LABEL hostgpu TIMEOUT 300
			ARGS --render-portraits=common/prefabs/quaternius/scifi/gun_pistol.prefab.xml -portrait-size=64 -portrait-dir=${CMAKE_BINARY_DIR}/Testing/Portraits/${backend}
				-gv_rhiBackend=${backend})
	endforeach()
endif()

# 헤드리스 도구 명령 — 사람이 손으로 쓰는 길이라 자동으로 돌지 않으면 깨져도 모른다. 작은 입력으로 한 번씩 돌고 산출물을 본다.
# 리플렉션 문서: 등록된 타입으로 Markdown 을 쓴다(한 장도 못 쓰면 종료 코드가 실패다).
sw_add_app_test(Tool.WriteReflectionDocs LABEL nogpu TIMEOUT 300 ARGS --write-reflection-docs=${CMAKE_BINARY_DIR}/Testing/ReflectionDocs)
# 리타깃 베이크: 커밋된 프로필로 임포트한 기사 클립 하나를 굽는다(`Tool/RunBakeRetarget.cmake`).
sw_add_test(Tool.BakeRetarget LABEL nogpu TIMEOUT 300
	COMMAND ${CMAKE_COMMAND} -DAPP=$<TARGET_FILE:App> "-DCONTENT_DIR=${CMAKE_SOURCE_DIR}/Content" "-DOUT_DIR=${CMAKE_BINARY_DIR}/Testing/Retarget"
		"-DLOG_DIR=${CMAKE_BINARY_DIR}/Testing/Logs" -P "${CMAKE_CURRENT_SOURCE_DIR}/Tool/RunBakeRetarget.cmake")
# 패치 만들기: 기준 빌드 → 새 빌드 → 서명한 패치 → 런타임 적용 결과 비교(`Pack/RunMakePatch.cmake`, 언리얼 `-generatepatch` 자리).
sw_add_test(Pack.MakePatch LABEL nogpu TIMEOUT 300
	COMMAND ${CMAKE_COMMAND} -DAPP=$<TARGET_FILE:App> "-DWORK_DIR=${CMAKE_BINARY_DIR}/Testing/MakePatch" "-DLOG_DIR=${CMAKE_BINARY_DIR}/Testing/Logs"
		-P "${CMAKE_CURRENT_SOURCE_DIR}/Pack/RunMakePatch.cmake")
# configure 의 낡은 모듈 산출물 지우기: 매니페스트 명단의 꺼진 · 자리 밖 산출물만 지우고 명단 밖 `Bin/Modules` 파일은 알리기만 한다(`Build/RunStaleModuleOutputs.cmake`).
sw_add_test(Build.StaleModuleOutputs LABEL nogpu TIMEOUT 60
	COMMAND ${CMAKE_COMMAND} "-DWORK_DIR=${CMAKE_BINARY_DIR}/Testing/StaleModuleOutputs" -P "${CMAKE_CURRENT_SOURCE_DIR}/Build/RunStaleModuleOutputs.cmake")

# 빌드 폴더 배치: 옛 배치 지우기 · 검사의 자기 테스트, 그리고 이 빌드 폴더 검사(`Build/RunBuildFolders.cmake` · `cmake/ScriptMode/CheckBuildFolders.cmake`).
sw_add_test(Build.RetiredLayout LABEL nogpu TIMEOUT 60
	COMMAND ${CMAKE_COMMAND} "-DWORK_DIR=${CMAKE_BINARY_DIR}/Testing/BuildFolders" -P "${CMAKE_CURRENT_SOURCE_DIR}/Build/RunBuildFolders.cmake")
sw_add_test(Build.Layout LABEL nogpu TIMEOUT 60
	COMMAND ${CMAKE_COMMAND} "-DBUILD_DIR=${CMAKE_BINARY_DIR}" -P "${CMAKE_SOURCE_DIR}/cmake/ScriptMode/CheckBuildFolders.cmake")

# 스크립트 자체 테스트 — `Scripts/Test/<폴더>/test_*.py` 를 모두 돈다. 손으로 한 줄씩 등록하면 빠뜨린다(test_cook_code_digest ·
# test_shipping_host_defaults 가 빠져 있었다). 무엇을 보는지는 각 파일 머리말에 있다.
# 이름은 `Scripts.<줄기의 낙타 이름>`(test_asset_references.py → Scripts.AssetReferences). cmake 를 부르는 테스트는 손으로 돌릴 때와 같게 PATH 의 cmake 를 쓴다(`common.script_command.find_cmake`).
# 도구 정책 훅의 판정 테스트(`.claude/hooks/test_*.py`)도 함께 돈다 — 손으로만 돌면 규칙 데이터가 바뀌어도 모른다.
# 두 폴더 모두 한 번만 훑는 뿌리(`Source/` · `Test/`, SourceTree.cmake) 밖이라 그대로 훑는다.
file(GLOB_RECURSE list_script_test CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/Scripts/Test/test_*.py")
file(GLOB list_hook_test CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/.claude/hooks/test_*.py")
foreach(script_test IN LISTS list_script_test list_hook_test)
	get_filename_component(script_test_stem "${script_test}" NAME_WE)
	string(REGEX REPLACE "^test_" "" script_test_stem "${script_test_stem}")
	string(REPLACE "_" ";" list_script_test_word "${script_test_stem}")
	set(script_test_name "")
	foreach(script_test_word IN LISTS list_script_test_word)
		string(SUBSTRING "${script_test_word}" 0 1 script_test_head)
		string(SUBSTRING "${script_test_word}" 1 -1 script_test_tail)
		string(TOUPPER "${script_test_head}" script_test_head)
		string(APPEND script_test_name "${script_test_head}${script_test_tail}")
	endforeach()
	sw_add_test(Scripts.${script_test_name} LABEL nogpu TIMEOUT 120
		COMMAND "${Python3_EXECUTABLE}" -X utf8 "${script_test}"
		WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}")
endforeach()

# 온라인 부하 봇의 짧은 시나리오 — 같은 프로세스 서버(`--local-server=0`, OS 가 고른 포트라 나란히 돌아도 다투지 않는다)에 봇 여덟이 붙어
# 로그인 · 게임 UDP 세션 · 채팅 · 순위와 원장 경로(영수증 · 구매 · 우편 · 점수 · 길드 창고 · 거래)를 한 번씩 돈다. 오류율 · 보고서 쓰기 실패 · 끝의 원장 감사 불균형이 종료 코드다
# (값은 Config/Build/ProcessExitCodes.json). 봇 로그는 `-log-file` 로 같은 폴더에 남는다.
set(list_online_load_test "")
if(TARGET OnlineLoadBot)
	set(load_bot_dir "${CMAKE_SOURCE_DIR}/Source/Programs/OnlineLoadBot")
	file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/Testing/Logs")
	sw_add_test(OnlineLoadBot.localServer LABEL nogpu TIMEOUT 120
		COMMAND $<TARGET_FILE:OnlineLoadBot>
			--scenario=${load_bot_dir}/Scenarios/smoke.json
			--local-server=0
			--online-config=${load_bot_dir}/LoadBot.online.json
			--report=${CMAKE_BINARY_DIR}/Testing/Logs/OnlineLoadBot.localServer.json
			-log-file=${CMAKE_BINARY_DIR}/Testing/Logs/OnlineLoadBot.localServer.log)

	# 대상 인자의 짝 규칙 — 전용 서버에 붙는 길(`--server` · `--tls` · `--game`)은 `Net.loginConnect.bots`(Test/Integration/Network)가 돌리고, 외부 저장소(`--store-config` — PostgreSQL · RESP)는
	# 띄울 서비스가 있어야 해 돌리는 항목이 없다. 여기서는 그 인자를 읽고 맞지 않는 짝을 거절하는지 본다(종료 코드가 아니라 거절 글로 판정한다).
	set(load_bot_base_argument --scenario=${load_bot_dir}/Scenarios/smoke.json -unattended)
	sw_add_test(OnlineLoadBot.RejectsTwoTargets LABEL nogpu TIMEOUT 60
		COMMAND $<TARGET_FILE:OnlineLoadBot> ${load_bot_base_argument} --server=127.0.0.1:1 --local-server=0
		PROPERTIES PASS_REGULAR_EXPRESSION "exactly one of --server")
	sw_add_test(OnlineLoadBot.RejectsTlsWithLocalServer LABEL nogpu TIMEOUT 60
		COMMAND $<TARGET_FILE:OnlineLoadBot> ${load_bot_base_argument} --local-server=0 --online-config=${load_bot_dir}/LoadBot.online.json --tls=${load_bot_dir}/LoadBot.online.json
		PROPERTIES PASS_REGULAR_EXPRESSION "--tls goes with --server")
	sw_add_test(OnlineLoadBot.RejectsStoreConfigWithServer LABEL nogpu TIMEOUT 60
		COMMAND $<TARGET_FILE:OnlineLoadBot> ${load_bot_base_argument} --server=127.0.0.1:1 --store-config=${load_bot_dir}/LoadBot.online.json
		PROPERTIES PASS_REGULAR_EXPRESSION "--store-config goes with --local-server")
	sw_add_test(OnlineLoadBot.RejectsGameWithoutTicket LABEL nogpu TIMEOUT 60
		COMMAND $<TARGET_FILE:OnlineLoadBot> ${load_bot_base_argument} --server=127.0.0.1:1 --game=127.0.0.1:1 --game-server-id=hub_server
		PROPERTIES PASS_REGULAR_EXPRESSION "ListenWireVersion")
	sw_add_test(OnlineLoadBot.RejectsGameScenarioWithoutGame LABEL nogpu TIMEOUT 60
		COMMAND $<TARGET_FILE:OnlineLoadBot> ${load_bot_base_argument} --server=127.0.0.1:1
		PROPERTIES PASS_REGULAR_EXPRESSION "game_connect [^\n]*--game")
	sw_add_test(OnlineLoadBot.RejectsMalformedWireVersion LABEL nogpu TIMEOUT 60
		COMMAND $<TARGET_FILE:OnlineLoadBot> ${load_bot_base_argument} --server=127.0.0.1:1 --game=127.0.0.1:1 --game-server-id=hub_server --game-wire-version=12
		PROPERTIES PASS_REGULAR_EXPRESSION "ListenWireVersion")
	sw_add_test(OnlineLoadBot.RejectsGameWithLocalServer LABEL nogpu TIMEOUT 60
		COMMAND $<TARGET_FILE:OnlineLoadBot> ${load_bot_base_argument} --local-server=0 --online-config=${load_bot_dir}/LoadBot.online.json --game=127.0.0.1:1
		PROPERTIES PASS_REGULAR_EXPRESSION "--game [^\n]*--server")
	sw_add_test(OnlineLoadBot.RejectsZeroClients LABEL nogpu TIMEOUT 60
		COMMAND $<TARGET_FILE:OnlineLoadBot> ${load_bot_base_argument} --local-server=0 --online-config=${load_bot_dir}/LoadBot.online.json --clients=0
		PROPERTIES PASS_REGULAR_EXPRESSION "kMaxBotCount")

	# 온라인 부하(라벨 `load`) — 시나리오마다 봇 수 둘(프로세스 하나씩). 이름 `OnlineLoadBot.load.<시나리오>.x<봇 수>` 와 보고 자리 `Automation/online.<시나리오>/<프로세스>/loadbot.report.json` 은
	# 부하 예산 비교기(Scripts/verify/load_budget.py)의 약속이다. 시나리오의 `_clients` 가 작은 규모이고 도착률은 봇이 같은 비율로 올린다. 오류 하나 · 원장 불균형이면 항목이 지고,
	# 지연 · 버린 도착 · 규모 사이 증가율은 load 단계의 비교기가 본다. 외부 저장소(`--store-config`)는 띄울 서비스가 있어야 해 여기 없다.
	foreach(online_load_scenario IN ITEMS login_storm chat_send_p99 friend_presence_fanout ledger_mix game_udp_session)
		foreach(online_load_clients IN ITEMS 100 400)
			set(online_load_test OnlineLoadBot.load.${online_load_scenario}.x${online_load_clients})
			sw_add_test(${online_load_test} LABEL load TIMEOUT 180
				COMMAND $<TARGET_FILE:OnlineLoadBot>
					--scenario=${load_bot_dir}/Scenarios/${online_load_scenario}.json
					--local-server=0
					--online-config=${load_bot_dir}/LoadBot.online.json
					--clients=${online_load_clients}
					--automation-report
					--max-error-percent=0
					-unattended
					-log-file=${CMAKE_BINARY_DIR}/Testing/Logs/${online_load_test}.log
				PROPERTIES RUN_SERIAL TRUE)
			list(APPEND list_online_load_test ${online_load_test})
		endforeach()
	endforeach()

	# 온라인 키트(클라이언트 · 서버 쌍)의 단위 테스트 — 게임이 싣지 않는 키트라 `UnitTests` 에 들지 않을 수 있다. 봇이 키트를 모두 싣으므로 엔진 인자(대시 하나)로
	# 테스트만 돌린다(`OnlineLoadBot` 의 `runBot` 이 헤드리스 결과로 끝낸다). 테스트가 있는 키트 폴더만 넘긴다(빈 실행은 실패다).
	get_property(list_load_bot_kit GLOBAL PROPERTY SW_LOADBOT_KITS)
	set(list_online_kit_test_folder "")
	foreach(kit IN LISTS list_load_bot_kit)
		get_property(kit_folder GLOBAL PROPERTY SW_MODULE_${kit}_DIR)
		sw_glob_tests_under(list_online_kit_test "${kit_folder}")
		list(FILTER list_online_kit_test EXCLUDE REGEX "/Editor/")
		if(list_online_kit_test)
			file(RELATIVE_PATH kit_relative "${CMAKE_SOURCE_DIR}" "${kit_folder}")
			list(APPEND list_online_kit_test_folder "${kit_relative}/")
		endif()
	endforeach()
	list(APPEND list_online_kit_test_folder "Source/Programs/OnlineLoadBot/") # 봇 자체의 테스트(보내기 방식 · 시나리오 읽기)
	if(list_online_kit_test_folder)
		list(JOIN list_online_kit_test_folder "," online_kit_test_source)
		sw_add_test(UnitTests.OnlineKits LABEL nogpu unit TIMEOUT 300
			COMMAND $<TARGET_FILE:OnlineLoadBot> -test -unattended -test-source=${online_kit_test_source}
				-log-file=${CMAKE_BINARY_DIR}/Testing/Logs/UnitTests.OnlineKits.log)
	endif()
endif()

# 셰이더 캐시 — 제 DDC(`-ddc-dir`)와 쿠킹 스테이징을 지운 뒤 굽고 판정한다(`Shader/RunShaderCacheRebuild.cmake`). 빌드 폴더가 함께 쓰는 DDC 는 건드리지 않는다 —
# 지우면 뒤에 도는 시나리오 체인이 모두 빈 캐시로 돌아 백엔드마다 실행 시한에 걸렸다.
# 사람이 짓는 Debug(Linux 단위 포함)와 새니타이저 구성(쿠커 단언은 SW_DO_CHECKS 로 들어 있다)에만 둔다: 보는 것은 빈 캐시에서 다시 만드는 길(구성과 무관한 로직)이다.
# 묶음 검증(Ninja-Release)은 이 항목을 돌리지 않는다 — Ninja-Release 에 두면 GPU 단계의 시간 판정 시나리오와 CPU 를 다투고, Debug 503 초 + Release 361 초를 차례로 썼다(2026-11-13).
# 묶음 검증이 보는 셰이더 길은 build 단계의 `WarmedShaders`(`preflight_stages.py` — 콘텐츠가 쓰는 변형을 데스크톱 네 백엔드로 굽는다, `-cook-development-shaders`)와
# shipping-check(배포 구성 빌드의 CookAssets — 모든 요청을 굽고 판정한다)와 WGSL 표본 쿠킹(`WgslSampleCookJob` — 함께 쓰는 DDC 로)다.
# 이 항목만 보는 것은 빈 DDC 에서 소스로 다시 만드는 길과 지운 두 폴더가 다시 차는지다.
# CPU 를 다 쓰는 굽기라 시간 판정이 있는 항목(hostgpu · load)은 이것 뒤에 돈다(`SW_CPU_HEAVY_TEST` → DEPENDS, 아래 · Scenario/) — 다른 nogpu 항목과는 함께 돈다(예전 RUN_SERIAL 은 그것까지 막았다).
set(SW_CPU_HEAVY_TEST "")
if(CMAKE_BUILD_TYPE STREQUAL "Debug" OR SW_ENABLE_SANITIZER)
	# 굽는 형식은 이 호스트가 굽는 것 모두다(`Config/Build/CookContract.json` 의 백엔드 표) — DXBC 는 FXC(d3dcompiler, Windows 전용)만 낸다.
	set(list_shader_rebuild_format "")
	foreach(backend IN LISTS SW_RHI_BACKEND_NAMES)
		if(WIN32 OR NOT backend STREQUAL "DirectX11")
			list(APPEND list_shader_rebuild_format ${SW_RHI_BACKEND_${backend}_COMMAND_LINE_NAME})
		endif()
	endforeach()
	list(JOIN list_shader_rebuild_format "," shader_rebuild_formats) # 쉼표로 넘긴다(테스트 명령의 `;` 는 인자를 나눈다)
	sw_add_test(ShaderCacheSubsystem.RebuildFromEmpty LABEL nogpu TIMEOUT 3600
		COMMAND ${CMAKE_COMMAND} -DAPP=$<TARGET_FILE:App> "-DFORMATS=${shader_rebuild_formats}" "-DDDC_DIR=${CMAKE_BINARY_DIR}/Testing/ShaderCacheSubsystem/DDC"
			"-DCOOKED_DIR=${CMAKE_BINARY_DIR}/Testing/ShaderCacheSubsystem/Cooked" "-DLOG_DIR=${CMAKE_BINARY_DIR}/Testing/Logs"
			-P "${CMAKE_CURRENT_SOURCE_DIR}/Shader/RunShaderCacheRebuild.cmake")
	set(SW_CPU_HEAVY_TEST ShaderCacheSubsystem.RebuildFromEmpty)
	# 요청 기록만 컴파일하는 데우기(`Shader/RunShaderWarm.cmake`) — 같은 요청의 둘째 컴파일이 DDC 에 맞는지 본다. 셰이더 하나라 몇 초다.
	# 묶음 검증은 요청 기록이 아니라 콘텐츠에서 열거해 굽는다(`WarmedShaders`) — 기록으로 굽는 이 길은 여기서만 본다.
	sw_add_test(ShaderCacheSubsystem.WarmFromRequestLog LABEL nogpu TIMEOUT 300
		COMMAND ${CMAKE_COMMAND} -DAPP=$<TARGET_FILE:App> "-DDDC_DIR=${CMAKE_BINARY_DIR}/Testing/ShaderWarm/DDC"
			"-DREQUEST_DIR=${CMAKE_BINARY_DIR}/Testing/ShaderWarm/Requests" "-DLOG_DIR=${CMAKE_BINARY_DIR}/Testing/Logs"
			-P "${CMAKE_CURRENT_SOURCE_DIR}/Shader/RunShaderWarm.cmake")
endif()

# ctest 항목이 띄우는 시나리오(에셋 id)를 적는다 — 항목을 만드는 자리마다 부른다. Scenario/ 의 끝이 어느 항목도 띄우지 않는 시나리오를 찾아 구성을 세운다.
function(sw_register_scenarios)
	set_property(GLOBAL APPEND PROPERTY SW_REGISTERED_SCENARIOS ${ARGN})
endfunction()

# 쿠킹본 실행 — 개발 구성의 `--cook-all` → `-cooked-content` 기동 → 셀 스트리밍 시나리오 → DLC 하나만 다시 굽기 → 산 · 사지 않은 플레이어(`Pack/RunCookedContent.cmake`). 어떤 테스트도 이 길을 돌지 않아 낡았다
# (상대 `--cooked-dir` 의 스테이징이 팩에서 빠졌다 — 감사 A-13). 배포 쿠킹(shipping-check)은 절대 경로 · 배포 구성이라 이 길을 지나지 않는다.
# Release 하나 · 게임 하나(Hub) · 백엔드 하나(DX12 — Windows)다: 셰이더 굽기가 길어 구성 · 백엔드를 늘릴 일이 아니다. 시나리오가 그림을 그려 hostgpu 다.
# 굽기는 CPU 를 다 써서 Release 의 CPU 무거운 항목(`SW_CPU_HEAVY_TEST`)이다 — 시간 판정이 있는 시나리오는 이것 뒤에 돈다.
if(CMAKE_BUILD_TYPE STREQUAL "Release" AND NOT SW_ENABLE_SANITIZER AND WIN32)
	set(owned_scenario dev/game/automation/hub/dlc/owned.scenario.xml)
	set(not_owned_scenario dev/game/automation/hub/dlc/not_owned.scenario.xml)
	# SCENARIOS 는 바뀐 시나리오만 도는 단계(changed_tests.py 의 `read_pair_scenarios`)가 이 항목을 찾는 선언이다.
	sw_add_test(Pack.CookedContent LABEL hostgpu TIMEOUT 3600
		COMMAND ${CMAKE_COMMAND} -DAPP=$<TARGET_FILE:App> "-DBIN_DIR=${CMAKE_BINARY_DIR}/Bin" "-DLOG_DIR=${CMAKE_BINARY_DIR}/Testing/Logs" -DSKIP_CODE=${SW_EXIT_CODE_Skipped}
			-DOWNED_SCENARIO=${owned_scenario} -DNOT_OWNED_SCENARIO=${not_owned_scenario} "-DSCENARIOS=${owned_scenario},${not_owned_scenario}"
			-P "${CMAKE_CURRENT_SOURCE_DIR}/Pack/RunCookedContent.cmake"
		PROPERTIES SKIP_RETURN_CODE ${SW_EXIT_CODE_Skipped})
	set(SW_CPU_HEAVY_TEST Pack.CookedContent)
	sw_register_scenarios(${owned_scenario} ${not_owned_scenario})
endif()

# 리플렉션 파서 — Engine 을 링크하지 못해 단위 테스트 틀에 들어가지 못한다. 사례 헤더 하나마다 실제 실행 파일을 돌려 산출물 · 오류를 대조한다(`ReflectionParser/RunParserFixture.cmake`, 왜 이 모양인지 거기 적었다).
if(TARGET ReflectionParser)
	# 빌드와 같은 대상 인자(`--target-arg`)를 넘긴다 — 파서는 대상 매크로를 추측하지 않는다(교차 빌드). 목록 구분자 ';' 는 -D 에서 갈라지므로 '|' 로 잇는다.
	sw_collect_reflection_target_args(list_parser_test_target_arg)
	if(NOT list_parser_test_target_arg)
		sw_log(Test FATAL_ERROR "ReflectionParser tests: no target macros found on sw_global_options / SW_FLAG_LIBRARIES")
	endif()
	# 언어 판은 빌드에서는 타깃 속성(CXX_STANDARD)이 넘긴다(ReflectionParser.target.rsp). 사례는 타깃이 없어 같은 값을 여기서 준다.
	list(APPEND list_parser_test_target_arg "-std=c++${CMAKE_CXX_STANDARD}")
	string(JOIN "|" parser_test_target_args ${list_parser_test_target_arg})
	# 사례 파일은 리플렉션 입력 확장자 전부다(`sw_get_reflection_input_globs`). .cpp 사례는 .cpp 입력의 길(`<이름>.cpp.gen.inl`)을 지난다. 사례 이름(확장자를 뺀 것)은 서로 겹치지 않게 짓는다.
	sw_get_reflection_input_globs(list_parser_fixture_glob "${CMAKE_CURRENT_SOURCE_DIR}/ReflectionParser/Fixtures")
	sw_glob_source_tree(list_parser_fixture ${list_parser_fixture_glob})
	foreach(parser_fixture IN LISTS list_parser_fixture)
		get_filename_component(parser_fixture_name "${parser_fixture}" NAME_WE)
		sw_add_test(ReflectionParser.${parser_fixture_name} LABEL nogpu TIMEOUT 120 WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
			COMMAND ${CMAKE_COMMAND}
				"-DPARSER=$<TARGET_FILE:ReflectionParser>"
				"-DFIXTURE=${parser_fixture}"
				"-DWORK_DIR=${CMAKE_BINARY_DIR}/Testing/ReflectionParser/${parser_fixture_name}"
				"-DSOURCE_ROOT=${CMAKE_SOURCE_DIR}"
				"-DGENERATED_DIR=${SW_GENERATED_DIR}"
				"-DCONFIG=${CMAKE_SOURCE_DIR}/${SW_DIR_CONFIG_ENV}/${SW_FILE_PARSER_CONFIG}"
				"-DTYPES_LIST_NAME=${SW_FILE_REFLECTED_TYPES_LIST}"
				"-DASSET_FIELDS_LIST_NAME=${SW_FILE_ASSET_REFERENCE_FIELD_LIST}"
				"-DFLAG_OPS_NAME=${SW_FILE_REFLECTION_FLAG_OPS}"
				"-DGEN_CPP_SUFFIX=${SW_EXT_REFLECTION_GEN_CPP}"
				"-DGEN_META_CPP_SUFFIX=${SW_EXT_REFLECTION_GEN_META_CPP}"
				"-DGEN_INLINE_SUFFIX=${SW_EXT_REFLECTION_GEN_INLINE}"
				"-DTARGET_ARGS=${parser_test_target_args}"
				-P "${CMAKE_CURRENT_SOURCE_DIR}/ReflectionParser/RunParserFixture.cmake")
	endforeach()
	# 도구 입력 — 같은 입력 두 번이면 같은 바이트 · 시각 그대로, 명령줄만 바꾸면 다시 파싱, 공유 의존 목록이 깨지거나 그 안의 헤더가 바뀌면 다시 파싱, 공유 PCH 를 읽어도 같은 바이트, 설정이 깨지면 0 이 아닌 종료(`ReflectionParser/RunParserToolInputs.cmake`).
	# 내장 표(`ReflectBuiltins.xxx`)는 파서에 컴파일되어 칸 규칙을 파서 빌드의 static_assert 가 본다(`ParserSession.cpp`).
	foreach(parser_tool_mode IN ITEMS determinism args-changed shared-dependencies shared-pch broken-config)
		sw_add_test(ReflectionParser.ToolInputs.${parser_tool_mode} LABEL nogpu TIMEOUT 120 WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
			COMMAND ${CMAKE_COMMAND}
				"-DMODE=${parser_tool_mode}"
				"-DPARSER=$<TARGET_FILE:ReflectionParser>"
				"-DFIXTURE=${CMAKE_CURRENT_SOURCE_DIR}/ReflectionParser/Fixtures/ValidTypes.h"
				"-DWORK_DIR=${CMAKE_BINARY_DIR}/Testing/ReflectionParser/ToolInputs.${parser_tool_mode}"
				"-DSOURCE_ROOT=${CMAKE_SOURCE_DIR}"
				"-DGENERATED_DIR=${SW_GENERATED_DIR}"
				"-DCONFIG=${CMAKE_SOURCE_DIR}/${SW_DIR_CONFIG_ENV}/${SW_FILE_PARSER_CONFIG}"
				"-DGEN_CPP_SUFFIX=${SW_EXT_REFLECTION_GEN_CPP}"
				"-DTARGET_ARGS=${parser_test_target_args}"
				-P "${CMAKE_CURRENT_SOURCE_DIR}/ReflectionParser/RunParserToolInputs.cmake")
	endforeach()
	# 타깃 인자 응답 파일(컴파일 정의 · include 자리, `sw_write_reflection_target_args`)은 구성 · 생성 때만 도는 file(GENERATE) 라 사례가 지나지 않는다 — 작은 프로젝트를 구성해 본다.
	sw_add_test(ReflectionParser.TargetArgs LABEL nogpu TIMEOUT 120 WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
		COMMAND ${CMAKE_COMMAND}
			"-DSOURCE_ROOT=${CMAKE_SOURCE_DIR}"
			"-DWORK_DIR=${CMAKE_BINARY_DIR}/Testing/ReflectionParser/TargetArgs"
			"-DGENERATED_CMAKE_VARS=${SW_GENERATED_CMAKE_VARS}"
			"-DGENERATOR=${CMAKE_GENERATOR}"
			"-DMAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
			"-DC_COMPILER=${CMAKE_C_COMPILER}"
			"-DCXX_COMPILER=${CMAKE_CXX_COMPILER}"
			-P "${CMAKE_CURRENT_SOURCE_DIR}/ReflectionParser/RunTargetArgsCheck.cmake")
	# 리플렉션 단계의 구성 경로(자리 표시자 · .cpp 의 OBJECT_DEPENDS · 후보 검사 명령 · 응답 파일의 전이) — 작은 프로젝트를 같은 컴파일러로 구성해 본다(링크 없음).
	sw_add_test(ReflectionParser.ReflectionStep LABEL nogpu TIMEOUT 180 WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
		COMMAND ${CMAKE_COMMAND}
			"-DSOURCE_ROOT=${CMAKE_SOURCE_DIR}"
			"-DWORK_DIR=${CMAKE_BINARY_DIR}/Testing/ReflectionParser/ReflectionStep"
			"-DGENERATED_CMAKE_VARS=${SW_GENERATED_CMAKE_VARS}"
			"-DGENERATOR=${CMAKE_GENERATOR}"
			"-DMAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
			"-DC_COMPILER=${CMAKE_C_COMPILER}"
			"-DCXX_COMPILER=${CMAKE_CXX_COMPILER}"
			-P "${CMAKE_CURRENT_SOURCE_DIR}/ReflectionParser/RunReflectionStepCheck.cmake")
	# 틀린 명령줄은 파서를 멈춘다 — 모르는 인자 · 필수 인자 빠짐. 입력을 읽기 전이라 사례 헤더가 필요 없다.
	sw_add_test(ReflectionParser.RejectsUnknownArgument LABEL nogpu TIMEOUT 60 WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
		COMMAND $<TARGET_FILE:ReflectionParser> --no-such-argument PROPERTIES WILL_FAIL TRUE)
	sw_add_test(ReflectionParser.RejectsMissingOutput LABEL nogpu TIMEOUT 60 WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
		COMMAND $<TARGET_FILE:ReflectionParser> --input nothing.h PROPERTIES WILL_FAIL TRUE)
endif()

# 임포트 밖의 모든 테스트가 임포트한 산출물을 요구한다(맨 위 라벨 `import` 항목). 이름 앞머리로 가르면 이름을 바꾼 임포트 항목이 제 고정 단계를 요구해 순환한다.
get_property(all_test DIRECTORY PROPERTY TESTS)
set(list_imported_user_test "")
foreach(test_name IN LISTS all_test)
	get_test_property(${test_name} LABELS test_labels)
	if(NOT "import" IN_LIST test_labels)
		list(APPEND list_imported_user_test ${test_name})
	endif()
endforeach()
set_tests_properties(${list_imported_user_test} PROPERTIES FIXTURES_REQUIRED ImportedAssets)
if(SW_CPU_HEAVY_TEST AND list_portrait_test)
	set_tests_properties(${list_portrait_test} PROPERTIES DEPENDS ${SW_CPU_HEAVY_TEST})
endif()
if(SW_CPU_HEAVY_TEST AND list_online_load_test)
	set_tests_properties(${list_online_load_test} PROPERTIES DEPENDS ${SW_CPU_HEAVY_TEST})
endif()

add_subdirectory(Network)
add_subdirectory(Scenario)

# 퍼저(Linux-Fuzz 프리셋만) — 신뢰 경계 파서의 스모크 `Fuzz.<이름>.Smoke`. 임포트 산출물을 읽지 않아 위의 고정 단계를 요구하지 않는다(다른 폴더라 걸리지 않는다).
if(SW_ENABLE_FUZZING)
	add_subdirectory(Fuzz)
endif()
