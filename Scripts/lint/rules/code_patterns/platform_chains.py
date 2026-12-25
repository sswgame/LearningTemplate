"""
Scripts/lint/rules/code_patterns/platform_chains.py

플랫폼 `#if` 사슬의 모양을 본다.

왜 린트인가. 전처리 갈래는 형식으로 막을 수 없다. `#if Windows #else` 는 "Windows 가 아니면 POSIX" 를 가정하고, `#if Windows #elif Linux` 뒤에 `#else` 가 없으면 새 플랫폼에서 몸이 조용히
비어, 새 플랫폼이 컴파일은 되고 틀린 가지를 타며 찾는 길이 런타임 실패뿐이다(2026-11-07 조사 — 92 + 24 곳). 언리얼 `PLATFORM_*` 처럼 빠진 플랫폼은 컴파일 오류로 낸다.

규칙:
1. 첫 조건이 플랫폼 매크로뿐인 사슬에 갈래가 둘 이상이면 끝은 `#else` + `#error` 다. 몸이 하나뿐인 `#if`(한 플랫폼만의 include · 파일 전체 가드)는 괜찮다.
2. `!defined( SW_PLATFORM_* )` 를 쓰지 않는다. 부정은 새 플랫폼까지 삼킨다. Windows 가 아닌 곳은 `SW_PLATFORM_POSIX` 다.

첫 조건에 다른 매크로가 섞인 사슬(`SW_PLATFORM_LINUX && SW_WITH_WAYLAND`, 내장 함수 고르기)은 기능 검사라 보지 않는다.
예외는 `Scripts/lint/rules/code_patterns/CodePatterns.json` 에 이유와 함께 적는다(데스크톱 전용 폴더 · 플랫폼 폴더 · 매크로 검사 파일).

CMake(`*.cmake` · `CMakeLists.txt`, ThirdParty 제외)도 같은 규칙이다 — `if(WIN32) … else()` 의 `else()` 가 몸을 가지면 Android · Emscripten 이 Linux 가지를
조용히 탄다. 플랫폼 검사(`WIN32` · `UNIX` · `CMAKE_SYSTEM_NAME STREQUAL` · `SW_PLATFORM_NAME STREQUAL` · 호스트 `CMAKE_HOST_*`)만으로 된 첫 조건의
사슬은 `else()` + `sw_log(<단계> FATAL_ERROR …)` 로 끝나고, 부정(`NOT WIN32`)만으로 된 조건은 `return()` · `FATAL_ERROR` 만 거는 가드일 때만 쓴다.
POSIX 계열은 `UNIX` · `CMAKE_HOST_UNIX` 로 이름을 적는다. 다른 변수가 섞인 조건(`WIN32 AND NOT SW_SHIPPING_BUILD`)은 기능 검사라 보지 않는다.

스크립트(`Scripts/**.py` · `.claude/hooks/*.py`)는 git 을 `common/git.py` 입구로만 띄운다(물려받은
저장소 환경 변수를 뺀다). 셸(`Scripts/**.sh`)과 CMake 는 git 을 띄우지 않는다(`execute_process` · `find_package(Git)` — 파이썬 단계로).
스크립트는 호스트 OS 를 `common/host_platform.py` 의 표에서만 읽는다 — `sys.platform` · `os.name` · `platform.system()` 을
다른 곳에서 물으면 `else` 가 "Windows 아니면 Linux" 가 된다. 표는 모르는 호스트에서 들여올 때 멈춘다.
`Scripts/**.py` 는 자식 프로세스를 `common/run_process.py`(run_process · spawn_process)로만 띄운다(`docs/agents/CppStyle.md` Existing facilities 의 Python `subprocess`).
곳마다 `subprocess.run` 을 부르면 출력을 시스템 코드 페이지로 읽고, 실행 파일이 없을 때 곳마다 다르게 죽는다. 입구 구현과 Scripts 를 들여올 수 없는 글은
`Scripts/lint/rules/code_patterns/CodePatterns.json` 의 `_processEntrance`(경로 → 까닭)다. `.claude/hooks/` 는 Scripts 를 들여오지 않는 따로 된 프로그램이라 보지 않는다.

`py -3 -m Scripts lint code-patterns [--self-check]` 로 돌리고, 커밋 훅이 돌린다.
"""

from __future__ import annotations

import re
from typing import Mapping, Sequence
from common.cpp_text import get_line_of
from common.host_platform import list_platform_folders
from common.project_paths import CODE_ROOTS
from common.project_constants import ENGINE_CPP_SUFFIXES

from lint.lint_rule import RulePart, SourceFile
from lint.lint_scope import LintScope
from lint.rule_tables import ExceptionTable

DIRECTIVE = re.compile(r"^\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b(.*)$")
PLATFORM_ONLY = re.compile(r"^!?defined\( SW_PLATFORM_\w+ \)(?: \|\| !?defined\( SW_PLATFORM_\w+ \))*$")
NEGATED = re.compile(r"!\s*defined\(\s*SW_PLATFORM_\w+\s*\)")


def _find_problems_in_text(path: str, text: str) -> list[str]:
    """글 하나의 사슬 모양 위반을 돌려준다."""
    list_problem: list[str] = []
    lines = text.split("\n")
    stack: list[list[tuple[str, str, int]]] = []
    for line_number, line in enumerate(lines, 1):
        match = DIRECTIVE.match(line)
        if match is None:
            continue
        keyword = match.group(1)
        condition = match.group(2).split("//")[0].strip()
        # `#ifdef X` · `#ifndef X` 는 `#if defined( X )` · `#if !defined( X )` 와 같은 사슬이다 — 맨 이름 그대로 두면 두 규칙 모두 빠져나간다
        if keyword in ("ifdef", "ifndef"):
            condition = f"{'!' if keyword == 'ifndef' else ''}defined( {condition} )"
        if keyword in ("if", "ifdef", "ifndef", "elif") and NEGATED.search(condition):
            list_problem.append(f"{path}:{line_number}: `!defined( SW_PLATFORM_* )` 는 새 플랫폼까지 삼킨다 — SW_PLATFORM_POSIX 나 플랫폼을 이름으로 적는다")
        if keyword in ("if", "ifdef", "ifndef"):
            stack.append([(keyword, condition, line_number)])
        elif keyword in ("elif", "else"):
            if stack:
                stack[-1].append((keyword, condition, line_number))
        elif stack:
            chain = stack.pop()
            if len(chain) < 2 or PLATFORM_ONLY.match(chain[0][1]) is None:
                continue
            last = chain[-1]
            if last[0] != "else":
                list_problem.append(f"{path}:{chain[0][2]}: 플랫폼 사슬에 `#else` 가 없어 새 플랫폼에서 몸이 조용히 빈다 — `#else` + `#error` 로 끝낸다")
            elif not any(body.lstrip().startswith("#error") for body in lines[last[2]:line_number - 1]):
                list_problem.append(f"{path}:{last[2]}: 플랫폼 사슬의 `#else` 가 몸을 가진다(남은 플랫폼을 가정한다) — `#elif defined( SW_PLATFORM_POSIX )` 처럼 이름으로 적고 `#else` + `#error` 로 끝낸다")
    return list_problem


def _is_exempt(path: str, table: ExceptionTable, platform_folders: Sequence[str]) -> bool:
    if table.allows_prefix("_exemptPaths", path):
        return True
    return any(part in platform_folders for part in path.split("/")[:-1])


# 여러 줄에 걸친 `if(` 도 사슬의 짝을 맞추려고 여는 줄만 본다 — 닫는 괄호가 없는 조건은 플랫폼 검사로 읽히지 않아 건너뛴다.
CMAKE_DIRECTIVE = re.compile(r"^\s*(if|elseif|else|endif)\s*\((?:(.*)\)\s*(?:#.*)?$|(.*)$)", re.I)
CMAKE_PLATFORM_ATOM = re.compile(
    r'^(?:NOT\s+)?(?:WIN32|UNIX|APPLE|ANDROID|EMSCRIPTEN|CMAKE_HOST_WIN32|CMAKE_HOST_UNIX|CMAKE_HOST_APPLE'
    r'|(?:CMAKE_SYSTEM_NAME|CMAKE_HOST_SYSTEM_NAME|SW_PLATFORM_NAME)\s+STREQUAL\s+"\w*")$')
CMAKE_GUARD_BODY = re.compile(r"^\s*(?:return\(\)|sw_log\(\s*\w+\s+FATAL_ERROR\b.*|#.*|)\s*$")
CMAKE_FATAL = re.compile(r"^\s*sw_log\(\s*\w+\s+FATAL_ERROR\b")
PYTHON_HOST_QUERY = re.compile(r"\bsys\.platform\b|\bos\.name\b|\bplatform\.system\(\)")
PYTHON_HOST_TABLE = "Scripts/common/host_platform.py"
# git 을 자식 프로세스로 직접 띄우는 줄(리스트 인자 · 셸 글) — 입구 `common/git.py`(run_git · run_git_in_hook_repository · run_git_bytes)만 띄운다.
PYTHON_DIRECT_GIT = re.compile(r"\b(?:subprocess\.(?:run|call|check_call|check_output|Popen)|Popen|shell)\s*\(\s*(?:\[\s*(?:[\"']git[\"']|gitExe\b|resolveGitExecutable\b)|f?[\"'][^\"']*\bgit\s)")
PYTHON_GIT_ENTRANCE = "Scripts/common/git.py"
# 자식 프로세스를 직접 띄우는 줄 — 입구 `common/run_process.py` 만 띄운다(형식 주석 `subprocess.Popen[bytes]` · 상수 `subprocess.PIPE` 는 부르지 않아 빠진다).
PYTHON_DIRECT_PROCESS = re.compile(r"\b(?:subprocess\.(?:run|call|check_call|check_output|Popen|getoutput|getstatusoutput)|os\.(?:system|popen))\s*\(")
PROCESS_PROBLEM = "자식 프로세스를 직접 띄운다"
# 셸: 명령 자리(줄 머리 · `;` `&` `|` `(` `$(` 뒤)의 `git`. 셸은 git 을 띄우지 않는다(파이썬 단계로 옮긴다).
SHELL_DIRECT_GIT = re.compile(r"(?:^|[;&|(]|\$\()\s*(?:command\s+)?git\s")
# CMake: 구성 중 git 을 띄우는 자리(`execute_process` · `add_custom_command` · `add_custom_target` 의 git · GIT_EXECUTABLE, find_package(Git)).
# 지금 CMake 는 git 을 띄우지 않는다 — 필요해지면 환경을 비우는 함수 하나를 cmake 쪽에 두고 이 예외에 그 파일을 적는다.
CMAKE_DIRECT_GIT = re.compile(r"\b(?:execute_process|add_custom_command|add_custom_target)\s*\((?:[^()]|\([^()]*\))*?\b(?:git|GIT_EXECUTABLE)\b|\bfind_package\s*\(\s*Git\b", re.I | re.S)
GIT_HINT = "물려받은 GIT_DIR · GIT_INDEX_FILE 을 빼는 입구를 거친다 — 커밋 훅이 넘긴 환경을 물려받으면 다른 저장소를 가리킨 git 이 훅의 저장소를 건드린다"


def _is_cmake_platform_only(condition: str) -> bool:
    """`OR` 로 이은 원자가 모두 플랫폼 검사면 True 다(다른 변수가 섞이면 기능 검사라 보지 않는다)."""
    list_atom = [atom.strip() for atom in re.split(r"\s+OR\s+", condition.strip())]
    return bool(list_atom) and all(CMAKE_PLATFORM_ATOM.match(atom) for atom in list_atom)


def _find_cmake_problems_in_text(path: str, text: str) -> list[str]:
    """CMake 글 하나의 플랫폼 사슬 위반을 돌려준다."""
    list_problem: list[str] = []
    lines = text.split("\n")
    stack: list[list[tuple[str, str, int]]] = []
    for line_number, line in enumerate(lines, 1):
        match = CMAKE_DIRECTIVE.match(line)
        if match is None:
            continue
        keyword = match.group(1).lower()
        condition = match.group(2) if match.group(2) is not None else f"<multi-line> {match.group(3)}"
        if keyword == "if":
            stack.append([(keyword, condition, line_number)])
        elif keyword in ("elseif", "else"):
            if stack:
                stack[-1].append((keyword, condition, line_number))
        elif stack:
            chain = stack.pop()
            first = chain[0]
            if not _is_cmake_platform_only(first[1]):
                continue
            if first[1].strip().startswith("NOT") and len(chain) == 1:
                if not all(CMAKE_GUARD_BODY.match(body) for body in lines[first[2]:line_number - 1]):
                    list_problem.append(f"{path}:{first[2]}: 플랫폼 부정(`if(NOT WIN32)`)이 몸을 가진다(남은 플랫폼을 가정한다) — 플랫폼을 이름으로 적고 `else()` + `sw_log(<단계> FATAL_ERROR …)` 로 끝낸다")
                continue
            if len(chain) < 2:
                continue
            last = chain[-1]
            if last[0] != "else":
                list_problem.append(f"{path}:{first[2]}: 플랫폼 사슬에 `else()` 가 없어 새 플랫폼에서 몸이 조용히 빈다 — `else()` + `sw_log(<단계> FATAL_ERROR …)` 로 끝낸다")
            elif not any(CMAKE_FATAL.match(body) for body in lines[last[2]:line_number - 1]):
                list_problem.append(f"{path}:{last[2]}: 플랫폼 사슬의 `else()` 가 몸을 가진다(남은 플랫폼을 가정한다) — `elseif(UNIX)` 처럼 이름으로 적고 `else()` + `sw_log(<단계> FATAL_ERROR …)` 로 끝낸다")
    return list_problem


def _find_python_problems_in_text(path: str, text: str) -> list[str]:
    """스크립트 하나가 호스트 OS 를 표 밖에서 묻는 줄을 돌려준다."""
    if path == "Scripts/lint/rules/code_patterns/platform_chains.py":   # 이 린트(질의 낱말을 글로 든다)
        return []
    list_problem: list[str] = []
    for line_number, line in enumerate(text.split("\n"), 1):
        code = line.split("#")[0]
        if path != PYTHON_HOST_TABLE and PYTHON_HOST_QUERY.search(code):
            list_problem.append(f"{path}:{line_number}: 호스트 OS 를 직접 묻는다 — `common/host_platform.py`(isWindowsHost · kHost · executableName)를 쓴다")
        if path != PYTHON_GIT_ENTRANCE and PYTHON_DIRECT_GIT.search(code):
            list_problem.append(f"{path}:{line_number}: git 을 직접 띄운다 — `common/git.py` 의 runGit(물려받은 GIT_DIR · GIT_INDEX_FILE 을 뺀다)을 쓴다. 커밋 훅이 넘긴"
                               " 환경을 물려받으면 다른 저장소를 가리킨 명령이 훅의 저장소를 건드린다")
        elif path.startswith("Scripts/") and PYTHON_DIRECT_PROCESS.search(code):
            list_problem.append(f"{path}:{line_number}: {PROCESS_PROBLEM} — `common/run_process.py` 의 run_process(기다림) · spawn_process(기다리지 않음)를 쓴다(UTF-8 출력,"
                               " 못 띄움을 결과 칸으로). 입구 구현이면 Scripts/lint/rules/code_patterns/CodePatterns.json 의 _processEntrance 에 까닭과 함께 적는다")
    return list_problem


def _is_build_file(path: str) -> bool:
    """CMake · 스크립트 파일(뿌리 CMakeLists.txt, cmake/*.cmake, Source 의 CMakeLists.txt, Scripts 의 .py · .sh, .claude/hooks 의 .py)."""
    return (path == "CMakeLists.txt" or (path.startswith("cmake/") and path.endswith(".cmake"))
            or (path.startswith(CODE_ROOTS) and path.endswith("/CMakeLists.txt"))
            or (path.startswith(("Scripts/", ".claude/hooks/")) and path.endswith(".py") and "/__pycache__/" not in path)
            or (path.startswith("Scripts/") and path.endswith(".sh")))


def _find_shell_problems_in_text(path: str, text: str) -> list[str]:
    """셸 스크립트 하나가 git 을 띄우는 줄."""
    return [f"{path}:{line_number}: 셸이 git 을 띄운다 — 파이썬 Scripts 의 runGit 을 부르는 단계로 옮긴다({GIT_HINT})"
            for line_number, line in enumerate(text.split("\n"), 1) if SHELL_DIRECT_GIT.search(line.split("#")[0])]


def _find_cmake_git_problems_in_text(path: str, text: str) -> list[str]:
    """CMake 글 하나가 git 을 띄우는 자리."""
    code = "\n".join(line.split("#")[0] for line in text.split("\n"))
    return [f"{path}:{get_line_of(code, match.start())}: CMake 가 git 을 띄운다 — 파이썬 Scripts 의 runGit 을 부르는 단계로 옮긴다({GIT_HINT})"
            for match in CMAKE_DIRECT_GIT.finditer(code)]


def _find_build_problems(path: str, text: str) -> list[str]:
    if path.endswith(".py"):
        return _find_python_problems_in_text(path, text)
    if path.endswith(".sh"):
        return _find_shell_problems_in_text(path, text)
    return _find_cmake_problems_in_text(path, text) + _find_cmake_git_problems_in_text(path, text)


class PlatformChainsPart(RulePart):
    key = "platformChains"

    def selects(self, path: str) -> bool:
        return (path.startswith(CODE_ROOTS) and path.endswith(ENGINE_CPP_SUFFIXES)) or _is_build_file(path)

    def inspect(self, file: SourceFile) -> list[str]:
        if _is_build_file(file.path):
            return _find_build_problems(file.path, file.text)
        return _find_problems_in_text(file.path, file.text) if "SW_PLATFORM_" in file.text else []

    def evaluate(self, scope: LintScope, found: Mapping[str, list[str]]) -> list[str]:
        table = self.load_exceptions("_exemptPaths", "_processEntrance")
        platform_folders = list_platform_folders(self.root)
        # 예외는 걸린 것이 있는 파일에만 묻는다 — 그래야 아무것도 막지 않는 앞머리 줄이 낡은 줄로 남는다
        list_problem = [problem for path, list_found in found.items() if list_found and (_is_build_file(path) or not _is_exempt(path, table, platform_folders))
                        for problem in list_found if PROCESS_PROBLEM not in problem or table.allows("_processEntrance", path) is False]
        return list_problem + table.list_problems(scope.whole_repo)

    def self_check(self) -> None:
        table = ExceptionTable.make(self.id, _exemptPaths={"Source/Editor/": "이유"})
        folders = ["Linux"]
        error = '#else\n    #error "Unsupported platform"\n#endif\n'
        clean = (
            "#if defined( SW_PLATFORM_WINDOWS )\nint a;\n#endif\n"
            + "#if defined( SW_PLATFORM_WINDOWS )\nint a;\n#elif defined( SW_PLATFORM_POSIX )\nint b;\n" + error
            + "#if defined( SW_PLATFORM_LINUX ) && defined( SW_WITH_WAYLAND )\nint a;\n#else\nint b;\n#endif\n"
            + "#if defined( SW_DEBUG )\nint a;\n#else\nint b;\n#endif\n"
        )
        assert _find_problems_in_text("Source/a.cpp", clean) == [], "허용 모양은 통과해야 한다"
        assert len(_find_problems_in_text("Source/a.cpp", "#if defined( SW_PLATFORM_WINDOWS )\nint a;\n#else\nint b;\n#endif\n")) == 1, "#else 몸"
        assert len(_find_problems_in_text("Source/a.cpp", "#if defined( SW_PLATFORM_WINDOWS )\nint a;\n#elif defined( SW_PLATFORM_LINUX )\nint b;\n#endif\n")) == 1, "#else 없음"
        assert len(_find_problems_in_text("Source/a.cpp", "#if !defined( SW_PLATFORM_WINDOWS )\nint a;\n#endif\n")) == 1, "부정"
        assert len(_find_problems_in_text("Source/a.cpp", "#ifndef SW_PLATFORM_WINDOWS\nint a;\n#endif\n")) == 1, "#ifndef 부정"
        assert len(_find_problems_in_text("Source/a.cpp", "#ifdef SW_PLATFORM_WINDOWS\nint a;\n#else\nint b;\n#endif\n")) == 1, "#ifdef 의 #else 몸"
        assert _find_problems_in_text("Source/a.cpp", "#ifdef SW_PLATFORM_WINDOWS\nint a;\n#elif defined( SW_PLATFORM_POSIX )\nint b;\n" + error) == [], "#ifdef 허용 모양"
        assert _find_problems_in_text("Source/a.cpp", "#ifndef SW_ENGINE_A_H\n#define SW_ENGINE_A_H\n#endif\n") == [], "플랫폼 밖 #ifndef(include 가드)"
        assert _is_exempt("Source/Editor/a.cpp", table, folders) and _is_exempt("Source/Engine/Linux/a.cpp", table, folders) and not _is_exempt("Source/Engine/a.cpp", table, folders), "예외 폴더"
        fatal = 'else()\n\tsw_log(Build FATAL_ERROR "x")\nendif()\n'
        clean_cmake = (
            "if(WIN32)\n\tset(a 1)\nendif()\n"
            + "if(WIN32)\n\tset(a 1)\nelseif(UNIX)\n\tset(a 2)\n" + fatal
            + "if(NOT WIN32)\n\treturn()\nendif()\n"
            + "if(WIN32 AND NOT SW_SHIPPING_BUILD)\n\tset(a 1)\nelse()\n\tset(a 2)\nendif()\n"
            + 'if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")\n\treturn()\nendif()\n'
        )
        assert _find_build_problems("cmake/a.cmake", clean_cmake) == [], "CMake 허용 모양은 통과해야 한다"
        assert len(_find_build_problems("cmake/a.cmake", "if(WIN32)\n\tset(a 1)\nelse()\n\tset(a 2)\nendif()\n")) == 1, "CMake else 몸"
        assert len(_find_build_problems("cmake/a.cmake", 'if(WIN32)\n\tset(a 1)\nelseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")\n\tset(a 2)\nendif()\n')) == 1, "CMake else 없음"
        assert len(_find_build_problems("cmake/a.cmake", "if(NOT WIN32)\n\tset(a 1)\nendif()\n")) == 1, "CMake 부정 몸"
        assert len(_find_build_problems("Scripts/a.py", 'x = sys.platform == "win32"\n')) == 1, "스크립트 직접 질의"
        assert _find_build_problems(PYTHON_HOST_TABLE, "platform.system()\n") == [], "호스트 표 자체"
        assert len(_find_build_problems("Scripts/a.py", "subprocess.run(['git', 'mv', a, b], cwd=root)\n")) == 1, "git 직접 띄우기"
        assert len(_find_build_problems("Scripts/a.py", "x = subprocess.check_output([\"git\", \"rev-parse\"])\n")) == 1, "git 직접 띄우기(큰따옴표)"
        assert len(_find_build_problems("Scripts/a.py", "shell(f'cd {CLONE} && git fetch -q')\n")) == 1, "셸 글 안의 git"
        assert len(_find_build_problems("Scripts/a.py", "shell(f'git -C {CLONE} log')\n")) == 1, "셸 글 git"
        assert all(PROCESS_PROBLEM in problem for problem in _find_build_problems(PYTHON_GIT_ENTRANCE, "subprocess.run([gitExe, 'status'])\n")), "git 입구 자체(프로세스 입구 예외는 표가 본다)"
        assert _find_build_problems("Scripts/a.py", "runGit(['mv', a, b], cwd=root)\n") == [], "입구를 거친 git"
        assert len(_find_build_problems("Scripts/a.sh", "SHA=$(git rev-parse HEAD)\n")) == 1, "셸 $( git"
        assert len(_find_build_problems("Scripts/a.sh", "cd x && git status\n")) == 1, "셸 && git"
        assert _find_build_problems("Scripts/a.sh", "# git push\necho \"use .gitignore\"\n") == [], "셸 주석 · 낱말 안 git"
        assert len(_find_build_problems("cmake/a.cmake", "execute_process(\n\tCOMMAND ${GIT_EXECUTABLE} rev-parse HEAD\n\tOUTPUT_VARIABLE x)\n")) == 1, "CMake execute_process git"
        assert len(_find_build_problems("cmake/a.cmake", "find_package(Git REQUIRED)\n")) == 1, "CMake find_package(Git)"
        assert _find_build_problems("cmake/a.cmake", "# execute_process(COMMAND git status)\nexecute_process(COMMAND python x.py)\n") == [], "CMake 주석 · git 없는 execute_process"
        assert len(_find_build_problems(".claude/hooks/a.py", "subprocess.run(['git', 'status'])\n")) == 1, "훅의 git 직접 띄우기"
        assert len(_find_build_problems("Scripts/a.py", "result = subprocess.run([cmake, '-P', script], capture_output=True)\n")) == 1, "자식 프로세스 직접 띄우기"
        assert len(_find_build_problems("Scripts/a.py", "process = subprocess.Popen(command)\nos.system('ls')\n")) == 2, "Popen · os.system"
        assert _find_build_problems("Scripts/a.py", "def stop(process: subprocess.Popen[bytes]) -> None:\n    run_process([cmake, '-P', script], stdout=subprocess.PIPE)\n") == [], "형식 주석 · 상수 · 입구"
        assert _find_build_problems(".claude/hooks/a.py", "subprocess.run([sys.executable, 'x.py'])\n") == [], "훅은 Scripts 를 들여오지 않는다"
