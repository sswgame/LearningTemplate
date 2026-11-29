---
name: preflight
description: "이 저장소의 묶음 끝 전체 검증과 push 절차: Windows Release · ASan · 서버(Release) · shipping-check, Linux, 로그 오류 · 경고 분류, 검증한 커밋만 push. 묶음을 끝낼 때, 검증 · 푸시 · 병합 전에, '다 됐다' 고 말하기 전에 쓴다."
---

# preflight

단계마다는 코드 → 린트 → 커밋만 한다. 아래는 묶음이 끝난 뒤 한 번만 돌린다. 반복 수정 중에는 영향 파일 · 증분 빌드 · 실패 테스트만 돌린다.

## 순서

1. 커밋이 다 됐는지 `git status` 와 HEAD 로 본다. 훅이 커밋을 막을 수 있으니 메시지만 믿지 않는다.
   - **새 이름 검토:** `py -3 -m Scripts api-diff --base <묶음 시작 커밋> [작업자 브랜치 …]` 가 낸 새 함수 이름을 언리얼 · 유니티 · Godot 의 같은 일 이름과 대조한다. 이름만으로 하는 일을 모르는 것(`allowsOneMore` · `finishGraceFind`)은 검증 전에 바꾸고, 옛 이름은 `Config/Rules/Lint/NamingWordsBannedNames.json` 의 `_bannedNames` 에 올린다. `naming-words` 는 낱말이 표에 있는지만 보므로 이 단계를 건너뛰지 않는다. 브랜치를 둘 이상 주면 두 갈래가 각자 더한 같은 이름 · Config 키를 `겹침` 으로 내고 실패한다 — 병합 전에 한 갈래로 모은다. <!-- keep-old-name -->
   - **생성물 · 골든을 다시 뜨는 큰 통합:** 메인 폴더에서 Release · Server 빌드 → 생성물 다시 만들기(.gen.inl 전체, `--gather-text` 번역 sourceHash, 셰이더 쿠킹 전체, 임포트 스탬프, magic-literals 기준선) → 전체 쿠킹 → 대표 장면 전후 사진 확인 → 골든 일괄 새로 뜨기(사용자가 승인한 묶음만 — 2026-11-29 승인. 옛 골든을 지우고 `-scenario-record-missing-golden`, 뜬 그림은 보고 커밋) → 2 단계 preflight → api-diff 이름 검토 · folder-layout 데이터 넓히기.
   - **합칠 때마다 먼저:** 작업자 갈래를 하나 합칠 때마다 메인 작업 폴더에서 Release 증분 빌드를 하고, 그 갈래가 더하거나 바꾼 테스트 · 시나리오만 dx12 로 혼자 돌려 고친 뒤 다음 갈래를 합친다.
2. **`bash Scripts/verify/preflight.sh --no-linux` 를 백그라운드로 한 번.** 단계 · 끝 줄 · 로그 자리의 정본은 `bash Scripts/verify/preflight.sh --help`(단계마다의 까닭은 `preflight_stages.py` 의 클래스)와 `--dry-run`(돌릴 명령 차례)이다. 여기에 다시 적지 않는다. 스크립트를 고치면 `--dry-run` 으로 순서를 본다. 판단할 것:
   - 작업 트리가 깨끗해야 시작하고, 끝에 HEAD 와 추적 파일이 그대로여야 통과다. 그동안 본 트리의 Source · Content 를 고치지 않는다.
   - 묶음마다는 `--no-linux` 로 Windows 까지만 돌린다. Linux(`linux-verify` 의 `all`, 이어서 `sanitize address`)는 여러 묶음을 push 한 뒤 모아서 한 번 — 할 일을 끝낼 때와 Linux 전용 코드를 고친 묶음일 때. Windows 가 지면 Linux 를 돌리지 않는다. Server 배포 구성은 묶음마다 돈다.
   - Debug 는 짓지 않는다(단언 · 검사는 `SW_DO_CHECKS` 로 Release 에 있다). Debug 프리셋은 사람이 디버거로 볼 때만.
   - 단계 기록: 단계가 통과한 sha 뒤 바뀐 파일이 모두 `Config/Dev/Verify.json` 의 `_nonInputPaths` 안이면 그 단계를 건너뛴다. 목록에는 확실한 것만 더한다. git 밖 입력(드라이버 · 도구)을 바꿨으면 `build/verify.stages.json` 을 지우고 돌린다.
   - `lint --all` 이 지면(낡은 예외 · 기준선 줄은 여기서 처음 걸린다) 표를 고쳐 커밋하고 다시 돌린다.
   - clang-tidy 는 ASan 빌드 직후 낮은 우선순위로 뒤에서 돌고 push 를 막지 않는다(언리얼 Horde 의 정적 분석처럼 제출과 따로 도는 작업). gpu-release 는 tidy 를 기다리지 않고, `WINDOWS_OK` 줄이 나오면 그 sha 를 바로 push 한다. tidy 는 그 뒤에 합류하고 끝날 때까지 잠금을 쥔다(ASan 컴파일 DB 를 읽는 동안 다음 실행이 다시 짓지 않게). 지면 끝 줄이 `TIDY_FAILED` 다. 진단이 있으면 통과여도 실패 표(`build/verify.failures.md`)에 `Diagnostics` 한 줄이 남으니 다음 묶음에서 고친다. 통과 기록이 따로(`tidy`)라 `--from` 으로 다시 돌려도 tidy 가 통과한 sha 가 아니면 다시 돈다(통과한 TU 는 `Saved/TidyCache`).
   - gpu-release 는 마지막 gpu-release 통과 커밋 뒤 바뀐 파일이 모두 `_gpuScopePaths`(Content 의 게임 팩 · 엔진 시나리오, 테스트 폴더, 검증 · 린트 스크립트) 안이면 영향 범위만 돈다. 단위 · 임포트 항목 전부와 바뀐 시나리오 · 골든 · 에셋이 닿는 시나리오 항목이 그 범위다. 엔진 · 코어 · RHI 코드, 공용 셰이더, 빌드 설정이 바뀌었거나 바뀐 에셋이 어느 항목에도 닿지 않으면 전체를 돈다. 같은 sha 에서 `changed` 가 통째로 통과시킨 항목(ctest 쌍 · 에디터 단위, 시나리오를 모두 돈 체인)은 뺀다. 체인의 일부 단계만 빼지는 못한다. `[gpu-release]` 줄 · 단계 시간 표 · `WINDOWS_OK` 줄에 `전체` 또는 `범위(n 항목)` 와 `뺀 항목 m` 이 찍힌다. 범위로 돈 단계 시간은 `gpu-release.scope` 로 따로 쌓인다.
   - `changed` 표의 줄마다 실패 종류 · 까닭 · 갈래가 있으니 그 갈래 몫으로 고친다(`전제` 는 시나리오의 가정, `백엔드 <이름>` 은 그 백엔드). `MissingBaseline` 은 없던 골든 · 스냅숏을 처음 쓴 것이다 — 그림 · 글을 보고 맞으면 커밋하고 `--from changed` 로 잇는다. `-scenario-update-golden` · `--update-snapshots` 로 다시 뜨지 않는다(진 기준 파일까지 덮어 회귀를 가린다).
   - 렌더 변경으로 그림이 바뀐 것이 맞을 때만 `py -3 -m Scripts regen-goldens <체인> [--backend X]` 로 다시 뜬다. 허용치를 넘은 골든의 `.ppm` 만 지우고 없는 것만 기록해 뜨며(`.golden.json` 은 둔다), 뜬 그림은 보고 커밋한다.
   - 격리 표(`Config/Rules/TestSelection/Quarantine.json`)의 만료가 지났으면 처음에 진다 — 고쳐서 빼거나 사유 · 새 만료를 적는다. 끝 줄 `FLAKY=` 로 지면 다시 돌려 넘기지 않는다: `py -3 -m Scripts verify-history report` 를 근거로 고치거나 격리 표에 적는다. 느려짐 경고는 판정을 바꾸지 않지만 원인을 본다.
   - 한 단계가 지면 처음부터 돌리지 않는다. 고친 것이 앞 단계에 영향을 주지 않으면 `--from changed|cpu|gpu-release|linux` 로 그 단계부터.
   - 단위 테스트(nogpu)가 모두 Not Run 이면 앞 준비 테스트 `Import.assets` 부터 본다.
3. **로그 분류:** `build/<프리셋>/Testing/Logs/*.log` 의 Error · Warning 을 id 별로 모아 테스트가 선언한 것인지 본다. 통과만 보지 않는다.
4. **push:** Windows 단계가 모두 통과하면 끝 줄 `WINDOWS_OK=<sha>` 의 sha 를 Linux 를 기다리지 않고 `git push origin <sha>:main`. pre-push 훅(preflight 가 시작에서 다시 깐다, 손으로는 `py -3 -m Scripts git-hooks`)이 `build/verify.ok` 와 다른 sha 를 막는다 — 막히면 검증하지 않은 커밋이다. Linux 가 지면 고친 커밋을 다음 검증에서 push 한다.

실패하면 `scenario-debug` 로 고치고 **진 테스트만** 다시 돌린다. 체인의 진 단계는 `py -3 -m Scripts scenario-bisect <체인> --rerun-failed --preset <프리셋>`(Linux `py -3 -m Scripts linux-verify rerun <체인>`)이 마지막 보고에서 골라 혼자 → 앞을 붙여 → 이분 탐색으로 돈다. 고친 것이 공통 코드여도 통과한 단계를 처음부터 다시 돌리지 않는다. 진 테스트가 통과하면 다음 단계부터 `--from` 으로 잇는다(ASan nogpu 에서 졌으면 그 테스트만 ASan 으로 돌리고 `--from gpu-release`). gpu-release 에서 졌고 고친 것이 시나리오 · 골든 · 테스트 폴더 · 세션 스크립트뿐이면 `bash Scripts/verify/preflight.sh --rerun-failed --no-linux` 를 백그라운드로 한 번 돌린다. 진 ctest(`build/verify.failed_tests.json`)만 다시 돌고, 통과하면 남은 단계를 이어 `WINDOWS_OK=HEAD` 를 찍는다. 진 커밋 뒤 바뀐 파일이 `Config/Dev/Verify.json` 의 `_rerunFailedPaths` · `_nonInputPaths` 밖이거나 앞 단계(build · changed · cpu)가 그 커밋에서 통과하지도, 진 실행이 `--from` 으로 면제하지도(진 기록의 `skipped`) 않았으면 까닭을 찍고 거절한다. 그때는 `--from gpu-release` 로 단계 전체를 돈다.

## 파이썬 도구

입구는 `bash Scripts/verify/preflight.sh` 하나, 도구는 `py -3 -m Scripts <명령>`(`--help`).

| 명령 | 쓰는 때 |
| --- | --- |
| `api-diff --base <묶음 시작> [브랜치 …]` | 1 단계 새 이름 검토 · 갈래 사이 겹침 |
| `verify-history report` · `flaky` | 흔들림 · p95 추세(격리 근거), 흔들림 판정(끝 줄 `FLAKY=`) |
| `scenario-bisect <체인> --rerun-failed --preset <프리셋>` | 진 체인 단계만 다시 |
| `linux-verify rerun <체인>` | Linux 진 단계만 다시 |
| `verify-history skip <단계> <sha>` | 단계 기록으로 건너뛸지 미리 본다 |
| `preflight shipping-check [--skip-build]` · `tidy --changed origin/main` | 배포 기동 · 바뀐 파일 clang-tidy 를 따로 볼 때 |

## 보고

- `App --test` 와 에디터 자체 테스트 수를 따로 적는다(`editor.selftests` 의 `EditorSelfTest|DONE|<개수>|<실패>`).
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
