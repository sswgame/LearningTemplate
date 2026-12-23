"""
Scripts/lint/rules/dev_macros/dev_macros.py

배포 분기 래칫. Dev · Editor 종류 밖(런타임 모듈) C++ 에서 배포 구성으로 갈리는 자리를 파일마다 종류별로 센다.
- `if-shipping`: `SW_SHIPPING` 을 묻는 전처리 조건 줄(`#if defined( SW_SHIPPING )` · `#if !defined( SW_SHIPPING )` · `#ifdef` · `#ifndef` · `#elif`)
- `k-shipping`: 코드의 `build::kShipping`
- `dev-only-function`: 코드의 `SW_DEV_ONLY_FUNCTION`(정의하는 `#define` 줄은 세지 않는다)

개발 기능은 매크로로 배포에서 접지 않고 배포에 들지 않는 Dev 모듈(EngineDev · DevTools · GameFrameworkDev, 표의 `Dev/` 폴더)로 옮긴다(docs/agents/CppStyle.md "Build configuration switches").
옮기기 전까지 수가 기준선(`Scripts/lint/rules/dev_macros/DevMacrosBaseline.json`)보다 늘면 커밋이 멈추고, 줄면 `--ratchet` 으로 낮춘다(`magic-literals` 와 같은 `Baseline` 형식).
`#if SW_DO_CHECKS` 와 `SW_PROFILE_*` 는 세지 않는다. 핫 경로에서 지우는 검사 · 계측이라 매크로로 남긴다(언리얼 `DO_CHECK` · `STATS` 자리).

Dev · Editor 종류 판정은 `Config/Rules/Build/DevFolders.json` 하나를 읽는다(배포가 짓지 않는 자리와 같은 표). 경로를 여기 다시 적지 않는다.

    py -3 -m Scripts lint dev-macros                    # 래칫 검사
    py -3 -m Scripts lint dev-macros --ratchet          # 줄어든 파일의 기준선을 낮춘다
    py -3 -m Scripts lint dev-macros --self-check
"""

from __future__ import annotations

import collections
import functools
import re
from typing import Mapping

from common.project_constants import DEV_FOLDERS_FILE, ENGINE_CPP_SUFFIXES
from common.project_paths import SKIP_THIRD_PARTY, SOURCE_ROOT
from generators.dev_source_folders import is_dev_kind_path, load_tables
from lint.lint_rule import LintRule, SourceFile
from lint.lint_scope import LintScope, read_staged_renames
from lint.rule_tables import Baseline

GROWN_ADVICE = "개발 기능은 Dev 모듈(EngineDev · DevTools · GameFrameworkDev)이나 DevFolders.json 의 `Dev/` 폴더로 옮긴다. 핫 경로 검사는 SW_DO_CHECKS 로 둔다"
KINDS = ("if-shipping", "k-shipping", "dev-only-function")

IF_SHIPPING = re.compile(r"^[ \t]*#[ \t]*(?:if|ifdef|ifndef|elif)\b[^\n]*\bSW_SHIPPING\b", re.M)
CODE_PATTERNS = (("k-shipping", re.compile(r"\bkShipping\b")), ("dev-only-function", re.compile(r"\bSW_DEV_ONLY_FUNCTION\b")))


def count_kinds(file: SourceFile) -> dict[str, int]:
    """세는 종류별 수(0 인 종류는 적지 않는다)."""
    counter: collections.Counter[str] = collections.Counter()
    counter["if-shipping"] = len(IF_SHIPPING.findall(file.code_with_macros))
    for kind, pattern in CODE_PATTERNS:
        counter[kind] = len(pattern.findall(file.code))
    return {kind: counter[kind] for kind in KINDS if counter[kind] > 0}


class DevMacrosRule(LintRule):
    id = "dev-macros"
    group = "래칫"
    blocks = "런타임 모듈(Dev · Editor 밖)의 배포 분기(SW_SHIPPING · kShipping · SW_DEV_ONLY_FUNCTION)가 파일마다 늘어남"
    why_not_type = "같은 DLL 안의 배포 분기는 형식이 가르지 못한다. Dev 모듈로 옮기는 동안 늘지 않게만 막는다"
    tables = ("Baseline",)
    inputs = (DEV_FOLDERS_FILE,)
    caches_inspect = True
    baseline_comment = ("배포 분기 래칫 기준선(Scripts/lint/rules/dev_macros/dev_macros.py). 런타임 모듈 파일마다 SW_SHIPPING 조건 줄 · kShipping · SW_DEV_ONLY_FUNCTION 수다. "
                        "늘면 커밋이 멈추고, 줄면 `py -3 -m Scripts lint dev-macros --ratchet` 으로 낮춘다. 손으로 올리지 않는다.")

    roots = (SOURCE_ROOT,)
    suffixes = ENGINE_CPP_SUFFIXES
    skip_parts = SKIP_THIRD_PARTY
    skip_tests = True

    @functools.cached_property
    def dev_tables(self) -> dict[str, list[str]]:
        return load_tables(self.root)

    def selects(self, path: str) -> bool:
        return super().selects(path) and not is_dev_kind_path(path, self.dev_tables)

    def inspect(self, file: SourceFile) -> dict[str, int]:
        return count_kinds(file)

    def evaluate(self, scope: LintScope, found: Mapping[str, dict[str, int]]) -> list[str]:
        """늘면 옮기기를, 줄면 기준선 낮추기를 요구한다. 저장소 전체일 때는 고르지 않는 파일(지웠거나 Dev 로 옮긴 파일)의 기준선 줄도 낸다."""
        baseline = Baseline.load(self.root, self.id)
        list_path = [path for path in scope.list_file if self.selects(path)]
        list_problem = baseline.compare(found, list_path, read_staged_renames(self.root, scope), KINDS, lambda _: GROWN_ADVICE, self.id) if list_path else []
        return list_problem + (baseline.list_missing(set(list_path)) if scope.whole_repo else [])

    def self_check(self) -> None:
        tables = {"_devModuleRoots": ["Dev/Tools/", "Dev/Game/"], "_devFolderAllowed": ["Engine/World/Scene/Dev/", "Game/Samples/"],
                  "_editorFolderAllowed": ["Game/Framework/Kits/"]}
        for path, expected in (("Source/Dev/Tools/A.cpp", True), ("Source/Dev/Game/B.h", True), ("Source/Engine/World/Scene/Dev/C.cpp", True),
                               ("Source/Engine/World/Scene/Scene.cpp", False), ("Source/Game/Samples/Hub/Client/Dev/D.cpp", True), ("Source/Game/Samples/Hub/E.cpp", False),
                               ("Source/Game/Framework/Kits/Feature/X/Editor/F.cpp", True), ("Source/Game/Framework/Kits/Feature/X/G.cpp", False),
                               ("Source/Game/Framework/Runtime/Editor/H.cpp", False), ("Source/Engine/DevToolsLike.cpp", False)):
            assert is_dev_kind_path(path, tables) == expected, f"{path}: dev kind should be {expected}"
        text = ("#if !defined( SW_SHIPPING )\n#  ifdef SW_SHIPPING\n#elif defined( SW_DEBUG ) && !defined( SW_SHIPPING )\n#if defined( SW_SHIPPING_BUILD )\n"
                "#if SW_DO_CHECKS\n// #if defined( SW_SHIPPING )\nif constexpr ( build::kShipping ) {}\nconst char* p = \"kShipping\";\n"
                "#define SW_DEV_ONLY_FUNCTION [[maybe_unused]]\nSW_DEV_ONLY_FUNCTION void f();\n")
        assert count_kinds(SourceFile("Source/Engine/A.cpp", text)) == {"if-shipping": 3, "k-shipping": 1, "dev-only-function": 1}, \
            "only shipping conditions and code uses count (not comments, strings, other macros or the #define)"
