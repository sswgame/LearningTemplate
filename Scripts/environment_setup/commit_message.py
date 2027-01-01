"""
Scripts/environment_setup/commit_message.py

커밋 메시지 양식의 정본(`SAMPLE_MESSAGE` · `find_problems`) — git `commit-msg` 훅이 부른다(설치: Scripts/environment_setup/setup.py).

보고서 꼴(사용자 결정 2027-01-02 "커밋 내용이 읽기 어렵다, 누가 · 언제 · 어디서가 있어야 한다"): 첫 줄 요약(72 자 안), 빈 줄, 머리 세 줄
`작업자:` · `일시:` · `위치:`, 빈 줄, 네 단락 `원인:` → `조치:` → `결과:` → `같은 결함:`(2026-11-20 · 2026-12-12). 단락 이름은 줄에 홀로 두고 아래는 `- `
목록만 쓴다(한 항목에 사실 하나, 한 줄 100 자 안, 이어지는 줄은 2 칸 들여쓰기) — 단락 안이 자유이면 긴 문단이 통과했다.
`작업자:` 만 적는 쪽이 쓴다. `일시:`(저자 시각)와 `위치:`(갈래 · 바뀐 맨 위 폴더)는 훅이 git 에서 채우고 적힌 값은 덮는다.
병합(`Merge `) · 되돌리기(`Revert `) · `fixup!` · `squash!` 커밋은 git 이 짓는 꼴이라 뺀다. 끝의 꼬리말 단락(`NEXT:` · `Co-Authored-By:` 등)과
`#` 주석 줄은 보지 않는다.
"""

from __future__ import annotations

import argparse
import re
from datetime import datetime
from pathlib import Path

from common.command_output import Problem, output
from common.git import run_git_in_hook_repository
from common.script_command import Command, ScriptContext
from common.run_process import ExitCode

LABELS = ("원인", "조치", "결과", "같은 결함")
HEADER_NAMES = ("작업자:", "일시:", "위치:")
SUBJECT_LIMIT = 72
LINE_LIMIT = 100
# 같은 결함 단락은 검색한 수를 적는다(`3 곳`, 없으면 `0 곳`) — 기능 · 문서처럼 결함이 아닌 일은 `해당 없음`. 맺음말로 얼버무리지 못하게 한다(Integration.md, 사용자 2026-12-12).
SWEEP_COUNT = re.compile(r"\d+\s*곳|해당 없음")
SWEEP_UNCHECKED = re.compile(r"있을 수|확인하지 못|확인 못|확인하지 않")
EXEMPT_SUBJECT_PREFIXES = ("Merge ", "Revert ", "fixup!", "squash!")
TRAILER = re.compile(r"^(?:[A-Za-z][A-Za-z-]*: |\(cherry picked from commit )")
LABEL_LINE = re.compile(r"^(" + "|".join(LABELS) + r"):\s*$")
INLINE_LABEL = re.compile(r"^\s*(?:[-*]\s*)?(" + "|".join(LABELS) + r")\s*:")
SCISSORS = re.compile(r"^# -+ >8 -+")   # `git commit -v` 는 이 줄 아래에 diff 를 붙인다

SAMPLE_MESSAGE = """렌더 그래프 HZB 전이를 그래프로 옮긴다

작업자: 구현 담당(opus)
일시: 2027-01-02 14:30
위치: w-hzb · Content/, Source/

원인:
- HZB 짓기가 손으로 전이해 그래프가 상태를 몰랐다.
- 읽는 쪽이 지난 피라미드를 읽을 수 있었다.
조치:
- 파이프라인 XML 에 HZB 를 출력으로 적고 FrameBufferTable 에 등록했다.
- 손 전이 6 곳을 지웠다.
결과:
- 전이는 레벨 콜백이 한 번에 낸다(RT.Graph.transitions).
- 남은 것: 뷰 그래프 안 두 짓기는 다음 커밋에서 옮긴다.
같은 결함:
- 손 전이 모양을 CodeGraph 로 전수 검색해 2 곳(ViewGraph 두 짓기)을 더 찾았다.
  이어지는 줄은 2 칸 들여쓴다. 결함이 아닌 일은 `해당 없음`."""


def _read_lines(message: str) -> list[str]:
    """주석 · 가위줄 아래 · 끝의 빈 줄을 뺀 줄."""
    lines: list[str] = []
    for line in message.split("\n"):
        line = line.rstrip()
        if SCISSORS.match(line):
            break
        if not line.startswith("#"):
            lines.append(line)
    while lines and not lines[-1]:
        lines.pop()
    return lines


def _is_exempt(message: str) -> bool:
    lines = _read_lines(message)
    return bool(lines) and lines[0].startswith(EXEMPT_SUBJECT_PREFIXES)


def find_problems(message: str) -> list[str]:
    """메시지의 양식 위반 목록을 돌려줍니다. 비면 통과입니다. `일시:` · `위치:` 는 훅이 채우므로 없어도 됩니다."""
    lines = _read_lines(message)
    if not lines or not lines[0].strip():
        return ["첫 줄(요약)이 비었다"]
    if _is_exempt(message):
        return []

    problems: list[str] = []
    if len(lines[0]) > SUBJECT_LIMIT:
        problems.append(f"첫 줄이 {len(lines[0])} 자다 — {SUBJECT_LIMIT} 자 안으로 줄인다")
    body = lines[1:]
    if body and body[0]:
        problems.append("첫 줄 아래는 빈 줄이다")
    while body:   # 끝의 꼬리말 단락
        start = max((index + 1 for index, line in enumerate(body) if not line), default=0)
        if not all(TRAILER.match(line) for line in body[start:]):
            break
        del body[start:]
        while body and not body[-1]:
            body.pop()

    first_label = next((index for index, line in enumerate(body) if LABEL_LINE.match(line)), len(body))
    header, sections = body[:first_label], body[first_label:]
    workers = [line.partition(":")[2].strip() for line in header if line.startswith("작업자:")]
    if len(workers) != 1 or not workers[0]:
        problems.append("머리에 `작업자: <담당 종류(모델)>` 한 줄이 있어야 한다(예: 구현 담당(opus), 메인 세션)")

    order: list[str] = []
    content: dict[str, list[str]] = {}
    stray = [line for line in header if line and not line.startswith(HEADER_NAMES)]
    in_item = False
    for line in sections:
        label = LABEL_LINE.match(line)
        if label:
            order.append(label.group(1))
            content.setdefault(label.group(1), [])
            in_item = False
        elif line.startswith("- "):
            content[order[-1]].append(line[2:].strip())
            in_item = True
        elif in_item and line.startswith("  "):
            content[order[-1]].append(line.strip())
        elif line:
            stray.append(line)

    inline = [line for line in stray if INLINE_LABEL.match(line)]
    if inline:
        problems.append(f"단락 이름은 줄에 홀로 두고 내용은 아래 `- ` 목록에 쓴다: {inline[0][:40]!r}")
    elif stray:
        problems.append(f"단락 안은 `- ` 목록만(이어지는 줄은 2 칸 들여쓰기), 머리는 `작업자:` · `일시:` · `위치:` 만 쓴다: {stray[0][:40]!r}")
    long_lines = [line for line in sections if len(line) > LINE_LIMIT]
    if long_lines:
        problems.append(f"{LINE_LIMIT} 자를 넘는 줄 {len(long_lines)} 개 — 사실 하나씩 항목을 나눈다: {long_lines[0][:40]!r}")

    missing = [label for label in LABELS if label not in content]
    if missing:
        problems.append("본문에 없는 단락: " + " · ".join(f"`{label}:`" for label in missing))
    duplicated = sorted({label for label in order if order.count(label) > 1})
    if duplicated:
        problems.append("두 번 나온 단락: " + " · ".join(f"`{label}:`" for label in duplicated))
    if not missing and not duplicated and order != list(LABELS):
        problems.append("단락 차례가 원인 → 조치 → 결과 → 같은 결함 이 아니다: " + " → ".join(order))
    empty = [label for label in LABELS if label in content and not content[label]]
    if empty:
        problems.append("내용이 빈 단락: " + " · ".join(f"`{label}:`" for label in empty))
    sweep = " ".join(content.get("같은 결함", []))
    if sweep and SWEEP_COUNT.search(sweep) is None:
        problems.append("`같은 결함:` 에 검색한 수가 없다 — 같은 모양을 전수 검색해 `N 곳`(없으면 `0 곳`)과 위치를 쓴다. 결함이 아닌 일은 `해당 없음`")
    if sweep and SWEEP_UNCHECKED.search(sweep):
        problems.append("`같은 결함:` 을 \"있을 수 있다 · 확인하지 못했다\" 로 쓰지 않는다 — 지금 도구로 확인해 수를 쓴다")
    return problems


def fill_header(message: str, when: str, where: str) -> str:
    """`작업자:` 아래에 `일시:` · `위치:` 를 놓는다(이미 적힌 것은 버린다). @p message 는 `find_problems` 를 통과한 것."""
    lines = message.split("\n")
    end = next((index for index, line in enumerate(lines) if LABEL_LINE.match(line)), len(lines))
    header = lines[:1] + [line for line in lines[1:end] if not line.startswith(("일시:", "위치:"))]
    after_worker = next(index for index, line in enumerate(header) if index and line.startswith("작업자:")) + 1
    rest = header[after_worker:] + lines[end:]
    while rest and not rest[0].strip():
        rest.pop(0)
    return "\n".join([*header[:after_worker], f"일시: {when}", f"위치: {where}", "", *rest])


def _read_header_facts(folder: Path, message: str) -> tuple[str, str]:
    """(일시, 위치) — @p folder(커밋하는 작업 폴더)의 git 에서 읽는다. 훅이 넘긴 색인 · 저자 환경을 그대로 본다."""

    def read(*arguments: str) -> str:
        result = run_git_in_hook_repository(list(arguments), cwd=folder)
        if not result.succeeded:
            raise RuntimeError(f"git {' '.join(arguments)} 실패: {result.stderr.strip()}")
        return result.stdout

    # 저자 시각은 amend · rebase · cherry-pick 이 지키므로 다시 채워도 같다. 꼴은 `이름 <메일> <초> <±HHMM>`.
    identity = read("var", "GIT_AUTHOR_IDENT").strip()
    _, seconds, zone = identity.rsplit(" ", 2)
    when = datetime.fromtimestamp(int(seconds), datetime.strptime(zone, "%z").tzinfo).strftime("%Y-%m-%d %H:%M")

    head = run_git_in_hook_repository(["log", "-1", "--date=raw", "--format=%P%n%an <%ae> %ad", "HEAD"], cwd=folder)
    parents, head_identity = head.stdout.split("\n")[:2] if head.succeeded else ("", "")
    # shortcut: commit-msg 훅은 amend 인지 받지 못한다 — 저자(이름 · 시각)가 HEAD 와 같으면 amend 로 보고 부모와 견준다.
    # 같은 초에 잇달아 만든 커밋은 앞 커밋의 폴더가 섞이고 `--reset-author` amend 는 덧댄 몫만 적힌다. 문제가 되면 prepare-commit-msg 훅으로 받는다.
    amend = identity == head_identity
    if not head.succeeded or (amend and not parents):
        changed = read("ls-files", "-z")
    else:
        changed = read("diff", "--cached", "--name-only", "-z", "--no-renames", parents.split()[0] if amend else "HEAD")
    folders = sorted({name + slash for name, slash, _ in (path.partition("/") for path in changed.split("\0") if path)})

    symbolic = run_git_in_hook_repository(["symbolic-ref", "--quiet", "--short", "HEAD"], cwd=folder)
    branch = symbolic.stdout.strip()
    if not symbolic.succeeded:   # rebase 중(분리 HEAD) — 옮기는 커밋에 적혀 있던 갈래를 둔다
        written = re.search(r"^위치: (.+?)(?: · |$)", message, re.M)
        branch = written.group(1) if written else "분리 HEAD"
    return when, f"{branch} · {', '.join(folders)}" if folders else branch


class CommitMessageCommand(Command):
    name = "commit-message"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("message_file", type=Path, help="커밋 메시지 파일(통과하면 `일시:` · `위치:` 를 채워 다시 쓴다)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        # surrogateescape — UTF-8 이 아닌 바이트도 그대로 다시 쓴다.
        message = args.message_file.read_text(encoding="utf-8", errors="surrogateescape")
        problems = find_problems(message)
        if not problems:
            if not _is_exempt(message):
                filled = fill_header(message, *_read_header_facts(Path.cwd(), message))   # 훅은 커밋하는 작업 폴더에서 돈다(context.root 는 메인 폴더)
                args.message_file.write_text(filled, encoding="utf-8", errors="surrogateescape", newline="\n")
            return ExitCode.PASSED
        for problem in problems:
            output.problem(Problem(problem, args.message_file.as_posix(), code=self.name))
        output.step(f"양식(`일시:` · `위치:` 는 훅이 채운다) 예:\n{SAMPLE_MESSAGE}")
        return ExitCode.FAILURE
