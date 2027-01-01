"""
Scripts/lint/rules/python_style.py

`Scripts/` · `.claude/hooks/` 파이썬의 꼴(docs/agents/NamingCpp.md "Python"). 판정 둘이 파일마다 한 번 파싱한 사실(`_extract_module`, 색인 `repo_index`)을 나눠 쓴다.
- 꼴: 파일 하나만 본다 — 모듈 docstring 과 future import, 형식 주석, 옛 typing 이름, `os.path`, `raise SystemExit`, 텍스트 I/O 의 encoding, 환경 변수 기본값.
- 참조: 파일 사이를 본다 — 정의한 파일만 쓰는 최상위 함수의 `_`, 앞 폴더가 뒤 폴더를 쓰는 import(`_FOLDER_ORDER`).

왜 린트인가: 파이썬에는 private 함수도 빌드도 없다. 형식 검사기를 의존으로 들이지 않아 빠진 형식 주석을 막을 자리가 여기뿐이다.
"""

from __future__ import annotations

import ast
import io
import re
import tokenize
from typing import Any, Iterable, Iterator, Mapping, Sequence

from common.command_output import Problem
from common.project_constants import MINIMUM_PYTHON_VERSION
from common.project_paths import SCRIPT_TEST_ROOT
from common.repo_index import LintScope, expand_facts, fold_facts, list_repo_files, open_facts
from lint.lint_rule import LintRule

_TOOL_ROOT = "Tools/DCC/Blender/"   # Blender 애드온 — `register` · `unregister` 는 Blender 가 이름으로 부른다
_MODULE_ROOTS = (SCRIPT_TEST_ROOT, "Scripts/", ".claude/hooks/", _TOOL_ROOT)   # 모듈 이름은 이 폴더부터 센다(`sys.path` 에 드는 폴더 — 테스트는 쓰는 쪽으로만 센다). 테스트 뿌리가 `Scripts/` 안이라 먼저 맞춘다
_OLD_TYPING_NAMES = frozenset({"Optional", "Union", "List", "Dict", "Set", "FrozenSet", "Tuple", "Type"})
_OS_PATH_ONLY_NAMES = frozenset({"normpath", "relpath", "commonpath", "commonprefix", "expandvars", "splitext", "normcase", "sep"})   # pathlib 에 짝이 없다
_MEASURED_REASON_RE = re.compile(r"(?=.*(?:os\.path|pathlib|Path\b)).*\d\s*(?:ms|µs|μs|초|배)")   # 재 본 수치가 있는 까닭 줄
_TEXT_MODE_RE = re.compile(r"[rwaxt+]+\Z")
_RUNNER_NAMES = frozenset({"main", "load_tests", "setUpModule", "tearDownModule"})   # 이름으로 부르는 쪽이 파이썬 관례 · unittest 다
_TOOL_ENTRY_NAMES = frozenset({"register", "unregister"})
_CAMEL_CASE_RE = re.compile(r"_*[a-z][a-z0-9]*[A-Z]")
# `Scripts/` 폴더의 차례 — 제 폴더와 앞 폴더만 import 한다(docs/agents/FolderLayout.md 3 절). 테스트(`Scripts/Test/`)는 제 코드를 부르는 쪽까지 보므로 보지 않는다. 새 폴더는 여기에 자리를 정하고 들어온다.
_FOLDER_ORDER = ("common", "network_sessions", "generators", "environment_setup", "assets", "lint", "packaging", "source_edit", "verify")

_Function = (ast.FunctionDef, ast.AsyncFunctionDef)


def _read_dotted(node: ast.AST) -> str | None:
    """이름 · 속성 사슬의 글(`os.path`). 그 밖의 식은 None. `ast.unparse` 는 파일마다 100 번 넘게 불려 이 규칙 시간의 5% 였다."""
    list_part: list[str] = []
    while isinstance(node, ast.Attribute):
        list_part.append(node.attr)
        node = node.value
    if not isinstance(node, ast.Name):
        return None
    return ".".join([node.id, *reversed(list_part)])


def _read_last_name(node: ast.AST) -> str:
    """이름 · 속성 식의 끝 이름(`mock.patch` 의 `patch`, `make().patch` 도). 그 밖의 식은 빈 글."""
    return node.id if isinstance(node, ast.Name) else node.attr if isinstance(node, ast.Attribute) else ""


def _find_annotation_problems(list_node: Iterable[ast.AST]) -> Iterator[tuple[int, str]]:
    """@p list_node 는 `ast.walk` 차례다(클래스가 제 메서드보다 앞)."""
    set_bound: set[int] = set()
    for node in list_node:
        if isinstance(node, ast.ClassDef):
            set_bound.update(id(method) for method in node.body if isinstance(method, _Function)
                             and not any(isinstance(decorator, ast.Name) and decorator.id == "staticmethod" for decorator in method.decorator_list))
        if not isinstance(node, _Function):
            continue
        arguments = node.args
        list_parameter = [*arguments.posonlyargs, *arguments.args][1 if id(node) in set_bound else 0:]
        list_parameter += [*arguments.kwonlyargs, *(extra for extra in (arguments.vararg, arguments.kwarg) if extra is not None)]
        list_missing = [parameter.arg for parameter in list_parameter if parameter.annotation is None] + (["반환"] if node.returns is None else [])
        if list_missing:
            yield node.lineno, f"'{node.name}' 의 형식 주석이 없다: {', '.join(list_missing)}"


def _is_text_open_without_encoding(call: ast.Call) -> bool:
    """텍스트로 여는데 encoding 을 적지 않았다. `tarfile.open(path)` 처럼 첫 인자가 모드가 아닌 `.open` 은 텍스트 열기가 아니다."""
    if any(keyword.arg in ("encoding", None) for keyword in call.keywords):
        return False
    if _read_last_name(call.func) == "TextIOWrapper":
        return len(call.args) < 2
    is_builtin = isinstance(call.func, ast.Name) and call.func.id == "open"
    method = call.func.attr if isinstance(call.func, ast.Attribute) else ""
    if method in ("read_text", "write_text"):
        return len(call.args) < (1 if method == "read_text" else 2)
    if not is_builtin and method != "open":
        return False
    mode_index = 1 if is_builtin else 0
    mode = next((keyword.value for keyword in call.keywords if keyword.arg == "mode"), call.args[mode_index] if len(call.args) > mode_index else ast.Constant("r"))
    return isinstance(mode, ast.Constant) and isinstance(mode.value, str) and _TEXT_MODE_RE.match(mode.value) is not None


def _find_variable_name(node: ast.AST) -> str:
    """마디가 새로 짓는 변수 · 매개변수 · 속성(`self.`) 이름. 남의 객체의 칸(`status.dwLength`)은 바깥 철자라 보지 않는다."""
    if isinstance(node, ast.arg):
        return node.arg
    if isinstance(node, ast.Name) and isinstance(node.ctx, ast.Store):
        return node.id
    if isinstance(node, ast.Attribute) and isinstance(node.ctx, ast.Store) and isinstance(node.value, ast.Name) and node.value.id == "self":
        return node.attr
    return ""


def _find_node_problems(node: ast.AST) -> Iterator[tuple[int, str]]:
    """마디 하나로 정해지는 꼴(`os.path` 는 파일의 까닭 줄도 봐야 해 `_find_form_problems` 가 본다)."""
    if isinstance(node, ast.Raise) and node.exc is not None:
        raised = node.exc.func if isinstance(node.exc, ast.Call) else node.exc
        if isinstance(raised, ast.Name) and raised.id == "SystemExit":
            yield node.lineno, "`raise SystemExit` 를 쓰지 않는다 — 명령의 실패는 `CommandError`, 진입점은 `sys.exit(…main())`"
    elif isinstance(node, ast.ImportFrom) and node.module == "typing":
        list_old = sorted(name.name for name in node.names if name.name in _OLD_TYPING_NAMES)
        if list_old:
            yield node.lineno, f"typing 의 {', '.join(list_old)} 대신 `X | None` · 내장 제네릭(`list[str]`)을 쓴다"
    elif isinstance(node, ast.Call):
        if _is_text_open_without_encoding(node):
            yield node.lineno, '텍스트 I/O 에 `encoding="utf-8"` 이 없다 — 기본값은 기계마다 다르다'
        if len(node.args) + len(node.keywords) > 1 and _read_dotted(node.func) in ("os.environ.get", "os.getenv"):
            yield node.lineno, "환경 변수에 기본값을 주지 않는다 — 없으면 `None` 으로 가르거나 멈춘다"


def _find_new_string_syntax(text: str) -> Iterator[tuple[int, str]]:
    """3.12 부터 읽는 f-string — 바꿈 칸 안의 바깥 따옴표 · 역슬래시 · 주석, 한 겹 따옴표 안의 줄 바꿈. `ast.parse` 는 `feature_version` 을 주어도 받는다(3.11 에서 돌면 파싱이 먼저 진다)."""
    list_quote: list[str] = []   # 열린 f-string 의 따옴표(바깥부터)
    for token in tokenize.generate_tokens(io.StringIO(text).readline):
        type_name = tokenize.tok_name[token.type]
        if type_name == "FSTRING_END":
            list_quote.pop()
            continue
        list_outer = list_quote[:-1] if type_name == "FSTRING_MIDDLE" else list_quote   # 가장 안쪽의 글 토막은 바꿈 칸 밖이다
        if list_outer and (type_name == "COMMENT" or "\\" in token.string or any(quote in token.string or len(quote) == 1 and "\n" in token.string for quote in list_outer)):
            yield token.start[0], f"Python {'.'.join(map(str, MINIMUM_PYTHON_VERSION))} 이 읽지 못하는 f-string 이다 — 바꿈 칸의 식을 변수로 뺀다"
        if type_name == "FSTRING_START":
            list_quote.append(token.string.lstrip("fFrR"))


def _find_form_problems(tree: ast.Module, list_node: list[ast.AST], text: str) -> list[tuple[int, str]]:
    """파일 하나의 (줄, 까닭) 목록."""
    if not tree.body:
        return []   # 빈 `__init__.py`
    list_problem: list[tuple[int, str]] = []
    if ast.get_docstring(tree) is None:
        list_problem.append((1, "모듈 docstring 이 없다"))
    if not any(isinstance(node, ast.ImportFrom) and node.module == "__future__" and node.names[0].name == "annotations" for node in tree.body):
        list_problem.append((1, "`from __future__ import annotations` 가 없다"))
    list_problem += _find_annotation_problems(list_node)
    list_problem += _find_new_string_syntax(text)
    list_path_import: list[int] = []
    list_path_call: list[int] = []
    for node in list_node:
        list_problem += _find_node_problems(node)
        if _CAMEL_CASE_RE.match(name := _find_variable_name(node)):
            list_problem.append((node.lineno, f"'{name}' — 변수 · 매개변수 · 속성은 snake_case(docs/agents/NamingCpp.md Python)"))
        if isinstance(node, ast.Attribute):
            if node.attr not in _OS_PATH_ONLY_NAMES and _read_dotted(node.value) == "os.path":
                list_path_call.append(node.lineno)
        elif (isinstance(node, ast.ImportFrom) and (node.module == "os.path" or node.module == "os" and any(name.name == "path" for name in node.names))
              or isinstance(node, ast.Import) and any(name.name == "os.path" for name in node.names)):
            list_path_import.append(node.lineno)
    if list_path_call and any(_MEASURED_REASON_RE.match(line) for line in text.split("\n")):
        list_path_call = []
    list_problem += [(line, "`os.path` 대신 `pathlib.Path` 를 쓴다 — 재 보고 느린 길이면 이유와 수치를 주석에 적는다") for line in (*list_path_import, *list_path_call)]
    return sorted(list_problem)


def _get_module_name(path: str) -> str:
    """`Scripts/lint/lint.py` → `lint.lint`, 패키지의 `__init__.py` → 폴더 이름."""
    root = next(root for root in _MODULE_ROOTS if path.startswith(root))
    return path[len(root):].removesuffix(".py").replace("/", ".").removesuffix(".__init__")


def _extract_module(path: str, text: str) -> dict[str, Any]:
    """파일 하나의 사실 — 꼴의 (줄, 까닭), 정의한 최상위 함수, 밖의 모듈에서 가리킨 이름(모듈 → 이름). 한 번 파싱하고 한 번 걷는다."""
    text = text.removeprefix("\ufeff")
    try:
        tree = ast.parse(text)
    except SyntaxError as error:
        return {"form": [(error.lineno or 1, f"파이썬으로 읽지 못한다: {error.msg}")], "defined": [], "used": []}
    list_node = list(ast.walk(tree))
    return {"form": _find_form_problems(tree, list_node, text), **_extract_references(path, tree, list_node)}


def _extract_references(path: str, tree: ast.Module, list_node: list[ast.AST]) -> dict[str, Any]:
    list_package = _get_module_name(path).split(".")
    if not path.endswith("/__init__.py"):
        list_package.pop()
    map_alias: dict[str, str] = {}
    set_used: set[tuple[str, str]] = set()
    for node in list_node:
        if isinstance(node, ast.Import):
            for name in node.names:
                map_alias[name.asname or name.name] = name.name
                set_used.add((name.name, ""))
        elif isinstance(node, ast.ImportFrom):
            list_base = list_package[:len(list_package) - node.level + 1] if node.level else []
            module = ".".join([*list_base, *([node.module] if node.module else [])])
            for name in node.names:
                map_alias[name.asname or name.name] = f"{module}.{name.name}"
                set_used |= {(module, ""), (module, name.name), (f"{module}.{name.name}", "")}
    for node in list_node:
        if isinstance(node, ast.Attribute) and (module := map_alias.get(_read_dotted(node.value) or "")) is not None:
            set_used.add((module, node.attr))
        elif isinstance(node, ast.Call) and node.args:
            called = _read_last_name(node.func)
            target = node.args[0]
            if called.endswith("patch") and isinstance(target, ast.Constant) and isinstance(target.value, str):
                module, _, attribute = target.value.rpartition(".")
                set_used.add((module, attribute))
            elif (called in ("object", "multiple") and isinstance(node.func, ast.Attribute) and _read_last_name(node.func.value).endswith("patch")
                  and (module := map_alias.get(_read_dotted(target) or "")) is not None):
                if called == "multiple":
                    set_name = {str(keyword.arg) for keyword in node.keywords}
                elif len(node.args) > 1 and isinstance(node.args[1], ast.Constant):
                    set_name = {str(node.args[1].value)}
                else:   # 이름을 표에서 돌며 바꾼다 — 그 파일의 식별자 꼴 문자열을 모두 가리킨 것으로 본다
                    set_name = {text.value for text in list_node if isinstance(text, ast.Constant) and isinstance(text.value, str) and text.value.isidentifier()}
                set_used |= {(module, name) for name in set_name}
    return {"defined": [node.name for node in tree.body if isinstance(node, _Function)], "used": sorted(set_used)}


def _find_order_problems(path: str, list_used: Iterable[Sequence[str]]) -> list[Problem]:
    """`Scripts/<폴더>/` 파일이 뒤 폴더를 import 하는 줄과, 차례에 없는 폴더."""
    list_part = path.split("/")
    if list_part[0] != "Scripts" or len(list_part) < 3 or path.startswith(SCRIPT_TEST_ROOT):
        return []
    if list_part[1] not in _FOLDER_ORDER:
        return [Problem(f"폴더 `{list_part[1]}` 의 자리가 `_FOLDER_ORDER` 에 없다 — 하는 일이 맞는 폴더에 두거나 차례에 넣는다", path)]
    set_later = set(_FOLDER_ORDER[_FOLDER_ORDER.index(list_part[1]) + 1:])
    list_module = sorted({module for module, _ in list_used if module.split(".")[0] in set_later})
    return [Problem(f"뒤 폴더의 '{module}' 을 import 한다 — 함께 쓰는 코드를 앞 폴더로 옮긴다(차례 {' → '.join(_FOLDER_ORDER)})", path) for module in list_module[:1]]


def _evaluate_references(map_fact: Mapping[str, Mapping[str, Any]]) -> list[Problem]:
    """파이썬 파일(경로 → `_extract_module`) 전부에서 `_` 가 쓰이는 범위와 어긋난 함수와, 폴더 차례를 거스르는 import 를 "파일: 까닭" 줄로 돌려준다."""
    map_user: dict[tuple[str, str], set[str]] = {}
    for path, fact in map_fact.items():
        for module, name in fact.get("used", ()):
            map_user.setdefault((module, name), set()).add(path)
    list_problem: list[Problem] = []
    for path, fact in sorted(map_fact.items()):
        module = _get_module_name(path)
        for name in fact.get("defined", ()):
            list_outside = sorted(map_user.get((module, name), set()) - {path})
            if list_outside and name.startswith("_") and not name.startswith("__"):
                list_problem.append(Problem(f"'{name}' 을 다른 파일({list_outside[0]})이 쓴다 — 앞 `_` 를 뗀다", path))
            elif not list_outside and not name.startswith("_") and name not in _RUNNER_NAMES and not (path.startswith(_TOOL_ROOT) and name in _TOOL_ENTRY_NAMES):
                list_problem.append(Problem(f"'{name}' 은 이 파일만 쓴다 — 앞에 `_` 를 붙인다", path))
        list_problem += _find_order_problems(path, fact.get("used", ()))
    return list_problem


class PythonStyleRule(LintRule):
    id = "python-style"
    group = "모양"
    blocks = "형식 주석 없는 함수 · 한 파일만 쓰는데 `_` 없는 함수 · `os.path` · `raise SystemExit` · encoding 없는 텍스트 I/O · 뒤 폴더를 쓰는 import · camelCase 변수"
    why_not_type = "파이썬에는 private 함수도 빌드도 없고, 형식 검사기를 의존으로 들이지 않는다"

    def evaluate(self, scope: LintScope, found: Mapping[str, object]) -> list[Problem]:
        """꼴은 범위의 파일만, 참조는 저장소 전체를 본다. 사실은 색인에 있어 바뀐 파일만 파싱한다(`inspect` 로 꼴을 따로 보면 같은 파일을 두 번 파싱한다)."""
        if not scope.whole_repo and not scope.touches(_MODULE_ROOTS, suffixes=(".py",)):
            return []
        list_python = [file for file in list_repo_files(self.root) if file.startswith(_MODULE_ROOTS) and file.endswith(".py")]
        facts = open_facts(self.root, self.id, [__file__], list_python, _extract_module, contribute=fold_facts, in_interpreters=True)
        map_fact = expand_facts(facts.summary)
        list_problem: list[Problem] = []
        for path in scope.list_file:
            if path.startswith(_MODULE_ROOTS) and path.endswith(".py"):
                if path not in map_fact:   # 건너뛰면 검사 없이 지나간다
                    list_problem.append(Problem("UTF-8 이 아니거나 git 이 무시하는 파일이라 보지 못했다", path))
                    continue
                list_problem += [Problem(reason, path, line) for line, reason in map_fact[path]["form"]]
        return list_problem + self.remember(scope, "visibility", (facts.digest,), lambda: _evaluate_references(map_fact))

    def self_check(self) -> None:
        def find_form(text: str) -> list[tuple[int, str]]:
            return _extract_module("Scripts/a.py", text)["form"]

        head = '"""모듈"""\nfrom __future__ import annotations\n'
        for clean in ("", head, head + "class A:\n    def run(self, path: str, *rest: int) -> None: ...\n    @staticmethod\n    def make(name: str) -> str: ...\n",
                      head + 'import os, tarfile\nos.path.normpath("a")\ntarfile.open(path)\npath.open("rb")\nstatus.dwLength = 1\nMatrix3 = list\npath.read_text(encoding="utf-8")\nos.environ.get("X")\n',
                      head + "import os\n# pathlib 은 호출마다 5 ms 더 든다\nos.path.join(a, b)\n", head + "class ConfigError(SystemExit): ...\nraise ConfigError(1)\n",
                      head + 'f"{a[\'b\']:#x} {{\\n}} #\\n {b:{c}} {\'#\' * 3}"\nf"""{a["b"]}\n{c}"""\nio.TextIOWrapper(raw, "utf-8")\n'):
            assert find_form(clean) == [], (clean, find_form(clean))
        for bad, word in (("def run(path): ...\n", "path, 반환"), ("class A:\n    def run(self): ...\n", "반환"), ("def run(*rest) -> None: ...\n", "rest"),
                          ("from typing import Iterator, Optional\n", "Optional"), ("import os\nos.path.join(a, b)\n", "pathlib"), ("from os.path import join\n", "pathlib"),
                          ("raise SystemExit(1)\n", "CommandError"), ("path.read_text()\n", "encoding"), ('path.write_text("a")\n', "encoding"), ("open(path)\n", "encoding"),
                          ('path.open("w")\n', "encoding"), ('os.environ.get("X", "1")\n', "기본값"), ("def (\n", "읽지 못한다"),
                          ("binDir = 1\n", "snake_case"), ("def run(appPath: str) -> None: ...\n", "snake_case"), ("self.bClean = True\n", "snake_case"),
                          ("io.TextIOWrapper(raw)\n", "encoding"), ('f"{a["b"]}"\n', "읽지 못"), ('f"{f"a"}"\n', "읽지 못"), ("f\"{'\\n'.join(a)}\"\n", "읽지 못"),
                          ('f"""{a  # c\n}"""\n', "읽지 못"), ('f"{a\n}"\n', "읽지 못")):
            list_problem = find_form(head + bad)
            assert len(list_problem) == 1 and word in list_problem[0][1], (bad, list_problem)
        assert len(find_form("import json\n")) == 2

        def evaluate(map_text: Mapping[str, str]) -> list[Problem]:
            return _evaluate_references({path: _extract_module(path, text) for path, text in map_text.items()})

        map_text = {"Scripts/common/__init__.py": "from .tool import add_path as _add_path\n", "Scripts/common/tool.py": "def add_path(): ...\ndef _split(): ...\n",
                    "Scripts/lint/a.py": "import common.tool as tool\ndef shown(): ...\ndef read(): ...\ndef patched(): ...\ndef listed(): ...\ndef main(): ...\n",
                    "Scripts/Test/lint/test_a.py": 'from lint import a\na.shown()\nmock.patch.object(a, "read")\nmock.patch("lint.a.patched")\nfor name in ("listed",):\n    mock.patch.object(a, name)\n',
                    ".claude/hooks/hook.py": "def on_stop(): ...\n", ".claude/hooks/test_hook.py": "import hook\nmock.patch.multiple(hook, on_stop=1)\n"}
        assert evaluate(map_text) == [], evaluate(map_text)
        list_problem = evaluate({"Scripts/a.py": "def helper(): ...\n", "Scripts/d.py": "def _hidden(): ...\n", "Scripts/e.py": "import d\nd._hidden()\n"})
        assert [problem.path for problem in list_problem] == ["Scripts/a.py", "Scripts/d.py"] and "붙인다" in str(list_problem[0]) and "뗀다" in str(list_problem[1]), list_problem
        list_problem = evaluate({"Scripts/common/a.py": "def _run() -> None:\n    from lint.lint import x\n", "Scripts/lint/b.py": "import common.a\nfrom lint import c\n", "Scripts/lint/c.py": "from verify import d\n",
                                 "Scripts/Test/lint/test_b.py": "from verify import d\n", "Scripts/verify/d.py": "import lint.b\n", "Scripts/other/e.py": "import re\n", "Scripts/__main__.py": "import verify.d\n"})
        assert [problem.path for problem in list_problem] == ["Scripts/common/a.py", "Scripts/lint/c.py", "Scripts/other/e.py"], list_problem
