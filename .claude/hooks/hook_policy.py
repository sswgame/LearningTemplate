"""Claude Code 훅의 판정. 진입점 `hook_entry.py` 가 `main` 을 부르고, 규칙은 `HookRules.json` 에 있다.

- PreToolUse: 안전 규칙(`_refuse`)에 걸린 호출을 거절하고, 처음 닿은 경로 · 명령의 규칙 문서와 스킬(`_advise`)을 결과 옆에 알린다. 알림은 호출을 막지 않는다.
  Agent 호출은 작업 종류 표(`_agentPrompt`)로 보고, 지시문에 적힌 경로의 문서를 골라 그 작업자가 시작할 때 넣을 쪽지로 둔다.
- SubagentStart: 공통 글(`_subagentStart`)과 그 쪽지를 넣는다. 입력에 지시문이 없어 쪽지로 잇는다. 고치는 작업자는 SubagentStop 까지 도는 수에 든다.
- PreCompact: 알린 기록을 지운다. 요약된 문맥에는 문서 본문이 없다.
- UserPromptSubmit: 사용자가 한 말을 장부에 적고 그 번호와 처리를 표시할 명령을 알린다. SessionStart(compact): 요약이 지운 것을 다시 넣는다. 메인 세션에는 그 말, 하위 에이전트에는 시작 글이다.
- Stop: 마지막 답(`_reply`)과 턴 끝의 사실(`_turnEnd`: 합쳐졌는데 남은 워크트리 · 줄어든 작업자 수), 처리를 표시하지 않은 사용자 말을 본다. 장부는 `session_state.py` 다.

막는 것은 되돌릴 수 없거나 다른 작업에 해가 되는 일뿐이다. 품질 규칙은 pre-commit 린트 · commit-msg · pre-push 가 본다. 2026-12-25 까지 "먼저 읽어라" 를 거절로
강제했더니 호출 643,083 건 가운데 14,631 건이 거절됐고 그 대부분이 다시 부르는 왕복이었다.
경로별 규칙 문서를 `.claude/rules` 의 `paths` 로 두지 않는 까닭: 그 규칙은 세션을 시작한 폴더 안의 파일에만 실리고 형제 워크트리의 파일에는 실리지 않는다
(code.claude.com/docs/en/memory "Path-specific rules"). 작업자는 모두 형제 워크트리에서 고친다.

훅 계약(code.claude.com/docs/en/hooks): 종료 코드 0 과 JSON 객체 하나로 답한다. 0 · 2 가 아닌 종료 코드는 `onFailure: block` 을 건 PreToolUse 만 호출을 막는다.
`additionalContext` 만 내면 권한 확인은 평소대로 돈다.

도구 호출마다 새 프로세스라 re · json 을 들이는 값이 파이썬 기동만큼 든다. 도구 사건은 내장 모듈(_sre · _json · marshal)과 규칙 캐시만 쓴다.
경로도 pathlib 이 아니라 `os.path` 로 다룬다: pathlib 을 들이면 호출마다 5~6 ms 가 더 든다(2026-12-25, 빈 파이썬 36 ms 대 41~42 ms, 40 번 잰 최솟값 두 번).
"""

from __future__ import annotations

import _json
import _sre
import marshal
import os
import sys
import time

from shell_command import parse_shell, resolve_path

TYPE_CHECKING = False   # typing 을 들이지 않는다. 형식 검사기는 이 이름을 참으로 본다
if TYPE_CHECKING:
    import re
    from types import ModuleType


def find_state_dir() -> str:
    """사용자마다 한 폴더다. POSIX 의 임시 폴더(/tmp)는 여러 사용자가 함께 써서 이름에 uid 를 넣는다(Windows 의 %TEMP% 는 사용자별이다).
    tempfile.gettempdir() 와 같은 환경 변수 차례다. tempfile 은 shutil · random 까지 들인다."""
    folder = os.path.abspath(next((os.environ[name] for name in ("TMPDIR", "TEMP", "TMP") if os.environ.get(name)), "/tmp"))
    return os.path.join(folder, "claude-hook-policy" + (f"-{os.getuid()}" if hasattr(os, "getuid") else ""))


STATE_DIR = find_state_dir()
HOOK_DIR = os.path.dirname(os.path.abspath(__file__))
RULES_PATH = os.path.join(HOOK_DIR, "HookRules.json")
# git 밖 실험 설정 `{"disableRule": "<알림 이름>"}`. 알림 하나를 끄고 견줄 때 사람이 손으로 만든다. 거절 규칙은 끌 수 없다.
LOCAL_RULES_PATH = os.path.join(HOOK_DIR, "HookRules.local.json")
PROJECT_ROOT = os.path.dirname(os.path.dirname(HOOK_DIR))
SHELL_TOOLS = ("Bash", "PowerShell", "Monitor")
WRITE_TOOLS = ("Edit", "Write", "NotebookEdit")
REGEX_KEYS = ("shell", "directory", "path", "exceptPath", "pattern", "debugger")
PATH_IN_PROMPT = r"[\w.:\\/*-]*[\w*][\\/][\w.\\/*-]*"
DOCUMENT_PATH = r"/docs/agents/(\w+)\.md$"
SKILL_PATH = r"/skills/([\w-]+)/SKILL\.md$"
GRAPH_COMMAND = r"(?m)^\S*codegraph (?:query|explore|context|node|callers|callees|impact|files)\b"
START_CONTEXT_LIFETIME_SECONDS = 600.0   # 띄우지 못한 작업자의 쪽지를 다음 작업자가 받지 않게 버리는 시간


class JsonDefaults:
    """`_json.make_scanner` 가 읽는 칸. json.loads 의 기본값과 같다."""
    strict = True
    object_hook = None
    object_pairs_hook = None
    array_hook = None
    parse_float = float
    parse_int = int
    parse_constant = float


SCAN_JSON = _json.make_scanner(JsonDefaults())


def make_state_dir() -> None:
    """상태 폴더(사용자 지시 장부 · 규칙 캐시 · 문맥 상태)를 이 사용자만 읽고 쓰게 만든다. 훅 프로세스마다 `main` 이 한 번 부르고, 쓰는 곳은 따로 만들지 않는다.
    다른 사용자가 같은 이름으로 먼저 만들어 둔 폴더면 멈춘다: 그 사용자가 장부를 읽고 "사용자가 한 말" 과 규칙 캐시를 끼워 넣을 수 있다."""
    os.makedirs(STATE_DIR, mode=0o700, exist_ok=True)
    if hasattr(os, "getuid") and os.stat(STATE_DIR).st_uid != os.getuid():
        raise PermissionError(f"상태 폴더 {STATE_DIR} 의 임자가 다른 사용자다")


def parse_json(text: str) -> object:
    """json 패키지 없이 값 하나를 읽는다. 뒤에 붙은 글은 보지 않는다."""
    try:
        return SCAN_JSON(text.lstrip(" \t\r\n"), 0)[0]
    except StopIteration as error:
        raise ValueError("JSON 값이 없다") from error


def dump_json(value: object) -> str:
    """json.dumps(ensure_ascii=False) 와 같은 값을 쓴다."""
    if isinstance(value, str):
        return _json.encode_basestring(value)
    if value is None or isinstance(value, bool):
        return {None: "null", True: "true", False: "false"}[value]
    if isinstance(value, (int, float)):
        return repr(value)
    if isinstance(value, dict):
        return "{" + ",".join(f"{_json.encode_basestring(str(key))}:{dump_json(item)}" for key, item in value.items()) + "}"
    return "[" + ",".join(dump_json(item) for item in value) + "]"


class RuleTable:
    """규칙 표와 정규식(_sre.compile 인자)을 marshal 캐시에서 읽는다. 이 파일 · 표의 mtime · 크기나 파이썬 판이 바뀌면 다시 짓는다."""

    def __init__(self) -> None:
        cache_path = self.cache_path()
        cache = self.read_cache(cache_path)
        if cache is None:
            cache = self.build_cache()
            self.write_cache(cache_path, cache)
        self.table = cache["table"]
        self._sre_arguments = cache["patterns"]
        self._compiled = {}

    @staticmethod
    def cache_path() -> str:
        """저장소(워크트리)마다 한 파일이다."""
        return os.path.join(STATE_DIR, "rules-" + "".join(char if char.isalnum() else "_" for char in HOOK_DIR) + ".marshal")

    @staticmethod
    def file_stat(path: str) -> tuple:
        try:
            status = os.stat(path)
        except FileNotFoundError:
            return (path, 0, 0)   # 나중에 생기면 캐시가 낡은 것으로 판정된다(LOCAL_RULES_PATH)
        return (path, status.st_mtime_ns, status.st_size)

    @classmethod
    def read_cache(cls, cache_path: str) -> dict | None:
        try:
            with open(cache_path, "rb") as stream:
                cache = marshal.loads(stream.read())
            if cache["version"] == sys.version and all(cls.file_stat(stat[0]) == stat for stat in cache["stats"]):
                return cache
        except (OSError, ValueError, EOFError, TypeError, KeyError):
            pass   # 없거나 반쯤 쓴 캐시는 다시 짓는다
        return None

    @staticmethod
    def write_cache(cache_path: str, cache: dict) -> None:
        temporary = f"{cache_path}.{os.getpid()}"
        with open(temporary, "wb") as stream:
            stream.write(marshal.dumps(cache))
        try:
            os.replace(temporary, cache_path)
        except OSError:
            os.remove(temporary)   # 다른 훅이 읽는 중이다. 다음 호출이 다시 짓는다

    @staticmethod
    def read_local_override(json: ModuleType, table: dict) -> str:
        """실험 설정이 끄는 알림 이름. 꼴이 틀렸거나 없는 이름 · 거절 규칙이면 ValueError 로 멈춘다(main 이 PreToolUse 를 모두 거절한다)."""
        try:
            with open(LOCAL_RULES_PATH, encoding="utf-8-sig") as stream:   # PowerShell 의 `>` 는 BOM 을 붙인다
                override = json.load(stream)
        except (OSError, ValueError) as error:
            raise ValueError(f"{LOCAL_RULES_PATH} 를 읽지 못한다({error})") from error
        name = override.get("disableRule") if isinstance(override, dict) and set(override) == {"disableRule"} else None
        if not isinstance(name, str):
            raise ValueError(f'{LOCAL_RULES_PATH} 의 꼴은 {{"disableRule": "<알림 이름>"}} 하나다')
        if name in [rule["name"] for rule in table["_refuse"]]:
            raise ValueError(f"{LOCAL_RULES_PATH} 가 끄려는 {name} 은 거절 규칙이라 끌 수 없다")
        if name not in [entry["name"] for entry in table["_advise"]]:
            raise ValueError(f"{LOCAL_RULES_PATH} 가 끄려는 알림 {name} 이 HookRules.json 에 없다")
        return name

    @classmethod
    def build_cache(cls) -> dict:
        import json
        import re
        stats = [cls.file_stat(os.path.abspath(__file__)), cls.file_stat(RULES_PATH), cls.file_stat(LOCAL_RULES_PATH)]
        with open(RULES_PATH, encoding="utf-8") as stream:
            table = json.load(stream)
        if stats[2][1]:
            disabled = cls.read_local_override(json, table)
            table["_advise"] = [entry for entry in table["_advise"] if entry["name"] != disabled]
            table["_localDisabledRule"] = disabled
        patterns = {PATH_IN_PROMPT, DOCUMENT_PATH, SKILL_PATH, GRAPH_COMMAND}
        patterns |= {entry[name] for entry in table["_refuse"] + table["_advise"] for name in REGEX_KEYS if name in entry}
        arguments = {}
        compile_original = _sre.compile

        def record(*call: object) -> re.Pattern:
            # 연산 번호는 int 파생(_NamedIntConstant)이라 marshal 이 못 쓴다
            arguments.setdefault(call[0], tuple([int(op) for op in value] if isinstance(value, list) else value for value in call))
            return compile_original(*call)

        re.purge()   # re 의 캐시에 있던 정규식도 record 를 지나게 한다
        _sre.compile = record
        try:
            for pattern in patterns:
                re.compile(pattern)
        finally:
            _sre.compile = compile_original
        missing = patterns - arguments.keys()
        if missing:
            raise RuntimeError(f"_sre.compile 을 지나지 않은 정규식: {sorted(missing)}")
        return {"version": sys.version, "stats": stats, "table": table, "patterns": arguments}

    def regex(self, pattern: str) -> re.Pattern:
        compiled = self._compiled.get(pattern)
        if compiled is None:
            compiled = self._compiled[pattern] = _sre.compile(*self._sre_arguments[pattern])
        return compiled


class ContextState:
    """한 문맥(세션이나 하위 에이전트)에 이미 있는 문서 · 스킬 · 도구 이름 · 알린 사실과, 시작할 때 받은 쪽지(문서 · 스킬 이름과 지시문의 경로), 이 작업자가 손댄 워크트리, 지난 턴 끝에 돌던 작업자 수와
    그때 git 에서 읽은 합쳐진 워크트리. 임시 폴더의 JSON 파일 하나다."""

    def __init__(self, key: str) -> None:
        self._path = os.path.join(STATE_DIR, "".join(char if char.isalnum() or char in "_.-" else "_" for char in key) + ".json")
        try:
            with open(self._path, encoding="utf-8") as stream:
                state = parse_json(stream.read())
        except (OSError, ValueError):
            state = {}
        self.known = set(state.get("known", []))
        self.start_names = state.get("startNames")
        self.start_paths = state.get("startPaths", [])
        self.worktree_roots = state.get("worktreeRoots", [])
        self.worker_count = state.get("workerCount")
        self.turn_end_stat = state.get("turnEndStat")
        self.merged_worktree_roots = state.get("mergedWorktreeRoots", [])

    def save(self) -> None:
        with open(self._path, "w", encoding="utf-8") as stream:
            stream.write(dump_json({"known": sorted(self.known), "startNames": self.start_names, "startPaths": self.start_paths, "worktreeRoots": self.worktree_roots, "workerCount": self.worker_count,
                                    "turnEndStat": self.turn_end_stat, "mergedWorktreeRoots": self.merged_worktree_roots}))


class AgentStartContext:
    """Agent 호출이 고른 문서 · 스킬과 지시문의 경로를 SubagentStart 까지 나르는 쪽지. 두 입력을 잇는 id 가 없어 같은 세션 · 같은 에이전트 종류끼리 온 차례로 받는다.
    shortcut: 같은 종류를 한꺼번에 띄우면 쪽지가 서로 바뀔 수 있다(워크트리는 `_record_used_worktree_roots` 가 실제로 손댄 곳으로 바로잡는다), SubagentStart 입력에 Agent 호출의 id 가 생기면 그것으로 잇는다."""

    @staticmethod
    def _prefix(session_id: str, agent_type: str) -> str:
        return "start-" + "".join(char if char.isalnum() else "_" for char in f"{session_id}-{agent_type}") + "-"

    @classmethod
    def leave(cls, session_id: str, agent_type: str, names: list, paths: list) -> None:
        with open(os.path.join(STATE_DIR, f"{cls._prefix(session_id, agent_type)}{time.time_ns()}-{os.getpid()}"), "w", encoding="utf-8") as stream:
            stream.write(dump_json({"names": names, "paths": paths}))

    @classmethod
    def take(cls, session_id: str, agent_type: str) -> dict:
        prefix = cls._prefix(session_id, agent_type)
        for name in sorted(name for name in os.listdir(STATE_DIR) if name.startswith(prefix)):
            path = os.path.join(STATE_DIR, name)
            try:
                with open(path, encoding="utf-8") as stream:
                    note = parse_json(stream.read())
                os.remove(path)   # 지운 쪽이 임자다
            except (OSError, ValueError):
                continue
            if isinstance(note, dict) and time.time() - int(name[len(prefix):].split("-")[0]) / 1e9 <= START_CONTEXT_LIFETIME_SECONDS:
                return note   # 이름 목록만 적던 옛 판의 쪽지는 버린다
        return {"names": [], "paths": []}


def _find_session_id(payload: dict) -> str:
    """Cursor 는 `conversation_id` 로 준다."""
    return str(payload.get("session_id") or payload.get("conversation_id") or "unknown")


def _normalize_tool_name(payload: dict) -> str:
    """Cursor 가 이 훅을 부를 때 쓰는 이름(`Shell` · `MCP:<도구>`)을 Claude Code 이름으로 바꾼다."""
    name = str(payload.get("tool_name", ""))
    if name == "Shell":
        return "Bash"
    if not name.startswith("MCP:"):
        return name
    name = name[4:].strip()
    if name.startswith("mcp__"):
        return name
    server = payload.get("mcp_server_name") or ("codegraph" if name.startswith("codegraph_") else "mcp-windbg")
    return f"mcp__{name}" if "__" in name else f"mcp__{server}__{name}"


class ToolCall:
    """PreToolUse 입력 하나. 도구마다 다른 인자를 명령 줄 · 읽는 경로 · 쓰는 경로로 바꿔 규칙이 도구 이름을 모르게 한다."""

    def __init__(self, payload: dict) -> None:
        self.tool = _normalize_tool_name(payload)
        self.input = payload.get("tool_input") or {}
        self.agent_id = payload.get("agent_id")
        self.agent_type = payload.get("agent_type")
        self.session_id = _find_session_id(payload)
        self.is_shell = self.tool in SHELL_TOOLS
        self.directory = str(payload.get("cwd") or PROJECT_ROOT)
        self.commands = parse_shell(str(self.input.get("command", "")), self.tool == "PowerShell", self.directory) if self.is_shell else []
        self.lines = "\n".join(command.line() for command in self.commands)
        self.path = str(self.input.get("file_path") or self.input.get("notebook_path") or "")

    def list_written_paths(self) -> list:
        if self.tool in WRITE_TOOLS:
            return [resolve_path(PROJECT_ROOT, self.path)]
        return [path for command in self.commands for path in command.list_writes()]

class RefusalRules:
    """`_refuse` 의 판정. 규칙마다 `kind` 하나이고 종류마다 함수 하나다."""

    def __init__(self, table: RuleTable, call: ToolCall, state: ContextState) -> None:
        self._table = table
        self._call = call
        self._state = state
        self._matchers = {"shell": self._match_shell, "shellRead": self._match_shell_read, "write": self._match_write,
                          "debugger": self._match_debugger}

    def find(self) -> str | None:
        for rule in self._table.table["_refuse"]:
            if rule.get("isOncePerContext") and rule["name"] in self._state.known:   # 되풀이 거절은 왕복만 늘린다
                continue
            if self._matchers[rule["kind"]](rule):
                if rule.get("isOncePerContext"):
                    self._state.known.add(rule["name"])
                return f"[도구 정책 {rule['name']}] {rule['hint']}"
        return None

    def _search(self, pattern: str, text: str) -> bool:
        return self._table.regex(pattern).search(text) is not None

    def _match_path(self, rule: dict, path: str) -> bool:
        return self._search(rule["path"], path) and not ("exceptPath" in rule and self._search(rule["exceptPath"], path))

    def _match_shell(self, rule: dict) -> bool:
        """명령 줄(`SimpleCommand.line`)들에 건다. `directory` 가 있으면 명령마다 보고, 그 실행 폴더나 인자가 거기 있어야 한다."""
        if "directory" not in rule:
            return self._search(rule["shell"], self._call.lines)
        return any(self._search(rule["shell"], command.line()) and self._search(rule["directory"], f"{command.directory}/ {command.text}") for command in self._call.commands)

    def _match_shell_read(self, rule: dict) -> bool:
        return any(self._match_path(rule, path) for command in self._call.commands for path in command.list_reads())

    def _match_write(self, rule: dict) -> bool:
        if rule.get("isAgentOnly") and not self._call.agent_id:
            return False
        if rule.get("isMainTreeOnly") and (not self._call.agent_id or self._call.agent_type in rule["exceptAgentTypes"]):
            return False
        for path in self._call.list_written_paths():
            if rule.get("isMainTreeOnly") and not path.lower().startswith(resolve_path("", PROJECT_ROOT).lower() + "/"):
                continue
            if self._match_path(rule, path) and ("jsonKey" not in rule or self._has_json_key(path, rule["jsonKey"])):
                return True
        return False

    @staticmethod
    def _has_json_key(path: str, key: str) -> bool:
        try:
            with open(path, encoding="utf-8") as stream:
                root = parse_json(stream.read())
        except (OSError, ValueError):
            return False
        return isinstance(root, dict) and key in root

    def _match_debugger(self, rule: dict) -> bool:
        return self._call.tool.startswith("mcp__mcp-windbg__") and self._search(rule["debugger"], str(self._call.input.get("command", "")))


class Advice:
    """`_advise` 의 판정. 경로 · 명령에 맞는 문서(`doc:<이름>`)와 스킬(`skill:<이름>`)을 고른다."""

    def __init__(self, table: RuleTable) -> None:
        self._table = table
        self._entries = table.table["_advise"]

    def _match_path(self, entry: dict, path: str) -> bool:
        return self._table.regex(entry["path"]).search(path) is not None and not ("exceptPath" in entry and self._table.regex(entry["exceptPath"]).search(path))

    @staticmethod
    def _merge(entries: list) -> list:
        return list(dict.fromkeys(name for entry in entries for name in entry["names"]))

    def list_for_call(self, call: ToolCall, is_editor: bool) -> list:
        if call.is_shell:
            return self._merge([entry for entry in self._entries if "shell" in entry and self._table.regex(entry["shell"]).search(call.lines)])
        if not is_editor or not call.path or call.tool not in ("Read",) + WRITE_TOOLS:
            return []
        path = resolve_path(PROJECT_ROOT, call.path)
        is_new = call.tool == "Write" and not os.path.exists(call.path)
        return self._merge([entry for entry in self._entries if "path" in entry and self._match_path(entry, path) and (is_new or not entry.get("isNewFileOnly"))])

    def list_for_paths(self, paths: list) -> list:
        """@p paths(`_list_prompt_paths`)를 고칠 때의 문서 · 스킬."""
        return self._merge([entry for path in paths for entry in self._entries if "path" in entry and self._match_path(entry, path)])

    @staticmethod
    def format(names: list) -> str:
        documents = [f"docs/agents/{name[4:]}.md" for name in names if name.startswith("doc:")]
        skills = [name[6:] for name in names if name.startswith("skill:")]
        return " · ".join((["규칙 문서 " + ", ".join(documents)] if documents else []) + (["스킬 " + ", ".join(skills)] if skills else []))


def _list_prompt_paths(table: RuleTable, prompt: str) -> list:
    """지시문에 적힌 경로. 폴더는 끝에 `/` 를 붙여 그 안의 파일처럼 본다."""
    paths = {}
    for text in table.regex(PATH_IN_PROMPT).findall(prompt):
        path = resolve_path(PROJECT_ROOT, text.rstrip("./\\:"))
        paths[path + ("" if "." in path.rsplit("/", 1)[-1] else "/")] = None
    return list(paths)


def _find_learned_name(table: RuleTable, call: ToolCall) -> str | None:
    """이 호출이 문맥에 들이는 것의 이름. 스킬은 전체 이름이라 같은 끝 이름의 플러그인 스킬과 섞이지 않는다."""
    if call.tool == "Skill":
        return "skill:" + str(call.input.get("skill", "")).lstrip("/")
    if call.tool.startswith("mcp__codegraph__") or table.regex(GRAPH_COMMAND).search(call.lines):
        return "codegraph"
    if call.tool == "Read":
        path = resolve_path(PROJECT_ROOT, call.path)
        for prefix, pattern in (("doc:", DOCUMENT_PATH), ("skill:", SKILL_PATH)):
            found = table.regex(pattern).search(path)
            if found:
                return prefix + found.group(1)
    return None


def _refuse(reason: str) -> dict:
    return {"hookSpecificOutput": {"hookEventName": "PreToolUse", "permissionDecision": "deny", "permissionDecisionReason": reason}}


def _find_worktree_root(path: str) -> str | None:
    """@p path 가 든 워크트리의 맨 위 폴더. 워크트리의 `.git` 은 파일이고, 폴더면 메인 작업 폴더다."""
    while "/" in path:
        if os.path.isfile(path + "/.git"):
            return path
        if os.path.isdir(path + "/.git"):
            return None
        path = path.rpartition("/")[0]
    return None


def _record_used_worktree_roots(call: ToolCall, state: ContextState) -> bool:
    """고치는 작업자가 처음 손댄 워크트리(쓰는 파일 · 명령의 실행 폴더)를 표지에 적는다. 지시문의 경로만으로는 모자란다: 쪽지가 바뀌거나 경로가 안 적힌 작업자,
    이 훅이 생기기 전에 띄운 작업자의 워크트리를 턴 끝 알림이 지우라고 하게 된다."""
    paths = dict.fromkeys(call.list_written_paths() + [resolve_path(call.directory, command.directory) for command in call.commands])
    roots = {_find_worktree_root(path) for path in paths if not any((path + "/").startswith(root + "/") for root in state.worktree_roots)} - {None}
    if not roots:
        return False
    from session_state import WorkerTracker
    state.worktree_roots = state.worktree_roots + sorted(roots)
    WorkerTracker(STATE_DIR, call.session_id).start(str(call.agent_id), str(call.agent_type), state.start_paths + state.worktree_roots)
    return True


def on_pre_tool_use(payload: dict) -> dict | None:
    table, call = RuleTable(), ToolCall(payload)
    state = ContextState(str(call.agent_id or call.session_id))
    before = set(state.known)
    editor_types = table.table["_subagentStart"]["editors"]["agentTypes"]
    reason = RefusalRules(table, call, state).find()
    if reason is None and call.tool == "Agent":
        from agent_prompt import find_agent_prompt_refusal
        reason = find_agent_prompt_refusal(call.input, table.table["_agentPrompt"], editor_types)
        if reason is None and call.input.get("subagent_type") in editor_types:
            paths = _list_prompt_paths(table, str(call.input.get("prompt", "")))
            AgentStartContext.leave(call.session_id, call.input["subagent_type"], Advice(table).list_for_paths(paths), paths)
    names = []
    if reason is None:
        learned = _find_learned_name(table, call)
        state.known |= {learned} if learned else set()
        names = [name for name in Advice(table).list_for_call(call, not call.agent_id or call.agent_type in editor_types) if name not in state.known]
        state.known |= set(names)
    has_new_worktree = bool(call.agent_id) and call.agent_type in editor_types and _record_used_worktree_roots(call, state)
    if state.known != before or has_new_worktree:
        state.save()
    if reason is not None:
        return _refuse(reason)
    if not names:
        return None
    text = f"[저장소 규칙] 이 문맥에서 처음 닿은 곳이다. 여기를 고치거나 돌리는 일의 기준: {Advice.format(names)}. 큰 문서는 `## ` 제목으로 맡은 절만 찾아 읽어도 된다."
    return {"hookSpecificOutput": {"hookEventName": "PreToolUse", "additionalContext": text}}


def on_agent_start(payload: dict) -> dict:
    """작업자의 시작 글. 같은 작업자를 재개하거나 자동 요약이 끝나면(SessionStart) 첫 시작과 같은 글을 낸다. 재개할 때 Claude Code 는 문맥에 그 글이 남아 있으면 다시 넣지 않는다."""
    table = RuleTable().table
    start, agent_type = table["_subagentStart"], str(payload.get("agent_type", ""))
    lines = list(start["context"])
    if agent_type in start["editors"]["agentTypes"]:
        from session_state import WorkerTracker
        lines += start["editors"]["context"]
        if agent_type not in start["editors"]["integratorTypes"]:
            lines += start["editors"]["workerContext"]
        session_id, agent_id = _find_session_id(payload), str(payload.get("agent_id") or "unknown")
        state = ContextState(agent_id)
        if state.start_names is None:
            note = AgentStartContext.take(session_id, agent_type)
            state.start_names, state.start_paths = note["names"], note["paths"]
            state.known |= set(state.start_names) | {f"skill:{name}" for name in start["editors"]["preloadedSkills"].get(agent_type, [])}
            state.save()
        WorkerTracker(STATE_DIR, session_id).start(agent_id, agent_type, state.start_paths + state.worktree_roots)
        if state.start_names:
            lines.append(f"[맡은 경로의 기준] 첫 고침 전에 읽는다: {Advice.format(state.start_names)}.")
    if "_localDisabledRule" in table:
        lines.append(f"[로컬 덮어쓰기] {LOCAL_RULES_PATH} 가 알림 {table['_localDisabledRule']} 을 껐다(사람이 만든 실험 설정).")
    return {"hookSpecificOutput": {"hookEventName": payload["hook_event_name"], "additionalContext": "\n".join(lines)}}


def on_pre_compact(payload: dict) -> None:
    state = ContextState(str(payload.get("agent_id") or _find_session_id(payload)))
    if state.known or state.turn_end_stat:
        state.known, state.turn_end_stat = set(), None
        state.save()


def _on_agent_stop(payload: dict) -> None:
    from session_state import WorkerTracker
    agent_id = str(payload.get("agent_id") or "unknown")
    state = ContextState(agent_id)
    WorkerTracker(STATE_DIR, _find_session_id(payload)).stop(agent_id, state.worktree_roots)
    if state.worktree_roots:   # 재개하면 시작할 때 받은 경로처럼 처음부터 쓰는 곳으로 보고, 다시 손대면 다시 적는다
        state.start_paths, state.worktree_roots = list(dict.fromkeys(state.start_paths + state.worktree_roots)), []
        state.save()


def _on_prompt_submit(payload: dict) -> dict | None:
    """이 사건은 사람이 친 글뿐 아니라 작업 알림 · 하위 에이전트의 보고에도 온다(문서 "UserPromptSubmit"). 입력에 보낸 쪽 칸이 없어 그 글은 머리의 요소 이름(`harnessTags`)으로 가른다.
    턴 도중에 덧보낸 말에도 온다(세션 기록의 그런 말 67 개를 장부와 견줬다, 2027-01-02).
    shortcut: 예약 작업(/loop · cron)이 낸 글은 사람 말로 적힌다, 입력에 보낸 쪽 칸이 생기면 그것으로 가른다."""
    if payload.get("agent_id"):
        return None
    from session_state import PromptHistory
    rules, history = RuleTable().table["_turnEnd"], PromptHistory(STATE_DIR, _find_session_id(payload))
    number = history.add(str(payload.get("prompt", "")), rules["promptLetters"], rules["harnessTags"])
    if number is None:
        return None
    text = f"[사용자 지시 장부] 이 말은 {number} 번이다. 턴을 끝내기 전에 처리를 표시한다(다른 도구 호출과 함께, 여러 번호는 한 번에): {history.format_mark_command([number])}"
    return {"hookSpecificOutput": {"hookEventName": "UserPromptSubmit", "additionalContext": text}}


def on_session_start(payload: dict) -> dict | None:
    """자동 요약 뒤의 새 문맥에 사용자가 이 세션에서 한 말을 넣는다. 요약은 대화에만 있던 지시 · 결정을 지운다(code.claude.com/docs/en/memory "Instructions seem lost after /compact").
    하위 에이전트의 요약은 시작 글을 지우고 SubagentStart 는 다시 오지 않는다. 다시 넣지 않던 동안 `no-shell-code-exploration` 거절 137 건 가운데 79 건이 요약 뒤에 났다(2026-12-30)."""
    if payload.get("source") != "compact":
        return None
    if payload.get("agent_id"):
        return on_agent_start(payload)
    from session_state import PromptHistory
    count, text = PromptHistory(STATE_DIR, _find_session_id(payload)).format_recent(RuleTable().table["_turnEnd"]["promptContextLetters"])
    if not text:
        return None
    head = f"[사용자 지시 장부] 요약 전에 사용자가 이 세션에서 한 말 {count} 개 가운데 최근 것이다(오래된 차례). docs/NEXT.md · 규칙 문서에 없는 지시 · 결정이 있으면 지금 적고, 끝내지 못한 것은 이어서 한다."
    return {"hookSpecificOutput": {"hookEventName": "SessionStart", "additionalContext": f"{head}\n{text}"}}


def _find_turn_end_problems(payload: dict, table: dict) -> list:
    """메인 세션이 턴을 끝낼 때의 사실: 합쳐졌는데 남은 워크트리와 줄어든 작업자 수."""
    from session_state import WorkerTracker, describe_fewer_workers, describe_leftover_worktree_roots, is_refill_paused, list_merged_worktree_roots, pick_leftover_worktree_roots, read_branch_stat
    session_id, rules = _find_session_id(payload), table["_turnEnd"]
    state, workers, stat = ContextState(session_id), WorkerTracker(STATE_DIR, session_id).list_running(), read_branch_stat(PROJECT_ROOT, rules)
    # git 은 통합 갈래가 움직였거나 지난 결과에 이제 알릴 것(작업자가 끝나 풀린 곳)이 있을 때만 띄운다. 알림은 늘 지금의 git 상태로 낸다: 그 사이 작업자가 더 커밋했을 수 있다.
    if stat != state.turn_end_stat or pick_leftover_worktree_roots(state.merged_worktree_roots, STATE_DIR, state.known):
        state.merged_worktree_roots = list_merged_worktree_roots(PROJECT_ROOT, rules)
    problems = [describe_leftover_worktree_roots(pick_leftover_worktree_roots(state.merged_worktree_roots, STATE_DIR, state.known), rules, state.known),
                None if is_refill_paused(PROJECT_ROOT, rules) else describe_fewer_workers(workers, state.worker_count, table["_agentPrompt"]["workerLimit"])]
    state.worker_count, state.turn_end_stat = len(workers), stat
    state.save()
    return [problem for problem in problems if problem]


def _record_refilled_workers(payload: dict) -> None:
    """알림을 받아 다시 하는 턴 끝에는 그 사이 채운 작업자 수만 올려 적는다. 적지 않으면 채운 자리가 다시 비어도 지난 값과 같아 알리지 못한다.
    그 사이 더 준 것은 내려 적지 않아 다음 턴 끝이 알린다."""
    from session_state import WorkerTracker
    session_id = _find_session_id(payload)
    state, running = ContextState(session_id), len(WorkerTracker(STATE_DIR, session_id).list_running())
    if state.worker_count is not None and running > state.worker_count:
        state.worker_count = running
        state.save()


def _describe_unmarked_prompts(payload: dict, table: dict) -> list:
    from session_state import PromptHistory
    reminder = PromptHistory(STATE_DIR, _find_session_id(payload)).describe_unmarked(table["_turnEnd"]["promptReminderLetters"])
    return [reminder] if reminder else []


def on_stop(payload: dict) -> dict | None:
    is_main_session, table = not payload.get("agent_id"), RuleTable().table
    parts = _describe_unmarked_prompts(payload, table) if is_main_session else []   # 말마다 한 번만 나오므로 다시 하는 턴 끝에도 본다. 그 사이 사용자가 덧보낸 말이 있다
    if payload.get("stop_hook_active"):   # 한 번 막아 다시 하는 중이다. 나머지 점검으로 두 번 막으면 끝없이 되풀이한다
        if is_main_session:
            _record_refilled_workers(payload)
        return {"decision": "block", "reason": parts[0]} if parts else None
    from final_reply import find_stop_problems
    problems = find_stop_problems(payload, table["_reply"])
    if problems:
        parts.insert(0, "마지막 답을 다시 쓴다: " + " / ".join(problems))
    if is_main_session:
        try:
            turn_problems = _find_turn_end_problems(payload, table)
        except Exception as error:
            if not parts:
                raise
            # 턴 끝 점검이 져도 마지막 답의 문제와 표시 안 된 말은 돌려준다. 점검 오류는 돌려줄 것이 없는 다음 턴 끝에 종료 코드 1 로 드러난다.
            sys.stderr.write(f"hook_policy: 턴 끝 점검을 하지 못했다({error!r})\n")
            turn_problems = []
        if turn_problems:
            parts.append("턴을 끝내기 전에 한다: " + " / ".join(turn_problems))
    return {"decision": "block", "reason": "\n".join(parts)} if parts else None


# `.claude/settings.json` 에 등록한 사건과 같아야 한다(test_tool_policy 가 본다).
HANDLERS = {"PreToolUse": on_pre_tool_use, "SubagentStart": on_agent_start, "SubagentStop": _on_agent_stop, "PreCompact": on_pre_compact, "UserPromptSubmit": _on_prompt_submit,
            "SessionStart": on_session_start, "Stop": on_stop}
CURSOR_EVENTS = {"preToolUse": "PreToolUse", "preCompact": "PreCompact", "stop": "Stop"}


def main() -> int:
    try:
        payload = parse_json(sys.stdin.buffer.read().decode("utf-8"))
        event_name = payload.get("hook_event_name")
        event_name = CURSOR_EVENTS.get(event_name, event_name)
        handler = HANDLERS[event_name]
    except (ValueError, KeyError, AttributeError) as error:
        # 조용히 지나치면 훅이 꺼진 줄 모른다. 종료 코드 1 로 알린다: 다른 사건에서는 막지 않는 오류이고, PreToolUse 는 등록의 `onFailure: block` 이 그 호출을 막는다.
        sys.stderr.write(f"hook_policy: 입력을 읽지 못했거나 맡지 않는 사건이다({error!r})\n")
        return 1
    try:
        make_state_dir()
        output = handler(payload)
    except Exception as error:
        # 도구 호출은 까닭을 적은 거절로 닫는다(fail closed). 종료 코드 1 도 `onFailure: block` 이 막지만 까닭이 전해지지 않고,
        # 그 칸을 모르는 판(Claude Code 2.1.295 앞 · Cursor)에서는 호출이 지나가 안전 규칙이 모두 꺼진다.
        if event_name != "PreToolUse":
            sys.stderr.write(f"hook_policy: {event_name} 을 처리하지 못했다({error!r})\n")
            return 1
        output = _refuse(f"[도구 정책] 훅이 규칙을 읽지 못해 모든 도구 호출을 거절한다: {error}. 사람이 그 파일을 고치거나 지운다.")
    if output is not None:
        sys.stdout.buffer.write(dump_json(output).encode("utf-8"))
    return 0
