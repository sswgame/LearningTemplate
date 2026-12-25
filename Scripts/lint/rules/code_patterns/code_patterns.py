"""
Scripts/lint/rules/code_patterns/code_patterns.py

「모양 패턴 + 까닭 있는 예외 표」 판정 — 갈래(`lint/rules/code_patterns/`)마다 C++ 글에서 막을 모양을 찾고, 예외는 표 하나(`Scripts/lint/rules/code_patterns/CodePatterns.json`)의
갈래 칸에 줄마다 까닭과 함께 둔다. 까닭 빈 줄 · 낡은 예외는 표 형식(`rule_tables`)이 낸다. 갈래:
- `handWritten`: 공통 기반을 두고 손으로 적은 모양(열거 이름 표 · id 를 버리는 입구 · 손으로 짝지은 writeState · readState( Archive& ) · 프레임 함수 안의 리터럴 hashed_string …)
- `imguiCalls`: 에디터 코드가 ImGui 입력 · 위젯 · Push/Begin 함수를 감싼 파일 밖에서 직접 부르는 모양
- `resultTypes`: std::optional · string& outError 모양(어디서나 0 — 예외는 까닭과 함께)
- `mutableStatics`: 주인 객체 밖의 가변 정적 저장소(감춘 싱글턴)와 문맥 없이 닿는 단일체 창구(`static T& get()` · `template <T> T& f()`)
- `threadOwners`: 표준 · OS 함수로 스레드를 바로 만드는 파일(엔진 스레드는 ThreadCreationKey 가 막는다)
- `platformChains`: 빠진 플랫폼을 컴파일 오류로 내지 않는 #if 사슬
- `loaderHandReads`: 로더가 데이터 문서(XML · JSON)의 값을 손으로 읽는 모양(예외 없음 — 가공 코드는 폴더로 갈린다)
- `domainNames`: id 도메인 이름(`ContentFolders.json` 의 `_kindFolders` · `_domainRoles`)을 글자로 적은 C++ · 파이썬 리터럴

  py -3 -m Scripts lint code-patterns [--self-check]
"""

from __future__ import annotations

from common.host_platform import PLATFORM_FOLDER_RULE
from common.project_constants import CONTENT_FOLDERS_FILE
from lint.rules.code_patterns.domain_names import DomainNamesPart
from lint.rules.code_patterns.hand_written_patterns import HandWrittenPart
from lint.rules.code_patterns.imgui_calls import ImGuiCallsPart
from lint.rules.code_patterns.loader_hand_reads import LoaderHandReadsPart
from lint.rules.code_patterns.mutable_statics import MutableStaticsPart
from lint.rules.code_patterns.platform_chains import PlatformChainsPart
from lint.rules.code_patterns.result_types import ResultTypesPart
from lint.rules.code_patterns.thread_owners import ThreadOwnersPart
from lint.lint_rule import LintRule


class CodePatternsRule(LintRule):
    id = "code-patterns"
    group = "모양"
    blocks = ("손으로 적은 모양(열거 이름 표 · id 를 버리는 입구 · 손 짝 writeState · readState · 프레임 함수 안의 리터럴 이름 …) · std::optional · string& outError · "
              "주인 밖 가변 정적 · 단일체 창구(static T& get()) · 표준 · OS 스레드 직접 만들기 · 빠진 플랫폼을 오류로 내지 않는 #if 사슬 · 도메인 이름 리터럴 · "
              "로더의 문서 값 손 읽기")
    why_not_type = ("칸 이름 · switch 글자 · 부른 함수 · 언어가 주는 모양 · 합법인 정적 · 우리가 정의하지 않은 표준 · OS 이름 · 전처리 갈래 · "
                    "어느 리터럴이 도메인 이름인지 · 문서를 읽는 파일이 로더인지 가공 코드인지는 형식이 말하지 못한다")
    tables = ("",)
    # 플랫폼 폴더 목록은 빌드 규칙에서 읽는다. domainNames 갈래도 ContentFolders.json 을 읽지만 입력으로 선언하지 않는다(lint-shape: 표 하나는 규칙 하나의 입력,
    # 주인은 assets). 그래서 표만 바꾼 커밋의 바뀐 범위 실행은 이 갈래를 다시 돌리지 않는다
    # shortcut: 선언 없는 입력, assets 규칙이 예외 표를 갖게 되면 이 갈래를 그쪽으로 옮긴다
    inputs = (PLATFORM_FOLDER_RULE.as_posix(),)
    caches_inspect = True
    result_inputs = (CONTENT_FOLDERS_FILE,)   # domainNames 갈래가 읽는다(위 shortcut). 결과 캐시의 판에는 넣는다
    parts = (HandWrittenPart, ImGuiCallsPart, ResultTypesPart, MutableStaticsPart, ThreadOwnersPart, PlatformChainsPart, DomainNamesPart, LoaderHandReadsPart)
