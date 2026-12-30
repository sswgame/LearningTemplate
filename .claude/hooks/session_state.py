"""세션 상태: 사용자가 한 말, 도는 작업자, 턴 끝의 저장소 상태. 표는 `HookRules.json` 의 `_turnEnd` 다.

문서에 적어도 지켜지지 않던 일 셋을 기억이 아니라 사실로 알린다(2026-11-23 ~ 12-25 사용자 글 1,109 개에서 센 지적, 2026-12-13 문서 개편 앞 → 뒤):
합친 워크트리를 안 지움 8 → 8, 빈 작업자 자리를 안 채움 13 → 11, 시킨 일을 잊음 12 → 14. 셋 다 "그 상태가 되면 한다" 꼴이라 상태를 보여 주는 것이 없으면 잊는다.
도구 호출(PreToolUse)은 작업자가 새 워크트리에 처음 손댈 때만 이 모듈을 들인다(pathlib 을 들이는 값이 든다). 상태 폴더는 `hook_policy.main` 이 만든다.
"""

from __future__ import annotations

import hashlib
import json
import re
import sys
import time
from pathlib import Path

WORKER_LIFETIME_SECONDS = 24 * 3600.0   # 끝 사건 없이 죽은 작업자의 표지를 세지 않는 시간


def _file_stem(kind: str, session_id: str) -> str:
    return f"{kind}-" + "".join(char if char.isalnum() else "_" for char in session_id)


def _strip_harness_elements(text: str, tags: list) -> str:
    """Claude Code 가 사용자 글 앞에 붙이는 요소(@p tags: 작업 알림 · 명령 출력 · IDE 가 연 파일)를 떼고 남은 사람 말.
    `<` 로 시작해도 그 이름이 아니면 사람 말이다(`<WaitUntil> gave up 이 또 나와`)."""
    element = re.compile(r"\s*<(" + "|".join(re.escape(tag) for tag in tags) + r")\b[^>]*>.*?(?:</\1>|\Z)", re.DOTALL)
    found = element.match(text)
    while found:
        text = text[found.end():]
        found = element.match(text)
    return text.strip()


class PromptHistory:
    """사용자가 이 세션에서 한 말을 줄마다 적는다. 자동 요약은 대화에만 있던 지시를 지우므로 요약 뒤 시작 글로 다시 넣는다."""

    def __init__(self, state_dir: str, session_id: str) -> None:
        self._path = Path(state_dir) / (_file_stem("prompts", session_id) + ".jsonl")

    def add(self, text: str, limit: int, harness_tags: list) -> None:
        text = _strip_harness_elements(text, harness_tags)
        if text:
            with self._path.open("a", encoding="utf-8") as stream:
                stream.write(json.dumps([time.strftime("%m-%d %H:%M"), text[:limit]], ensure_ascii=False) + "\n")

    def format_recent(self, budget: int) -> tuple[int, str]:
        """(적힌 수, 최근 것부터 @p budget 자까지 고른 뒤 오래된 차례로 적은 글)."""
        entries = []
        try:
            with self._path.open(encoding="utf-8") as stream:
                for line in stream:   # `splitlines` 는 사용자 글에 그대로 적히는 U+2028 · U+2029 · U+0085 에서도 나눠 그 줄을 읽지 못한다
                    try:
                        stamp, text = json.loads(line)
                    except (ValueError, TypeError):
                        continue   # 쓰다가 끊긴 줄이다
                    entries.append(f"- {stamp} {text}")
        except FileNotFoundError:
            return 0, ""
        chosen = []
        for entry in reversed(entries):
            if budget < len(entry):
                break
            budget -= len(entry) + 1
            chosen.append(entry)
        return len(entries), "\n".join(reversed(chosen))


def _read_worker_markers(folder: Path, prefix: str) -> list[dict]:
    oldest, markers = time.time() - WORKER_LIFETIME_SECONDS, []
    for path in folder.glob(prefix + "*"):
        try:
            if path.stat().st_mtime < oldest:
                continue
            text = path.read_text(encoding="utf-8")
        except FileNotFoundError:
            continue   # 세는 사이에 끝난 작업자다
        try:
            markers.append(json.loads(text))
        except ValueError:
            markers.append({})   # 쓰는 중인 표지다. 수에는 넣는다
    return markers


class WorkerTracker:
    """도는 고치는 작업자마다 표지 파일 하나(에이전트 종류, 지시문에 적힌 경로와 실제로 손댄 워크트리). 시작 · 끝 사건이 따로 와도 서로의 값을 덮지 않는다.
    끝나면 손댄 워크트리마다 끝남 기록을 남기고, 누가 다시 쓰면 지운다."""

    def __init__(self, state_dir: str, session_id: str) -> None:
        self._folder = Path(state_dir)
        self._prefix = _file_stem("worker", session_id) + "-"

    def _path(self, agent_id: str) -> Path:
        return self._folder / (self._prefix + "".join(char if char.isalnum() else "_" for char in agent_id))

    def start(self, agent_id: str, agent_type: str, paths: list) -> None:
        """시작했거나 새 워크트리에 손댔다. @p paths 는 지금까지의 모든 경로다."""
        self._path(agent_id).write_text(json.dumps({"type": agent_type, "paths": paths}, ensure_ascii=False), encoding="utf-8")
        for path in paths:
            self._finished_path(path).unlink(missing_ok=True)

    def stop(self, agent_id: str, worktree_roots: list) -> None:
        for root in worktree_roots:
            self._finished_path(root).write_text(root.lower(), encoding="utf-8")
        self._path(agent_id).unlink(missing_ok=True)

    def _finished_path(self, path: str) -> Path:
        return self._folder / ("finished-" + hashlib.sha1(path.rstrip("/").lower().encode("utf-8")).hexdigest())

    def list_running(self) -> list[dict]:
        """이 세션에서 도는 작업자의 표지."""
        return _read_worker_markers(self._folder, self._prefix)


def _list_finished_worktree_roots(state_dir: str) -> set[str]:
    """손댄 작업자가 끝났고 그 뒤 다시 쓴 작업자가 없는 워크트리의 경로(소문자)."""
    roots = set()
    for path in Path(state_dir).glob("finished-*"):
        try:
            roots.add(path.read_text(encoding="utf-8"))
        except FileNotFoundError:
            continue   # 읽는 사이에 다시 쓰기 시작한 작업자가 지웠다
    return roots


def _list_worker_paths(state_dir: str) -> list[str]:
    """도는 작업자들이 지시문으로 받았거나 손댄 경로(소문자). 다른 세션의 작업자가 쓰는 워크트리도 지우라고 알리면 안 되므로 모든 세션의 표지를 본다."""
    return sorted({path.lower() for marker in _read_worker_markers(Path(state_dir), "worker-") for path in marker.get("paths", [])})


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


def _has_own_commit(git_folder: Path, branch: str) -> bool:
    """이 갈래에서 커밋을 만든 적이 있는가. 갓 만든 갈래와 빨리감기로 main 을 받기만 한 갈래도 통합 갈래의 조상이라 "합쳐진" 것으로 보인다.
    커밋 그래프로는 가르지 못해(빨리감기로 합쳐진 갈래의 제 커밋도 통합 갈래의 첫 부모 줄에 있다) reflog 에서 커밋을 만든 줄을 찾는다. reflog 가 없으면 모르는 것이라 거짓이다."""
    try:
        with (git_folder / "logs" / "refs" / "heads" / branch).open(encoding="utf-8", errors="replace") as stream:
            messages = [line.partition("\t")[2] for line in stream]
    except FileNotFoundError:
        return False
    return any(message.startswith(("commit", "cherry-pick", "revert")) or ": Merge made by " in message for message in messages)


def list_merged_worktree_roots(folder: str, rules: dict) -> list[list[str]]:
    """통합 갈래에 합쳐졌고 제 커밋이 있는 워크트리의 [갈래, 경로, sha, 합쳐진 통합 갈래]. 문맥 상태(JSON)에 두는 값이라 list 다."""
    sys.path.append(str(Path(__file__).resolve().parents[2] / "Scripts"))   # 훅은 -I 로 떠서 저장소 폴더가 sys.path 에 없다
    from common.git import run_git, run_git_or_raise   # 물려받은 GIT_DIR 을 떼는 입구는 Scripts 의 한 곳
    worktrees, path, main_path = [], "", ""
    for line in run_git_or_raise(["worktree", "list", "--porcelain"], cwd=Path(folder)).splitlines():
        key, _, value = line.partition(" ")
        if key == "worktree":
            path = value
            main_path = main_path or value   # 첫 줄이 메인 작업 폴더다. HEAD 가 떨어져 있으면 branch 줄이 없어 차례로는 가르지 못한다
        elif key == "branch" and path != main_path:
            worktrees.append((value.removeprefix("refs/heads/"), path))
    keep = re.compile(rules["keepBranch"])
    candidates = [(branch, path) for branch, path in worktrees if not keep.search(branch)]
    if not candidates:
        return []
    merged: dict[str, tuple[str, str]] = {}
    for target in rules["integrationBranches"]:
        result = run_git(["for-each-ref", f"--merged={target}", "--format=%(refname:short) %(objectname)", "refs/heads"], cwd=Path(folder))
        if result.return_code == 0:   # 아니면 그 통합 갈래가 아직 없다
            for line in result.stdout.splitlines():
                branch, sha = line.split(" ", 1)
                merged.setdefault(branch, (sha, target))
    git_folder = _find_git_folder(folder)
    return [[branch, path, *merged[branch]] for branch, path in candidates if branch in merged and _has_own_commit(git_folder, branch)]


def _name_worktree(entry: list) -> str:
    return f"worktree:{entry[0]}@{entry[2]}"


def pick_leftover_worktree_roots(merged: list, state_dir: str, known: set) -> list:
    """@p merged(`list_merged_worktree_roots`) 가운데 이 문맥에 아직 알리지 않았고, 손댄 작업자가 끝났다는 기록이 있고, 도는 작업자의 경로에 없는 것.
    작업자는 단계마다 커밋해 단계 사이에 트리가 깨끗하므로 깨끗하다는 것으로는 쓰는 중인지 가르지 못한다. 누가 썼는지 모르는 워크트리는 알리지 않는다: 도는 작업자의 것을
    지우게 하는 쪽이 남은 것을 놓치는 쪽보다 해롭다. 경로는 앞머리로 견준다(지시문의 `…/fix에서` 처럼 조사가 붙은 경로도 그 폴더로 본다)."""
    finished, busy_paths = _list_finished_worktree_roots(state_dir), _list_worker_paths(state_dir)
    folders = [(entry, entry[1].replace("\\", "/").lower()) for entry in merged if _name_worktree(entry) not in known]
    return [entry for entry, folder in folders if folder in finished and not any(busy.startswith(folder) for busy in busy_paths)]


def describe_leftover_worktree_roots(leftover: list, rules: dict, known: set) -> str | None:
    """@p leftover(`pick_leftover_worktree_roots`)를 알리는 글. 알린 것은 @p known 에 적어 문맥마다 한 번만 알린다."""
    if not leftover:
        return None
    known.update(_name_worktree(entry) for entry in leftover)
    limit = rules["shownWorktrees"]
    shown = ", ".join(f"{branch}({path}, {target} 에 합쳐짐)" for branch, path, _, target in leftover[:limit]) + (f" 외 {len(leftover) - limit} 개" if len(leftover) > limit else "")
    return (f"통합 갈래에 합쳐졌고 쓰던 작업자가 멈춘 워크트리 {len(leftover)} 개가 남아 있다: {shown}. 작업자가 끝났다고 보고한 갈래만 `git worktree remove <경로>` 와 `git branch -d <갈래>` 로 지운다"
            "(멈춘 작업자를 다시 깨워 이을 일이 남았으면 둔다. `branch -d` 는 그 갈래가 합쳐진 통합 갈래의 워크트리에서 돌려야 받는다). 끝났는지 모르는 곳은 두고 까닭을 적는다")


def is_refill_paused(root: str, rules: dict) -> bool:
    """docs/NEXT.md 에 새 작업자를 띄우지 않는다는 세션 지시가 있는가."""
    try:
        with open(f"{root}/docs/NEXT.md", encoding="utf-8") as stream:
            return re.search(rules["refillPausedPattern"], stream.read()) is not None
    except OSError:
        return False


def describe_fewer_workers(workers: list, last_running: int | None, worker_limit: int) -> str | None:
    """고치는 작업자(@p workers, `WorkerTracker.list_running`)가 지난 턴 끝보다 줄었을 때 알리는 글. 상한과 견주지 않는다: 사용자가 그 세션에만 올린 상한은 표가 아니라
    NEXT 에 있어, 표 값 아래일 때만 알리면 그 세션에서는 알림이 나오지 않는다."""
    if last_running is None or len(workers) >= last_running:
        return None
    counts: dict[str, int] = {}
    for worker in workers:
        counts[worker.get("type", "?")] = counts.get(worker.get("type", "?"), 0) + 1
    running = " · ".join(f"{name} {count}" for name, count in sorted(counts.items())) or "없음"
    return (f"고치는 작업자가 {last_running} → {len(workers)} 명으로 줄었다(도는 것: {running}. 표 상한 {worker_limit}, 이 세션에만 쓰는 상한은 docs/NEXT.md \"00. 진행 중인 물결\")."
            " 끝난 갈래는 이름을 적어 병합 담당에게 알려 합치게 한다. 병합 담당은 동시에 하나이고, 묶음(병합 · 검증 · push)이 끝나면 인계 파일을 받아 새로 띄운다. 묶음 도중에는 `LT-wt/notes/merge-queue.md` 에 갈래 한 줄을 더하고, `SendMessage` 는 멈춘 담당을 깨울 때만 쓴다."
            " 상한 아래면 docs/NEXT.md 에서 지금 띄울 수 있는 줄을 이 턴에 띄우고(다른 갈래와 파일이 겹치는 것은 미룰 까닭이 아니다), 띄울 것이 없으면 까닭을 한 줄로 적는다")
