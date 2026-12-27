---
name: preflight
description: "이 저장소의 묶음 끝 전체 검증과 push 절차: Windows Release · 서버(Release) · shipping-check, 로그 오류 · 경고 분류, 검증한 커밋만 push, 진 것만 다시 돌리기. 묶음을 끝낼 때, 검증 · 푸시 · ctest 전에, 다른 에이전트에게 검증을 다시 돌리라고 시키기 전에, '다 됐다' 고 말하기 전에 쓴다. Linux 는 linux-verify."
---

# preflight

단계마다는 코드 → 린트 → 커밋만 한다. 아래는 묶음이 끝난 뒤 한 번만 돌린다. 반복 수정 중에는 영향 파일 · 증분 빌드 · 실패 테스트만 돌린다.

## 순서

1. 커밋이 다 됐는지 `git status` 와 HEAD 로 본다. 훅이 커밋을 막을 수 있으니 메시지만 믿지 않는다.
   - **새 이름 검토:** 갈래마다 병합 전에 `integrator` "병합 담당" 2 의 판정을 끝냈는지 본다(기준은 거기 한 곳). 빠진 갈래는 `py -3 -m Scripts new-api-names --base <묶음 시작 커밋>` 으로 검증 전에 마저 한다.
   - **생성물 · 골든을 다시 뜨는 큰 통합:** 메인 폴더에서 Release · Server 빌드 → 생성물 다시 만들기(.gen.inl 전체, `--gather-text` 번역 sourceHash, 셰이더 쿠킹 전체, 임포트 스탬프, magic-literals 기준선) → 전체 쿠킹 → 대표 장면 전후 사진 확인 → 골든 일괄 새로 뜨기(사용자가 승인한 묶음만. 옛 골든을 지우고 `-scenario-record-missing-golden`, 뜬 그림은 보고 커밋) → 2 단계 preflight → new-api-names 이름 검토 · folder-layout 데이터 넓히기.
   - **미룬 지름길:** `git diff origin/main..HEAD` 에 새로 든 `shortcut:` 주석을 본다. 올릴 조건이 없으면 적고, 이미 조건이 맞으면 작업자에게 맡긴다.
   - 갈래를 합치는 차례와 합친 뒤의 증분 빌드는 [Integration](../../../docs/agents/Integration.md) · 에이전트 `integrator` 가 정한다(병합 담당은 컴파일 오류 · 경고까지 맞추고 테스트는 하지 않는다).
2. **`bash Scripts/verify/preflight.sh --no-linux > <로그> 2>&1` 을 도구의 백그라운드로 한 번.** 단계 · 끝 줄 · 로그 자리 · 단계 기록과 하위 일 건너뛰기 · 바뀐 것만 도는 범위 · 이어 돌기 · tidy · 주기 검증 · 단계 시한의 정본은 `bash Scripts/verify/preflight.sh --help`(단계마다의 까닭은 `preflight_stages.py` 의 클래스)와 `--dry-run`(돌릴 명령 차례)이다. 여기에 다시 적지 않는다. 스크립트를 고치면 `--dry-run` 으로 순서를 본다. 판단할 것:
   - 작업 트리가 깨끗해야 시작하고, 끝에 HEAD 와 추적 파일이 그대로여야 통과다. 그동안 메인 작업 폴더의 추적 파일을 고치지 않는다(NEXT · 규칙 문서는 Integration "병합 · 검증 · push" 의 문서 갈래에서 고쳐 미루지 않는다).
   - 늘 `--no-linux` 로 Windows 까지만 돌린다. Linux 는 사용자가 요청할 때만 스킬 `linux-verify` 로 돈다. Server 배포 구성은 묶음마다 돈다.
   - Debug 는 build 단계 끝에서 짓기만 하고 테스트는 돌리지 않는다(사용자 결정 2026-12-18). 컴파일 · 링크 오류와 경고가 나면 고친다.
   - git 밖 입력(드라이버 · 도구)을 바꿨으면 `build/Verify/stages.json` 을 지우고 돌린다. `_nonInputPaths` 에는 확실한 것만 더한다. 참조 표에 없이 이름으로 고르는 에셋 · 빌드 밖 입력을 바꿨으면 `--full`.
   - `lint --all` 이 지면(낡은 예외 · 기준선 줄은 여기서 처음 걸린다) 표를 고쳐 커밋하고 다시 돌린다.
   - tidy 는 기다리지 않는다. 시작 줄 `[tidy] 지난 결과:` 아래 `[tidy] 진단 N 건 가운데 … 남은 M 건` 줄과 그 밑의 `경로:줄 검사 - 글` 줄(20 줄까지, 전부는 `build/Verify/tidy.diagnostics.json`)이 이번 묶음에서 고칠 것이다. 그 sha 뒤 바뀐 파일의 진단은 낡은 것이라 가려져 있으니 로그의 `진단 N` 을 그대로 고칠 양으로 읽지 않는다. `TIDY_RESULT=STALE` · `PERIODIC_RESULT=STALE` 은 도는 동안 읽는 것(tidy 는 빌드 폴더의 생성 헤더, 주기 검증은 HEAD)이 바뀌어 버린 결과라 결함이 아니다(이번 실행이 다시 띄운다).
   - 주기 검증(`periodic`: 시나리오 전부 × 모든 백엔드 · 결정성 · 부하 전부)도 기다리지 않는다. 시작 줄 `[periodic] 지난 결과:` 가 `PERIODIC_RESULT=FAILED` 면 그 아래 `[periodic] [Changed] 졌다: …` 줄(20 줄까지, 나머지는 `build/Verify/periodic.log`)과 결과 줄 꼬리의 `부하(…)` 를 이번 묶음에서 고친다. `INTERRUPTED` 는 다음 묶음 검증 · `merge-branch` 에 물러난 것이라 결함이 아니다(통과한 항목은 남아 다음에 잇는다). `--from cpu` 뒤로 시작한 실행은 주기 검증을 띄우지 않는다.
   - `changed` 표의 줄마다 실패 종류 · 까닭 · 갈래가 있으니 그 갈래 몫으로 고친다(`전제` 는 시나리오의 가정, `백엔드 <이름>` 은 그 백엔드). 골든 · 스냅숏(`MissingBaseline` · 골든 불일치 · `golden-review` · `regen-goldens`)은 `scenario-debug` 5 절이 정본이다. 맞으면 커밋하고 `--from changed` 로 잇는다.
   - 격리 표(`Scripts/verify/Quarantine.json`)의 만료가 지났으면 처음에 진다 — 고쳐서 빼거나 사유 · 새 만료를 적는다. 끝 줄 `FLAKY=` 로 지면 다시 돌려 넘기지 않는다: `py -3 -m Scripts verify-history report` 를 근거로 고치거나 격리 표에 적는다. 느려짐 경고는 판정을 바꾸지 않지만 원인을 본다.
   - 한 단계가 지면 처음부터 돌리지 않는다. 고친 것이 앞 단계에 영향을 주지 않으면 `--from changed|cpu|gpu-release|load|linux` 로 그 단계부터.
   - **load 는 지금 push 를 막지 않는다**(Verify.json `_loadBlocksPush` 0, 사용자 지시 2026-12-27: 리팩토링 뒤 성능 측정에서 다시 잰다). 차례도 `WINDOWS_OK` 줄 뒤다(사용자 결정 2026-12-28, `--no-linux` 에서도 돈다). 지면 경고만 남고 진 묶음은 `build/Verify/load_groups.json` 에 쌓인다. 1 로 되돌리면 load 가 다시 `WINDOWS_OK` 앞에서 돌고 아래 줄대로 고친다.
   - `load` 단계가 "예산이 비었거나" · "잰 조건 … 이 예산의 조건 … 과 다르다" 로 지면 결함이 아니라 예산 표가 이 기계 · 시나리오와 맞지 않는 것이다. 메인 폴더에서 `py -3 -m Scripts load-budget fill` 로 채운 `Scripts/verify/LoadBudgets.json` 을 커밋하고 `--from load` 로 잇는다(`fill` 은 증가율 · 할당 · 메모리 기울기에 지는 시나리오를 채우지 않는다. 그 결함을 먼저 고친다). 시간 퇴행(프레임 중앙값 · p95 · 스코프 · 증가율)은 단계가 이미 두 번 더 돌려 본 중앙값이고 할당 수 · 호출 수 · 메모리는 다시 돌려도 같은 값이라, 코드에서 원인을 찾는다. 의도한 비용 증가면 그 시나리오의 줄을 지우고 fill 로 다시 채워 커밋 본문에 전 · 후 값을 적는다. 끝 줄의 `load 미룬 항목 N` 은 첫 측정 몫(`_preflightLoadFirstPassSeconds`)에 들지 않아 뒤로 미룬 부하 항목 수다. 진 시나리오는 `build/Verify/load_groups.json` 에 남아 통과할 때까지 맨 앞에서 돌고, 몫에 다 들지 않아 남으면 load 가 진다(`--from load` 로 잇는다).
   - 단위 테스트(nogpu)가 모두 Not Run 이면 앞 준비 테스트 `Import.assets` 부터 본다.
   - 단계가 시한(`Timeout`)으로 지면 멈춘 자식을 먼저 찾고, 일이 늘어 정상으로 넘긴 것이 `verify-history` 단계 시간으로 확인될 때만 `TimeLimits.json` 칸을 올린다.
3. **로그 분류:** `build/<프리셋>/Testing/Logs/*.log` 의 Error · Warning 을 id 별로 모아 테스트가 선언한 것인지 본다. 통과만 보지 않는다.
4. **push:** Windows 단계가 모두 통과하면 `WINDOWS_OK=<sha>` 줄의 sha 를 `git push origin <sha>:main`. pre-push 훅(preflight 가 시작에서 다시 깐다, 손으로는 `py -3 -m Scripts setup`)이 `build/Verify/ok` 와 다른 sha 를 막는다 — 막히면 검증하지 않은 커밋이다.
   - load 가 push 를 막지 않는 동안은 `WINDOWS_OK` 줄이 프로세스가 끝나기 전에 찍힌다. 그 줄을 보면 바로 push 한다(`timeout <초> tail -n +1 -F <로그> | grep -m1 -E 'WINDOWS_OK=|_FAILED'`). 프로세스는 부하 측정을 마저 돌고 끝나므로, 끝날 때까지 메인 폴더의 HEAD 를 옮기거나 빌드 · App 실행을 하지 않는다(재는 App 이 `Bin/` 과 작업 폴더의 `Content` 를 읽는다).

실패하면 `ponytail` 의 결함 차례(시나리오 · 크래시는 `scenario-debug`)로 고치고 **진 테스트만** 다시 돈다. 체인의 진 단계는 `py -3 -m Scripts scenario-bisect <체인> --rerun-failed --preset <프리셋>` 이 마지막 보고에서 골라 혼자 → 앞을 붙여 → 이분 탐색으로 돈다. 고친 것이 공통 코드여도 통과한 단계를 처음부터 다시 돌리지 않는다. 진 테스트가 통과하면 같은 `preflight.sh` 를 다시 돌려 남은 단계를 잇는다(앞 단계의 진 기록이 이어 돌기 기록이다). 다시 돈 gpu-release 는 진 체인도 통째로 돌지 않는다: 진 실행이 통과가 유효한 단계를 진 커밋과 함께 적어 두고, 진 단계 · 돌지 못한 단계와 그 뒤 바뀐 것이 닿는 단계만 돈다(범위 줄의 `<체인> n/전체 단계`). 그것이 통과하면 앞 실행의 통과와 합쳐 `WINDOWS_OK` 가 나온다. 단계 시한에 끊기거나 도중에 죽은 gpu-release 도 통과한 항목은 다시 돌지 않는다(`--full` 은 빼고). 앞 단계가 남긴 상태 때문에 지던 단계는 혼자서는 통과할 수 있으니 `--rerun-failed` 가 "체인에서만 진다" 고 한 단계는 앞 단계를 붙인 재현으로 먼저 확인한다.

## 파이썬 도구

입구는 `bash Scripts/verify/preflight.sh` 하나, 도구는 `py -3 -m Scripts <명령>`(`--help`).

| 명령 | 쓰는 때 |
| --- | --- |
| `new-api-names --base <묶음 시작> [브랜치 …]` | 1 단계 새 이름 검토 · 갈래 사이 겹침 |
| `verify-history report` · `flaky` | 흔들림 · p95 추세(격리 근거), 흔들림 판정(끝 줄 `FLAKY=`) |
| `scenario-bisect <체인> --rerun-failed --preset <프리셋>` | 진 체인 단계만 다시 |
| `verify-history skip <단계> <sha>` | 단계 기록으로 건너뛸지 미리 본다 |
| `preflight startup-check` · `shipping-check [--skip-build]` · `tidy --sha <sha>` · `periodic --sha <sha>` | 개발 Release App 기동(모듈 형식 등록까지, build 단계 · merge-branch 가 빌드하고 개발 셰이더를 구운 뒤 부른다) · 배포 기동 · 바뀐 파일 clang-tidy · 주기 검증을 따로 볼 때 |

## 보고

- 완료를 말하기 전에 `superpowers:verification-before-completion` 차례로 끝 줄 · 수를 다시 확인한다(끝 줄 · 명령의 정본은 이 스킬).
- `App --test` 와 에디터 자체 테스트 수를 따로 적는다(`editor.selftests` 의 `EDITOR_TEST_RESULT=<결과> run=<개수> failed=<실패> skipped=<건너뜀>`).
- OS · 구성마다 건수와 빌드 경고 수를 적는다. 돌리지 않은 것은 돌리지 않았다고 적는다.
- 실패는 출력과 함께 그대로 적는다. 끝난 것은 단정해서 적는다.
- 고친 결함의 근본 원인과 같은 결함이 다른 곳에 있을 가능성을 한 줄로 적는다.
- 사람이 눈으로 볼 결과(골든 · 사진 · 단계 시간 추세)는 `claude-artifacts`(guide 먼저, 추세 그림은 `dataviz`)로 비공개 페이지를 올려 링크를 적는다. 로그 · 비밀은 올리지 않는다.
- `docs/NEXT.md` 에서 끝난 줄을 지운다.

## 지킬 것

- 검증하는 앱의 창을 보일지는 Verify.json `_showWindows` 다(지금 0, 사용자 지시 2026-12-27 무인 진행. 부하 측정은 늘 숨긴다). 테스트를 하나씩 보려면 `--show` 를 준다. 판정 · 골든은 같다.
- 키트는 Release 에서만 지어진다. 온라인 키트 테스트는 `UnitTests.OnlineKits` 가 돌린다.
- 검증 빌드 중에 그 트리를 다시 빌드하거나, 테스트 단계 중에 다시 짓지 않는다.
- 주기 검증은 `Bin/` 의 App 을 쥔다. 묶음 검증 · `merge-branch` 는 시작에서 스스로 물러나게 하지만, 메인 폴더에서 손으로 짓거나 App 을 띄울 때는 `build/Verify/periodic.lock.stop` 을 만들고 `build/Verify/periodic.log` 끝에 `PERIODIC_RESULT=INTERRUPTED` 가 찍힌 뒤에 한다(돌고 있지 않았으면 줄이 생기지 않는다. 표지는 지우지 않는다 — 다음 묶음 검증이 주기 검증을 다시 띄울 때 지운다).
- 이름으로 프로세스를 죽이지 않는다(`App.exe` · `ninja` · `ctest`).
- 테스트 실행 명령 뒤에 `git commit` 을 잇지 않는다. 결과를 보고 커밋한다.
