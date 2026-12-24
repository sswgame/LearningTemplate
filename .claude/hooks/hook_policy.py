"""Claude Code 형식 호환 훅이 하는 일 전부. 진입점 `hook_entry.py` 가 `main` 을 부르고, 사건(`hook_event_name`)마다 맡는 일이 다르다. 규칙은 모두 `HookRules.json` 의 절이다(규칙은 데이터, 이 파일은 판정만).

- PreToolUse: 도구 정책(`_rules`)의 조건을 채우지 않은 호출을 거절하고 먼저 할 일을 알린다. Agent 호출은 지시문도 본다(`_agentPrompt`).
- PostToolUse: 표지를 남긴다. `skill:<이름>`(Skill 도구)과 `_markers` 의 표지(CodeGraph 호출, 규칙 문서 Read 의 `doc:<이름>` — 절만 읽어도 남는다).
- PreCompact: 스킬 · 문서 표지를 지운다. SubagentStart: 표지를 지우고 먼저 알릴 글(`_subagentStart`)을 넣는다.
- Stop: 턴을 끝내는 마지막 답을 본다(`_reply`).

훅 계약(code.claude.com/docs/en/hooks 의 "JSON output" · "Decision control"): 판정은 종료 코드 0 과 표준 출력의 JSON 객체 하나로 낸다. PreToolUse 는
`hookSpecificOutput.permissionDecision`, Stop 은 맨 위 `decision: "block"` + `reason`, SubagentStart 는 `hookSpecificOutput.additionalContext`(10,000 자를 넘으면
앞머리만 전해진다)이고 PostToolUse · PreCompact 는 아무것도 내지 않는다. 0 · 2 가 아닌 종료 코드는 막지 않는 오류라 호출은 지나가고 기록에 알림만 남는다.

CLAUDE.md 의 "보조 도구" 는 글로만 있어 세션마다 지켜지지 않았다(2026-11-08 사용자 지적). 에이전트의 행동은 형식으로 막을 수 없어 정책으로 둔다.
표지 `never` 는 남지 않아 그것을 요구하는 규칙은 언제나 거절한다(금지 명령 · 손으로 고치지 않는 파일). 상태는 에이전트마다(하위 에이전트는 agent_id,
아니면 session_id · conversation_id) 임시 폴더의 JSON 에 둔다.

경로 규칙은 `stemTables` 로 린트 표를 읽어 파일 줄기도 볼 수 있다(`newFileOnly` 면 아직 없는 파일만): 금지 낱말 목록을 훅에 다시 적지 않고 린트와 한 표를 쓴다.
표는 이 훅과 같은 저장소의 것이다(규칙 표와 같은 판).

훅은 도구 호출마다 새 프로세스라 re · json 패키지를 들이는 값(파일 열다섯 개, 부하 없이 30 ms 안팎)이 판정(1 ms 안)보다 크다.
그래서 도구 사건의 판정 · 표지 경로는 내장 모듈(_sre · _json · marshal)만 쓴다. 규칙 표 · 린트 표의 낱말 · 정규식 컴파일 결과는 RuleTable 캐시 한 파일에 두고,
json · re 는 그 캐시를 지을 때와 드문 사건(Agent 지시문 · Stop)에서만 들인다.
"""
import _json
import _sre
import marshal
import os
import sys
import time

# tempfile.gettempdir() 와 같은 환경 변수 차례다. tempfile 을 들이면 shutil · random 까지 따라와 훅 한 번에 25 ms 가 든다.
STATE_DIR = os.path.join(os.path.abspath(next((os.environ[name] for name in ("TMPDIR", "TEMP", "TMP") if os.environ.get(name)), "/tmp")), "claude-toolgate")
HOOK_DIR = os.path.dirname(os.path.abspath(__file__))   # pathlib 은 glob · fnmatch 까지 들여 훅마다 10 ms 넘게 든다
RULES_PATH = os.path.join(HOOK_DIR, "HookRules.json")
# git 밖 실험용 덮어쓰기: `{"disableRule": "규칙 이름"}`. 금지(never)가 아닌 규칙 하나만 끈다(스킬 효과 측정처럼 한 규칙 없이 돌려 볼 때).
# 사람만 손으로 만든다(규칙 no-agent-write-local-rules). 이 훅 폴더를 쓰는 모든 세션 · 작업자에 걸리니 견주기는 워크트리별 세션이나 차례로 돌린다.
LOCAL_RULES_PATH = os.path.join(HOOK_DIR, "HookRules.local.json")
PROJECT_ROOT = os.path.dirname(os.path.dirname(HOOK_DIR))
IDENTIFIER = r"[A-Za-z_][A-Za-z0-9_]*"
SOURCE_FILE = r"[A-Za-z0-9_+-]+\.(?:h|hpp|hh|inl|cpp|cc|cxx|c|mm)\b"
WORD = r"[A-Z]+(?![a-z])|[A-Z]?[a-z0-9]+"   # Scripts/lint/name_collection.py 의 ANY_WORD 와 같은 쪼개기
STATE_KEY_UNSAFE = r"[^A-Za-z0-9_.-]"
MAX_COVERED = 3000
SHELL_TOOLS = ("Bash", "PowerShell", "Monitor")
MAX_SHELL_DEPTH = 3   # `bash -c "bash -c '…'"` 처럼 겹친 명령 글을 따라 들어가는 깊이
KIND_PATTERN = r"작업 종류:\s*([a-z-]+)"
REPLY_STRIP = r"(?s)```.*?```|`[^`\n]*`|\[[^\]]*\]\([^)]*\)|https?://\S+|[A-Za-z]:[\\/]\S+|\S+\.(?:h|cpp|py|md|json|cmake|xml|sh)\b"


class JsonDefaults:
    """`_json.make_scanner` 가 읽는 칸. json.loads 의 기본값과 같다."""
    strict = True
    object_hook = None
    object_pairs_hook = None
    array_hook = None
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
        self.table = cache["table"]   # 규칙 표 전체. 절(`_reply` · `_subagentStart` · `_agentPrompt`)은 여기서 꺼낸다
        self.rules = self.table["_rules"]
        self.markers = self.table["_markers"]
        self._stems = cache["stems"]
        self._sre_arguments = cache["patterns"]
        self._compiled = {}

    @staticmethod
    def cache_path() -> str:
        """저장소(워크트리)마다 한 파일이다. 훅 폴더 경로를 이름에 넣는다."""
        return os.path.join(STATE_DIR, "rules-" + "".join(c if c.isalnum() else "_" for c in HOOK_DIR) + ".marshal")

    @staticmethod
    def file_stat(path: str) -> tuple:
        try:
            status = os.stat(path)
        except FileNotFoundError:
            return (path, 0, 0)   # 없는 파일도 칸으로 둬서 나중에 생기면 캐시가 낡은 것으로 판정된다(LOCAL_RULES_PATH)
        return (path, status.st_mtime_ns, status.st_size)

    @classmethod
    def read_cache(cls, cache_path: str) -> dict | None:
        try:
            with open(cache_path, "rb") as stream:
                cache = marshal.loads(stream.read())
            if cache["version"] == sys.version and "table" in cache and all(cls.file_stat(stat[0]) == stat for stat in cache["stats"]):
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

    @staticmethod
    def read_local_override(json, rules: list) -> str:
        """덮어쓰기 파일이 끄는 규칙 이름입니다. 꼴이 틀렸거나 없는 이름 · 금지 규칙이면 ValueError 로 멈춘다(main 이 PreToolUse 를 모두 거절한다)."""
        try:
            with open(LOCAL_RULES_PATH, encoding="utf-8-sig") as stream:   # PowerShell `>` · Out-File 은 BOM 을 붙여 쓴다
                override = json.load(stream)
        except (OSError, ValueError) as error:   # ValueError: 깨진 JSON · UTF-8 이 아닌 글
            raise ValueError(f"{LOCAL_RULES_PATH} 를 읽지 못한다({error})") from error
        name = override.get("disableRule") if isinstance(override, dict) and set(override) == {"disableRule"} else None
        if not isinstance(name, str):
            raise ValueError(f'{LOCAL_RULES_PATH} 의 꼴은 {{"disableRule": "<규칙 이름>"}} 하나다')
        rule = next((rule for rule in rules if rule["name"] == name), None)
        if rule is None:
            raise ValueError(f"{LOCAL_RULES_PATH} 가 끄려는 규칙 {name} 이 HookRules.json 에 없다")
        if "never" in rule["requiresAny"]:
            raise ValueError(f"{LOCAL_RULES_PATH} 가 끄려는 규칙 {name} 은 금지(never) 규칙이라 끌 수 없다")
        return name

    @classmethod
    def build_cache(cls) -> dict:
        """규칙 표를 읽고 쓰는 정규식을 모두 컴파일해 그 인자를 모은다. 표 · 칸이 없으면 멈춘다(폴백 없음)."""
        import json
        import re
        stats = [cls.file_stat(os.path.abspath(__file__)), cls.file_stat(RULES_PATH), cls.file_stat(LOCAL_RULES_PATH)]
        with open(RULES_PATH, encoding="utf-8") as stream:
            table = json.load(stream)
        if stats[2][1]:
            disabled = cls.read_local_override(json, table["_rules"])
            table["_rules"] = [rule for rule in table["_rules"] if rule["name"] != disabled]
            table["_localDisabledRule"] = disabled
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
        patterns |= {item[name] for item in markers + rules for name in ("tool", "shell", "unlessShell", "path", "exceptPath", "text", "addedDeclaration") if item.get(name)}
        patterns |= {pattern for rule in rules for pattern in rule.get("argv", {}).values()}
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
        return {"version": sys.version, "stats": stats, "table": table, "stems": stems, "patterns": arguments}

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


class SimpleCommand:
    """셸의 단순 명령 하나 — 명령 자리 앞의 낱말(`then` · `X=1`), 변수를 펼친 낱말, 낱말을 다시 적은 글, 적은 글, 뒤에 온 구분 글(`;` · `&&` · `|` · 줄바꿈)."""
    __slots__ = ("prefix", "words", "text", "raw", "separator")
    QUOTED = frozenset(" \t\r\n;|&\"'")

    def __init__(self, prefix: list, words: list, text_words: list, raw: str, separator: str, escape: str) -> None:
        self.prefix = prefix
        self.words = words
        # 공백 · 구분 글자 · 따옴표가 든 낱말만 큰따옴표로 싸서, 따옴표 안에 있던 글은 따옴표 안에 남는다.
        self.text = " ".join(word if word and self.QUOTED.isdisjoint(word) else '"' + word.replace('"', escape + '"') + '"' for word in text_words)
        self.raw = raw
        self.separator = separator


class ShellCommand:
    """셸 명령 글을 단순 명령마다 낱말로 푼다. 따옴표 · 이스케이프 · 붙여 쓴 조각 · 변수 대입과 펼치기를 셸이 하는 대로 따라간다.

    규칙이 적은 글만 보면 `git st""ash` · `X=-scenario=a; App $X` 처럼 글을 쪼개거나 변수에 담은 명령이 지나간다.
    shortcut: 돌려 봐야 아는 글(명령 치환 `$(…)` · 중괄호와 글롭 펼치기 · 파일이나 스크립트에 든 인자)과 PowerShell 스크립트 블록(`{ … }`) 안의 명령 자리는 풀지 못한다, 그런 우회가 실제로 나오면 그 실행 입구를 규칙으로 막는다.
    """
    SEPARATORS = ";|&\n"
    FIELD_BREAK = "\0"   # 펼친 값 안에서 낱말이 갈리는 자리. 명령 글에는 올 수 없는 글자다
    ASSIGNMENT_WORDS = ("export", "declare", "local", "readonly", "typeset")
    KEYWORDS = ("if", "then", "elif", "else", "while", "until", "do", "time", "!", "{", "(", "command", "exec", "builtin", "nohup")   # 뒤에 명령이 오는 bash 예약어 · 앞말

    def __init__(self, text: str, powershell: bool) -> None:
        self._text = text
        self._powershell = powershell
        self._escape = "`" if powershell else "\\"
        self._variables = {}
        self._words = []     # 변수를 펼친 낱말
        self._written = []   # 변수를 적은 대로 둔 낱말(`$S`)
        self._parts = None   # 짓는 중인 낱말의 조각. None 이면 낱말 밖이다
        self._written_parts = []
        self._command_start = 0
        self.commands = []
        self._parse()

    def _parse(self) -> None:
        text, length, index = self._text, len(self._text), 0
        while index < length:
            char = text[index]
            if char in " \t\r":
                self._end_word()
                index += 1
            elif char in self.SEPARATORS and not (char == "&" and (text[index - 1:index] in ("<", ">") or text[index + 1:index + 2] == ">")):   # `2>&1` · `&>` 는 리다이렉트다
                end = index
                while end < length and text[end] in self.SEPARATORS:
                    end += 1
                self._end_command(index, end)
                index = end
            elif char == "'":
                end = text.find("'", index + 1)
                end = length if end < 0 else end
                self._add(text[index + 1:end])
                index = end + 1
            elif char == '"':
                index = self._read_double_quoted(index + 1)
            elif char == self._escape and index + 1 < length:
                if text[index + 1] != "\n":   # 이스케이프한 줄바꿈은 줄 잇기다
                    self._add(text[index + 1])
                index += 2
            elif char == "$" or (char == "@" and self._powershell):   # PowerShell 의 `@이름` 은 배열을 인자로 펼친다
                index = self._read_variable(index, True)
            else:
                self._add(char)
                index += 1
        self._end_command(length, length)

    def _add(self, piece: str, written: str | None = None) -> None:
        if self._parts is None:
            self._parts = []
        self._parts.append(piece)
        self._written_parts.append(piece if written is None else written)

    def _end_word(self) -> None:
        if self._parts is not None:
            self._words.extend("".join(self._parts).split(self.FIELD_BREAK))
            self._written.append("".join(self._written_parts))
            self._parts, self._written_parts = None, []

    def _count_prefix(self, words: list) -> int:
        """명령 자리 앞의 낱말 수입니다 — bash 예약어와, 뒤에 명령이 따라오는 변수 대입(`then git stash` · `X=1 git push` 의 명령 자리는 `git` 이다)."""
        count = 0
        if self._powershell:
            return count
        while count < len(words) and words[count] in self.KEYWORDS:
            count += 1
        end = count
        while end < len(words) and words[end].partition("=")[1] and words[end].partition("=")[0].rstrip("+").isidentifier():
            end += 1
        return end if end < len(words) else count

    def _end_command(self, end: int, next_start: int) -> None:
        self._end_word()
        words, written, self._words, self._written = self._words, self._written, [], []
        if self._powershell:
            words, written = self._join_concatenated(words), self._join_concatenated(written)
        self._record_assignment(words)
        count, written_count = self._count_prefix(words), self._count_prefix(written)
        # 다시 적는 글은 변수를 적은 대로 둔다. 값(자료)을 명령 줄에 풀어 넣으면 한 줄에서 낱말을 찾는 규칙이 값에 걸린다. 명령 자리의 변수(`$G stash`)만 펼친다.
        expands_command = written[written_count:written_count + 1] and written[written_count].startswith("$")
        self.commands.append(SimpleCommand(words[:count], words[count:], words[count:] if expands_command else written[written_count:],
                                           self._text[self._command_start:end], self._text[end:next_start], self._escape))
        self._command_start = next_start

    def _read_double_quoted(self, index: int) -> int:
        text, length = self._text, len(self._text)
        self._add("")
        while index < length and text[index] != '"':
            char = text[index]
            # bash 의 큰따옴표 안에서 `\` 는 `$` · `` ` `` · `"` · `\` · 줄바꿈 앞에서만 이스케이프다(`"D:\P\x"` 의 `\` 는 글자다).
            if char == self._escape and index + 1 < length and (self._powershell or text[index + 1] in '$`"\\\n'):
                if text[index + 1] != "\n":
                    self._add(text[index + 1])
                index += 2
            elif char == "$":
                index = self._read_variable(index, False)
            else:
                self._add(char)
                index += 1
        return index + 1

    def _read_variable(self, index: int, splitting: bool) -> int:
        """`$이름` · `${이름}` · `${이름[@]}` 을 대입해 둔 값으로 바꾼다. 모르는 이름은 글자 그대로 둔다. @p splitting 은 따옴표 밖이라 값의 공백에서 낱말이 갈린다는 뜻이다."""
        text, length, start = self._text, len(self._text), index + 1
        if splitting and text[index] == "$" and text[start:start + 1] in ("'", '"'):   # `$'…'` · `$"…"` 는 따옴표 글이다
            return start
        braced = text[index] == "$" and text[start:start + 1] == "{"   # `@{…}` 는 PowerShell 해시 표다
        if braced:
            end = text.find("}", start)
            end = length if end < 0 else end
            inner, after = text[start + 1:end], min(end + 1, length)
        else:
            end = start
            while end < length and (text[end].isalnum() or text[end] == "_" or (self._powershell and text[end] == ":" and text[end + 1:end + 2].isalnum())):   # `$env:이름`
                end += 1
            inner, after = text[start:end], end
        name = inner.rsplit(":", 1)[-1] if self._powershell else inner
        cut = next((position for position, char in enumerate(name) if not (char.isalnum() or char == "_")), len(name))   # `${이름[@]}` · `${이름:-기본}` 의 이름
        name = name[:cut].lower() if self._powershell else name[:cut]
        if not name:
            self._add(text[index])
            return start
        value = self._variables.get(name)
        rest = text[after:].lstrip(" \t") if self._powershell else ""
        if value is None or rest.startswith("+=") or (rest.startswith("=") and not rest.startswith("==")):   # 모르는 이름이거나 PowerShell 대입의 왼쪽이다
            self._add(text[index:after])
        else:
            self._add(self.FIELD_BREAK.join(value.split()) if splitting or (braced and "[" in inner) else value, text[index:after])   # `"${배열[@]}"` 은 따옴표 안에서도 낱말마다 갈린다
        return after

    @staticmethod
    def _join_concatenated(words: list) -> list:
        """PowerShell 의 `'-scen' + 'ario=x'` 를 한 낱말로 잇는다."""
        joined, index = [], 0
        while index < len(words):
            if words[index] == "+" and joined and index + 1 < len(words):
                joined[-1] += words[index + 1]
                index += 2
            else:
                joined.append(words[index])
                index += 1
        return joined

    def _record_assignment(self, words: list) -> None:
        """단순 명령 앞머리의 변수 대입을 적어 둔다 — 뒤 명령의 `$이름` 을 그 값으로 펼친다."""
        while words and not self._powershell and words[0] in self.KEYWORDS:
            words = words[1:]
        if not words:
            return
        if self._powershell:
            head, equal, value = " ".join(words).partition("=")
            target = head.rstrip(" +")
            name = target[1:].rsplit(":", 1)[-1].lower()
            if equal and target.startswith("$") and name.isidentifier():   # `$x = …` · `$x += …` · `$env:X = …`
                self._variables[name] = (self._variables.get(name, "") + " " if head.rstrip().endswith("+") else "") + value.strip()
            return
        if words[0] == "for" and words[2:3] == ["in"]:   # `for a in -scenario=x; do App $a; done`
            self._variables[words[1]] = " ".join(words[3:])
            return
        index = 0
        while index < len(words) and (words[index] in self.ASSIGNMENT_WORDS or (index > 0 and words[index].startswith("-"))):
            index += 1
        while index < len(words):
            name, equal, value = words[index].partition("=")
            appending, name = name.endswith("+"), name.rstrip("+")
            if not equal or not name.isidentifier():
                return
            is_array = value.startswith("(")   # 배열 — `)` 로 끝나는 낱말까지가 값이다
            if is_array:
                end = index
                while end + 1 < len(words) and not words[end].endswith(")"):
                    end += 1
                value, index = " ".join([value] + words[index + 1:end + 1]).strip("()"), end
            self._variables[name] = (self._variables.get(name, "") + (" " if is_array else "") if appending else "") + value
            index += 1


class ToolPolicy:
    """도구 사건(PreToolUse · PostToolUse · PreCompact · SubagentStart) 하나의 입력을 읽어 표지를 남기거나, 규칙에 걸리면 거절을 낸다."""

    def __init__(self, payload: dict) -> None:
        self._payload = payload
        self._tool_name = str(payload.get("tool_name", ""))
        if self._tool_name == "Shell":
            self._tool_name = "Bash"
        elif self._tool_name.startswith("MCP:"):
            tool_name = self._tool_name[4:].strip()
            server_name = str(payload.get("mcp_server_name", ""))
            if tool_name.startswith("mcp__"):
                self._tool_name = tool_name
            elif "__" in tool_name:
                self._tool_name = "mcp__" + tool_name
            elif server_name:
                self._tool_name = f"mcp__{server_name}__{tool_name}"
            elif tool_name.startswith("codegraph_"):
                self._tool_name = f"mcp__codegraph__{tool_name}"
            elif tool_name in ("run_cdb_command", "run_kd_command"):
                self._tool_name = f"mcp__mcp-windbg__{tool_name}"
        self._tool_input = payload.get("tool_input") or {}
        self._table = RuleTable()
        self._shell_commands = None
        self._command_texts = None
        key = str(payload.get("agent_id") or payload.get("session_id") or payload.get("conversation_id") or "unknown")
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
        """파일 · 폴더 인자와 파일 거르개(Glob 의 pattern · Grep 의 glob)를 `/` 로 맞춘다. Grep 의 pattern 은 찾을 글이라 경로에 넣지 않는다(넣으면 `*.json` 만 찾는 Grep 도 끝이 정규식이라 확장자로 거를 수 없다)."""
        filter_name = "pattern" if self._tool_name == "Glob" else "glob"
        parts = [str(self._tool_input.get(name, "")) for name in ("file_path", "notebook_path", "path", filter_name) if self._tool_input.get(name)]
        if self._tool_name == "Grep" and self._tool_input.get("type") and not self._tool_input.get("glob"):
            parts.append("*." + str(self._tool_input["type"]))   # rg 형식 이름은 대개 확장자와 같다(json · cpp · py)
        return "/" + "/".join(parts).replace("\\", "/").lstrip("/")

    def message_text(self) -> str:
        """다른 에이전트에게 보내는 글(SendMessage 의 message · Agent 의 prompt)입니다."""
        return " ".join(str(self._tool_input.get(name, "")) for name in ("message", "prompt"))

    def search(self, pattern: str, text: str):
        return self._table.regex(pattern).search(text)

    def shell_commands(self) -> list:
        """셸 도구의 명령을 단순 명령마다 낱말로 푼 것입니다."""
        if self._shell_commands is None:
            self._shell_commands = ShellCommand(self.command(), self._tool_name == "PowerShell").commands
        return self._shell_commands

    def find_command_marker(self, command: SimpleCommand) -> str | None:
        """단순 명령이 표지를 남기는 명령(codegraph CLI)이면 그 표지입니다. 풀어 낸 낱말로 보므로 명령 자리에 온 것만 맞는다(인자에 적힌 `codegraph query` 는 아니다)."""
        return next((entry["marker"] for entry in self._table.markers if entry.get("shell") and self.search(entry["shell"], command.text)), None)

    def shell_marker(self) -> str | None:
        """셸 명령 가운데 표지를 남기는 단순 명령이 있으면 그 표지입니다."""
        if self._tool_name not in ("Bash", "PowerShell"):
            return None
        return next((marker for marker in map(self.find_command_marker, self.shell_commands()) if marker), None)

    def marker_for(self) -> str | None:
        if self._tool_name == "Skill":
            # 전체 이름으로 남긴다: 플러그인 `humanizer:humanizer` 가 저장소 스킬 규칙(skill:<이름>)을 풀면 저장소 규칙 없이 지나간다.
            return "skill:" + str(self._tool_input.get("skill", "")).lstrip("/")
        for entry in self._table.markers:
            if not entry.get("tool") or self.search(entry["tool"], self._tool_name) is None:
                continue
            if not entry.get("path"):
                return entry["marker"]
            found = self.search(entry["path"], self.target_path())   # 규칙 문서 읽기 — `doc:{1}` 의 {1} 은 경로의 첫 무리(문서 이름)
            if found:
                return entry["marker"].replace("{1}", found.group(1))
        return self.shell_marker()

    def find_exempt_marker(self, command: SimpleCommand) -> str | None:
        """셸 규칙에서 빼는 단순 명령이면 그 표지입니다. 표지를 남기는 명령(codegraph CLI)의 질의 글에 든 `grep` · `find` 같은 낱말이 규칙에 걸리지 않게 뺀다.
        명령 줄 전체를 빼지 않으므로 `codegraph query x; git stash` 의 뒤 명령은 그대로 걸린다."""
        return self.find_command_marker(command) if self._tool_name in ("Bash", "PowerShell") else None

    def command_texts(self) -> tuple:
        """`shell` 정규식이 볼 명령 글입니다. 셸 도구는 적은 그대로와 낱말로 풀어 다시 적은 글 둘이고, 셸이 아닌 도구(디버거 MCP 의 `command`)는 셸 문법이 아니라 적은 그대로만이다.

        다시 적은 글은 단순 명령이 줄 · 구분 글자 바로 뒤에서 시작한다(들여쓰기를 떼고 예약어 · 변수 대입은 제 줄에 둔다). 규칙이 명령 자리를 `(^|[;&|(]\\s*)git` 꼴로
        찾아서 ` git push`(앞 공백) · `then git push` · `X=1 git push` 가 지나갔다. 빼는 명령은 표지 이름으로 바꿔 적어 앞뒤 구분 글자(`|`)가 제자리에 남는다."""
        if self._command_texts is None:
            if self._tool_name in SHELL_TOOLS:
                written, parsed = [], []
                for command in self.shell_commands():
                    marker = self.find_exempt_marker(command)
                    written.append((f" {marker} " if marker else command.raw) + command.separator)
                    parsed.append("".join(word + "\n" for word in command.prefix) + (marker or command.text)
                                  + (command.separator if "\n" in command.separator or not command.separator else f" {command.separator} "))
                written, parsed = "".join(written), "".join(parsed)
                self._command_texts = (written,) if parsed == written else (written, parsed)
            else:
                self._command_texts = (self.command(),)
        return self._command_texts

    def runs_program_with_argument(self, commands: list, argv: dict, depth: int = 0) -> bool:
        """단순 명령 가운데 `program` 낱말 뒤에 `argument` 낱말이 오는 것이 있나. `shells`(명령 글을 받아 돌리는 프로그램) 뒤의 따옴표 글은 명령으로 한 번 더 풀어 본다."""
        for command in commands:
            for index, word in enumerate(command.words):
                later = command.words[index + 1:]
                if self.search(argv["program"], word) and any(self.search(argv["argument"], item) for item in later):
                    return True
                if depth < MAX_SHELL_DEPTH and self.search(argv["shells"], word):
                    for item in later:
                        # 안쪽 글이 어느 셸의 것인지는 바깥에서 알 수 없어 두 문법으로 다 풀어 본다.
                        if " " in item and any(self.runs_program_with_argument(ShellCommand(item, powershell).commands, argv, depth + 1) for powershell in (False, True)):
                            return True
        return False

    def matches_command(self, rule: dict) -> bool:
        """명령이 규칙의 `shell`(명령 글의 정규식)이나 `argv`(풀어 낸 낱말)에 맞나."""
        shell = rule.get("shell")
        unless_shell = rule.get("unlessShell")
        if shell and unless_shell and self._tool_name in SHELL_TOOLS:
            for command in self.shell_commands():
                texts = (command.raw, "".join(word + "\n" for word in command.prefix) + command.text)
                if (any(self.search(shell, text) is not None for text in texts)
                        and not any(self.search(unless_shell, text) is not None for text in texts)):
                    return True
            return False
        if shell and any(self.search(shell, text) is not None for text in self.command_texts()):
            return True
        if "argv" not in rule or self._tool_name not in SHELL_TOOLS:
            return False
        return self.runs_program_with_argument([command for command in self.shell_commands() if self.find_exempt_marker(command) is None], rule["argv"])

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
        if self._tool_name in SHELL_TOOLS or (rule.get("shell") and not rule.get("path")):
            # 셸 밖의 명령 도구(MCP 디버거의 `command` 인자)도 shell 정규식으로 본다
            return self.matches_command(rule)
        if rule.get("text"):
            return self.search(rule["text"], self.message_text()) is not None
        if not rule.get("path") or self.search(rule["path"], self.target_path()) is None:
            return False
        if rule.get("exceptPath") and self.search(rule["exceptPath"], self.target_path()) is not None:
            return False
        if rule.get("newFileOnly") and os.path.exists(str(self._tool_input.get("file_path", ""))):
            return False
        if rule.get("jsonMarker") and not self.has_json_marker(rule["jsonMarker"]):
            return False
        if rule.get("addedDeclaration") and not self.adds_declaration(rule["addedDeclaration"]):
            return False
        return "stemTables" not in rule or self._table.find_stem_hit(self.target_path(), rule["stemTables"]) is not None

    def adds_declaration(self, pattern: str) -> bool:
        """Edit · Write 가 옛 글에 없던 선언 이름을 들이는가. @p pattern 에서 맞은 무리가 이름이고, 옛 글은 Edit 면 old_string, Write 면 지금 파일이다."""
        new = self._tool_input.get("new_string", self._tool_input.get("content", ""))
        old = self._tool_input.get("old_string")
        if old is None:
            try:
                with open(str(self._tool_input.get("file_path", "")), encoding="utf-8", errors="replace") as file:
                    old = file.read()
            except OSError:
                old = ""
        compiled = self._table.regex(pattern)
        names = lambda text: {next(filter(None, match.groups())) for match in compiled.finditer(str(text))}
        return bool(names(new) - names(old))

    def has_json_marker(self, key: str) -> bool:
        """고칠 파일이 루트 객체에 칸 @p key 를 든 JSON 인가(생성물 표지 `_generated`). 파일 이름이 아니라 내용으로 가른다. 없거나 읽지 못하면 아니다."""
        try:
            with open(str(self._tool_input.get("file_path", "")), encoding="utf-8") as file:
                root = parse_json(file.read())
        except (OSError, ValueError):
            return False
        return isinstance(root, dict) and key in root

    def covered_tokens(self) -> set[str]:
        """CodeGraph 호출이 보여 준 파일 — 질의 · 명령에 적은 낱말과 응답에 나온 소스 파일 이름(소문자, 확장자 뗀 것도)."""
        found = {word.lower() for word in self._table.regex(IDENTIFIER).findall(dump_json(self._tool_input))}
        response = self._payload.get("tool_response", self._payload.get("tool_output", self._payload.get("result_json", "")))
        for name in self._table.regex(SOURCE_FILE).findall(dump_json(response)):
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
        start = self._table.table["_subagentStart"]
        lines = start["context"] + (start["editors"]["context"] if self._payload.get("agent_type") in start["editors"]["agentTypes"] else [])
        disabled = self._table.table.get("_localDisabledRule")
        if disabled:
            lines = lines + [f"[로컬 덮어쓰기] 이 폴더의 {LOCAL_RULES_PATH} 가 규칙 {disabled} 을 껐다(사람이 만든 실험 설정)."]
        return {"hookSpecificOutput": {"hookEventName": "SubagentStart", "additionalContext": "\n".join(lines)}}

    def find_rule_refusal(self) -> str | None:
        """걸린 규칙 가운데 요구 표지가 없는 첫 규칙의 거절 글입니다."""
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
                return f"[도구 정책 {rule['name']}] {rule['hint']} 그 뒤에 이 호출을 다시 한다(CLAUDE.md 보조 도구, 규칙 .claude/hooks/HookRules.json 의 _rules)."
        return None

    def find_agent_prompt_refusal(self) -> str | None:
        """작업자에게 일을 맡기는 호출(Agent)이 작업 종류 표에 어긋나면 그 거절 글입니다."""
        if self._tool_name != "Agent":
            return None
        table = self._table.table
        return validate_agent_prompt(self._tool_input, table["_agentPrompt"], tuple(table["_subagentStart"]["editors"]["agentTypes"]))

    def on_pre_tool_use(self) -> dict | None:
        reasons = [reason for reason in (self.find_rule_refusal(), self.find_agent_prompt_refusal()) if reason]
        if not reasons:
            return None
        return {"hookSpecificOutput": {"hookEventName": "PreToolUse", "permissionDecision": "deny", "permissionDecisionReason": " / ".join(reasons)}}


def search_text(pattern: str, text: str):
    """규칙 캐시에 없는 정규식(Agent 지시문 · 마지막 답 검사)을 re 로 본다. 드문 사건이라 re 를 들이는 값을 그때만 치른다."""
    import re
    return re.search(pattern, text)


def find_missing(prompt: str, rules: dict, kind: dict) -> list[str]:
    """공통 필수 문구와 그 종류만의 필수 문구(kind 의 required) 가운데 지시문에 없는 것의 이름입니다."""
    items = rules["required"] + kind.get("required", [])
    return [item["name"] for item in items if not any(search_text(pattern, prompt) for pattern in item["anyOf"])]


def find_forbidden(prompt: str, rules: dict) -> list[str]:
    """지시문이 담으면 안 되는 꼴(`forbidden`) 가운데 맞은 것의 이름입니다. `unlessAnyOf` 가 맞으면 뺀다."""
    found = []
    for item in rules.get("forbidden", []):
        if any(search_text(pattern, prompt) for pattern in item["anyOf"]) and not any(search_text(pattern, prompt) for pattern in item.get("unlessAnyOf", [])):
            found.append(item["name"])
    return found


def validate_agent_prompt(tool_input: dict, rules: dict, editor_types: tuple[str, ...] = ()) -> str | None:
    """Agent 호출을 표(`_agentPrompt`)로 보고 거절 사유를 돌려준다. 통과면 None. @p editor_types 는 작업 규칙을 주입받는 에이전트(`_subagentStart.editors.agentTypes`)다.

    - 지시문의 `작업 종류: <키>` 가 `kinds` 의 한 줄을 고른다. 호출의 subagent_type · model · effort 가 그 줄 밖이면 거절한다.
      일의 무게에 맞는 모델 · effort 를 고르게 해 토큰을 아낀다(사용자 요청 2026-11-26).
    - 코드를 고치는 종류(edits)는 @p editor_types 의 에이전트로만 띄운다. 작업 규칙(C++17 · 빌드 금지 · 새 린트 금지 …)은 SubagentStart 가 그 에이전트에게
      주입하므로(C++20 을 써 통합 빌드가 수백 곳 깨졌다, 2026-11-13) 지시문에서는 그 띄움에만 있는 것(범위 · 완료 조건)만 본다.
    - 이 기계에서 실패하는 isolation 값(`refusedIsolation`, worktree)은 종류와 상관없이 거절하고 대신할 길을 알린다.
    """
    refused = rules["refusedIsolation"].get(tool_input.get("isolation", ""))
    if refused:
        return refused
    subagent_type = tool_input.get("subagent_type") or "general-purpose"
    if subagent_type == "fork":
        return None  # 포크는 부모의 모델 · effort · 지시를 그대로 잇는다
    kinds = rules["kinds"]
    prompt = tool_input.get("prompt", "")
    match = search_text(KIND_PATTERN, prompt)
    if match is None or match.group(1) not in kinds:
        return "지시문에 `작업 종류: <키>` 가 없거나 표에 없는 키다. 키: " + " · ".join(kinds) + " (스킬 agent-dispatch 로 고른다)."
    name = match.group(1)
    kind = kinds[name]
    wrong = []
    if subagent_type not in kind["subagentTypes"]:
        wrong.append(f"subagent_type {subagent_type} → {' | '.join(kind['subagentTypes'])}")
    if tool_input.get("model") not in kind["models"]:
        wrong.append(f"model {tool_input.get('model')} → {' | '.join(kind['models'])}")
    if tool_input.get("effort") not in kind["efforts"]:
        wrong.append(f"effort {tool_input.get('effort')} → {' | '.join(kind['efforts'])}")
    if wrong:
        return f"작업 종류 {name} 에 맞지 않는 호출: " + ", ".join(wrong) + " (.claude/hooks/HookRules.json _agentPrompt.kinds)."
    # 낮은 모델(sonnet · haiku)은 판단이 필요 없게 입력이 정해진 일에만 쓴다 — 그 증거 문구를 지시문에 요구한다(`requiredByModel`).
    # effort 도 같다(`requiredByEffort`): 낮은 값은 범위가 좁다는 증거를, 가장 높은 값은 그럴 만한 일이라는 증거를 요구한다.
    unmet = [item["name"] for field in ("model", "effort") for item in kind.get(f"requiredBy{field.capitalize()}", {}).get(tool_input.get(field), [])
             if not any(search_text(pattern, prompt) for pattern in item["anyOf"])]
    if unmet:
        return f"작업 종류 {name} 를 이 모델 · effort 로 띄우려면 지시문에 있어야 한다: " + " · ".join(unmet) + " — 아니면 한 등급 옆 값으로 띄운다(.claude/hooks/HookRules.json _agentPrompt.kinds)."
    if kind["edits"]:
        if subagent_type not in editor_types:
            return f"작업 종류 {name} 는 코드를 고친다 — 작업 규칙을 주입받는 에이전트({' | '.join(editor_types)})로만 띄운다(.claude/hooks/HookRules.json _subagentStart.editors)."
        missing = find_missing(prompt, rules, kind)
        if missing:
            return "작업자 지시문에 빠진 것: " + " · ".join(missing) + " — 지시문에 적고 다시 맡긴다(.claude/hooks/HookRules.json _agentPrompt)."
        forbidden = find_forbidden(prompt, rules)
        if forbidden:
            return "작업자 지시문에 넣으면 안 되는 것: " + " · ".join(forbidden) + " (.claude/hooks/HookRules.json _agentPrompt.forbidden)."
    return None


def read_last_reply_text(transcript_path: str) -> str:
    """기록(JSONL)에서 마지막 어시스턴트 메시지의 글 조각을 잇는다. 도구 호출만 있는 메시지는 건너뛴다."""
    with open(transcript_path, encoding="utf-8", errors="replace") as stream:
        lines = stream.read().splitlines()
    for line in reversed(lines):
        try:
            entry = parse_json(line)
        except ValueError:
            continue
        if not isinstance(entry, dict) or entry.get("type") != "assistant":
            continue
        content = entry.get("message", {}).get("content", [])
        texts = [block.get("text", "") for block in content if isinstance(block, dict) and block.get("type") == "text"]
        if any(text.strip() for text in texts):
            return "\n".join(texts)
    return ""


def find_reply_problems(text: str, rules: dict) -> list[str]:
    """마지막 답 @p text 가 표(`_reply`)에 어긋나는 점들입니다 — 지어낸 말, 확인 없이 맺는 말, 남은 일을 넘기는 말, 한국어가 아닌 답."""
    import re
    problems = [f"'{term}' 는 내가 지어낸 말이다 — '{instead}' 로 쓴다" for term, instead in rules["bannedTerms"].items() if term in text]
    hedge = next((phrase for phrase in rules["hedgePhrases"] if phrase in text), None)
    if hedge and rules["hedgeExemptMarker"] not in text:
        problems.append(f"'{hedge}' 로 끝내지 않는다 — 도구로 지금 확인해 수 · 위치를 쓴다. 외부 · 사용자 결정이 정말 필요하면 '{rules['hedgeExemptMarker']} <이유>' 를 적는다(Integration.md 19행)")
    offer = next((phrase for phrase in rules["offerPhrases"] if phrase in text), None)
    if offer and rules["offerExemptMarker"] not in text:
        problems.append(f"'{offer}' 로 남은 일을 사용자에게 넘기지 않는다 — 범위 안의 빈틈 · 후속은 묻지 않고 이 턴에 한다. 법 · 비용 · 외부 공개 · 되돌리기 어려운 삭제 · 인증 변경만 '{rules['offerExemptMarker']} <무엇>' 을 적고 묻는다(CLAUDE.md 원칙 3 · 4)")
    body = re.sub(REPLY_STRIP, " ", text)
    hangul = len(re.findall(r"[가-힣]", body))
    latin = len(re.findall(r"[A-Za-z]", body))
    if hangul + latin >= rules["minLetters"] and hangul / (hangul + latin) < rules["minHangulRatio"]:
        problems.append(f"답이 한국어가 아니다(한글 {hangul} · 영문 {latin}) — 사용자에게 하는 모든 답 · 진행 문장은 한국어로 쓴다")
    return problems


def on_stop(payload: dict) -> dict | None:
    """턴을 끝내는 마지막 답이 한국어가 아니거나 금지한 말을 쓰면 막고 다시 쓰게 한다.

    사용자가 "한글로좀" · "왜 자꾸 영어로 하니" · "본트리가 뭔데" 를 되풀이해 말했다(2026-11-12 ~ 13). 기억 파일은 세션마다 다시 읽히지 않아 잊으므로 훅이 강제한다.
    """
    if payload.get("stop_hook_active"):
        return None  # 이미 한 번 막아 다시 쓰는 중이다 — 같은 턴에 두 번 막지 않는다(끝없는 되풀이 방지)
    # 답은 입력의 `last_assistant_message` 로 온다. Stop 때 기록 파일에 마지막 답이 아직 없을 수 있어(훅 문서 "Stop input") 그 칸이 없는 판에서만 기록을 읽는다.
    text = payload.get("last_assistant_message")
    if not isinstance(text, str) or not text.strip():
        text = read_last_reply_text(str(payload.get("transcript_path", "")))
    problems = find_reply_problems(text, RuleTable().table["_reply"])
    return {"decision": "block", "reason": "마지막 답을 다시 쓴다: " + " / ".join(problems)} if problems else None


# 사건 → 맡는 함수(입력을 받아 낼 JSON 객체나 None 을 돌려준다). `.claude/settings.json` 에 등록한 사건은 모두 여기 있어야 한다(test_tool_policy 가 본다).
HANDLERS = {
    "PreToolUse": lambda payload: ToolPolicy(payload).on_pre_tool_use(),
    "PostToolUse": lambda payload: ToolPolicy(payload).on_post_tool_use(),
    "PreCompact": lambda payload: ToolPolicy(payload).clear_skill_markers(),
    "SubagentStart": lambda payload: ToolPolicy(payload).on_agent_start(),
    "Stop": on_stop,
}


def main() -> int:
    try:
        payload = parse_json(sys.stdin.buffer.read().decode("utf-8"))
        event_name = payload.get("hook_event_name")
        event_name = {
            "preToolUse": "PreToolUse",
            "postToolUse": "PostToolUse",
            "preCompact": "PreCompact",
            "stop": "Stop",
        }.get(event_name, event_name)
        handler = HANDLERS[event_name]
    except (ValueError, KeyError, AttributeError) as error:
        # 읽지 못한 입력 · 맡지 않는 사건을 조용히 지나치면 훅이 꺼진 줄 모른다. 막지 않는 오류(종료 코드 1)로 기록에 알림을 남긴다.
        sys.stderr.write(f"hook_policy: 입력을 읽지 못했거나 맡지 않는 사건이다({error!r})\n")
        return 1
    try:
        output = handler(payload)
    except Exception as error:
        # 규칙 표 · 덮어쓰기 파일이 깨져도 종료 코드 1 로 넘기면 Claude Code 가 호출을 지나 보내 모든 규칙이 꺼진다. 도구 호출은 거절로 닫는다(fail closed).
        if event_name != "PreToolUse":
            sys.stderr.write(f"hook_policy: {event_name} 을 처리하지 못했다({error!r})\n")
            return 1
        output = {"hookSpecificOutput": {"hookEventName": "PreToolUse", "permissionDecision": "deny",
                                         "permissionDecisionReason": f"[도구 정책] 훅이 규칙을 읽지 못해 모든 도구 호출을 거절한다: {error}. 사람이 그 파일을 고치거나 지운다."}}
    if output is not None:
        sys.stdout.buffer.write(dump_json(output).encode("utf-8"))
    return 0
