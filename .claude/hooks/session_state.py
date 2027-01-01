"""세션 상태: 사용자가 한 말, 도는 작업자, 턴 끝의 저장소 상태. 표는 `HookRules.json` 의 `_turnEnd` 다.

문서에 적어도 지켜지지 않던 일 셋을 기억이 아니라 사실로 알린다(2026-11-23 ~ 12-25 사용자 글 1,109 개에서 센 지적, 2026-12-13 문서 개편 앞 → 뒤):
합친 워크트리를 안 지움 8 → 8, 빈 작업자 자리를 안 채움 13 → 11, 시킨 일을 잊음 12 → 14. 셋 다 "그 상태가 되면 한다" 꼴이라 상태를 보여 주는 것이 없으면 잊는다.
도구 호출(PreToolUse)은 작업자가 새 워크트리에 처음 손댈 때만 이 모듈을 들인다(pathlib 을 들이는 값이 든다). 상태 폴더는 `hook_policy.main` 이 만든다.

명령으로 돌리면 사용자가 한 말의 처리를 표시한다: py -3 .claude/hooks/session_state.py <세션 id> 3=next 4=done 5=none
"""

from __future__ import annotations

import hashlib
import json
import re
import sys
import time
from pathlib import Path

WORKER_LIFETIME_SECONDS = 24 * 3600.0   # 끝 사건 없이 죽은 작업자의 표지를 세지 않는 시간
NEXT_DOCUMENT = "docs/NEXT.md"
PROMPT_RESULTS = ("next", "done", "none")   # 사용자가 한 말의 처리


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
    """사용자가 이 세션에서 한 말과 그 처리. 줄마다 JSON 하나를 덧붙이기만 한다: `[적은 시각(초), 글]` 은 말이고 번호는 나온 차례(1 부터), `{"marked": [번호]}` 는 처리를 표시한 말,
    `{"reminded": [번호]}` 는 턴 끝에 한 번 돌려보낸 말이다. 시각이 글자(`12-25 10:00`)인 말은 표시가 생기기 전 것이라 처리를 묻지 않는다.
    자동 요약은 대화에만 있던 지시를 지우므로 요약 뒤 시작 글로 말을 다시 넣는다."""

    def __init__(self, state_dir: str, session_id: str) -> None:
        self._session_id = session_id
        self._path = Path(state_dir) / (_file_stem("prompts", session_id) + ".jsonl")

    def _append(self, entry: list | dict) -> None:
        with self._path.open("a", encoding="utf-8") as stream:
            stream.write(json.dumps(entry, ensure_ascii=False) + "\n")

    def _read(self) -> tuple[list, set, set]:
        """(말 [시각, 글] 의 목록, 표시한 번호, 돌려보낸 번호)."""
        prompts, marked, reminded = [], set(), set()
        try:
            with self._path.open(encoding="utf-8") as stream:
                for line in stream:   # `splitlines` 는 사용자 글에 그대로 적히는 U+2028 · U+2029 · U+0085 에서도 나눠 그 줄을 읽지 못한다
                    try:
                        entry = json.loads(line)
                    except ValueError:
                        continue   # 쓰다가 끊긴 줄이다
                    if isinstance(entry, dict):
                        marked.update(entry.get("marked", []))
                        reminded.update(entry.get("reminded", []))
                    else:
                        prompts.append(entry)
        except FileNotFoundError:
            pass
        return prompts, marked, reminded

    def add(self, text: str, limit: int, harness_tags: list) -> int | None:
        """적은 말의 번호. 사람 말이 없으면 None 이다."""
        text = _strip_harness_elements(text, harness_tags)
        if not text:
            return None
        self._append([time.time(), text[:limit]])
        return len(self._read()[0])

    def format_mark_command(self, numbers: list) -> str:
        script = str(Path(__file__).resolve()).replace("\\", "/")
        return f"`py -3 {script} {self._session_id} " + " ".join(f"{number}=next" for number in numbers) + "` (번호마다 next: docs/NEXT.md 에 적은 뒤 · done: 이 턴에 끝냄 · none: 질문 · 잡담이라 할 일 없음)"

    def describe_unmarked(self, shown_letters: int) -> str | None:
        """처리를 표시하지 않은 말을 알리는 글. 말마다 한 번만 알린다: 되풀이하면 턴을 끝낼 수 없다."""
        prompts, marked, reminded = self._read()
        numbers = [number for number, (stamp, _) in enumerate(prompts, 1) if not isinstance(stamp, str) and number not in marked and number not in reminded]
        if not numbers:
            return None
        self._append({"reminded": numbers})
        shown = "\n".join(f"{number}. {prompts[number - 1][1][:shown_letters]}" for number in numbers)
        return f"사용자가 한 말 {len(numbers)} 개의 처리가 표시되지 않았다. 남은 일은 docs/NEXT.md 에 적고 한 번에 표시한다: {self.format_mark_command(numbers)}\n{shown}"

    def mark(self, results: dict, folder: str) -> list[str]:
        """@p results(번호 → `next` · `done` · `none`)를 적고, 받지 않은 것의 까닭을 돌려준다. `next` 는 그 말 뒤에 저장소 @p folder 의 docs/NEXT.md 에 적은 것이 있어야 받는다."""
        prompts, _, _ = self._read()
        known = {number: result for number, result in results.items() if 1 <= number <= len(prompts) and not isinstance(prompts[number - 1][0], str)}
        problems = [f"{number} 번 말은 장부에 없다" for number in results if number not in known]
        asked_times = {number: int(prompts[number - 1][0]) for number, result in known.items() if result == "next"}
        written_time = _find_last_next_write(folder, min(asked_times.values())) if asked_times else 0
        unwritten = [number for number, asked in asked_times.items() if written_time < asked]
        problems += [f"{number} 번 말 뒤에 docs/NEXT.md 에 더하거나 고친 줄이 없다(모든 갈래의 커밋과 워크트리를 봤다). 적은 뒤 다시 표시한다" for number in unwritten]
        accepted = [number for number in known if number not in unwritten]
        if accepted:
            self._append({"marked": accepted})
        return problems

    def format_recent(self, budget: int) -> tuple[int, str]:
        """(적힌 수, 최근 것부터 @p budget 자까지 고른 뒤 오래된 차례로 적은 글)."""
        prompts, _, _ = self._read()
        entries = [f"- {stamp if isinstance(stamp, str) else time.strftime('%m-%d %H:%M', time.localtime(stamp))} {text}" for stamp, text in prompts]
        chosen = []
        for entry in reversed(entries):
            if budget < len(entry):
                break
            budget -= len(entry) + 1
            chosen.append(entry)
        return len(entries), "\n".join(reversed(chosen))


def _add_scripts_to_path() -> None:
    """훅은 -I 로 떠서 저장소 폴더가 sys.path 에 없다. 물려받은 GIT_DIR 을 떼는 git 입구는 Scripts 의 `common.git` 한 곳이다."""
    sys.path.append(str(Path(__file__).resolve().parents[2] / "Scripts"))


def _has_added_line(numstat: str) -> bool:
    """`--numstat` 한 줄(`더한 수<TAB>지운 수<TAB>경로`)에 더한 줄이 있는가. 끝난 줄을 지우기만 한 것은 지시를 적은 것이 아니다."""
    return numstat.partition("\t")[0] not in ("", "0")


def _find_last_next_write(folder: str, since: int) -> int:
    """@p since(초) 뒤에 docs/NEXT.md 의 줄을 더하거나 고친 마지막 시각. 없으면 0. 모든 갈래의 커밋과 모든 워크트리의 커밋 전 내용을 본다.
    커밋은 작성 시각으로 본다: 옛 커밋을 cherry-pick · rebase 로 옮기면 커밋 시각만 새것이 된다."""
    _add_scripts_to_path()
    from common.git import list_worktrees, run_git_or_raise
    root, times = Path(folder), [0]
    worktrees = list_worktrees(root)
    heads = [fields["HEAD"] for fields in worktrees if "detached" in fields]   # `--all` 은 갈래와 이 폴더의 HEAD 만 본다
    log = run_git_or_raise(["log", "--all", *heads, f"--since=@{since}", "--format=%x00%at", "--numstat", "--", NEXT_DOCUMENT], cwd=root)
    for block in log.split("\0")[1:]:
        author_time, _, numstat = block.partition("\n")
        if _has_added_line(numstat.strip()):
            times.append(int(author_time))
    for fields in worktrees:
        path = Path(fields["worktree"]) / NEXT_DOCUMENT
        written = int(path.stat().st_mtime) if path.is_file() else 0
        if written >= since and _has_added_line(run_git_or_raise(["diff", "HEAD", "--numstat", "--", NEXT_DOCUMENT], cwd=Path(fields["worktree"]))):
            times.append(written)
    return max(times)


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


def list_worker_paths(state_dir: str) -> list[str]:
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


def has_own_commit(git_folder: Path, branch: str) -> bool:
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
    _add_scripts_to_path()
    from common.git import list_worktrees, run_git
    worktrees = [(fields["branch"].removeprefix("refs/heads/"), fields["worktree"])
                 for fields in list_worktrees(Path(folder))[1:] if "branch" in fields]   # 첫 항목이 메인 작업 폴더다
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
    return [[branch, path, *merged[branch]] for branch, path in candidates if branch in merged and has_own_commit(git_folder, branch)]


def _name_worktree(entry: list) -> str:
    return f"worktree:{entry[0]}@{entry[2]}"


def pick_leftover_worktree_roots(merged: list, state_dir: str, known: set) -> list:
    """@p merged(`list_merged_worktree_roots`) 가운데 이 문맥에 아직 알리지 않았고, 손댄 작업자가 끝났다는 기록이 있고, 도는 작업자의 경로에 없는 것.
    작업자는 단계마다 커밋해 단계 사이에 트리가 깨끗하므로 깨끗하다는 것으로는 쓰는 중인지 가르지 못한다. 누가 썼는지 모르는 워크트리는 알리지 않는다: 도는 작업자의 것을
    지우게 하는 쪽이 남은 것을 놓치는 쪽보다 해롭다. 경로는 앞머리로 견준다(지시문의 `…/fix에서` 처럼 조사가 붙은 경로도 그 폴더로 본다)."""
    finished, busy_paths = _list_finished_worktree_roots(state_dir), list_worker_paths(state_dir)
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
        with open(f"{root}/{NEXT_DOCUMENT}", encoding="utf-8") as stream:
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


def main(arguments: list) -> int:
    from hook_policy import PROJECT_ROOT, STATE_DIR
    pairs = [argument.partition("=")[::2] for argument in arguments[1:]]
    if not pairs or any(not number.isdecimal() or result not in PROMPT_RESULTS for number, result in pairs):
        sys.stderr.write(f"쓰는 법: session_state.py <세션 id> <번호>=<{'|'.join(PROMPT_RESULTS)}> ...\n")
        return 2
    problems = PromptHistory(STATE_DIR, arguments[0]).mark({int(number): result for number, result in pairs}, PROJECT_ROOT)
    sys.stderr.write("".join(problem + "\n" for problem in problems))
    return 1 if problems else 0


if __name__ == "__main__":
    sys.stderr.reconfigure(encoding="utf-8")   # 한국어 Windows 의 파이프 기본은 cp949 다
    sys.exit(main(sys.argv[1:]))
