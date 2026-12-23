#!/usr/bin/env python3
"""
Scripts/commit_msg/commit_message.py

커밋 메시지 양식 검사 — git `commit-msg` 훅이 부른다(설치: Scripts/environment_setup/git_hooks.py).

양식(사용자 결정 2026-11-20 "원인-조치-결과 내용으로 기승전결이 있게", 2026-12-12 "같은 결함이 다른 곳" 을 구조로 막으라): 첫 줄은 한 줄 요약,
본문에 `원인:` → `조치:` → `결과:` → `같은 결함:` 네 단락이 이 차례로 있고 단락마다 내용이 있다. `같은 결함:` 은 전수 검색한 수(`N 곳`)나 `해당 없음` 을 적는다. 기억 · 지시문에 두면 되풀이해 빠지므로 훅이 막는다.
병합(`Merge `) · 되돌리기(`Revert `) · `fixup!` · `squash!` 커밋은 git 이 짓는 꼴이라 뺀다. 꼬리말(`Co-Authored-By:` 등)과 `#` 주석 줄은 보지 않는다.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

if __name__ == "__main__":
    # 파일 경로로 불리면(옛 git 훅) `common` 을 찾도록 Scripts 를 먼저 둔다 — 아래 import 보다 늦으면 ModuleNotFoundError 로 커밋이 막힌다
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from common.script_command import Command, ScriptContext  # noqa: E402
from common.exit_code import ExitCode  # noqa: E402

LABELS = ("원인", "조치", "결과", "같은 결함")
# 같은 결함 단락은 검색한 수를 적는다(`3 곳`, 없으면 `0 곳`) — 기능 · 문서처럼 결함이 아닌 일은 `해당 없음`. 맺음말로 얼버무리지 못하게 한다(Integration.md 19행, 사용자 2026-12-12).
SWEEP_COUNT = re.compile(r"\d+\s*곳|해당 없음")
SWEEP_UNCHECKED = re.compile(r"있을 수|확인하지 못|확인 못|확인하지 않")
EXEMPT_SUBJECT_PREFIXES = ("Merge ", "Revert ", "fixup!", "squash!")
TRAILER = re.compile(r"^[A-Za-z][A-Za-z-]*: ")
LABEL_LINE = re.compile(r"^\s*(?:[-*]\s*)?(" + "|".join(LABELS) + r")\s*:\s*(.*)$")

SAMPLE_MESSAGE = """예:
  렌더 그래프 HZB 전이를 그래프로 옮긴다

  원인: HZB 짓기가 손으로 전이해 그래프가 상태를 몰랐고, 읽는 쪽이 지난 피라미드를 읽을 수 있었다.
  조치: 파이프라인 XML 에 HZB 를 출력으로 적고 FrameBufferTable 에 등록, 손 전이 6 곳을 지웠다.
  결과: 전이는 레벨 콜백이 한 번에 낸다(RT.Graph.transitions). 남은 몫: 뷰 그래프 안 두 짓기는 ③에서.
  같은 결함: 손 전이 모양을 CodeGraph 로 전수 검색해 2 곳(ViewGraph 두 짓기)을 더 찾아 ③ 에서 고친다. 결함이 아닌 일은 `해당 없음`."""


def find_problems(message: str) -> list[str]:
    """메시지의 양식 위반 목록을 돌려줍니다. 비면 통과입니다."""
    lines = [line.rstrip("\r") for line in message.split("\n") if not line.startswith("#")]
    while lines and lines[-1].strip() == "":
        lines.pop()
    if not lines or lines[0].strip() == "":
        return ["첫 줄(요약)이 비었다"]
    subject = lines[0].strip()
    if subject.startswith(EXEMPT_SUBJECT_PREFIXES):
        return []
    body = [line for line in lines[1:] if TRAILER.match(line.strip()) is None]

    order: list[str] = []
    content: dict[str, list[str]] = {}
    current: str | None = None
    for line in body:
        matched = LABEL_LINE.match(line)
        if matched:
            current = matched.group(1)
            order.append(current)
            content.setdefault(current, [])
            if matched.group(2).strip():
                content[current].append(matched.group(2).strip())
        elif current is not None and line.strip():
            content[current].append(line.strip())

    problems: list[str] = []
    missing = [label for label in LABELS if label not in content]
    if missing:
        problems.append("본문에 없는 단락: " + " · ".join(f"`{label}:`" for label in missing))
    duplicated = sorted({label for label in order if order.count(label) > 1})
    if duplicated:
        problems.append("두 번 나온 단락: " + " · ".join(f"`{label}:`" for label in duplicated))
    present = [label for label in order if order.count(label) == 1]
    if not missing and not duplicated and present != list(LABELS):
        problems.append("단락 차례가 원인 → 조치 → 결과 → 같은 결함 이 아니다: " + " → ".join(present))
    empty = [label for label in LABELS if label in content and not content[label]]
    if empty:
        problems.append("내용이 빈 단락: " + " · ".join(f"`{label}:`" for label in empty))
    sweep = " ".join(content.get("같은 결함", []))
    if sweep and SWEEP_COUNT.search(sweep) is None:
        problems.append("`같은 결함:` 에 검색한 수가 없다 — 같은 모양을 전수 검색해 `N 곳`(없으면 `0 곳`)과 위치를 쓴다. 결함이 아닌 일은 `해당 없음`")
    if sweep and SWEEP_UNCHECKED.search(sweep):
        problems.append("`같은 결함:` 을 \"있을 수 있다 · 확인하지 못했다\" 로 쓰지 않는다 — 지금 도구로 확인해 수를 쓴다")
    return problems


class CommitMessageCommand(Command):
    name = "commit-message"
    help = "커밋 메시지 양식(첫 줄 요약 + 원인: → 조치: → 결과: → 같은 결함:)을 본다 — git commit-msg 훅이 부른다"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("message_file", type=Path, help="커밋 메시지 파일")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        problems = find_problems(args.message_file.read_text(encoding="utf-8", errors="replace"))
        if not problems:
            return ExitCode.PASSED
        print("[commit-msg] 커밋 메시지 양식 위반 — 첫 줄 요약 + 본문 `원인:` → `조치:` → `결과:` → `같은 결함:`(사용자 결정 2026-11-20 · 2026-12-12):", file=sys.stderr)
        for problem in problems:
            print(f"  - {problem}", file=sys.stderr)
        print(SAMPLE_MESSAGE, file=sys.stderr)
        return ExitCode.FAILURE


if __name__ == "__main__":
    # shortcut: 옛 git 훅(파일 경로로 부른다) 자리 — 훅을 입구 꼴로 다시 깔고 이번 검사는 그대로 돈다(조용히 통과시키지 않는다). 모든 PC 의 훅이 바뀐 뒤 지운다.
    from common.git import get_main_working_tree
    from environment_setup.git_hooks import install_pre_commit_hook
    install_pre_commit_hook(get_main_working_tree(Path.cwd()))
    sys.exit(CommitMessageCommand.main())
