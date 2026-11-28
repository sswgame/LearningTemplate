#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
Scripts/verify/verify_record.py

묶음 검증(`preflight.sh`)의 통과 기록과 push 게이트. 기록은 메인 작업 폴더의 `build/` 에 둔다(빌드 · 검증은 그 폴더 하나).

- `build/verify.stages.json`: 단계 → 마지막으로 통과한 sha. 다음 실행에서 그 sha 뒤 바뀐 파일이 모두 입력이 아닌 경로(`Config/Dev/Verify.json` 의
  `_nonInputPaths`)면 그 단계를 건너뛴다. 거꾸로 적는 목록이다 — 단계마다 입력 경로를 적으면 git 밖 입력(도구 · 드라이버 · 임포트 산출물 · 셰이더 요청 기록)까지
  닫지 못해 빠진 경로가 "검증 안 된 단계 건너뛰기" 가 된다. 이 목록에서 빠뜨리면 더 돌 뿐이다(Bazel 은 샌드박스가 입력을 강제하지만 여기는 강제할 것이 없다).
- `build/verify.ok`: Windows 단계가 모두 통과한 sha 한 줄. git `pre-push` 훅(`setup/git_hooks.py`)이 보호 ref(`_verifiedPushRefs`)로 가는 sha 가 이것과 같은지
  본다 — 스킬을 읽었다는 표지(도구 정책 훅)가 아니라 진짜 통과 기록을 본다. `--dry-run` 은 아무것도 적지 않는다(preflight.sh).
- `build/verify.failures.json`: 단계 → {진 커밋 sha, 진 ctest 이름}. `preflight.sh --rerun-failed` 가 읽는다. 그 sha 에서 앞 단계가 모두 통과했고 그 뒤 바뀐 파일이
  모두 진 테스트에만 닿는 경로(`_nonInputPaths` 또는 `_rerunFailedPaths` 글롭)일 때만 진 이름만 다시 돈다. 아니면 거절한다. Bazel 의 테스트 결과 캐시처럼 입력이
  같은 테스트만 결과를 잇는 자리라, 빌드 산출물 · 설정이 바뀌면 통과한 테스트도 다시 봐야 해서 단계 전체를 돈다.

명령은 `verify-history` 의 skip · pass · ok · failed · pre-push 다(검증 기록과 테스트 이력을 한 명령에 둔다).
"""

from __future__ import annotations

import fnmatch
import json
import sys
from pathlib import Path
from typing import Iterable, Sequence

from common.exit_code import ExitCode  # noqa: E402
from common.git import get_main_working_tree, list_changed_files  # noqa: E402
from common.verify_config import read_verify_list  # noqa: E402

STAGES_FILE = Path("build") / "verify.stages.json"
OK_FILE = Path("build") / "verify.ok"
FAILURES_FILE = Path("build") / "verify.failures.json"
ZERO_SHA_CHARACTERS = frozenset("0")


def is_non_input(path: str, list_prefix: Sequence[str]) -> bool:
    """`list_prefix` 의 줄은 `/` 로 끝나면 폴더, 아니면 파일 하나다."""
    return any(path.startswith(prefix) if prefix.endswith("/") else path == prefix for prefix in list_prefix)


def find_input_changes(list_changed: Iterable[str], list_prefix: Sequence[str]) -> list[str]:
    """바뀐 파일 가운데 입력일 수 있는 것(목록 밖 — 모르는 경로는 입력으로 본다)."""
    return [path for path in list_changed if not is_non_input(path, list_prefix)]


def read_stages(main_tree: Path) -> dict[str, str]:
    path = main_tree / STAGES_FILE
    return json.loads(path.read_text(encoding="utf-8")) if path.is_file() else {}


def decide_skip(stage: str, sha: str, map_stage: dict[str, str], list_changed: Sequence[str] | None, list_prefix: Sequence[str]) -> tuple[bool, str]:
    """(건너뛰나, 까닭). `list_changed` 가 None 이면 기록한 sha 와 비교하지 못했다(지운 커밋 · 다른 저장소)."""
    recorded = map_stage.get(stage)
    if not recorded:
        return False, f"{stage}: 통과 기록이 없다"
    if recorded == sha:
        return True, f"{stage}: 이 커밋({sha[:10]})에서 이미 통과했다"
    if list_changed is None:
        return False, f"{stage}: 기록한 커밋 {recorded[:10]} 과 견주지 못했다"
    list_input = find_input_changes(list_changed, list_prefix)
    if list_input:
        return False, f"{stage}: {recorded[:10]} 뒤 입력이 바뀌었다({len(list_input)} 개 — 예: {list_input[0]})"
    return True, f"{stage}: {recorded[:10]} 에서 통과했고 그 뒤 입력이 아닌 경로만 바뀌었다({len(list_changed)} 개)"


def decide_rerun(stage: str, failure: dict | None, map_stage: dict[str, str], list_before: Sequence[str], list_changed: Sequence[str] | None,
                 list_prefix: Sequence[str], list_pattern: Sequence[str]) -> tuple[list[str], str, str]:
    """
    (다시 돌 ctest 이름, 진 커밋, 까닭). 이름이 비면 거절이다. `failure` 는 `verify.failures.json` 의 그 단계 칸, `list_before` 는 앞 단계 기록 이름,
    `list_changed` 는 진 커밋 뒤 바뀐 파일(None 이면 견주지 못했다).
    """
    if not failure or not failure.get("tests"):
        return [], "", f"{stage}: 진 테스트 기록이 없다({FAILURES_FILE.as_posix()}) - 단계 전체를 돈다"
    base = failure["sha"]
    list_behind = [record for record in list_before if map_stage.get(record) != base]
    if list_behind:
        return [], base, f"{stage}: 앞 단계({', '.join(list_behind)})가 진 커밋 {base[:10]} 에서 통과한 기록이 없다 - 단계 전체를 돈다"
    if list_changed is None:
        return [], base, f"{stage}: 진 커밋 {base[:10]} 과 견주지 못했다 - 단계 전체를 돈다"
    list_outside = [path for path in list_changed if not is_non_input(path, list_prefix) and not any(fnmatch.fnmatchcase(path, pattern) for pattern in list_pattern)]
    if list_outside:
        return [], base, (f"{stage}: {base[:10]} 뒤 진 테스트 밖에도 닿는 파일이 바뀌었다({len(list_outside)} 개, 예: {list_outside[0]}) - "
                          "빌드 산출물 · 설정이 바뀌면 통과한 테스트도 다시 봐야 하니 단계 전체를 돈다")
    list_test = list(failure["tests"])
    return list_test, base, f"{stage}: {base[:10]} 에서 진 {len(list_test)} 개만 다시 돈다(그 뒤 바뀐 {len(list_changed)} 개는 모두 테스트 · 스크립트 범위)"


def read_failures(main_tree: Path) -> dict[str, dict]:
    path = main_tree / FAILURES_FILE
    return json.loads(path.read_text(encoding="utf-8")) if path.is_file() else {}


def plan_rerun(project_root: Path, stage: str, sha: str, list_before: Sequence[str]) -> tuple[list[str], str, str]:
    """`decide_rerun` 을 기록 파일 · git · `Config/Dev/Verify.json` 으로 부른다."""
    main_tree = get_main_working_tree(project_root)
    failure = read_failures(main_tree).get(stage)
    list_changed: list[str] | None = []
    if failure and failure.get("sha") and failure["sha"] != sha:
        try:
            list_changed = list_changed_files(project_root, failure["sha"], sha)
        except RuntimeError:
            list_changed = None
    return decide_rerun(stage, failure, read_stages(main_tree), list_before, list_changed,
                        read_verify_list("_nonInputPaths", project_root), read_verify_list("_rerunFailedPaths", project_root))


def write_failures(project_root: Path, stage: str, sha: str, list_test: Sequence[str]) -> int:
    """단계의 진 ctest 이름을 적는다. 이름이 비면 그 칸을 지운다(통과)."""
    main_tree = get_main_working_tree(project_root)
    map_failure = read_failures(main_tree)
    if list_test:
        map_failure[stage] = {"sha": sha, "tests": sorted(set(list_test))}
    else:
        map_failure.pop(stage, None)
    path = main_tree / FAILURES_FILE
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(map_failure, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    return ExitCode.PASSED


def find_unverified_pushes(list_line: Iterable[str], verified_sha: str, list_protected: Sequence[str]) -> list[str]:
    """pre-push 표준 입력 줄 가운데 보호 ref 로 가는데 검증한 sha 가 아닌 것(지우기 포함)의 까닭."""
    list_problem: list[str] = []
    for line in list_line:
        parts = line.split()
        if len(parts) != 4 or parts[2] not in list_protected:
            continue
        local_sha, remote_ref = parts[1], parts[2]
        if set(local_sha) <= ZERO_SHA_CHARACTERS:
            list_problem.append(f"{remote_ref} 를 지우는 push 는 막는다")
        elif local_sha != verified_sha:
            list_problem.append(f"{remote_ref} 로 가는 {local_sha[:10]} 는 검증한 커밋({verified_sha[:10] or '없음'})이 아니다")
    return list_problem


def run_pre_push(project_root: Path, list_line: Sequence[str]) -> int:
    main_tree = get_main_working_tree(project_root)
    ok_path = main_tree / OK_FILE
    verified_sha = ok_path.read_text(encoding="utf-8").strip() if ok_path.is_file() else ""
    list_problem = find_unverified_pushes(list_line, verified_sha, read_verify_list("_verifiedPushRefs", main_tree))
    for problem in list_problem:
        print(f"[pre-push] {problem} — `bash Scripts/verify/preflight.sh --no-linux` 의 끝 줄 WINDOWS_OK=<sha> 를 push 한다({ok_path})", file=sys.stderr)
    return ExitCode.FAILURE if list_problem else ExitCode.PASSED


def run_skip(project_root: Path, stage: str, sha: str) -> int:
    main_tree = get_main_working_tree(project_root)
    map_stage = read_stages(main_tree)
    list_changed: list[str] | None = None
    recorded = map_stage.get(stage)
    if recorded and recorded != sha:
        try:
            list_changed = list_changed_files(project_root, recorded, sha)
        except RuntimeError:
            list_changed = None   # 지운 커밋 · 다른 저장소 — 견주지 못했다고 적고 돈다
    skip, reason = decide_skip(stage, sha, map_stage, list_changed, read_verify_list("_nonInputPaths", project_root))
    print(f"[VerifyRecord] {'건너뜀' if skip else '돈다'} — {reason}")
    return ExitCode.PASSED if skip else ExitCode.FAILURE


def write_stage(project_root: Path, stage: str, sha: str) -> int:
    main_tree = get_main_working_tree(project_root)
    map_stage = read_stages(main_tree)
    map_stage[stage] = sha
    path = main_tree / STAGES_FILE
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(map_stage, indent=2, sort_keys=True) + "\n", encoding="utf-8")
    return ExitCode.PASSED


def write_ok(project_root: Path, sha: str) -> int:
    path = get_main_working_tree(project_root) / OK_FILE
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(sha + "\n", encoding="utf-8")
    return ExitCode.PASSED


if __name__ == "__main__":
    # shortcut: 옛 git 훅(파일 경로로 부른다) 자리 — 훅을 입구 꼴로 다시 깔고 이번 검사는 그대로 돈다(조용히 통과시키지 않는다). 모든 PC 의 훅이 바뀐 뒤 지운다.
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))   # Scripts
    from common.git import get_main_working_tree
    from setup.git_hooks import install_pre_commit_hook
    from verify.verify_history import VerifyHistoryCommand
    install_pre_commit_hook(get_main_working_tree(Path.cwd()))
    sys.exit(VerifyHistoryCommand.main())
