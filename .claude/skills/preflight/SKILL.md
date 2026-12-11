---
name: preflight
description: "이 저장소의 묶음 끝 전체 검증과 push 절차: Windows Release · ASan · 서버(Release) · shipping-check, (요청받을 때만) Linux, 로그 오류 · 경고 분류, 검증한 커밋만 push. 묶음을 끝낼 때, 검증 · 푸시 전에, '다 됐다' 고 말하기 전에 쓴다."
---

# preflight

단계마다는 코드 → 린트 → 커밋만 한다. 아래는 묶음이 끝난 뒤 한 번만 돌린다. 반복 수정 중에는 영향 파일 · 증분 빌드 · 실패 테스트만 돌린다.

## 순서

1. 커밋이 다 됐는지 `git status` 와 HEAD 로 본다. 훅이 커밋을 막을 수 있으니 메시지만 믿지 않는다.
   - **새 이름 검토:** `py -3 -m Scripts api-diff --base <묶음 시작 커밋> [작업자 브랜치 …]` 가 낸 새 함수 이름을 언리얼 · 유니티 · Godot 의 같은 일 이름과 대조한다. 이름만으로 하는 일을 모르는 것(`allowsOneMore` · `finishGraceFind`)은 검증 전에 바꾸고, 옛 이름은 `Config/Rules/Lint/NamingWordsBannedNames.json` 의 `_bannedNames` 에 올린다. `naming-words` 는 낱말이 표에 있는지만 보므로 이 단계를 건너뛰지 않는다. 브랜치를 둘 이상 주면 두 갈래가 각자 더한 같은 이름 · Config 키를 `겹침` 으로 내고 실패한다 — 병합 전에 한 갈래로 모은다. <!-- keep-old-name -->
   - **생성물 · 골든을 다시 뜨는 큰 통합:** 메인 폴더에서 Release · Server 빌드 → 생성물 다시 만들기(.gen.inl 전체, `--gather-text` 번역 sourceHash, 셰이더 쿠킹 전체, 임포트 스탬프, magic-literals 기준선) → 전체 쿠킹 → 대표 장면 전후 사진 확인 → 골든 일괄 새로 뜨기(사용자가 승인한 묶음만. 옛 골든을 지우고 `-scenario-record-missing-golden`, 뜬 그림은 보고 커밋) → 2 단계 preflight → api-diff 이름 검토 · folder-layout 데이터 넓히기.
   - **미룬 지름길:** `git diff origin/main..HEAD` 에 새로 든 `shortcut:` 주석을 본다. 올릴 조건이 없으면 적고, 이미 조건이 맞으면 작업자에게 맡긴다.
   - 갈래를 합치는 차례와 합친 뒤의 증분 빌드는 [Integration](../../../docs/agents/Integration.md) · 에이전트 `integrator` 가 정한다(병합 담당은 빌드하지 않는다).
2. **`bash Scripts/verify/preflight.sh --no-linux` 를 백그라운드로 한 번.** 단계 · 끝 줄 · 로그 자리의 정본은 `bash Scripts/verify/preflight.sh --help`(단계마다의 까닭은 `preflight_stages.py` 의 클래스)와 `--dry-run`(돌릴 명령 차례)이다. 여기에 다시 적지 않는다. 스크립트를 고치면 `--dry-run` 으로 순서를 본다. 판단할 것:
   - 작업 트리가 깨끗해야 시작하고, 끝에 HEAD 와 추적 파일이 그대로여야 통과다. 그동안 메인 작업 폴더의 Source · Content 를 고치지 않는다.
   - 늘 `--no-linux` 로 Windows 까지만 돌린다. Linux 검증(`linux-verify`)은 사용자가 요청할 때만 돌린다(Linux 전용 코드를 고친 묶음이어도 스스로 돌리지 않는다). Server 배포 구성은 묶음마다 돈다.
   - Debug 는 짓지 않는다(단언 · 검사는 `SW_DO_CHECKS` 로 Release 에 있다). Debug 프리셋은 사람이 디버거로 볼 때만.
   - 단계 기록: 단계가 통과한 sha 뒤 바뀐 파일이 모두 `Config/Dev/Verify.json` 의 `_nonInputPaths` 안이면 그 단계를 건너뛴다. 목록에는 확실한 것만 더한다. git 밖 입력(드라이버 · 도구)을 바꿨으면 `build/verify.stages.json` 을 지우고 돌린다.
   - `lint --all` 이 지면(낡은 예외 · 기준선 줄은 여기서 처음 걸린다) 표를 고쳐 커밋하고 다시 돌린다. 다시 부르면 통과한 하위 일(build 의 프리셋 빌드 · import · 배포 빌드와 shipping-check, cpu 의 ASan nogpu · server unit · extension tests · shader warm)은 스스로 건너뛴다(`build/verify.stages.json` 의 `build.<이름>` · `cpu.<이름>`). lint 는 늘 다시 돈다.
   - clang-tidy 는 기다리지 않는다. ASan 빌드 직후 `preflight tidy --sha <sha>` 를 따로 된 프로세스로 띄우고 손을 뗀다(언리얼 Horde 의 정적 분석처럼 제출과 따로 도는 작업). 끝 줄 · `WINDOWS_OK` · `build/verify.ok`(pre-push 판정)에 들지 않고, 묶음 검증이 끝나도 계속 돈다. 결과는 tidy 로그(`build/Ninja-Release-ASan/Testing/Logs/verify.tidy.log`) 끝의 `TIDY_RESULT=` 줄과 통과 기록 `tidy` 에만 남고, 다음 묶음 검증이 시작에서 `[tidy] 지난 결과:` 로 찍는다. 진단이 있으면 그 줄의 명령으로 보고 다음 묶음에서 고친다. 앞 tidy 가 아직 돌면 새 tidy 는 잠금(`build/verify.tidy.lock`)을 못 잡고 물러나고, 그 커밋은 다음 tidy 가 범위로 덮는다(통과한 TU 는 `Saved/TidyCache`).
   - 검증은 바뀐 것만 돈다. 범위 기준은 단계마다 마지막 통과 커밋(`build/verify.stages.json`, 없으면 origin/main)이다. `changed` 가 그 뒤 바뀐 테스트 · 시나리오 · 골든과 바뀐 에셋이 닿는 시나리오 표본을 모든 백엔드로 먼저 돌고, gpu-release 는 단위 · 임포트 항목과, 바뀐 것이 닿는 시나리오의 체인 단계 가운데 `changed` 가 같은 sha 에서 통과시키지 않은 것만 돈다(닿음 상한을 넘은 나머지). 체인의 닿지 않은 단계는 App 이 뺀다(`SW_SCENARIO_SKIP_FILE`, 첫 단계는 남는다). 엔진 · 코어 · RHI 코드만 바뀌었으면 시나리오는 돌지 않는다. 결함은 증분 빌드와 단위가 드러낸다. 전체 체인이 필요하면(참조 표에 없이 이름으로 고르는 에셋, 빌드 밖 입력) `--full` 을 붙인다. `[gpu-release]` 줄 · 단계 시간 표 · `WINDOWS_OK` 줄에 `범위(n 항목)` 또는 `전체` 와 `뺀 항목 m` · `뺀 단계 k` 가 찍힌다. 범위로 돈 단계 시간은 `gpu-release.scope` 로 따로 쌓인다. cpu(ASan 단위)는 몫이 파일이 아니라 수로 나뉘어 바뀐 것만 고를 수 없어 늘 전부 돈다.
   - `changed` 표의 줄마다 실패 종류 · 까닭 · 갈래가 있으니 그 갈래 몫으로 고친다(`전제` 는 시나리오의 가정, `백엔드 <이름>` 은 그 백엔드). `MissingBaseline` 은 없던 골든 · 스냅숏을 처음 쓴 것이다 — 그림 · 글을 보고 맞으면 커밋하고 `--from changed` 로 잇는다. `-scenario-update-golden` · `--update-snapshots` 로 다시 뜨지 않는다(진 기준 파일까지 덮어 회귀를 가린다).
   - 판정 전에 `py -3 -m Scripts golden-review` 로 옛 골든 · 찍은 그림(영역대로 자름) · 차이를 나란히 본다. 다시 뜬 뒤에는 옮겨 둔 옛 골든과 `--old <폴더>` 로 견준다. 비교 그림용 임시 스크립트는 만들지 않는다.
   - 렌더 변경으로 그림이 바뀐 것이 맞을 때만 `py -3 -m Scripts regen-goldens <체인> [--backend X]` 로 다시 뜬다. 허용치를 넘은 골든의 `.ppm` 만 지우고 없는 것만 기록해 뜨며(`.golden.json` 은 둔다), 뜬 그림은 보고 커밋한다.
   - 격리 표(`Config/Rules/TestSelection/Quarantine.json`)의 만료가 지났으면 처음에 진다 — 고쳐서 빼거나 사유 · 새 만료를 적는다. 끝 줄 `FLAKY=` 로 지면 다시 돌려 넘기지 않는다: `py -3 -m Scripts verify-history report` 를 근거로 고치거나 격리 표에 적는다. 느려짐 경고는 판정을 바꾸지 않지만 원인을 본다.
   - 한 단계가 지면 처음부터 돌리지 않는다. 고친 것이 앞 단계에 영향을 주지 않으면 `--from changed|cpu|gpu-release|linux` 로 그 단계부터.
   - `changed` 는 앞 실행의 기록(`build/<프리셋>/verify.changed_record.json`)을 보고 앞 실행 뒤 바뀐 파일과 앞 실행이 지거나 끊긴 몫만 다시 돈다(기준 · 계보가 다르면 전부). 고쳐서 다시 돌릴 때 통과한 항목을 또 돌지 않는다. 전부 보려면 `--full`.
   - `gpu-release` 도 앞 실행이 진 ctest 항목이 있으면(`build/verify.failed_tests.json`) 그 진 커밋 뒤 바뀐 것이 닿는 시나리오 항목과 진 항목만 돈다. 소스가 바뀌어도 통과한 항목은 다시 돌지 않는다. 전부 보려면 `--full`.
   - 단위 테스트(nogpu)가 모두 Not Run 이면 앞 준비 테스트 `Import.assets` 부터 본다.
3. **로그 분류:** `build/<프리셋>/Testing/Logs/*.log` 의 Error · Warning 을 id 별로 모아 테스트가 선언한 것인지 본다. 통과만 보지 않는다.
4. **push:** Windows 단계가 모두 통과하면 끝 줄 `WINDOWS_OK=<sha>` 의 sha 를 Linux 를 기다리지 않고 `git push origin <sha>:main`. pre-push 훅(preflight 가 시작에서 다시 깐다, 손으로는 `py -3 -m Scripts setup`)이 `build/verify.ok` 와 다른 sha 를 막는다 — 막히면 검증하지 않은 커밋이다. Linux 가 지면 고친 커밋을 다음 검증에서 push 한다.

실패하면 `scenario-debug` 로 고치고 **진 테스트만** 다시 돌린다. 체인의 진 단계는 `py -3 -m Scripts scenario-bisect <체인> --rerun-failed --preset <프리셋>`(Linux `py -3 -m Scripts linux-verify rerun <체인>`)이 마지막 보고에서 골라 혼자 → 앞을 붙여 → 이분 탐색으로 돈다. 고친 것이 공통 코드여도 통과한 단계를 처음부터 다시 돌리지 않는다. 진 테스트가 통과하면 다음 단계부터 `--from` 으로 잇는다. ASan nogpu · server unit · gpu-release · linux 에서 졌고 고친 것이 시나리오 · 골든 · 테스트 폴더 · 세션 스크립트뿐이면 `bash Scripts/verify/preflight.sh --rerun-failed --no-linux`(linux 에서 졌으면 `--no-linux` 없이)를 백그라운드로 한 번 돌린다. 진 테스트를 적은 칸(`build/verify.failed_tests.json` 의 `cpu.nogpu` · `cpu.server` · `gpu-release` · `linux`) 가운데 단계 차례에서 가장 앞 단계를 골라 그 단계의 칸을 모두 진 것만 다시 돌고(ASan · Release ctest 는 그 이름만 `-R`, 서버 단위는 진 케이스만 `--test-filter`, cpu 의 다른 하위 일은 진 커밋에서 통과했으면 건너뛴다, linux 는 `linux-verify all --only=` 로 빌드 뒤 진 일 · 체인만), 통과하면 남은 단계를 평소대로 잇는다. 진 커밋 뒤 바뀐 파일이 `Config/Dev/Verify.json` 의 `_rerunFailedPaths` · `_nonInputPaths` 밖이거나 앞 단계가 그 커밋에서 통과하지도, 진 실행이 `--from` 으로 면제하지도(진 기록의 `skipped`) 않았으면 까닭을 찍고 거절한다. 그때는 `--from <그 단계>` 로 단계 전체를 돈다.

## 파이썬 도구

입구는 `bash Scripts/verify/preflight.sh` 하나, 도구는 `py -3 -m Scripts <명령>`(`--help`).

| 명령 | 쓰는 때 |
| --- | --- |
| `api-diff --base <묶음 시작> [브랜치 …]` | 1 단계 새 이름 검토 · 갈래 사이 겹침 |
| `verify-history report` · `flaky` | 흔들림 · p95 추세(격리 근거), 흔들림 판정(끝 줄 `FLAKY=`) |
| `scenario-bisect <체인> --rerun-failed --preset <프리셋>` | 진 체인 단계만 다시 |
| `linux-verify rerun <체인>` | Linux 진 단계만 다시 |
| `verify-history skip <단계> <sha>` | 단계 기록으로 건너뛸지 미리 본다 |
| `preflight shipping-check [--skip-build]` · `tidy --sha <sha>` | 배포 기동 · 바뀐 파일 clang-tidy 를 따로 볼 때(진단을 보는 명령은 `[tidy] 지난 결과:` 줄에 찍힌다) |

## 보고

- `App --test` 와 에디터 자체 테스트 수를 따로 적는다(`editor.selftests` 의 `EDITOR_TEST_RESULT=<결과> run=<개수> failed=<실패> skipped=<건너뜀>`).
- OS · 구성마다 건수와 빌드 경고 수를 적는다. 돌리지 않은 것은 돌리지 않았다고 적는다.
- 실패는 출력과 함께 그대로 적는다. 끝난 것은 단정해서 적는다.
- 고친 결함의 근본 원인과 같은 결함이 다른 곳에 있을 가능성을 한 줄로 적는다.
- `docs/NEXT.md` 에서 끝난 줄을 지운다.

## 지킬 것

- 사용자가 볼 때는 `--show` 로 돌린다(테스트 창이 뜨고 하나씩 돈다). 판정 · 골든은 같다.
- 키트는 Release 에서만 지어진다. 온라인 키트 테스트는 `UnitTests.OnlineKits` 가 돌린다.
- 검증 빌드 중에 그 트리를 다시 빌드하거나, 테스트 단계 중에 다시 짓지 않는다.
- 이름으로 프로세스를 죽이지 않는다(`App.exe` · `ninja` · `ctest`).
- 테스트 실행 명령 뒤에 `git commit` 을 잇지 않는다. 결과를 보고 커밋한다.
