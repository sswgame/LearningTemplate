# Testing

테스트는 부하 · 앞선 실행과 무관하게 결과가 같아야 한다. 쓰는 법은 [Test/Integration/README](../../Test/Integration/README.md)(단위) · [Test/Integration/Scenario/README](../../Test/Integration/Scenario/README.md)(시나리오).

## 단위 테스트

- 틀(`SW_TEST_CASE` · 단언 매크로 · 시나리오 XML 형식 · 단계 등록)을 바꾸지 않는다. 실행기(`TestRunner`) 상태가 케이스마다 갈리지 않아 같은 프로세스 병렬은 하지 않고, 나눌 때는 샤드(`--test-shard`)를 쓴다.
- `Bin` · 고정 파일 이름 · 고정 포트에 쓰지 않는다. 실행마다 임시 경로, 소켓은 포트 0, 프로세스마다 빈 사용자 데이터 폴더.
- 시간 · 부하에 기대지 않는다. 잠 대신 사건 동기화 · 조건 대기, 상태는 RAII 로 되돌리고, 시한 대신 샤드를 쓴다. "부하 탓" 으로 닫지 않고 흔들리는 시간 문턱은 CI 에 넣지 않는다.
- 묶음 검증이 빌드 시간을 빼고 20 분 안에 끝나게 쓴다(사용자 결정 2026-12-29, [Integration](Integration.md)). 배속으로 돌린다. 고정 초 대기 · 벽시계 진행 · `sleep` 을 새로 넣지 않는다.
- 벤치는 문턱 없이 값만 로그로 남긴다. 문턱은 통합이 정한다(`--test-run-disabled`, Release 5 번 중앙값).
- 에디터 ViewModel 명령은 헤드리스 테스트로 확인한다([EditorUI](EditorUI.md) MVVM).
- 테스트 .cpp 는 유니티 빌드로 묶인다(최상위 폴더마다 `SW_UNITY_BATCH_SIZE` 개). `#include` 뒤 본문을 `SW_TEST_FILE_BEGIN( 파일 줄기 )` … `SW_TEST_FILE_END()` 로 감싸고(케이스 등록 매크로는 밖에서 컴파일되지 않는다), `::sw` 에 있어야 하는 선언(리플렉션 형식 · friend 창구 · 특수화)만 감싸개 밖에 둔다. 도움 이름은 `namespace sw { namespace { … } }` 가 아니라 감싸개 안에 둔다.
- 테스트는 비공개 값 · 함수에 friend 없이 아래 길로 닿는다. 표지(`PROPERTY( NoSave )` · `REFLECT( DevReflect )` · `FUNCTION( TestCallable )`)를 다는 조건과 칸이 생기는 멤버는 [CppStyle](CppStyle.md) "Reflection" 이 정하고, 여기에는 테스트 쪽 쓰는 법만 둔다(사용자 결정 2026-12-20).
  - 공개 API: 같은 일을 공개 API 가 이미 하면 그것을 쓴다(비공개 `putBytes` 대신 `put( ServiceOpaqueTable … )`).
  - 칸: 리플렉션 칸이 있는 `PROPERTY` 는 `TypeInfo::requireCodeProperty` 로 접근한다. 키가 `NoSave` · `CustomSave` 하나뿐인 멤버도 된다(개발 구성에만 칸이 생기고 테스트는 배포 구성에서 돌지 않는다).
  - 읽기: 평범한 값은 `test::ReflectedFieldRead::read`, 포인터 · `unique_ptr` · `DevCounter` · 원자 · 반사 안 된 구조체는 `readReference<선언 형식>`.
  - 쓰기: `ReflectedFieldRead::write`(평범한 값 · 깃발) · `edit`(자리만 든 칸의 참조). `mutex` 도 칸이라 `edit` · `readReference` 로 참조를 받고 도우미가 잠근다.
  - 칸이 없는 멤버: 이미 반사된 형식은 멤버에 `PROPERTY( NoSave )` 만 단다(배포 비용이 없다). 반사 안 된 클래스는 `REFLECT( DevReflect )` · `REFLECT_BODY( DevReflect );` 를 달고 멤버에 `PROPERTY( NoSave )` 를 적는다(컴포넌트는 파서 오류라 멤버에 `PROPERTY( NoSave )` 만). `DevReflect` 형식은 `StaticType()` 이 없어 형식 정보가 직접 필요하면 `test::ReflectedFieldRead::findTypeInfo<형식>()` 로 받는다. 테스트 하나가 읽자고 배포 칸이 생기는 `PROPERTY`(`Inspector` 같은 키를 더한 것) · `REFLECT`(DevReflect 가 아닌 것)를 더하지 않는다(Shipping 메타데이터 비용).
  - 칸이 못 되는 꼴: `readReference<T>` 의 `T` 로 써야 하는 중첩 형식은 접근자 없이 public 으로 올리고, C 배열 멤버는 `array`(`Core/Container/array.h`)로 바꿔 칸을 만든다.
  - 칸 이름: 테스트 도우미 한 곳에 상수로 둔다(이름이 바뀌면 컴파일 오류가 아니라 치명 오류가 된다). `XxxTestAccess` 는 칸 이름 상수와 읽기 한 줄만 든 도우미 구조체이고 friend 가 아니니 파일 감싸개 안 무명 이름공간에 둔다.
  - 함수: `FUNCTION( TestCallable )` 를 단 비공개 · 보호 함수는 `test::ReflectedMethod<R( P... )>::call( 객체, "이름", 인자… )`(정적은 `callStatic<형식>`)로 부른다(`Unit/Foundation/Reflection/ReflectedMethod.h`, 몸통은 개발 도구도 쓰는 `Foundation/Reflection/ReflectedMethod.h`). 호출 람다는 잠금 분석을 끄므로 `SW_REQUIRES_LOCK` 함수도 부를 수 있고, 잠금은 테스트 도우미가 쥔다. 반환 · 인자 형식이 비공개 별칭이면 별칭 이름만 공개로 올린다.
  - 생성자: friend 대신 열쇠(`PassKey`)를 받고 테스트는 `PassKeyAccess<열쇠>` 를 물려받아 연다(`RHIUploadPhaseKey`).
  - Core: 반사를 못 쓰므로 늘 friend 다.
- 신뢰 경계 파서의 퍼저 크래시 입력은 테스트 옆 `Snapshots/` + 단위 케이스로 남긴다(경로는 [FolderLayout](FolderLayout.md) 3 절).

## 시나리오

- 여러 프로세스 시나리오도 고정 프레임 시간으로 돈다. 벽시계를 따라가게 만드는 선언은 없고, 세션 스크립트의 프레임 장벽(`Scripts/network_sessions/process_session.py`, `MultiProcessSession( frame_barrier=True )`)이 프로세스들의 시뮬레이션 시각을 맞춘다(사용자 결정 2026-12-24). 전용 서버가 있어도 벽시계에 묶지 않고 전속으로 돈다. 그래서 게임 · 서버의 시각은 실행 시계에서 읽는다: 만료 · 기간 · 하루 경계는 `DeterministicRunUtil::nowUnixMilliseconds()`, 시한은 `DeterministicRunUtil::getRunPolicy().getClock()`, 시계를 오래 빌려 주는 곳은 `DeterministicRunUtil::getRunClock()` 이다. OS 시계(`WallClock` · `ClockReference::realTime()`)는 소켓 · 외부 HTTP · 디스크 · 다른 프로세스처럼 바깥 일을 기다리는 시한과 측정에만 쓴다. 워커 스레드가 하는 일(저장소 · 비밀번호 해시)은 고정 걸음 실행이면 그 갱신에서 끝을 기다린다. 세션 스크립트가 로그를 기다리는 동안에는 장벽이 `advance` 로 한 토막씩만 나아간다.
- 골든 · `<Record>` 는 혼자 돈 실행에서만 기록하고 체인으로 검증한다.
- 기다림은 `<WaitUntil>` · `<Expect watch>` 조건 대기로 한다. 조건이 늦게 답해(GPU 되읽기) 그동안 게임이 흘러 결과가 달라지면 고정 대기로 바꾸지 않고, CPU 가 아는 상태를 바로 답하는 감시 값을 더한다(사용자 지적 2027-01-01). 짧은 고정 대기 · 시나리오마다 `gv_timeScale` 적기(그리지 않는 프레임의 배속은 실행기가 `gv_scenarioTimeScale` 로 한 번에 건다. 그리며 기다리는 구간만 [시나리오 README](../../Test/Integration/Scenario/README.md) "대기" 대로 감싼다) · 사진 수 줄이기 · 백엔드 함께 돌리기는 하지 않는다.
- 새 시나리오의 시간 기준은 백엔드당 5 초(`py -3 -m Scripts verify-history report` 의 중앙값)다. 넘으면 씬 로드 · 고정 진행 · 그리는 대기 가운데 무엇이 드는지 재서 커밋 본문에 적는다. `<AdvanceSimulation>` 은 시간이 내용인 구간에만 그 길이만큼 쓰고, `render="true"` 는 그린 프레임을 읽는 단계가 있을 때만 쓴다(없으면 읽기 오류). 같은 씬을 여는 확인은 새 시나리오를 만들지 않고 있는 시나리오에 단계를 더한다.
- 새 · 바뀐 시나리오는 묶음 끝의 `changed` 단계(수가 많으면 이어 도는 gpu-release)에서 그 체인의 백엔드 나누기대로만 돈다(단계가 백엔드마다 판정되는 시나리오는 실행기가 모든 백엔드에 준다, 시나리오 README 의 `-scenario-backend-split`). 나머지 백엔드 · 결정성은 push 를 막지 않는 주기 검증이 돈다. 그래서 다른 백엔드의 실패는 다음 묶음 검증의 시작 줄에서 드러난다(읽는 법은 스킬 `preflight` 2, 단계의 정본은 `bash Scripts/verify/preflight.sh --help`).
- 흔들림 판정(`verify-history flaky`)은 묶음 검증이 돌린 실행만 센다. `changed` 단계와 주기 검증의 시나리오 묶음도 여기에 들고, 결정성 실행 · 손 실행 · 다시 돌리기 도구의 실행은 들지 않는다.
- 시나리오가 느리거나 필요한 것을 automation 이 못 하면 우회나 "안 됨" 으로 끝내지 않고 automation 기능을 고친다(사용자 결정 2026-12-24).
- 단계마다 프로세스 · 체인 순서 섞기 · 정지 시한에 걸린 자식 다시 띄우기는 하지 않는다. `{out}` · 체인 보고를 실행 뿌리로 옮기지 않는다(도구가 시나리오 이름으로 찾는다).
- 자동 플레이는 플레이어와 같은 입력 · 서비스를 쓴다(치트 경로 금지).
- 개발 그림(디버그 드로우 · HUD)은 스크린샷 · `<ExpectImage>` 골든에 넣지 않는다. 캔버스 겹치기 등록은 `CanvasOverlayLayer` 를 밝힌다.
- 에디터 UI 는 화소 골든을 두지 않는다(폰트 · DPI 가 머신마다 다르다). 같은 머신에서 PNG 를 읽는다.
- 그림을 바꾸는 변경은 `<ExpectImagesDiffer>`, 기능 없는 백엔드는 `<SkipUnless watch="…">`.
- 감시 값 · 로그 id · 리플렉션 컴포넌트 · 개발 명령 참조는 린트 `feature-refs` 가 본다(`Scripts/lint/tables/FeatureRefs.json`).
- 측정 장치를 두는 시나리오는 판정 없이 값만 기록하고 문턱은 통합이 정한다.
- 부하 시나리오(`load/` 폴더, `<Load frames scales scope>`)는 파일 하나가 주제 하나다. 형식 · ctest 항목은 시나리오 README "부하 시나리오".
  - 규모는 `scales="N,4N"`(N 은 그 기능이 실제 게임에서 흔히 갖는 수, 규모가 뜻이 없으면 `"1"`)로 선언하고 개체는 `{scale}` 로 만든다: 프리팹 + `gv_stressTestPrefab` · `gv_stressTestPrefabCount` → 그 기능의 개발 명령. 씬 파일에 개체를 박지 않고 파일 이름에 숫자를 넣지 않는다.
  - `<BeginLoadWindow/>` 앞에서 준비가 끝난 것을 조건으로 기다린다(`Assets.Pending` 0, 그 기능의 개수 감시 값이 `{scale}` 이상). `scope` 에는 재려는 CPU 스코프와 그리는 기능이면 GPU 패스 스코프를 적고, 코드에 없으면 묶음 처리 함수에 `SW_PROFILE_SCOPE` 를 하나 더한다(개체마다 열지 않는다). 기능이 돌았는지 보는 `<Expect>` 를 하나 이상 둔다.
  - 도중 생성 · 삭제를 넣고(`gv_stressTestSpawnChurn` · 기능의 추가 · 제거 명령) 창 앞 `<Store>` 와 끝 `<Expect sameAs>` 로 개체 수가 돌아왔는지 단언한다. `<Pass/>` · `<AllowLog>` 는 쓰지 않는다. 내용이 원래 늘어나는 시나리오만 `steadyMemory="false"` 와 이유 주석을 둔다.
  - 문턱은 `Scripts/verify/LoadBudgets.json` 머리 칸이다(식은 `Scripts/verify/load_budget.py`). 예산 줄은 통합이 `py -3 -m Scripts load-budget fill` 로 여러 번 돌린 중앙값을 채우고 손으로 고치지 않는다. 묶음 검증의 load 단계가 견주고, 시간만 넘은 항목은 두 번 더 돌려 중앙값으로 다시 본다. 할당 수 · 호출 수 · 메모리는 바로 진다. load 단계는 성능 최적화 때만 돈다(사용자 결정 2026-12-28): 기본 실행과 주기 검증에 없고 `preflight.sh --from load` · `--until load` 로 고를 때만 부하 항목 전부를 잰다.
  - 절대 상한은 사양 층(`_deviceProfiles`: 최소 · 권장 · 기준)마다 둔다: 최소 fps(최소 층은 30 이상), 끊김(절대 시간과 중앙값 비율을 모두 넘는 긴 프레임), 프로세스 메모리(최소 층은 8 GB 기기). 가장 작은 규모만 본다. 끊김은 구간 기록(`<BeginFrameStats/>` · `<EndFrameStats file>`)을 둔 시나리오면 구간 안의 프레임만 판정하고(지면 그 구간의 가장 긴 프레임에서 창 중앙값보다 오래 걸린 스코프를 줄 끝에 적는다 — 구간 기록의 `worstFrameScopes`) 구간 밖은 표로 찍으니, 창 안에서 씬 · 문서 · 세션을 여는 시나리오는 재려는 프레임을 구간으로 감싼다(구간이 없으면 창 전체를 본다). load 단계는 기준 층만 보고, 다른 층은 `py -3 -m Scripts load-budget profile --profile <이름>` 이 그 층의 품질 프리셋과 메모리 상한을 걸고 돌린다. 값을 코드나 시나리오에 적지 않는다(사용자 지시).
  - 증가율 · 할당 · 메모리 기울기에 지는 시나리오는 `fill` 이 채우지 않는다(느린 값이 기준이 된다). 먼저 고친다.

## 부하 테스트 판정(사용자 지시 2026-12-26)

- 최소 사양(RAM 8 GB · VRAM 4 GB · 게임 프로세스 4 GB)에서 30 fps 이상이다. 값은 데이터에 둔다.
- 평균 · p50 · p95 만으로 통과시키지 않는다. p99 · 최대, 33.3 ms · 50 ms 초과 수, 연속 느린 프레임 길이를 재고 끊긴 프레임의 번호와 상위 스코프를 남긴다. 기본 판정은 준비 구간을 뺀 창에서 p99 ≤ 33.3 ms, 50 ms 초과 0 회다.
- 측정 구간이 비정상적으로 길어지면 진다(구간별 벽시계 상한). 로딩 · 씬 전환 창은 따로 선언한다.
- 메모리 상한을 걸고 재며(Windows 는 Job Object, GPU 는 RHI 예산), 측정 창 끝의 누수를 함께 본다.
