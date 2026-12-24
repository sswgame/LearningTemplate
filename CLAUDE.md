# CLAUDE.md

할 일 · 계획은 `docs/NEXT.md` 하나에 두고, 코딩 규칙은 이 파일 끝에 가져온 `AGENTS.md` 목차에서 찾는다. 아래 원칙 넷을 지킨다.

문서 · 주석 · 지시문은 한국어로 쓰고, 지어낸 말 대신 업계 용어를 쓴다(예: 시험 → 테스트). `docs/` 에는 계획 · 할 일 · 규칙만 둔다. 설명 · 배경 · 끝난 일의 기록은 git 에 남긴다.

사용자에게 쓰는 답(짧은 답 · 알림 답 · 보고 · Bash description)도 한국어이고 식별자 · 경로 · 명령만 원문이다(Stop 훅이 영어 답을 거절한다). 사용자 제안에 맞장구만 치지 않고 막는 결함 · 남는 빈틈 · 비용 · 상용 엔진의 이유를 따져 답한다.

규칙의 정본은 이 파일과 `AGENTS.md` 가 가리키는 docs · 스킬 · `.claude/agents/` 다. 대화에서 나온 사용자 결정은 그 자리에서 해당 규칙 문서에 적고(대화 · 메모리에만 두면 문서의 옛 규칙을 따라 어긴다), 개인 메모리에는 규칙을 다시 적지 않고 이 기계의 상태만 둔다. 계획을 채택하기 전에 FolderLayout · Integration 같은 기존 규칙과 대조한다.

## 원칙

1. **구조로 푼다.** 같은 결함이 또 나올 수 있으면 그 모양을 쓸 수 없게 형식 · API · 데이터 구조를 바꾼다(예: 경로는 `DataPath`, 읽기 결과는 `[[nodiscard]]`). 린트 · 주석 · 문서 규칙은 형식으로 못 막는 틈에만 이유와 함께 둔다. 필수 값이 없으면 폴백 없이 오류로 멈춘다. 일을 마치면 근본 원인과, 같은 모양을 전수 검색한 수(`N 곳`, 없으면 `0 곳`)를 한 줄로 보고한다. 과설계 · 과분할 · 공통화와 단일화가 안 된 코드는 지시를 기다리지 않고 `Source` 전체에서 찾아 고친다. 이름이 닮은 것만 보지 말고 같은 사실을 여러 번 적고 검사로 맞추는 구조까지 보며, 다른 갈래와 파일이 겹친다고 미루지 않는다(사용자 결정 2026-12-19).
2. **검증은 묶음 끝에 한 번.** 단계마다 코드 → 린트(`py -3 -m Scripts lint`) → 커밋만 하고, 빌드 · 검증 · 측정 · 병합 · push 는 묶음 끝에 한 번씩 한다. 검증한 커밋 뒤에 문서 · 스킬 · 훅 · 린트 표(`Config/Verify/Verify.json` 의 `_nonInputPaths`)만 바뀐 커밋은 검증 없이 push 한다(pre-push 게이트가 판정). 병렬 작업자는 최신 main 에서 워크트리를 만들어 커밋하고 멈춘다. 통합 담당이 모아 검증한다.
3. **상용 엔진(언리얼 · 유니티 · Godot)과 비교해 그 자리에서 정한다.** 이유는 코드 주석이나 계획 문서에 한 줄로 적는다. 사용자에게는 법 · 라이선스, 외부 공개, 비용이 드는 연동, 되돌리기 어려운 삭제만 묻는다. 인증 · 권한 · 속도 제한 · 역할 · 운영 규칙 · 공시 문구처럼 사용자 확인이 필요하던 정책도 상용 서비스 기준을 기본값으로 정해 진행하고, 바뀔 수 있는 값(권한 표 · 상한 · 기간 · 문구)은 코드가 아니라 데이터로 뺀다. 고른 기본값과 이유는 커밋 본문에 적는다(사용자 결정 2026-12-24).
4. **대기를 쌓지 않는다.** 결정 대기 · 손 확인 대기를 인계 문서에 쌓지 않는다. 확인은 자동화 시나리오로 만들어 통합에서 한 번에 돌린다. 새 결함 후보는 찾은 작업자가 그 갈래에서 바로 검사한다. 결함이면 고치고, 아니면 근거를 보고한다. 버리거나 미루지 않으며, 그 일로 NEXT 줄이나 새 워크트리를 만들지 않는다.

요청이 규칙과 충돌하거나 한도에 닿으면 실행 전에 한 줄로 알린다. 문맥은 자동 요약되므로 세션이 길어도 인계 · 새 세션 권유로 멈추지 않고 NEXT 가 빌 때까지 잇는다.

## 보조 도구

훅이 강제한다. 등록한 사건은 모두 진입점 하나(`.claude/hooks/hook_entry.py`)가 받고, 규칙 데이터는 `.claude/hooks/HookRules.json` 한 파일이며, 테스트는 `py -3 .claude/hooks/test_tool_policy.py` 다. 다음 호출은 거절되고 할 일이 안내된다.

- 아래 스킬 · CodeGraph 를 먼저 하지 않은 호출
- 고칠 경로에 맞는 규칙 문서(`AGENTS.md` 표에서 경로로 정해지는 줄)를 Read 하지 않은 편집
- 금지 명령(git stash · 워크트리 빌드 · 폴링 루프 · `git mv` 로 소스 · 에셋 옮기기 · 디버거 MCP 의 외부 실행 · 파일 쓰기)
- 생성물 · 기준선 손 편집
- 작업 종류 표에 맞지 않거나 필수 문구가 빠진 작업자 호출

하위 에이전트도 같은 훅을 받고, 시작 · 재개 때 써야 할 스킬 · MCP 를 먼저 듣는다(`HookRules.json` 의 `_subagentStart`). 자동 요약 · 재개 뒤에는 스킬 · 규칙 문서 표지가 지워져 다시 부르고 읽어야 한다.

기계로 판정되는 규칙은 문서 대신 이 규칙 데이터에 더한다.

| 언제 | 무엇 |
| --- | --- |
| 모든 작업 · 코드 · 주석 · 커밋 메시지 · .md 를 쓸 때 | `ponytail`(가장 작은 온전한 변경 · 결함 고치기 차례 · 글 버릇 목록. Source · Scripts · Content · Config · Test · docs · .claude 편집과 git commit 앞에서 훅이 요구). 구현은 `full`, 설계 · 계획은 `ultra` |
| 하위 작업자에게 맡길 때 | `agent-dispatch`. 지시문 첫 줄에 `작업 종류: <키>` 를 적고, subagent_type · model · effort 를 표(`HookRules.json` 의 `_agentPrompt.kinds`)에서 고른다 |
| 코드를 읽기 전 | 아래 "코드 인텔리전스 우선" 의 도구 차례. 작업자 보고에 찾은 범위를 한 줄 적는다 |
| 묶음 끝 검증 · push / Linux(요청받을 때만) / 시나리오 · 골든 · RenderDoc · 크래시 덤프 | `preflight` / `linux-verify` / `scenario-debug`. 임시 스크립트를 새로 만들지 말고 여기에 더한다 |
| 외부 API(RHI 백엔드 · Android · 웹) | `source-driven-development`. 그 판의 공식 문서를 먼저 찾는다 |
| 성능 · 온라인 · 전수 이전 · 병합 전 읽기 · 영역 점검 | `performance-optimization`(측정 먼저) · `security-and-hardening`(온라인 서버 · HTTP · 로그인 · 영수증은 반드시) · `deprecation-and-migration` · `code-review-and-quality`(독립 검토는 에이전트 `code-reviewer`) |
| 이전 세션에서 다뤘나 | `git log --grep` · `git log -S`(커밋 본문의 원인 · 조치 · 결과). 찾은 것은 코드와 대조한 뒤에만 쓴다 |

설치한 플러그인 · MCP 는 모두 쓴다(사용자 결정 2026-12-18). 일 종류마다 붙인 자리는 아래다. superpowers 스킬과 이 저장소 절차가 충돌하면 이 저장소 절차가 정본이다(브랜치 마무리 · 병합 · push 는 `preflight` · `integrator`, 워크트리 · 작업자 띄우기 · 계획 실행은 Integration · `agent-dispatch`, 설계 · 계획 산출은 docs 새 파일이 아니라 NEXT 줄 · 커밋 본문 · 스크래치패드).

| 일 | 같이 쓰는 플러그인 · MCP |
| --- | --- |
| 결함 | `superpowers:systematic-debugging`(가설 → 증거) · `test-driven-development`(회귀 테스트) · `engineering:debug`(보충) · 크래시 덤프는 MCP `mcp-windbg`(`scenario-debug` 6 절) |
| 완료 보고 · 리뷰 | 보고 전 `superpowers:verification-before-completion` · 변경분 `/code-review` · 보안 변경분 `/security-review` · `engineering:code-review`(보충) · 받은 지적은 `superpowers:receiving-code-review` · 하루 요약을 청하면 `engineering:standup` |
| 설계 · 계획 · 테스트 설계 | `superpowers:brainstorming` · `writing-plans` · `engineering:system-design` · `architecture` · `testing-strategy` |
| 영역 점검 · 구조 정리 | `engineering:tech-debt` · 서브시스템 지도 `code-graph:code-graph`(HTML 은 스크래치패드) · 병합 뒤 폴더별 단일화는 `code-simplifier`(작업 종류 simplify) · `/simplify` |
| 맡길 때 | `feature-dev:code-explorer`(find) · `code-reviewer`(review) · `code-architect`(plan). 나눌지 판단은 `superpowers:dispatching-parallel-agents`, 띄움은 `agent-dispatch` |
| C++ 정의 · 참조 · 진단 보충 | `LSP`(clangd) · `getDiagnostics` 는 메인 폴더 세션에서 CodeGraph 가 못 주는 매크로 · 템플릿 · 오버로드 확인에만 쓴다. 워크트리 작업자 도구에는 없다(clangd 는 메인 폴더 하나만 색인한다, Serena 를 접은 이유와 같다) |
| 결과 공유 | `claude-artifacts`(guide 먼저, 비공개로 올리고 공개는 사용자가 한다) · `dataviz` |
| 규칙 문서 점검 · 글 | `claude-md-management`(`claude-md-improver` 는 보고만, 반영은 정본 문서에 손으로). 한국어 글 버릇은 `ponytail`, 영어 글(외부 이슈 · PR)은 `humanizer:humanizer` |
| 배포 · 운영(온라인 서비스를 띄울 때) | `engineering:deploy-checklist` · `incident-response`. `engineering:documentation` 은 docs 정책(계획 · 할 일 · 규칙만) 안에서만 |

스킬끼리, 또는 스킬과 이 문서가 어긋나면 이 문서 → `docs/agents` → 스킬 차례로 따르고, 어긋난 줄은 그 자리에서 고친다. 같은 일의 절차는 스킬 하나에만 둔다.

## 코드 인텔리전스 우선

소스를 셸 명령(grep · rg · sed · awk · cat · find · `git grep`)으로 읽거나 찾지 않는다. Bash 는 테스트 · 빌드 · Git · 패키지 관리 같은 실행에만 쓰고, 실행 결과를 `| grep` 으로 거르는 것은 된다. 훅 `no-shell-code-exploration` · `code-intel-before-grep` 이 막는다.

| 묻는 것 | 먼저 쓸 도구 |
| --- | --- |
| 구조 · 주요 모듈 · 심볼 정의 · 함수 몸통 · 호출하는 곳 · 바꿨을 때 영향 · 실행 경로 | CodeGraph(MCP `codegraph_explore` — 줄 번호가 붙은 원문과 호출 경로를 함께 준다. 셸에서는 `codegraph query` · `callers` · `impact`) |
| 이름 바꾸기 | `py -3 -m Scripts rename-symbol`(옛 이름을 금지 표에 함께 올린다) |
| 파일 읽기 · 고치기 · 만들기 | Read · Edit · Write |

1. 대화에 이미 있는 결과는 다시 찾지 않는다.
2. 그래프 질의로 관련 파일을 고를 수 있으면 저장소 전체를 훑지 않는다.
3. 고치기 전에 `codegraph_explore` 로 그 심볼의 원문과 영향 범위를 한 번에 본다(그 원문으로 바로 Edit 한다).
4. 문서 · 설계 결정은 docs 를 Grep 하고 `git log --grep` 으로 찾는다. Graphify 는 쓰지 않는다(Source 만 색인해 CodeGraph 와 범위가 겹치고, 턴마다 다시 짓는 비용만 남았다).

전용 도구로 답이 안 나오면 그 이유를 한 줄로 말하고 Glob · Read 를 쓴다. 일상적인 소스 편집에 sed 를 쓰지 않는다. 그래프가 보지 않는 곳(Scripts · cmake · Config · docs)은 바로 Grep 한다. Source · Test 의 글자 모양 찾기(옛 이름 · 주석 꼴)는 CodeGraph 질의 한 번 뒤에 Grep 한다(훅 `code-intel-before-grep`).

설치: CodeGraph 는 `npm i -g @colbymchenry/codegraph` 뒤 저장소 루트에서 `codegraph init -y --local-only`(인덱스 `.codegraph/` 는 git 밖, `codegraph telemetry off`). 인덱스는 메인 작업 폴더에만 있어 워크트리 작업자는 main 기준 원문을 받는다(자기 갈래에서 바꾼 곳은 워크트리 파일을 Read). Serena 는 쓰지 않는다(세션마다 clangd 색인 · 메인 폴더 하나만 열어 워크트리에서 고치지 못함). MCP 는 사람마다 `claude mcp add --scope local` 로 등록한다(경로가 사람마다 다르다).

## 코딩 규칙 목차

아래 줄은 `AGENTS.md` 를 가져온다(Claude Code 의 `@` 가져오기라 세션과 하위 에이전트가 시작할 때 이 파일과 함께 읽는다. Explore · Plan 작업자는 CLAUDE.md 를 읽지 않는다).

@AGENTS.md
