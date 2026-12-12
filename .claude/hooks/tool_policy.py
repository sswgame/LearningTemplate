"""도구 사용 정책(PreToolUse · PostToolUse · PostCompact · SubagentStart 훅) — 설치한 스킬 · CodeGraph 를 그 일 앞에서 반드시 쓰게 한다.

CLAUDE.md 의 "보조 도구" 는 글로만 있어 세션마다 지켜지지 않았다(2026-11-08 사용자 지적). 에이전트의 행동은 형식으로 막을 수 없어
정책으로 둔다: 규칙 표(`ToolPolicyRules.json` — 규칙은 데이터, 이 파일은 판정만)의 조건을 채우지 않은 호출은 거절하고 먼저 할 일을 알린다.

PostToolUse 는 표지를 남긴다: `skill:<이름>`(Skill 도구), 그리고 규칙 표 `_markers` 의 표지(CodeGraph 호출, 규칙 문서 Read 의 `doc:<이름>` — 절만 읽어도 남는다). 표지 `never` 는 남지 않아
그것을 요구하는 규칙은 언제나 거절한다(금지 명령 · 손으로 고치지 않는 파일). 상태는 에이전트마다(하위 에이전트는 agent_id, 아니면 session_id) 임시 폴더의 JSON 에 둔다.

경로 규칙은 `stemTables` 로 린트 표를 읽어 파일 줄기도 볼 수 있다(`newFileOnly` 면 아직 없는 파일만): 금지 낱말 목록을 훅에 다시 적지 않고 린트와 한 표를 쓴다.
표는 이 훅과 같은 저장소의 것이다(규칙 표와 같은 판).

훅은 도구 호출마다 새 프로세스라 re · json 패키지를 들이는 값(파일 열다섯 개, 부하 없이 30 ms 안팎)이 판정(1 ms 안)보다 크다.
그래서 판정 · 표지 경로는 내장 모듈(_sre · _json · marshal)만 쓴다. 규칙 표 · 린트 표의 낱말 · 정규식 컴파일 결과는 RuleTable 캐시 한 파일에 두고,
json · re 는 그 캐시를 지을 때만 들인다.
"""
import _json
import _sre
import marshal
import os
import sys
import time

# tempfile.gettempdir() 와 같은 환경 변수 차례다. tempfile 을 들이면 shutil · random 까지 따라와 훅 한 번에 25 ms 가 든다.
STATE_DIR = os.path.join(os.path.abspath(next((os.environ[name] for name in ("TMPDIR", "TEMP", "TMP") if os.environ.get(name)), "/tmp")), "claude-toolgate")
HOOK_DIR = os.path.dirname(os.path.abspath(__file__))
RULES_PATH = os.path.join(HOOK_DIR, "ToolPolicyRules.json")
PROJECT_ROOT = os.path.dirname(os.path.dirname(HOOK_DIR))
IDENTIFIER = r"[A-Za-z_][A-Za-z0-9_]*"
SOURCE_FILE = r"[A-Za-z0-9_+-]+\.(?:h|hpp|hh|inl|cpp|cc|cxx|c|mm)\b"
WORD = r"[A-Z]+(?![a-z])|[A-Z]?[a-z0-9]+"   # Scripts/lint/name_collection.py 의 ANY_WORD 와 같은 쪼개기
STATE_KEY_UNSAFE = r"[^A-Za-z0-9_.-]"
MAX_COVERED = 3000


class JsonDefaults:
    """`_json.make_scanner` 가 읽는 칸. json.loads 의 기본값과 같다."""
    strict = True
    object_hook = None
    object_pairs_hook = None
    parse_float = float
    parse_int = int
    parse_constant = float   # NaN · Infinity · -Infinity


SCAN_JSON = _json.make_scanner(JsonDefaults())


def parse_json(text: str):
    """json 패키지 없이 C 스캐너로 값 하나를 읽는다. 뒤에 붙은 글은 보지 않는다(입력은 Claude Code 와 이 훅이 쓴 것뿐이다)."""
    try:
        return SCAN_JSON(text.lstrip(" \t\r\n"), 0)[0]
    except StopIteration as error:
        raise ValueError("JSON 값이 없다") from error


def dump_json(value) -> str:
    """json.dumps(ensure_ascii=False) 와 같은 값을 쓴다(사이 공백만 없다). 거절 · 표지 저장에서 json 패키지를 들이지 않으려고 둔다."""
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
    """규칙 표 · stemTables 의 금지 낱말 · 정규식(_sre.compile 인자)을 marshal 캐시에서 읽는다.

    캐시는 이 파일 · 규칙 표 · 린트 표의 mtime · 크기와 파이썬 판이 같을 때만 쓰고, 다르면 re 로 다시 지어 바꿔 쓴다.
    정규식은 re 가 이 판에서 _sre.compile 에 넘긴 인자를 그대로 적어 두었다가 다시 넘긴다(파서 · 컴파일러를 들이지 않는다)."""

    def __init__(self) -> None:
        cache_path = self.cache_path()
        cache = self.read_cache(cache_path)
        if cache is None:
            cache = self.build_cache()
            self.write_cache(cache_path, cache)
        self.rules = cache["rules"]
        self.markers = cache["markers"]
        self._stems = cache["stems"]
        self._sre_arguments = cache["patterns"]
        self._compiled = {}

    @staticmethod
    def cache_path() -> str:
        """저장소(워크트리)마다 한 파일이다. 훅 폴더 경로를 이름에 넣는다."""
        return os.path.join(STATE_DIR, "rules-" + "".join(c if c.isalnum() else "_" for c in HOOK_DIR) + ".marshal")

    @staticmethod
    def file_stat(path: str) -> tuple:
        status = os.stat(path)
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
        os.makedirs(STATE_DIR, exist_ok=True)
        temporary = f"{cache_path}.{os.getpid()}"
        with open(temporary, "wb") as stream:
            stream.write(marshal.dumps(cache))
        try:
            os.replace(temporary, cache_path)
        except OSError:
            os.remove(temporary)   # 다른 훅이 읽는 중이면 이번엔 두지 않는다. 다음 호출이 다시 짓는다

    @classmethod
    def build_cache(cls) -> dict:
        """규칙 표를 읽고 쓰는 정규식을 모두 컴파일해 그 인자를 모은다. 표 · 칸이 없으면 멈춘다(폴백 없음)."""
        import json
        import re
        stats = [cls.file_stat(os.path.abspath(__file__)), cls.file_stat(RULES_PATH)]
        with open(RULES_PATH, encoding="utf-8") as stream:
            table = json.load(stream)
        rules, markers = table["_rules"], table["_markers"]
        stems = {}
        for rule in rules:
            for entry in rule.get("stemTables", []):
                path = os.path.join(PROJECT_ROOT, entry["table"])
                stats.append(cls.file_stat(path))
                with open(path, encoding="utf-8") as stream:
                    keys = json.load(stream)[entry["key"]]
                stems[(entry["table"], entry["key"])] = [(key, re.findall(WORD, key)) for key in keys]
        patterns = {IDENTIFIER, SOURCE_FILE, WORD, STATE_KEY_UNSAFE}
        patterns |= {item[name] for item in markers + rules for name in ("tool", "shell", "path", "exceptPath", "text") if item.get(name)}
        arguments = {}
        compile_original = _sre.compile

        def record(*call):
            # 코드 목록의 연산 번호는 int 파생(_NamedIntConstant)이라 marshal 이 못 쓴다. 값은 같으니 int 로 내린다.
            arguments.setdefault(call[0], tuple([int(op) for op in value] if isinstance(value, list) else value for value in call))
            return compile_original(*call)

        re.purge()   # re 의 캐시에 있던 정규식도 _sre.compile 을 지나게 한다
        _sre.compile = record
        try:
            for pattern in patterns:
                re.compile(pattern)
        finally:
            _sre.compile = compile_original
        missing = patterns - arguments.keys()
        if missing:
            raise RuntimeError(f"_sre.compile 을 지나지 않은 정규식: {sorted(missing)}")
        return {"version": sys.version, "stats": stats, "rules": rules, "markers": markers, "stems": stems, "patterns": arguments}

    def regex(self, pattern: str):
        compiled = self._compiled.get(pattern)
        if compiled is None:
            compiled = self._compiled[pattern] = _sre.compile(*self._sre_arguments[pattern])
        return compiled

    def find_stem_hit(self, path: str, stem_tables: list) -> str | None:
        """파일 줄기가 린트 표의 금지 낱말에 걸리면 그 낱말 — `lastWord` 는 끝 낱말, `phrase` 는 이어 나오는 낱말들."""
        words = self.regex(WORD).findall(os.path.basename(path).split(".")[0])
        for entry in stem_tables:
            for key, key_words in self._stems[(entry["table"], entry["key"])]:
                if entry["match"] == "lastWord" and words[-1:] == key_words:
                    return key
                if entry["match"] == "phrase" and any(words[index:index + len(key_words)] == key_words for index in range(len(words))):
                    return key
        return None


class ToolPolicy:
    """한 훅 호출의 입력을 읽어 표지를 남기거나, 규칙에 걸리면 거절을 낸다."""

    def __init__(self, payload: dict) -> None:
        self._payload = payload
        self._tool_name = str(payload.get("tool_name", ""))
        self._tool_input = payload.get("tool_input") or {}
        self._table = RuleTable()
        key = str(payload.get("agent_id") or payload.get("session_id") or "unknown")
        self._state_path = os.path.join(STATE_DIR, self._table.regex(STATE_KEY_UNSAFE).sub("_", key) + ".json")

    def load_state(self) -> dict:
        try:
            with open(self._state_path, encoding="utf-8") as stream:
                return parse_json(stream.read())
        except (OSError, ValueError):
            return {}

    def save_state(self, state: dict) -> None:
        os.makedirs(STATE_DIR, exist_ok=True)
        with open(self._state_path, "w", encoding="utf-8") as stream:
            stream.write(dump_json(state))

    def command(self) -> str:
        return str(self._tool_input.get("command", ""))

    def target_path(self) -> str:
        """파일 · 폴더 인자(Glob 은 패턴도 붙인다)를 `/` 로 맞춘다."""
        parts = [str(self._tool_input.get(name, "")) for name in ("file_path", "notebook_path", "path", "pattern") if self._tool_input.get(name)]
        return "/" + "/".join(parts).replace("\\", "/").lstrip("/")

    def message_text(self) -> str:
        """다른 에이전트에게 보내는 글(SendMessage 의 message · Agent 의 prompt)입니다."""
        return " ".join(str(self._tool_input.get(name, "")) for name in ("message", "prompt"))

    def search(self, pattern: str, text: str):
        return self._table.regex(pattern).search(text)

    def shell_marker(self) -> str | None:
        """셸 명령이 표지를 남기는 명령(codegraph CLI)이면 그 표지입니다."""
        if self._tool_name not in ("Bash", "PowerShell"):
            return None
        return next((entry["marker"] for entry in self._table.markers if entry.get("shell") and self.search(entry["shell"], self.command())), None)

    def marker_for(self) -> str | None:
        if self._tool_name == "Skill":
            return "skill:" + str(self._tool_input.get("skill", "")).split(":")[-1]
        for entry in self._table.markers:
            if not entry.get("tool") or self.search(entry["tool"], self._tool_name) is None:
                continue
            if not entry.get("path"):
                return entry["marker"]
            found = self.search(entry["path"], self.target_path())   # 규칙 문서 읽기 — `doc:{1}` 의 {1} 은 경로의 첫 무리(문서 이름)
            if found:
                return entry["marker"].replace("{1}", found.group(1))
        return self.shell_marker()

    def rule_matches(self, rule: dict) -> bool:
        if self._tool_name not in rule.get("tools", []):
            return False
        # 하위 에이전트의 입력에만 agent_id · agent_type 이 있다.
        if rule.get("subagentOnly") and not self._payload.get("agent_id"):
            return False
        if self._payload.get("agent_type") in rule.get("exceptAgentTypes", []):
            return False
        if rule.get("mainTreeOnly") and not self.target_path().lstrip("/").lower().startswith(PROJECT_ROOT.replace("\\", "/").lstrip("/").lower() + "/"):
            return False
        if self._tool_name in ("Bash", "PowerShell", "Monitor") or (rule.get("shell") and not rule.get("path")):
            # 셸 밖의 명령 도구(MCP 디버거의 `command` 인자)도 shell 정규식으로 본다
            return bool(rule.get("shell")) and self.search(rule["shell"], self.command()) is not None and self.shell_marker() is None
        if rule.get("text"):
            return self.search(rule["text"], self.message_text()) is not None
        if not rule.get("path") or self.search(rule["path"], self.target_path()) is None:
            return False
        if rule.get("exceptPath") and self.search(rule["exceptPath"], self.target_path()) is not None:
            return False
        if rule.get("newFileOnly") and os.path.exists(str(self._tool_input.get("file_path", ""))):
            return False
        return "stemTables" not in rule or self._table.find_stem_hit(self.target_path(), rule["stemTables"]) is not None

    def covered_tokens(self) -> set[str]:
        """CodeGraph 호출이 보여 준 파일 — 질의 · 명령에 적은 낱말과 응답에 나온 소스 파일 이름(소문자, 확장자 뗀 것도)."""
        found = {word.lower() for word in self._table.regex(IDENTIFIER).findall(dump_json(self._tool_input))}
        for name in self._table.regex(SOURCE_FILE).findall(dump_json(self._payload.get("tool_response", ""))):
            found.add(name.lower())
            found.add(name.rsplit(".", 1)[0].lower())
        return found

    def is_file_covered(self) -> bool:
        base = os.path.basename(str(self._tool_input.get("file_path", ""))).lower()
        covered = self.load_state().get("covered", {})
        return base in covered or base.rsplit(".", 1)[0] in covered

    def on_post_tool_use(self) -> None:
        marker = self.marker_for()
        if marker is None:
            return
        state = self.load_state()
        now = time.time()
        state[marker] = now
        if marker == "codegraph":
            # 파일마다 판정한다: 세션 표지 하나로 모든 Source 읽기를 풀지 않는다(작업자가 한 번 부른 뒤 Read 로 돌아갔다, 2026-11-29).
            covered = state.setdefault("covered", {})
            covered.update({token: now for token in self.covered_tokens()})
            if len(covered) > MAX_COVERED:
                state["covered"] = dict(sorted(covered.items(), key=lambda item: item[1])[-MAX_COVERED:])
        self.save_state(state)

    def clear_skill_markers(self) -> None:
        """자동 요약 · 재개 뒤에는 스킬 본문 · 읽은 규칙 문서가 문맥에 없을 수 있다. 표지를 지워 다음에 걸리는 호출에서 다시 부르거나 읽게 한다."""
        state = self.load_state()
        kept = {marker: when for marker, when in state.items() if not marker.startswith(("skill:", "doc:"))}
        if len(kept) != len(state):
            self.save_state(kept)

    def on_agent_start(self) -> dict:
        """하위 에이전트(새로 띄우거나 재개)는 첫 호출이 거절되기 전에 써야 할 스킬 · MCP 를 먼저 받는다. 코드를 고치는 에이전트는 작업 규칙(`editors`)도 받는다."""
        self.clear_skill_markers()
        with open(os.path.join(HOOK_DIR, "HookRules.json"), encoding="utf-8") as stream:
            start = parse_json(stream.read())["_subagentStart"]
        lines = start["context"] + (start["editors"]["context"] if self._payload.get("agent_type") in start["editors"]["agentTypes"] else [])
        return {"hookSpecificOutput": {"hookEventName": "SubagentStart", "additionalContext": "\n".join(lines)}}

    def on_pre_tool_use(self) -> dict | None:
        state = self.load_state()
        now = time.time()
        for rule in self._table.rules:
            if not self.rule_matches(rule):
                continue
            window = rule.get("windowMinutes")
            if rule.get("perFile"):
                satisfied = self.is_file_covered()
            else:
                satisfied = any(marker in state and (window is None or now - state[marker] <= window * 60) for marker in rule["requiresAny"])
            if not satisfied:
                reason = f"[도구 정책 {rule['name']}] {rule['hint']} 그 뒤에 이 호출을 다시 한다(CLAUDE.md 보조 도구, 규칙 .claude/hooks/ToolPolicyRules.json)."
                return {"hookSpecificOutput": {"hookEventName": "PreToolUse", "permissionDecision": "deny", "permissionDecisionReason": reason}}
        return None


def main() -> int:
    try:
        payload = parse_json(sys.stdin.buffer.read().decode("utf-8"))
    except ValueError:
        return 0
    event = payload.get("hook_event_name")
    if event == "PostToolUse":
        ToolPolicy(payload).on_post_tool_use()
    elif event == "PostCompact":
        ToolPolicy(payload).clear_skill_markers()
    elif event == "SubagentStart":
        sys.stdout.buffer.write(dump_json(ToolPolicy(payload).on_agent_start()).encode("utf-8"))
    elif event == "PreToolUse":
        decision = ToolPolicy(payload).on_pre_tool_use()
        if decision is not None:
            sys.stdout.buffer.write(dump_json(decision).encode("utf-8"))
    return 0
