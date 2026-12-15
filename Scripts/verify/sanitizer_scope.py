"""
묶음 검증 cpu 의 ASan nogpu(`preflight_stages.SanitizerCpuJob`)가 돌 것. 기본은 바뀐 파일이 닿는 단위 테스트만이고, 전부(`ctest -L nogpu`)는 `--full` 로만 돈다.
gpu-release(gpu_scope.py)와 같은 결정이다: 언리얼 CI(Horde)도 제출마다 변경 범위 테스트를 돌고 전체 실행은 따로 둔다.

  범위      cpu 가 마지막으로 통과한 커밋 뒤 바뀐 파일(`_nonInputPaths` 는 뺀다)이 닿는 단위 테스트 TU 와 에디터 단위 테스트. 고르기는 changed 와 같은
            `changed_tests.select_unit_scope` 다. 닿는 테스트가 상한(`DEPENDENT_TEST_LIMIT`)을 넘으면 단위 ctest 항목을 몫째 모두 돈다
            (`DependentSelection.describe` 가 상한을 넘은 몫을 cpu 단계에 맡긴다).
  뺀 것     단위 밖 nogpu 항목(도구 검사 · 리플렉션 파서 · 셰이더 캐시 다시 굽기 · 퍼저 스모크)은 범위에서 ASan 으로 돌지 않는다. Release 로는 gpu-release 가 늘 돈다.
  이어 돌기 진 ctest 이름은 `cpu.nogpu` 칸, 진 좁힌 실행을 고른 바뀐 파일은 `cpu.nogpu.files` 칸에 적는다(칸 하나에 이름 종류 하나). 다음 실행은 두 칸의 것과
            그 진 커밋 뒤 바뀐 파일만 돈다(changed 의 `narrow_to_dirty`).
"""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path
from typing import Sequence

from common.git import get_main_working_tree, run_git_or_raise
from common.project_paths import get_build_dir
from common.verify_config import read_verify_list
from verify.changed_tests import EDITOR_UNIT_LABEL, UNIT_LABEL, ChangedRun, CtestItem, UnitScope, make_editor_unit_run, make_unit_runs, narrow_to_dirty, parse_name_status, select_unit_scope
from verify.gpu_scope import read_ctest_items
from verify.verify_record import is_non_input

SANITIZER_OUTPUT = Path("Testing") / "SanitizerUnits"   # ASan 빌드 폴더 아래 좁힌 단위 실행의 보고 · 로그 — 돌 때마다 비운다(Release 의 `Testing/Changed` 와 따로)
Resume = tuple[str, tuple[str, ...]]                    # 앞 실행이 기록 칸에 남긴 (진 커밋, 진 이름)


@dataclass(frozen=True)
class SanitizerPlan:
    """ASan nogpu 가 돌 것. `list_ctest` 가 None 이면 `ctest -L nogpu` 전부, 아니면 그 이름만 `-R` 로 돈다(빈 것이면 ctest 를 띄우지 않는다)."""

    list_ctest: tuple[str, ...] | None
    list_run: tuple[ChangedRun, ...]   # 좁힌 단위 실행(`--test-source`)
    reason: str


def decide_sanitizer_plan(scope: UnitScope, list_item: Sequence[CtestItem], list_pending: Sequence[str], output: Path, reason: str) -> SanitizerPlan:
    """
    @p scope 의 단위 테스트를 ASan ctest 항목(@p list_item)에 싣는다. @p list_pending 은 앞 실행이 진 ctest 이름이다(그대로 `-R` 로 다시 돈다).
    """
    # 몫(`UnitTests.<i>`)은 케이스를 수로 나눈 것이라 바뀐 파일로 몫을 고를 수 없다. 좁힌 실행은 첫 몫 명령에서 몫 인자를 빼고 `--test-source` 로 한 프로세스에 돌고(Horde 의 변경 범위 실행),
    # 몫 병렬은 전부 도는 길(--full · 닿음 상한 넘음)에만 쓴다 — 한 프로세스에 TU 수십 개를 실으면 몫으로 나눠 도는 편이 빠르다.
    if scope.selection.count_dropped():
        list_unit = [item.name for item in list_item if UNIT_LABEL in item.labels or EDITOR_UNIT_LABEL in item.labels]
        return SanitizerPlan(tuple(dict.fromkeys([*list_pending, *list_unit])), (),
                             f"{reason} · 닿는 테스트가 상한 {scope.selection.limit} 을 넘어 단위 항목 {len(list_unit)} 개를 몫째 모두 돈다")
    list_run = make_unit_runs(list_item, scope.map_folder, output, record_missing=False)
    editor_run = make_editor_unit_run(list_item, scope.list_editor_file, output, record_missing=False)
    return SanitizerPlan(tuple(list_pending), (*list_run, *([editor_run] if editor_run is not None else [])), reason)


def read_sanitizer_plan(project_root: Path, preset: str, sha: str, base: str | None, resume_names: Resume | None, resume_files: Resume | None) -> SanitizerPlan:
    """
    `decide_sanitizer_plan` 을 git · 빌드 폴더 · Config/Dev/Verify.json 으로 부른다. @p base 가 None 이면 전부(`--full`)다. 읽지 못하면 RuntimeError.
    @p resume_names(`cpu.nogpu` — 진 ctest 이름)나 @p resume_files(`cpu.nogpu.files` — 진 실행을 고른 바뀐 파일)가 있으면 그 진 커밋 뒤 바뀐 파일과 그것만 본다.
    두 칸은 한 실행이 함께 적고(`--full` 은 files 칸을 지운다) 진 커밋이 같다.
    """
    if base is None:
        return SanitizerPlan(None, (), "--full - ctest -L nogpu 전부")
    list_prefix = read_verify_list("_nonInputPaths", project_root)
    list_changed = [changed for changed in parse_name_status(run_git_or_raise(["diff", "--name-status", "-M", f"{base}...{sha}"], cwd=project_root))
                    if not is_non_input(changed.path, list_prefix)]
    resume = resume_files or resume_names
    narrow_note = ""
    if resume is not None:
        list_since = run_git_or_raise(["diff", "--name-only", "-M", f"{resume[0]}...{sha}"], cwd=project_root).splitlines()
        list_changed, narrow_note = narrow_to_dirty(list_changed, (resume[0], resume_files[1] if resume_files else ()), list_since)
    list_pending = resume_names[1] if resume_names else ()
    scope = select_unit_scope(project_root, list_changed)
    reason = (f"{base[:10]} 뒤 바뀐 파일 {len(list_changed)} · 단위: {scope.selection.describe()} · 에디터 파일 {len(scope.list_editor_file)}"
              + (f" · {narrow_note}" if narrow_note else "") + (f" · 앞 실행의 진 항목 {len(list_pending)} 개" if list_pending else ""))
    if scope.is_empty():
        return SanitizerPlan(tuple(list_pending), (), reason)
    build_dir = get_build_dir(preset, get_main_working_tree(project_root))   # 빌드는 메인 작업 폴더에서만 한다(gpu_scope 와 같다)
    return decide_sanitizer_plan(scope, read_ctest_items(build_dir), list_pending, build_dir / SANITIZER_OUTPUT, reason)
