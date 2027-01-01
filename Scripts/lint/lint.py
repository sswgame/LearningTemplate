"""
Scripts/lint/lint.py

린트 입구(`lint`)와 포맷(`format` — clang-format · vcpkg format-manifest). 규칙은 `Scripts/lint/rules/` 모듈의 `LintRule` 하위 클래스다(`lint_rule.py`).
"""

from __future__ import annotations

import argparse
import builtins
import collections
import copy
import io
import subprocess
import tempfile
import time
from pathlib import Path
from typing import Any, Callable, IO, Sequence

from common.command_output import Problem, Severity, output
from common import repo_index
from common.project_constants import CPP_ALL_EXTENSIONS, DIR_CACHE, DIR_STATE, NOT_OUR_DIR_NAMES, is_shader_source
from common.project_paths import SOURCE_FOLDER, SOURCE_ROOT, get_project_root
from common.repo_index import (FactsStore, LintScope, validate_stored_summaries, clear_read_cache, get_module_file, list_imported_module_files, list_staged_with_unstaged_changes,
                               make_changed_scope, make_file_scope, make_staged_scope, make_whole_scope)
from common.run_process import ExitCode, run_process, run_until_non_zero
from common.script_command import Command, ScriptContext, run_command
from common.tool_download import resolve_clang_format
from common.verify_config import read_verify_number
from lint.lint_rule import COMMAND_RULES, LintRule, TABLE_FOLDER, find_orphan_tables, find_rules, format_rules, inspect_file, inspect_files


# ------------------------------------------------------------------------------
# 포맷 대상 고르기와 일괄 실행 — 고치는 명령(`format`) · 커밋 훅 · 이름 바꾸기 도구가 함께 쓴다. 대상은 git 이 아는 파일이다(빌드 산출물 · 받아 온 외부 트리를 줍지 않는다).
# ------------------------------------------------------------------------------
LINT_TARGET_REL_DIRS = (SOURCE_FOLDER,)   # clang-format 이 보는 C++ 뿌리. 프로그램(리플렉션 파서 · 부하 봇)도 `Source/Programs` 아래라 따로 적지 않는다
CPP_SUFFIXES = tuple(sorted(CPP_ALL_EXTENSIONS))


def _select_format_files(scope: LintScope) -> list[str]:
    """clang-format 이 볼 파일 — C++ 은 `LINT_TARGET_REL_DIRS`, 셰이더는 남의 코드 · 산출물 폴더 밖. 받아 온 남의 헤더는 고치지 않는다."""
    list_cpp = scope.select(LINT_TARGET_REL_DIRS, CPP_SUFFIXES)
    list_shader = [path for path in scope.list_file if is_shader_source(path) and not any(part in NOT_OUR_DIR_NAMES for part in path.split("/")[:-1])]
    return list_cpp + list_shader


def filter_cpp_format_targets(list_path: Sequence[Path], root: Path) -> list[Path]:
    """도구가 고친 C++ 가운데 포맷 검사가 보는 것 — 검사 밖(`Test/`)을 포맷하면 고친 곳과 무관한 줄이 수백 파일에서 바뀐다."""
    set_head = tuple(f"{folder}/" for folder in LINT_TARGET_REL_DIRS)
    return [path for path in list_path if path.relative_to(root).as_posix().startswith(set_head)]


def _select_vcpkg_manifests(scope: LintScope) -> list[str]:
    return [path for path in scope.list_file if path.rsplit("/", 1)[-1] == VCPKG_MANIFEST_NAME]


def run_clang_format_batch(files: Sequence[Path | str],
                        *,
                        check_only: bool = False,
                        cwd: Path | None = None,
                        clang_format_path: str | None = None,
                        batch_size: int = 64) -> int:
    """
    지정된 파일 목록에 대해 clang-format을 배치 단위로 병렬 실행합니다.

    Args:
        files: 포맷팅할 파일 경로 목록
        check_only: True이면 --dry-run --Werror 모드로 검사만 수행, False이면 -i 모드로 파일 직접 수정
        cwd: 실행 기준 디렉터리 (기본값: 프로젝트 루트)
        clang_format_path: 사용할 clang-format 실행 파일 경로 (None이면 자동 탐색)
        batch_size: 1회 배치당 처리할 파일 개수 (기본 64개)

    Returns:
        모든 배치가 성공하면 0, 실패 시 해당 프로세스 종료 코드 반환
    """
    if not files:
        return ExitCode.PASSED
    project_root = cwd or get_project_root()
    clang_format_exe = clang_format_path or resolve_clang_format()
    if not clang_format_exe:
        output.problem(Problem("clang-format 을 찾지 못했다", code=FORMAT_CODE, fix="py -3 -m Scripts setup"))
        return ExitCode.FAILURE

    file_path_strings = [str(f) for f in files]
    batches = [
        file_path_strings[start_index : start_index + batch_size]
        for start_index in range(0, len(file_path_strings), batch_size)
    ]

    def _run_single_batch(batch: list[str]) -> int:
        command = [clang_format_exe]
        if check_only:
            command.extend(["--dry-run", "--Werror"])
        else:
            command.append("-i")
        command.extend(batch)
        return output.run_child(command, cwd=project_root, fix=FORMAT_FIX if check_only else "").return_code

    # clang-format 은 자식 프로세스라 코어 수를 넘겨 띄우면 서로 경합한다.
    return run_until_non_zero(_run_single_batch, batches)


VCPKG_MANIFEST_NAME = "vcpkg.json"
FORMAT_CODE = "format"
FORMAT_FIX = "py -3 -m Scripts format 으로 고친 뒤 다시 git add 한다"


def run_vcpkg_manifest_format(files: Sequence[Path], *, check_only: bool, vcpkg_command: Sequence[str | Path] | None = None) -> int:
    """
    `vcpkg.json` 들을 `vcpkg format-manifest` 모양(의존 이름 순 · 필드 순)으로 맞춘다. `check_only` 면 고치지 않고 다른 파일만 알린다.

    명령에 검사 방식이 없어 사본을 고쳐 견준다(한 번 띄워 모든 파일을 본다). vcpkg 실행 파일이 없으면 오류다 — 건너뛰면 어긋난 매니페스트가 통과한다.
    `vcpkg_command` 는 `format-manifest` 앞의 명령이다(없으면 `environment_setup.tool_install` 가 찾는다).
    """
    if not files:
        return ExitCode.PASSED
    if vcpkg_command is None:
        from environment_setup.tool_install import find_vcpkg_executable  # 매니페스트를 볼 때만
        executable = find_vcpkg_executable()
        if executable is None:
            output.problem(Problem("vcpkg 실행 파일을 찾지 못했다", code=FORMAT_CODE, fix="py -3 -m Scripts setup --install"))
            return ExitCode.FAILURE
        vcpkg_command = [executable]

    has_difference = False
    with tempfile.TemporaryDirectory() as folder:
        map_copy: dict[Path, Path] = {}
        for index, path in enumerate(files):
            copy = Path(folder) / str(index) / VCPKG_MANIFEST_NAME
            copy.parent.mkdir()
            copy.write_bytes(path.read_bytes())
            map_copy[path] = copy
        result = run_process([*vcpkg_command, "format-manifest", *map_copy.values()])
        if not result.succeeded:
            names = ", ".join(str(path) for path in files)
            output.problem(Problem(f"vcpkg format-manifest 실패({names}): {result.stderr.strip() or result.stdout.strip()}", str(files[0]), code=FORMAT_CODE))
            return ExitCode.FAILURE
        for path, copy in map_copy.items():
            formatted = copy.read_bytes()
            if formatted == path.read_bytes():
                continue
            has_difference = True
            if check_only:
                output.problem(Problem("vcpkg format-manifest 모양과 다르다", str(path), code=FORMAT_CODE, fix=FORMAT_FIX))
            else:
                path.write_bytes(formatted)
    return ExitCode.FAILURE if has_difference and check_only else ExitCode.PASSED


# ------------------------------------------------------------------------------
# C++ · 셰이더 소스와 vcpkg 매니페스트를 고친다(`FormatCommand`)
# ------------------------------------------------------------------------------
class FormatCommand(Command):
    """
    C++ · 셰이더 소스와 vcpkg 매니페스트를 고친다 — 고치는 명령은 `format` 하나다: clang-format(include 순서 · 묶음도 `.clang-format` 의 IncludeCategories 가 정한다)과
    `vcpkg format-manifest`(모든 `vcpkg.json` — 저장소 매니페스트 · 오버레이 포트). 린트의 format 안내도 이 명령을 가리킨다.
    대상은 준 파일 > `--all` > git 변경분 > 전체다 — 변경분이 없으면 전체를 본다(처음 받은 저장소에서도 한 번에 맞춰진다). 줄 끝 · BOM 은 건드리지 않는다.
    """

    name = "format"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("files", nargs="*", metavar="파일", help="대상 파일 · 폴더(없으면 git 변경 파일, 그것도 없으면 전체)")
        parser.add_argument("--files", nargs="*", default=[], dest="option_files", metavar="파일", help="위와 같다(`lint <규칙> --files` 와 같은 꼴)")
        parser.add_argument("--all", action="store_true", help="저장소 전체")
        parser.add_argument("--check", action="store_true", help="고치지 않고 다른 파일만 알린다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        scope = self.select_scope(context.root, args)
        manifest_result = run_vcpkg_manifest_format([context.root / path for path in _select_vcpkg_manifests(scope)], check_only=args.check)
        list_file = [context.root / path for path in _select_format_files(scope)]
        output.add_summary(f"{len(list_file)}개 파일에 clang-format {'검사' if args.check else '적용'}{' (저장소 전체)' if scope.whole_repo else ''}")
        return run_clang_format_batch(list_file, check_only=args.check, cwd=context.root) or manifest_result

    @staticmethod
    def select_scope(root: Path, args: argparse.Namespace) -> LintScope:
        list_file = args.files + args.option_files
        if list_file:
            return make_file_scope(root, list_file)
        changed = None if args.all else make_changed_scope(root)
        return changed if changed is not None and (_select_format_files(changed) or _select_vcpkg_manifests(changed)) else make_whole_scope(root)


# ------------------------------------------------------------------------------
# 린트 입구 하나(`LintCommand`)
# ------------------------------------------------------------------------------
#: 입력 세기에서 뺄 폴더 머리 — 규칙의 표, 프로젝트 루트의 쓰는 폴더 둘(캐시 · 상태), git 자신.
NOT_COUNTED_PREFIXES = ("Config/Build/", TABLE_FOLDER, f"{DIR_CACHE}/", f"{DIR_STATE}/", ".git/")

def _select_rule_scope(rule: LintRule, scope: LintScope) -> LintScope:
    """
    규칙 자신의 표 · 예외 · 코드(그 규칙만 쓰는 도우미 파일과 정의 포함)가 바뀌었으면 그 규칙만 범위를 넓힌다 — 바뀌지 않은 파일의 판정도 달라진다.
    바뀐 표 줄이 닿는 파일을 가를 수 있으면(기준선 줄 · 이름 이력의 옛 이름, `LintRule.list_table_reach`) 스테이지에 그 파일만 더하고, 아니면 저장소 전체다.

    여러 규칙이 함께 쓰는 도우미(`lint_rule` · `cpp_text` · common …)만 바뀌었으면 전체로 돌리지 않는다 — 도우미 하나에 규칙 수십 개가 저장소 전체를 돌았다.
    그 도우미를 쓰는 규칙의 자체 검사가 보고, 실제 파일에서 판정이 달라졌는지는 묶음 검증 첫 단계 `lint --all` 이 본다.
    """
    if scope.whole_repo or not rule.touches_own_inputs(scope):
        return scope
    list_reach = rule.list_table_reach(scope)
    if list_reach is None:
        return make_whole_scope(rule.root)
    return LintScope(tuple(sorted({*scope.list_file, *list_reach})), scope.list_removed, False)


#: 읽기 한도를 볼 스테이지 파일의 갈래(뿌리, 접미사) — 갈래마다 저장소의 첫 파일 하나를 스테이지된 것처럼 넘긴다.
PROBE_TYPES = (("Source/Engine/", ".cpp"), ("Source/Engine/", ".h"), ("Source/Editor/", ".cpp"), ("Source/Editor/", ".h"),
               (SOURCE_ROOT, "CMakeLists.txt"), ("Content/", ".xml"), ("Content/", ".hlsl"), ("Scripts/__main__", ".py"))   # 스크립트는 진입점 — `Scripts/` 의 첫 파일은 테스트(`Scripts/Test/`)라 규칙 대부분이 건너뛴다


def list_probe_files(project_root: Path) -> list[str]:
    list_repo = make_whole_scope(project_root).list_file
    return [next(path for path in list_repo if path.startswith(root) and path.endswith(suffix)) for root, suffix in PROBE_TYPES]


def list_blob_reads(list_argument: Sequence[str], input_data: bytes | str | None) -> list[tuple[str, str]]:
    """git 호출 하나가 내용을 읽는 블롭의 (판, 경로) — `cat-file --batch`(표준 입력의 `<판>:<경로>` 줄) · `show <판>:<경로>`. 판이 빈 글이면 인덱스(`:경로`)다.
    `--batch-check` 는 내용이 아니라 크기 · 종류만 읽어 세지 않는다."""
    if not list_argument or not Path(list_argument[0]).name.lower().startswith("git"):
        return []
    list_spec: list[str] = []
    if "cat-file" in list_argument and "--batch" in list_argument:
        text = input_data.decode("utf-8", "replace") if isinstance(input_data, bytes) else (input_data or "")
        list_spec = [line.strip() for line in text.splitlines()]
    elif "show" in list_argument:
        list_spec = [argument for argument in list_argument[list_argument.index("show") + 1:] if not argument.startswith("-")]
    return [(spec.partition(":")[0], spec.partition(":")[2]) for spec in list_spec if ":" in spec and spec.partition(":")[2]]


SHAPE_CODE = "lint-shape"


def find_read_bound_problems(project_root: Path) -> list[Problem]:
    """
    커밋 훅이 저장소 크기에 비례하지 않는다는 것을 형식으로 지킨다(시간을 재지 않는다): 파일 하나를 스테이지한 범위로 모든 규칙을 차례로 돌 때
    연 파일이 그 파일 한 번뿐이어야 한다. 사실 캐시(`repo_index`)를 먼저 데우므로 캐시 미스는 0 이다 — 넘으면 어떤 규칙이 스테이지 밖 파일을 읽거나
    (색인 없이 저장소 · 폴더 · 짝을 읽는다) 같은 파일을 따로 읽은 것이다(`repo_index` 의 읽기를 거치지 않았다).

    판정이 사실 저장에 달라고 한 줄(`repo_index.FactsStore.read_wanted`)도 센다: 저장마다 한 줄(스테이지 파일이나 그 짝)까지 — 판정에 전체가 필요한 규칙은
    요약(manifest)만 읽어야 한다. 색인을 트리에 맞추는 읽기는 저장의 상태(다른 프로세스 · 식은 색인)를 따라 세지 않는다.
    git 으로 읽는 블롭(`cat-file --batch` · `show`, `list_blob_reads`)도 센다 — 인덱스 블롭은 그 파일을 연 것과 같고, 다른 판(HEAD)의 블롭은 스테이지 파일 자신의 옛 판만 된다.
    세지 않는 것: 규칙의 표(`Config/Build/` · 표 폴더 · `Scripts/` 의 다른 표, `LintRule.list_tables`), 규칙 코드(Scripts 모듈 — 사실 캐시의 판), 그 밖의 `build/Cache/` · `build/State/`, `.git/`.

    기억하는 판정(`LintRule.remember`) 가운데 세는 읽기가 하나도 없는 것은 입력 지문마다 한 번만 돈다 — 답은 지문으로 정해지고 견본에 남길 읽기가 없다.
    저장소 전체 판정(include 닫힘 · 타깃 경계)을 견본 8 개마다 되풀이해 이 검사가 20 초를 넘겼다. 파일이나 사실 줄을 읽는 판정(캐시에서 받은 것 포함)은 견본마다 다시 돈다.
    """
    map_rule = find_rules(project_root)
    set_code = {path for rule in map_rule.values() for path in list_imported_module_files(type(rule).__module__)}
    set_code |= {table for rule in map_rule.values() for table in rule.list_tables() if table.startswith("Scripts/")}   # Scripts 의 표(층 격자)도 코드처럼 세지 않는다
    resolved_root = project_root.resolve()
    list_probe = list_probe_files(project_root)
    for rule in map_rule.values():
        rule.list_problems(LintScope(tuple(list_probe), (), False, remembers=False))   # 사실 캐시 데우기
    list_problem: list[Problem] = []
    original_open = io.open
    original_run = subprocess.run
    original_read = FactsStore.read_wanted
    original_bytes = repo_index.read_bytes
    original_remember = LintRule.remember
    map_judged: dict[tuple[str, str, str], list[Any]] = {}   # (규칙, 갈래, 입력) → 읽기 없이 낸 판정
    for probe in list_probe:
        clear_read_cache()
        list_opened: list[tuple[str, str]] = []
        list_asked: list[str] = []   # 규칙이 달라고 한 세는 파일(캐시에서 받은 것 포함)
        row_count: collections.Counter[tuple[str, str]] = collections.Counter()   # (규칙, 사실 저장) → 읽은 줄
        current = [""]

        def find_counted(file: Any) -> str:
            """@p file 이 세는 파일이면 저장소 기준 경로, 아니면 빈 글."""
            if not isinstance(file, (str, Path)):
                return ""
            path = Path(file).resolve()
            if resolved_root not in path.parents:
                return ""
            relative = path.relative_to(resolved_root).as_posix()
            return "" if relative in set_code or relative.startswith(NOT_COUNTED_PREFIXES) else relative

        def counting_open(file: Any, *args: Any, **kwargs: Any) -> IO[Any]:   # io.open 과 같은 인자
            if relative := find_counted(file):
                list_opened.append((current[0], relative))
            return original_open(file, *args, **kwargs)

        def counting_bytes(path: Path | str) -> bytes | None:
            if relative := find_counted(path):
                list_asked.append(relative)
            return original_bytes(path)

        def remember_once(rule: LintRule, scope: LintScope, part: str, list_input: Sequence[object], evaluate: Callable[[], list[Any]]) -> list[Any]:
            key = (rule.id, part, repr(tuple(list_input)))
            if key not in map_judged:
                before = (len(list_opened), len(list_asked), row_count.total())
                result = evaluate()
                if (len(list_opened), len(list_asked), row_count.total()) != before:
                    return result
                map_judged[key] = result
            return copy.deepcopy(map_judged[key])

        def counting_run(list_argument: Any, *args: Any, **kwargs: Any) -> subprocess.CompletedProcess:   # subprocess.run 과 같은 인자
            if isinstance(list_argument, (list, tuple)):
                for revision, relative in list_blob_reads([str(part) for part in list_argument], kwargs.get("input")):
                    if relative not in set_code and not relative.startswith(NOT_COUNTED_PREFIXES):
                        list_opened.append((current[0], f"{revision}:{relative}" if revision else relative))
            return original_run(list_argument, *args, **kwargs)

        def counting_read(store: FactsStore, list_row: Sequence[tuple[str, str]]) -> dict[str, Any]:
            row_count[current[0], store.path.parent.parent.name] += len(list_row)   # `<이름>/<판>/facts.sqlite`
            return original_read(store, list_row)

        io.open = builtins.open = counting_open   # Path.read_text · read_bytes 는 io.open, 맨 open 은 builtins.open 을 부른다
        subprocess.run = counting_run              # git 은 `run_process` · `run_git_bytes` 둘 다 subprocess.run 을 부른다
        FactsStore.read_wanted = counting_read
        repo_index.read_bytes = counting_bytes
        LintRule.remember = remember_once
        try:
            scope = LintScope((probe,), (), False, remembers=False)   # 기억이 맞으면 판정이 돌지 않아 그 안의 읽기를 세지 못한다
            current[0] = "inspect"
            map_found, _ = inspect_file(project_root, probe, [rule for rule in map_rule.values() if rule.selects(probe)])
            for rule in map_rule.values():
                current[0] = rule.id
                if rule.evaluate(scope, {probe: map_found[rule.id]} if rule.id in map_found else {}):
                    row_count = collections.Counter({key: count for key, count in row_count.items() if key[0] != rule.id})   # 걸린 규칙은 줄 번호를 내려고 사실을 읽는다
        finally:
            io.open = builtins.open = original_open
            subprocess.run = original_run
            FactsStore.read_wanted = original_read
            repo_index.read_bytes = original_bytes
            LintRule.remember = original_remember
        def report(rule_id: str, message: str) -> None:
            list_problem.append(Problem(f"{rule_id}: 스테이지 '{probe}' {message}", get_module_file(type(map_rule[rule_id]).__module__) if rule_id in map_rule else "Scripts/lint/lint_rule.py", code=SHAPE_CODE))

        for index, (rule_id, relative) in enumerate(list_opened):
            if any(relative == table or relative.startswith(table.rstrip("/") + "/") for table in (map_rule[rule_id].list_tables() if rule_id in map_rule else ())):
                continue
            revision, _, history_path = relative.partition(":")
            if history_path:   # 다른 판의 블롭 — 스테이지 파일 자신의 옛 판만 된다(같은 파일의 다른 내용이라 다시 읽기가 아니다)
                if history_path != probe:
                    report(rule_id, f"하나에 스테이지 밖 '{history_path}' 의 {revision} 판 블롭을 읽는다 — 여러 파일을 보는 판정은 `repo_index` 색인으로")
                continue
            if relative != probe:
                report(rule_id, f"하나에 스테이지 밖 '{relative}' 를 읽는다 — 여러 파일을 보는 판정은 `repo_index` 색인으로")
            elif any(other == relative for _, other in list_opened[:index]):
                report(rule_id, f"를 다른 규칙과 따로 다시 읽는다 — `repo_index.read_text` · `readTexts` 로")
        for (rule_id, store), count in sorted(row_count.items()):
            if count > 1:
                report(rule_id, f"하나에 사실 저장 '{store}' 의 {count} 줄을 읽는다 — 판정은 요약(`contribute`)으로")
    return list_problem


def _run_self_check(rule: LintRule) -> list[Problem]:
    """규칙의 자체 검사 — 실패면 문제 하나."""
    try:
        rule.self_check()
    except Exception as error:   # noqa: BLE001 — 자체 검사의 assert · 오류는 모두 실패다
        return [Problem(f"자체 검사 실패 — {type(error).__name__}: {error}", get_module_file(type(rule).__module__), code=rule.id)]
    return []


def read_hook_budget_seconds(project_root: Path) -> float:
    """커밋 훅의 규칙 하나 · 도구 정책 훅 호출 하나의 시간 예산(초, Verify.json `_hookBudgetMilliseconds`). 판정은 바꾸지 않고 경고만 낸다(시간은 기계 · 부하마다 달라 형식으로 지킬 것이 아니다)."""
    return read_verify_number("_hookBudgetMilliseconds", project_root) / 1000.0


def format_rule_times(list_time: Sequence[tuple[float, str]], whole_repo: bool, budget_seconds: float) -> str | None:
    """
    규칙별 시간 줄(ESLint `TIMING=1` 꼴) — `--all` 은 느린 다섯과 합을 늘 찍고(재지 않고 줄일 수 없다), 커밋 훅은 예산을 넘은 규칙만 경고한다(없으면 None).
    시간은 프로세스마다 잰 합이고(풀로 나눈 것은 벽시계보다 크다) 그 규칙의 자체 검사가 든다.
    """
    ordered = sorted(list_time, reverse=True)
    if whole_repo:
        return f"[lint-time] 느린 규칙: {' · '.join(f'{rule_id} {seconds:.2f}s' for seconds, rule_id in ordered[:5])} (합 {sum(seconds for seconds, _ in ordered):.1f}s)"
    list_slow = [(seconds, rule_id) for seconds, rule_id in ordered if seconds > budget_seconds]
    if not list_slow:
        return None
    return f"[lint-time] 경고: 규칙 하나가 {budget_seconds * 1000:.0f} ms 를 넘었다 — {' · '.join(f'{rule_id} {seconds * 1000:.0f} ms' for seconds, rule_id in list_slow)}"


def _report_problems(rule: LintRule, list_problem: Sequence[Problem]) -> bool:
    """규칙 하나의 문제를 낸다 — 예외 · 기준선 표가 있으면 그 자리를 고치기 줄에 붙인다. 오류가 있으면 참."""
    fix = f"고치거나, 예외면 {rule.describe_tables()} 에 적는다" if rule.describe_tables() else ""
    for problem in list_problem:
        output.problem(problem._replace(fix=problem.fix or (fix if problem.severity == Severity.ERROR else "")))
    return any(problem.severity == Severity.ERROR for problem in list_problem)


def run_rules(project_root: Path, scope: LintScope, list_rule: Sequence[LintRule]) -> bool:
    """@p list_rule 을 @p scope 로 돌아 문제와 느린 규칙을 낸다 — 오류가 있으면 참. `lint` 와 `COMMAND_RULES` 의 명령이 함께 쓴다."""
    map_scope = {rule: _select_rule_scope(rule, scope) for rule in list_rule}
    list_whole = [rule.id for rule, rule_scope in map_scope.items() if rule_scope.whole_repo and not scope.whole_repo]
    map_found, seconds = inspect_files(project_root, map_scope)
    has_errors = False
    with validate_stored_summaries(scope.whole_repo):   # 아래 모양 검사(`find_read_bound_problems`)는 밖이다 — 읽은 사실 줄을 센다
        for rule, rule_scope in map_scope.items():
            started = time.perf_counter()
            list_problem = rule.collect_problems(rule_scope, map_found[rule.id])
            if scope.whole_repo or rule.touches_inputs(scope):
                list_problem += _run_self_check(rule)
            seconds[rule.id] += time.perf_counter() - started
            has_errors |= _report_problems(rule, list_problem)
    time_line = format_rule_times([(value, rule_id) for rule_id, value in seconds.items()], scope.whole_repo, read_hook_budget_seconds(project_root))
    if time_line:
        output.detail(time_line)
    what = "저장소 전체" if scope.whole_repo else f"스테이지 {len(scope.list_file) + len(scope.list_removed)}개"
    output.add_summary(f"{what}, 규칙 {len(list_rule)}개{f'(표가 바뀌어 전체: {", ".join(list_whole)})' if list_whole else ''}")
    return has_errors


def _run_lint(project_root: Path, scope: LintScope) -> int:
    if not scope.list_file and not scope.list_removed:
        return ExitCode.PASSED
    map_rule = find_rules(project_root)
    has_errors = run_rules(project_root, scope, [rule for rule in map_rule.values() if rule.id not in COMMAND_RULES])

    # 린트 코드(규칙 · 도우미 · 이 파일) · 린트 표 폴더가 바뀌면 커밋 훅의 모양(스테이지 비례 읽기)과 린트 표마다 읽는 규칙이 하나인지를 다시 본다 — 시간을 재지 않고 연 파일을 센다.
    if scope.whole_repo or scope.touches(roots=("Scripts/lint/",)) or (
            scope.touches(("Scripts/",), suffixes=(".py",)) and scope.touches(roots=sorted({path for rule in map_rule.values() for path in rule.list_inputs() if path.startswith("Scripts/")}))):
        for problem in find_read_bound_problems(project_root) + find_orphan_tables(project_root):
            has_errors = True
            output.problem(problem)

    # 포맷 설정(include 순서 포함)이 바뀌면 바뀌지 않은 파일의 판정도 바뀐다 — 전체를 본다.
    format_scope = make_whole_scope(project_root) if ".clang-format" in scope.list_file else scope
    list_format = [project_root / path for path in _select_format_files(format_scope)]
    if list_format and run_clang_format_batch(list_format, check_only=True, cwd=project_root) != 0:
        has_errors = True
    # vcpkg 실행 파일을 한 번 띄운다 — 매니페스트가 스테이지에 있을 때만(`--all` 은 모두).
    if run_vcpkg_manifest_format([project_root / path for path in _select_vcpkg_manifests(scope)], check_only=True) != 0:
        has_errors = True
    output.add_summary("포맷")
    return ExitCode.FAILURE if has_errors else ExitCode.PASSED


def add_rule_modes(mode: argparse._MutuallyExclusiveGroup) -> None:
    """규칙 하나를 도는 방식의 인자(`run_rule` 이 읽는다)."""
    mode.add_argument("--files", nargs="+", metavar="파일", help="규칙 하나가 이 파일만 본다")
    mode.add_argument("--self-check", action="store_true", help="규칙 하나의 자체 검사")
    mode.add_argument("--ratchet", action="store_true", help="규칙 하나의 기준선을 줄어든 만큼 낮춘다(올리지 않는다)")
    mode.add_argument("--accept", nargs="+", metavar="파일", help="규칙 하나의 기준선에서 그 파일 · 폴더를 지금 수로 바꾼다(올리는 유일한 길 — 통합에서만)")


def run_rule(rule: LintRule, args: argparse.Namespace) -> int:
    """규칙 하나를 `add_rule_modes` 의 방식으로 돈다(방식이 없으면 저장소 전체)."""
    if args.ratchet or args.accept:
        rule.update_baseline(args.accept)
        return ExitCode.PASSED
    if args.self_check:
        list_problem = _run_self_check(rule)
    else:
        list_problem = rule.list_problems(make_file_scope(rule.root, args.files) if args.files else make_whole_scope(rule.root))
    output.add_summary(rule.id)
    return ExitCode.FAILURE if _report_problems(rule, list_problem) else ExitCode.PASSED


class LintCommand(Command):
    """
    린트 입구 하나 — 규칙은 `Scripts/lint/rules/*.py` 의 `LintRule` 하위 클래스다(`lint_rule.py`).

      py -3 -m Scripts lint                 # 커밋 훅: 모든 규칙이 스테이지된 파일만 본다(LintScope) + 포맷 + 콘텐츠 검사(`check-content --staged`)
      py -3 -m Scripts lint --all           # 묶음 검증: 모든 규칙이 저장소 전체를 본다 + 포맷(preflight.sh 첫 단계)
      py -3 -m Scripts lint --list          # 규칙 목록(갈래 · 막는 것 · 왜 린트인가 · 예외 파일)
      py -3 -m Scripts lint <id>            # 규칙 하나가 저장소 전체를 본다(--files: 그 파일만, --self-check: 자체 검사, --ratchet · --accept: 기준선)

    커밋 훅은 저장소 크기에 비례하지 않는다: 규칙은 스테이지된 파일만 보고, 여러 파일을 보는 규칙은 내용 해시 색인(`repo_index`)을 바뀐 파일만
    다시 계산해 쓴다. 규칙의 표 · 예외 · 코드(그 규칙만 쓰는 도우미 파일과 정의 포함)가 스테이지에 있으면 그 규칙만 저장소 전체를 보고(`LintRule.touches_own_code` —
    바뀐 표 줄이 닿는 파일을 가를 수 있는 기준선 · 이름 이력은 그 파일만, `LintRule.list_table_reach`),
    여러 규칙이 함께 쓰는 도우미만 바뀌었으면 그것을 쓰는 규칙의 자체 검사를 돈다(`LintRule.list_inputs`). `--all` 은 모든 규칙의 자체 검사도 돈다.
    이 모양은 시간이 아니라 연 파일 수로 지킨다(`find_read_bound_problems` — 린트 코드가 바뀐 커밋과 `--all` 이 돈다): 파일 하나를 스테이지하면 모든 규칙을 통틀어
    그 파일을 한 번만 연다. 규칙은 파일 글을 `SourceFile` · `common/repo_index.py` 로만 얻는다.
    저장소 전체의 사실로 내는 판정(include 그래프 · 호출 범위)은 입력 지문이 지난 커밋과 같으면 다시 내지 않는다(`LintRule.remember` — `--all` 은 늘 다시 낸다).
    색인은 fsync 를 하지 않는다. 정전 뒤 깨졌는지는 그 작업 폴더의 `--all` 이 가린다 — 저장한 요약을 사실에서 접은 것과 견주고 다르면 경고 `[lint-index]` 를 내고 다시 짓는다
    (`repo_index.validate_stored_summaries`).
    고치는 것은 `py -3 -m Scripts format` 하나다(clang-format — include 순서 포함, vcpkg format-manifest).
    """

    name = "lint"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        mode = parser.add_mutually_exclusive_group()
        mode.add_argument("--all", action="store_true", help="모든 규칙이 저장소 전체를 본다 + 포맷(묶음 검증)")
        mode.add_argument("--list", action="store_true", help="규칙 목록을 찍는다")
        add_rule_modes(mode)
        parser.add_argument("rule", nargs="?", metavar="규칙", help="규칙 id(--list)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        if args.rule is not None:
            rule = find_rules(context.root).get(args.rule)
            if rule is None or rule.id in COMMAND_RULES:
                self.parser.error(f"모르는 규칙 '{args.rule}' — `py -3 -m Scripts lint --list`")
            return run_rule(rule, args)
        if args.files or args.self_check or args.ratchet or args.accept:
            self.parser.error("--files · --self-check · --ratchet · --accept 는 규칙 id 와 함께 준다")
        if args.list:
            output.data(format_rules(context.root))
            return ExitCode.PASSED
        if args.all:
            return _run_lint(context.root, make_whole_scope(context.root))
        scope = make_staged_scope(context.root)
        list_partial = list_staged_with_unstaged_changes(context.root, scope)
        if list_partial:
            for path in list_partial:
                output.problem(Problem("스테이지한 파일에 스테이지 안 된 변경이 더 있다(린트는 작업 폴더 글을 본다)", path, code=self.name,
                                       fix="남은 변경도 git add 하거나 되돌린 뒤 커밋한다(git stash 는 쓰지 않는다)"))
            return ExitCode.FAILURE
        result = _run_lint(context.root, scope)
        # 콘텐츠 검사도 여기서 잇는다. 훅 파일(`.git/hooks/pre-commit`)은 모든 워크트리가 함께 써서, 거기에 명령을 더하면 그 명령이 없는 갈래의 커밋이 모두 막힌다.
        return run_command("check-content", ["--staged"]) or result
