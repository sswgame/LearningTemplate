"""셸 명령 글(Bash · PowerShell · Monitor)을 단순 명령마다 낱말 · 실행 폴더 · 읽는 파일 · 쓰는 파일로 푼다. 규칙은 모른다.

글을 통째로 정규식에 걸면 인자 · 히어독 본문 · 커밋 메시지에 적힌 낱말이 명령으로 잡힌다(기록의 거절에서 `git stash list`, 히어독 속 파이썬, 다른 폴더의 로그 경로가 그랬다).
shortcut: 돌려 봐야 아는 글(큰따옴표 안의 `$(…)` · 배열 · 글롭 · 셸이 받는 히어독 본문)은 풀지 못한다, 그 모양의 사고가 실제로 나오면 그때 푼다."""

from __future__ import annotations

SEPARATORS = ";|&\n"
# 뒤에 명령이 오는 낱말. 제 줄에 적어 되풀이문 꼴을 규칙이 볼 수 있게 한다.
KEYWORDS = frozenset(("if", "then", "elif", "else", "while", "until", "do", "time", "!", "{", "command", "exec", "builtin", "nohup"))
CHANGE_FOLDER_COMMANDS = frozenset(("cd", "pushd", "Set-Location", "sl"))
PATTERN_READERS = frozenset(("grep", "egrep", "fgrep", "rg", "sed", "awk"))   # 첫 피연산자가 찾을 글 · 스크립트다
FILE_READERS = frozenset(("cat", "Get-Content", "gc"))
VALUE_ARGUMENTS = frozenset(("-A", "-B", "-C", "-m", "-g", "-t", "-F", "-v", "-TotalCount", "-Tail", "-Encoding"))   # 다음 낱말이 값인 선택지
FILE_WRITERS = frozenset(("tee", "rm", "Remove-Item", "Set-Content", "Add-Content", "Out-File"))
COPY_COMMANDS = frozenset(("cp", "mv", "Copy-Item", "Move-Item"))   # 마지막 피연산자에 쓴다
PATH_ARGUMENTS = frozenset(("-Path", "-LiteralPath", "-FilePath"))
UNKNOWN_FOLDER = "?:"   # 돌려 봐야 아는 폴더(`cd "$(…)"` · `Set-Location (Split-Path $p)`). 절대 경로 꼴이라 그 아래 상대 경로가 호출한 폴더로 풀리지 않는다


def resolve_path(directory: str, path: str) -> str:
    """@p directory 에서 본 @p path 의 절대 경로를 `/` 로 적는다. Git Bash 의 `/d/x` 는 `d:/x` 다."""
    path = path.replace("\\", "/")
    if len(path) > 2 and path[0] == "/" and path[1].isalpha() and path[2] == "/":
        path = path[1] + ":" + path[2:]
    if not (path.startswith("/") or path[1:2] == ":"):
        path = directory.replace("\\", "/").rstrip("/") + "/" + path
    parts = []
    for part in path.split("/"):
        if part == ".." and parts:
            parts.pop()
        elif part != ".":
            parts.append(part)
    return "/".join(parts)


class SimpleCommand:
    """단순 명령 하나. `text` 는 낱말을 한 칸씩 띄워 다시 적은 글이고, 입력을 받으면 끝에 ` <<`, `timeout N` 으로 감쌌으면 ` @timeout` 이 붙는다."""

    def __init__(self, words: list, directory: str, is_piped: bool, has_input: bool, redirects: list, is_time_limited: bool = False) -> None:
        self.words = words
        self.directory = directory
        self.is_piped = is_piped
        self.is_background = False
        self.text = " ".join('"' + word + '"' if not word or any(char in word for char in " \t\n;|&") else word for word in words) + (" <<" if has_input else "") + (" @timeout" if is_time_limited else "")
        self._redirects = redirects

    def line(self) -> str:
        """`shell` 정규식이 보는 한 줄. 파이프를 받으면 `| ` 로 시작하고 셸 백그라운드면 ` &` 로 끝난다."""
        return ("| " if self.is_piped else "") + self.text + (" &" if self.is_background else "")

    def _split_program(self) -> tuple:
        """(프로그램 이름, 인자). `git -C x grep` · `xargs grep` 은 뒤의 프로그램이다."""
        words = self.words
        if words[0] == "git" and "grep" in words[1:4]:
            return "grep", words[words.index("grep") + 1:]
        if words[0] == "xargs":
            index = next((index for index, word in enumerate(words) if index and not word.startswith("-")), len(words) - 1)
            words = words[index:]
        return words[0].replace("\\", "/").rsplit("/", 1)[-1], words[1:]

    @staticmethod
    def _find_operands(arguments: list) -> tuple:
        """(피연산자, 이름으로 준 경로, `-e` 로 찾을 글을 줬는가)."""
        operands, named, has_expression, index = [], [], False, 0
        while index < len(arguments):
            word = arguments[index]
            if word in PATH_ARGUMENTS and index + 1 < len(arguments):
                named.append(arguments[index + 1])
                index += 1
            elif word in VALUE_ARGUMENTS:
                index += 1
            elif word in ("-e", "-f"):
                has_expression = True
                index += 1
            elif not word.startswith("-"):
                operands.append(word)
            index += 1
        return operands, named, has_expression

    @staticmethod
    def _list_name_filters(arguments: list, options: tuple) -> list:
        """`--include=*.xml` · `-name '*.json'` 이 고른 파일 이름들. 뺄 이름(`! -name`)은 고른 것이 아니다."""
        around = zip([""] + arguments, arguments, arguments[1:] + [""])
        return [word.partition("=")[2] or following for before, word, following in around if word.partition("=")[0] in options and before not in ("!", "-not")]

    def _resolve_searches(self, folders: list, name_filters: list) -> list:
        """폴더를 뒤지는 명령이 여는 경로. 이름을 골랐으면 그 이름의 파일만 연다."""
        return self._resolve([f"{folder}/{name}" for folder in folders for name in name_filters] if name_filters else folders)

    def _resolve(self, paths: list) -> list:
        return [resolve_path(self.directory, path) for path in paths if path and not path.startswith(("$", "/dev/"))]

    def list_reads(self) -> list:
        """파일을 읽거나 찾는 명령이 여는 경로. 파이프로 받은 글을 거르는 것은 파일을 열지 않아 비어 있다."""
        program, arguments = self._split_program()
        operands, named, has_expression = self._find_operands(arguments)
        if program == "find":
            end = next((index for index, word in enumerate(arguments) if word.startswith("-")), len(arguments))
            return self._resolve_searches(arguments[:end] or ["."], self._list_name_filters(arguments, ("-name", "-iname")))
        if program == "Select-String":
            return self._resolve(named + operands[1:])
        if program in FILE_READERS:
            return self._resolve(named + operands)
        if program not in PATTERN_READERS:
            return []
        paths = operands if has_expression else operands[1:]
        searches_folder = self.words[0] == "git" or program == "rg" or any(word.startswith("-") and not word.startswith("--") and "r" in word.lower() for word in arguments)
        return self._resolve_searches(paths or (["."] if searches_folder and not self.is_piped and self.words[0] != "xargs" else []), self._list_name_filters(arguments, ("--include",)))

    def list_writes(self) -> list:
        """리다이렉트 · `sed -i` · 쓰기 명령이 고치거나 지우는 경로."""
        program, arguments = self._split_program()
        operands, named, has_expression = self._find_operands(arguments)
        paths = list(self._redirects)
        if program == "sed" and any(word.startswith("-i") for word in arguments):
            paths += operands if has_expression else operands[1:]
        elif program in FILE_WRITERS:
            paths += named or (operands if program in ("tee", "rm", "Remove-Item") else operands[:1])
        elif program in COPY_COMMANDS:
            paths += operands[-1:]
        return self._resolve(paths)


class ShellParser:
    """따옴표 · 이스케이프 · 히어독 · 주석 · 리다이렉트 · 글로 적은 변수 대입을 따라가며 단순 명령을 모은다."""

    def __init__(self, text: str, is_powershell: bool, directory: str) -> None:
        self._text = text.replace("\r\n", "\n")
        self._is_powershell = is_powershell
        self._escape = "`" if is_powershell else "\\"
        self._directory = directory
        self._subshells = []       # 열린 괄호마다 들어가기 전의 실행 폴더
        self._variables = {}
        self._words = []
        self._word = None          # 짓는 중인 낱말. None 이면 낱말 밖이다
        self._redirects = []
        self._heredocs = []        # 본문을 건너뛸 히어독의 끝 낱말
        self._expects = ""         # 다음 낱말의 쓰임: `>` 쓸 파일, `<` 읽을 글
        self._has_input = False
        self._is_piped = False
        self.commands = []
        self._parse()

    def _parse(self) -> None:
        text, length, index = self._text, len(self._text), 0
        while index < length:
            char = text[index]
            if char in " \t":
                self._end_word()
                index += 1
            elif char == "#" and self._word is None:
                end = text.find("\n", index)
                index = length if end < 0 else end
            elif char == "&" and text[index + 1:index + 2] == ">":
                index += 1   # `&> 파일`
            elif char in SEPARATORS:
                index = self._read_separator(index)
            elif char in "<>":
                index = self._read_redirect(index)
            elif self._is_powershell and char == "@" and text[index + 1:index + 3] in ("'\n", '"\n'):   # 히어스트링
                end = text.find("\n" + text[index + 1] + "@", index)
                self._add("@")
                index = length if end < 0 else end + 3
            elif char in "'\"":
                index = self._read_quoted(index)
            elif char == self._escape and index + 1 < length:
                if text[index + 1] != "\n":
                    self._add(text[index + 1])
                index += 2
            elif char == "$":
                index = self._read_variable(index)
            elif char in "()" or (self._is_powershell and char in "{}" and self._word is None):
                self._end_command("")
                if char == "(":
                    self._subshells.append(self._directory)
                elif char == ")" and self._subshells:
                    self._directory = self._subshells.pop()   # 하위 셸 안의 cd 는 밖에 남지 않는다
                index += 1
            else:
                self._add(char)
                index += 1
        self._end_command("")

    def _add(self, piece: str) -> None:
        self._word = (self._word or "") + piece

    def _end_word(self) -> None:
        word, self._word = self._word, None
        if word is None:
            return
        if self._expects == ">":
            self._redirects.append(word)
        elif not self._expects:
            self._words.append(word)
        self._expects = ""

    def _read_separator(self, index: int) -> int:
        end = index
        while end < len(self._text) and self._text[end] in SEPARATORS:
            end += 1
            if self._text[end - 1] == "\n":
                break
        self._end_command(self._text[index:end])
        if self._text[end - 1] == "\n":
            for word in self._heredocs:   # 본문은 자료다
                while end < len(self._text):
                    line_end = self._text.find("\n", end)
                    line_end = len(self._text) if line_end < 0 else line_end
                    line, end = self._text[end:line_end], line_end + 1
                    if line.strip() == word:
                        break
            self._heredocs = []
        return end

    def _read_redirect(self, index: int) -> int:
        text = self._text
        if self._word is not None and (self._word.isdigit() or self._word == "*"):
            self._word = None   # `2>` 의 2
        self._end_word()
        end = index
        while text[end:end + 1] == text[index]:
            end += 1
        if text[index] == ">":
            if text[end:end + 1] == "&":
                end += 1
                while text[end:end + 1].isdigit():
                    end += 1
                if text[end - 1].isdigit():
                    return end   # `2>&1`
            self._expects = ">"
            return end
        self._has_input = True
        self._expects = "<"
        if end - index == 2 and not self._is_powershell:
            while text[end:end + 1] in ("-", " "):
                end += 1
            start = end
            while end < len(text) and text[end] not in " \t\n;|&)>":
                end += 1
            self._heredocs.append(text[start:end].strip("'\"\\"))
            self._expects = ""
        return end

    def _read_quoted(self, index: int) -> int:
        text, quote = self._text, self._text[index]
        self._add("")
        index += 1
        while index < len(text) and text[index] != quote:
            if quote == '"' and text[index] == self._escape and (self._is_powershell or text[index + 1:index + 2] in ("$", "`", '"', "\\", "\n")):
                self._add(text[index + 1:index + 2])
                index += 2
            elif quote == '"' and text[index] == "$":
                index = self._read_variable(index)
            else:
                self._add(text[index])
                index += 1
        return index + 1

    def _read_variable(self, index: int) -> int:
        """`$이름` · `${이름}` 을 앞에서 글로 대입한 값으로 바꾼다. 모르는 이름은 적은 그대로 둔다."""
        text, start = self._text, index + 1
        is_braced = text[start:start + 1] == "{"
        start += is_braced
        end = start
        while end < len(text) and (text[end].isalnum() or text[end] == "_"):
            end += 1
        after = end + (is_braced and text[end:end + 1] == "}")
        value = self._variables.get(text[start:end]) if after > start else None
        if value is None or text[after:].lstrip(" ")[:1] == "=" and self._is_powershell:
            self._add(text[index:max(after, index + 1)])
            return max(after, index + 1)
        self._add(value)
        return after

    def _end_command(self, separator: str) -> None:
        self._end_word()
        words, redirects, has_input = self._words, self._redirects, self._has_input
        self._words, self._redirects, self._has_input, self._expects = [], [], False, ""
        is_time_limited = False
        while words:
            name, equal, value = words[0].partition("=")
            if not self._is_powershell and words[0] in KEYWORDS:
                self.commands.append(SimpleCommand(words[:1], self._directory, False, False, []))
            elif not self._is_powershell and words[0] == "timeout":
                is_time_limited = True
                while words[1:] and words[1].startswith("-"):
                    words = words[2:] if words[1] in ("-k", "-s") else words[1:]
                words = words[1:]   # 다음 낱말은 시한이다
            elif not self._is_powershell and equal and name.isidentifier():
                self._variables[name] = value
            elif words[0] not in ("export", "local", "readonly"):
                break
            words = words[1:]
        if self._is_powershell and words[1:2] == ["="] and words[0].startswith("$"):
            self._variables[words[0][1:]] = " ".join(words[2:])
            words = words[2:]
        if words or redirects:
            command = SimpleCommand(words or [":"], self._directory, self._is_piped, has_input, redirects, is_time_limited)
            self.commands.append(command)
            if command.words[0] in CHANGE_FOLDER_COMMANDS:
                target = words[-1] if len(words) > 1 else "$"   # PowerShell 의 `(…)` 는 따로 풀려 낱말이 남지 않는다
                self._directory = UNKNOWN_FOLDER if target[:1] in ("-", "~") or "$" in target or "`" in target else resolve_path(self._directory, target)
        if separator.strip() == "&" and self.commands:
            self.commands[-1].is_background = True
        self._is_piped = separator.strip() in ("|", "|&")


def parse_shell(text: str, is_powershell: bool, directory: str) -> list:
    """@p directory 에서 돌리는 명령 글 @p text 의 단순 명령들."""
    return ShellParser(text, is_powershell, directory).commands
