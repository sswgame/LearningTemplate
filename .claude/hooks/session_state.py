"""세션 상태: 사용자가 한 말, 도는 작업자, 턴 끝의 저장소 상태. 표는 `HookRules.json` 의 `_turnEnd` 다.

문서에 적어도 지켜지지 않던 일 셋을 기억이 아니라 사실로 알린다(2026-11-23 ~ 12-25 사용자 글 1,109 개에서 센 지적, 2026-12-13 문서 개편 앞 → 뒤):
합친 워크트리를 안 지움 8 → 8, 빈 작업자 자리를 안 채움 13 → 11, 시킨 일을 잊음 12 → 14. 셋 다 "그 상태가 되면 한다" 꼴이라 상태를 보여 주는 것이 없으면 잊는다.
도구 호출(PreToolUse)은 이 모듈을 들이지 않는다(pathlib 과 Scripts 의 git 입구를 들인다).
"""

from __future__ import annotations

import json
import re
import sys
import time
from pathlib import Path

WORKER_LIFETIME_SECONDS = 24 * 3600.0   # 끝 사건 없이 죽은 작업자의 표지를 세지 않는 시간


def _file_stem(kind: str, session_id: str) -> str:
    return f"{kind}-" + "".join(char if char.isalnum() else "_" for char in session_id)


class PromptHistory:
    """사용자가 이 세션에서 한 말을 줄마다 적는다. 자동 요약은 대화에만 있던 지시를 지우므로 요약 뒤 시작 글로 다시 넣는다."""

    def __init__(self, state_dir: str, session_id: str) -> None:
        self._path = Path(state_dir) / (_file_stem("prompts", session_id) + ".jsonl")

    def add(self, text: str, limit: int) -> None:
        text = text.strip()
        if not text or text.startswith("<"):   # 명령 · 알림 꼴은 사람 말이 아니다
            return
        self._path.parent.mkdir(parents=True, exist_ok=True)
        with self._path.open("a", encoding="utf-8") as stream:
            stream.write(json.dumps([time.strftime("%m-%d %H:%M"), text[:limit]], ensure_ascii=False) + "\n")

    def format_recent(self, budget: int) -> tuple[int, str]:
        """(적힌 수, 최근 것부터 @p budget 자까지 고른 뒤 오래된 차례로 적은 글)."""
        try:
            lines = self._path.read_text(encoding="utf-8").splitlines()
        except FileNotFoundError:
            return 0, ""
        chosen = []
        for line in reversed(lines):
            stamp, text = json.loads(line)
            entry = f"- {stamp} {text}"
            if budget < len(entry):
                break
            budget -= len(entry) + 1
            chosen.append(entry)
        return len(lines), "\n".join(reversed(chosen))


class WorkerTracker:
    """도는 고치는 작업자마다 표지 파일 하나. 시작 · 끝 사건이 따로 와도 서로의 값을 덮지 않는다."""

    def __init__(self, state_dir: str, session_id: str) -> None:
        self._folder = Path(state_dir)
        self._prefix = _file_stem("worker", session_id) + "-"

    def _path(self, agent_id: str) -> Path:
        return self._folder / (self._prefix + "".join(char if char.isalnum() else "_" for char in agent_id))

    def start(self, agent_id: str) -> None:
        self._folder.mkdir(parents=True, exist_ok=True)
        self._path(agent_id).write_text("", encoding="utf-8")

    def stop(self, agent_id: str) -> None:
        self._path(agent_id).unlink(missing_ok=True)

    def count(self) -> int:
        oldest, count = time.time() - WORKER_LIFETIME_SECONDS, 0
        for path in self._folder.glob(self._prefix + "*"):
            try:
                count += path.stat().st_mtime >= oldest
            except FileNotFoundError:
                pass   # 세는 사이에 끝난 작업자다
        return count


def _find_git_folder(folder: str) -> Path:
    """저장소 공통 `.git` 폴더. 워크트리의 `.git` 은 `gitdir: <공통>/worktrees/<이름>` 한 줄짜리 파일이다."""
    git_folder = Path(folder) / ".git"
    if git_folder.is_file():
        git_folder = Path(git_folder.read_text(encoding="utf-8").partition("gitdir:")[2].strip()).parent.parent
    return git_folder


def read_branch_stat(folder: str, rules: dict) -> list[int]:
    """통합 갈래 reflog 의 크기와 워크트리 목록 폴더의 mtime. 지난 턴 끝과 같으면 새로 합쳐진 갈래도 새 워크트리도 없으니 git 을 띄우지 않는다
    (git 세 번과 Scripts 의 git 입구를 들이는 데 작업자 30 명이 도는 중 최솟값 0.6 s 가 들었다, 2026-12-25)."""
    git_folder = _find_git_folder(folder)
    paths = [git_folder / "logs" / "refs" / "heads" / branch for branch in rules["integrationBranches"]]
    return [path.stat().st_size if path.is_file() else -1 for path in paths] + [(git_folder / "worktrees").stat().st_mtime_ns if (git_folder / "worktrees").is_dir() else 0]


def _has_own_commit(git_folder: Path, branch: str, sha: str) -> bool:
    """갈래의 끝이 만든 자리에서 움직였는가. 갓 만든 갈래도 main 의 조상이라 "합쳐진" 것으로 보이므로 reflog 첫 줄(만든 자리)과 견준다. reflog 가 없으면 모르는 것이라 거짓이다."""
    try:
        with (git_folder / "logs" / "refs" / "heads" / branch).open(encoding="utf-8", errors="replace") as stream:
            created = stream.readline().split(" ")
    except FileNotFoundError:
        return False
    return len(created) > 1 and created[1] != sha


def list_merged_worktree_roots(folder: str, rules: dict) -> list[tuple[str, str, str]]:
    """통합 갈래에 합쳐졌고 제 커밋이 있는 워크트리의 (갈래, 경로, sha)."""
    sys.path.append(str(Path(__file__).resolve().parents[2] / "Scripts"))   # 훅은 -I 로 떠서 저장소 폴더가 sys.path 에 없다
    from common.git import run_git, run_git_or_raise   # 물려받은 GIT_DIR 을 떼는 입구는 Scripts 의 한 곳
    worktrees, path = [], ""
    for line in run_git_or_raise(["worktree", "list", "--porcelain"], cwd=Path(folder)).splitlines():
        key, _, value = line.partition(" ")
        if key == "worktree":
            path = value
        elif key == "branch":
            worktrees.append((value.removeprefix("refs/heads/"), path))
    keep = re.compile(rules["keepBranch"])
    candidates = [(branch, path) for branch, path in worktrees[1:] if not keep.search(branch)]   # 첫 줄은 메인 작업 폴더다
    if not candidates:
        return []
    merged: dict[str, str] = {}
    for target in rules["integrationBranches"]:
        result = run_git(["for-each-ref", f"--merged={target}", "--format=%(refname:short) %(objectname)", "refs/heads"], cwd=Path(folder))
        if result.return_code == 0:   # 아니면 그 통합 갈래가 아직 없다
            merged.update(line.split(" ", 1) for line in result.stdout.splitlines())
    git_folder = _find_git_folder(folder)
    return [(branch, path, merged[branch]) for branch, path in candidates if branch in merged and _has_own_commit(git_folder, branch, merged[branch])]


def find_turn_end_problems(merged: list, rules: dict, known: set, running: int, last_running: int | None, worker_limit: int) -> list[str]:
    """턴을 끝내기 전에 할 일. @p merged 는 `list_merged_worktree_roots` 의 결과이고, 알린 워크트리는 @p known 에 적어 문맥마다 한 번만 알린다."""
    problems, fresh = [], []
    for branch, path, sha in merged:
        name = f"worktree:{branch}@{sha}"
        if name not in known:
            known.add(name)
            fresh.append((branch, path))
    if fresh:
        shown = ", ".join(f"{branch}({path})" for branch, path in fresh[:rules["shownWorktrees"]]) + (f" 외 {len(fresh) - rules['shownWorktrees']} 개" if len(fresh) > rules["shownWorktrees"] else "")
        problems.append(f"통합 갈래에 합쳐진 워크트리 {len(fresh)} 개가 남아 있다: {shown}. `git worktree remove <경로>` 와 `git branch -d <갈래>` 로 지운다"
                        "(도는 작업자가 쓰는 곳과 변경이 남아 거절되는 곳은 두고 까닭을 적는다)")
    if last_running is not None and running < last_running and running < worker_limit:
        problems.append(f"고치는 작업자가 {last_running} → {running} 명으로 줄었다(상한 {worker_limit}). 끝난 갈래는 병합 담당을 깨워(없으면 띄워) 합치게 하고, docs/NEXT.md 에서"
                        " 지금 띄울 수 있는 줄을 이 턴에 띄운다(다른 갈래와 파일이 겹치는 것은 미룰 까닭이 아니다). 띄울 것이 없으면 까닭을 한 줄로 적는다")
    return problems
