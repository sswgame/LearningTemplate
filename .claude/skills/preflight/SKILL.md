---
name: preflight
description: "이 저장소의 묶음 끝 전체 검증과 push 절차: Windows Release · 서버(Release) · shipping-check, 로그 오류 · 경고 분류, 검증한 커밋만 push, 진 것만 다시 돌리기. 묶음을 끝낼 때, 검증 · 푸시 · ctest 전에, 다른 에이전트에게 검증을 다시 돌리라고 시키기 전에, '다 됐다' 고 말하기 전에 쓴다. Linux 는 linux-verify."
---

# preflight

묶음이 끝난 뒤 한 번만 돌린다(묶음의 차례는 CLAUDE.md 원칙 2, 합치기는 에이전트 `integrator`). 반복 수정 중에는 영향 파일 · 증분 빌드 · 실패 테스트만 돌린다.

## 순서

1. `git status` 와 HEAD 로 커밋이 다 됐는지 보고(훅이 커밋을 막을 수 있다), `build/Verify/lock` 이 없는지 본다.
   - **새 이름 검토:** `integrator` "병합 담당" 2 의 판정이 빠진 갈래는 `py -3 -m Scripts new-api-names --base <묶음 시작 커밋>` 으로 마저 한다.
   - **생성물 · 골든을 다시 뜨는 큰 통합:** 메인 폴더에서 Release · Server 빌드 → 생성물 다시 만들기(.gen.inl 전체, `--gather-text` 번역 sourceHash, 셰이더 쿠킹 전체, 임포트 스탬프) → 전체 쿠킹 → 대표 장면 전후 사진 확인 → 골든 일괄 새로 뜨기(사용자가 승인한 묶음만. 옛 골든을 지우고 `-scenario-record-missing-golden`, 뜬 그림은 보고 커밋) → 2 → folder-layout 데이터 넓히기.
   - **미룬 지름길:** `git diff origin/main..HEAD` 에 새로 든 `shortcut:` 주석을 본다. 올릴 조건이 없으면 적고, 이미 맞으면 작업자에게 맡긴다.
2. **`bash Scripts/verify/preflight.sh --no-linux > <로그> 2>&1` 을 도구의 백그라운드로 한 번.** 단계 · 끝 줄 · 로그 자리 · 이어 돌기 · tidy · 주기 검증 · 시한의 정본은 `bash Scripts/verify/preflight.sh --help` 와 `--dry-run`(까닭은 `preflight_stages.py` 의 클래스)이다. 자식 명령의 줄까지 보려면 `build/Logs/preflight.log` · `build/Verify/<단계>.log` 를 읽는다. 판단할 것:
   - 작업 트리가 깨끗해야 시작하고, 끝에 HEAD 와 추적 파일이 그대로여야 통과다. 그동안 메인 폴더를 고치지 않는다(문서는 Integration 의 문서 갈래로).
   - Linux 는 사용자가 요청할 때만 스킬 `linux-verify` 로 돈다. Server 배포 구성은 묶음마다 돈다. Debug 는 짓기만 하고 테스트는 돌리지 않는다(사용자 결정 2026-12-18). 오류 · 경고는 고친다.
   - 빌드 시간을 뺀 묶음 검증은 20 분 안에 끝난다(사용자 결정 2026-12-29). 넘으면 결함이며 느린 단계부터 고친다.
   - git 밖 입력(드라이버 · 도구)을 바꿨으면 `build/Verify/stages.json` 을 지우고 돌린다. 참조 표에 없이 이름으로 고르는 에셋 · 빌드 밖 입력을 바꿨으면 `--full`. `_nonInputPaths` 에는 확실한 것만 더한다.
   - `lint --all` · `check-content` 가 지면(낡은 예외 · 기준선 줄은 여기서 처음 걸린다) 표를 고쳐 커밋하고 다시 돌린다.
   - tidy 는 사용자가 시킬 때만 `py -3 -m Scripts preflight tidy --sha <sha>` 를 백그라운드로 돌린다(사용자 결정 2026-12-31). 시작 줄 `[tidy] 지난 결과:` 아래 `남은 M 건` 과 그 밑의 줄(전부는 `build/Verify/tidy.diagnostics.json`)이 이번 묶음에서 고칠 것이다. 로그의 `진단 N` 에는 그 뒤 바뀐 파일의 낡은 것이 들어 있다.
   - 주기 검증(`periodic`: 시나리오 전부 × 모든 백엔드 · 결정성)은 기다리지 않고 push 도 막지 않는다. 시작 줄 `[periodic] 지난 결과:` 가 `PERIODIC_RESULT=FAILED` 면 그 아래 `졌다: …` 줄(나머지는 `build/Verify/periodic.log`)을 이번 묶음에서 고친다. `--from cpu` 뒤로 시작한 실행은 띄우지 않는다.
   - `STALE`(도는 동안 읽는 것이 바뀌어 버린 결과) · `INTERRUPTED`(다음 검증에 물러남, 통과한 항목은 남는다)는 결함이 아니다.
   - `changed` 표의 줄마다 실패 종류 · 까닭 · 갈래가 있다(`전제` 는 시나리오의 가정, `백엔드 <이름>` 은 그 백엔드). `changed.log` 에 "이어 도는 gpu-release 가 돈다" 가 있으면 그 실패는 gpu-release 줄로 나온다. 골든 · 스냅숏(`MissingBaseline` · 골든 불일치 · `golden-review` · `regen-goldens`)은 `scenario-debug` 5 절이 정본이다. 맞으면 커밋하고 `--from changed` 로 잇는다.
   - 격리 표(`Scripts/verify/Quarantine.json`)의 만료가 지났으면 고쳐서 빼거나 사유 · 새 만료를 적는다. 끝 줄 `FLAKY=` 로 지면 다시 돌려 넘기지 않고 `py -3 -m Scripts verify-history report` 를 근거로 고치거나 격리 표에 적는다. 느려짐 경고도 원인을 본다.
   - **load(부하 측정)는 성능 최적화 때만 돈다**(사용자 결정 2026-12-28): `bash Scripts/verify/preflight.sh --from load --until load`(스킬 `performance-optimization`). 골라 돈 load 가 지면 `WINDOWS_OK` 를 쓰지 않는다. "예산이 비었거나" · "잰 조건 … 과 다르다" 는 결함이 아니라 예산 표가 맞지 않는 것이다: `py -3 -m Scripts load-budget fill` 로 채운 `Scripts/verify/LoadBudgets.json` 을 커밋하고 `--from load` 로 잇는다(`fill` 이 채우지 않는 시나리오는 증가율 · 할당 · 메모리 결함이 있는 것이다). 시간 퇴행은 이미 두 번 더 돌린 중앙값이니 코드에서 원인을 찾는다. 의도한 비용 증가면 그 줄을 지우고 `fill` 로 다시 채워 커밋 본문에 전 · 후 값을 적는다.
   - 단위 테스트(nogpu)가 모두 Not Run 이면 앞 준비 테스트 `Import.assets` 부터 본다.
   - 시한(`Timeout`)으로 지면 멈춘 자식을 먼저 찾고, 일이 늘어 정상으로 넘긴 것이 `verify-history` 단계 시간으로 확인될 때만 `TimeLimits.json` 칸을 올린다.
3. **로그 분류:** `build/<프리셋>/Testing/Logs/*.log` 의 Error · Warning 을 id 별로 모아 테스트가 선언한 것인지 본다. 통과만 보지 않는다.
4. **push:** Windows 단계가 모두 통과하면 `WINDOWS_OK=<sha>` 줄의 sha 를 `git push origin <sha>:main`. pre-push 훅이 `build/Verify/ok` 와 다른 sha 를 막는다 — 막히면 검증하지 않은 커밋이다.

## 졌을 때

- 하나가 져도 나머지는 끝까지 돈다. 끝 줄과 `build/Verify/failures.md` 의 실패를 한꺼번에, 메인 폴더에서 바로 고쳐 커밋하고 같은 `preflight.sh` 를 다시 돌린다. 작업자 · 워크트리 · 새 통합 갈래로 넘기지 않고(push 가 밀린다), 고치는 동안 main 에는 진 것을 고치는 커밋만 넣는다.
- 고치는 차례는 `ponytail` 의 결함 차례(시나리오 · 크래시는 `scenario-debug`)이고 **진 테스트만** 다시 돈다. 체인의 진 단계는 `py -3 -m Scripts scenario-bisect <체인> --rerun-failed --preset <프리셋>` 이 혼자 → 앞을 붙여 → 이분 탐색으로 돈다. "체인에서만 진다" 고 한 단계는 앞 단계를 붙인 재현으로 확인한다.
- 다시 돌린 preflight 는 진 것 · 돌지 못한 것 · 그 뒤 바뀐 것이 닿는 것만 돌고, 앞 실행의 통과와 합쳐 `WINDOWS_OK` 를 낸다. 고친 것이 앞 단계에 영향을 주지 않으면 `--from changed|cpu|gpu-release|linux` 로 그 단계부터.
- 이번 묶음에 새로 넣은 테스트 · 시나리오(origin 에 없던 검사)가 지면 push 를 막지 않는다. 그 단계를 제 ctest 항목으로 떼어 격리 표에 까닭 · 만료를 적고 push 하되, 같은 턴에 그 갈래의 작업자를 이어 띄워 고친다. origin 에 있던 검사가 진 것(퇴행)은 고쳐야 push 한다.

## 파이썬 도구

입구는 `bash Scripts/verify/preflight.sh` 하나, 도구는 `py -3 -m Scripts <명령>`(`--help`).

| 명령 | 쓰는 때 |
| --- | --- |
| `new-api-names --base <묶음 시작> [브랜치 …]` | 1 단계 새 이름 검토 · 갈래 사이 겹침 |
| `verify-history report` · `flaky` | 흔들림 · p95 추세(격리 근거), 흔들림 판정(끝 줄 `FLAKY=`) |
| `scenario-bisect <체인> --rerun-failed --preset <프리셋>` | 진 체인 단계만 다시 |
| `verify-history skip <단계> <sha>` | 단계 기록으로 건너뛸지 미리 본다 |
| `build-time [--measured <커밋>] [--against <커밋>]` | 묶음 검증이 빌드마다 남긴 시간 요약을 커밋끼리 견준다(인자가 없으면 지금 로그와 앞 커밋) |
| `preflight startup-check` · `shipping-check [--skip-build]` · `tidy --sha <sha>` · `periodic --sha <sha>` | 개발 Release App 기동(모듈 형식 등록까지, build 단계 · merge-branch 가 빌드하고 개발 셰이더를 구운 뒤 부른다) · 배포 기동 · 바뀐 파일 clang-tidy · 주기 검증을 따로 볼 때 |

## 보고

- 완료를 말하기 전에 끝 줄 · 수를 다시 확인한다.
- `App --test` 와 에디터 자체 테스트 수를 따로 적는다(`editor.selftests` 의 `EDITOR_TEST_RESULT=<결과> run=<개수> failed=<실패> skipped=<건너뜀>`).
- OS · 구성마다 건수와 빌드 경고 수를 적는다. 돌리지 않은 것은 돌리지 않았다고 적는다.
- 실패는 출력과 함께 그대로 적는다. 고친 결함의 근본 원인과 같은 결함을 전수 검색한 수를 한 줄로 적는다.
- 사람이 눈으로 볼 결과(골든 · 사진 · 단계 시간 추세)는 `claude-artifacts`(guide 먼저, 추세 그림은 `dataviz`)로 비공개 페이지를 올려 링크를 적는다. 로그 · 비밀은 올리지 않는다.

## 지킬 것

- 검증하는 앱의 창을 보일지는 Verify.json `_showWindows` 다(지금 0, 사용자 지시 2026-12-27 무인 진행. 부하 측정은 늘 숨긴다). 테스트를 하나씩 보려면 `--show` 를 준다. 판정 · 골든은 같다.
- 키트는 Release 에서만 지어진다. 온라인 키트 테스트는 `UnitTests.OnlineKits` 가 돌린다.
- 검증 빌드 중에 그 트리를 다시 빌드하거나, 테스트 단계 중에 다시 짓지 않는다.
- 주기 검증은 `Bin/` 의 App 을 쥔다. 묶음 검증 · `merge-branch` 는 시작에서 스스로 물러나게 하지만, 메인 폴더에서 손으로 짓거나 App 을 띄울 때는 `build/Verify/periodic.lock.stop` 을 만들고 `build/Verify/periodic.log` 끝에 `PERIODIC_RESULT=INTERRUPTED` 가 찍힌 뒤에 한다(돌고 있지 않았으면 줄이 생기지 않는다. 표지는 지우지 않는다 — 다음 묶음 검증이 주기 검증을 다시 띄울 때 지운다).
- 이름으로 프로세스를 죽이지 않는다(`App.exe` · `ninja` · `ctest`).
- 테스트 실행 명령 뒤에 `git commit` 을 잇지 않는다. 결과를 보고 커밋한다.
