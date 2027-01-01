"""
Scripts/common/fixture_files.py

파이썬 테스트가 임시 폴더에 픽스처 파일과 git 저장소를 만드는 도우미. 테스트 파일마다 쓰기 · git 신원 래퍼를 다시 두지 않는다.
"""

from __future__ import annotations

import json
from pathlib import Path

from common.git import run_git

# 임시 저장소의 커밋 신원과 줄 끝. 사람의 전역 설정(autocrlf · 신원)이 테스트 저장소에 닿지 않게 한다.
# 자동 정리는 끈다 — 커밋마다 `git maintenance run --auto` 자식이 하나 더 뜬다.
FIXTURE_GIT_CONFIG = ("-c", "user.name=t", "-c", "user.email=t@localhost", "-c", "commit.gpgsign=false", "-c", "core.autocrlf=false",
                      "-c", "maintenance.auto=false")


def write_fixture_file(path: Path, text: str = "") -> Path:
    """부모 폴더를 만들고 @p text 를 UTF-8 · LF 로 쓴 뒤 @p path 를 돌려준다."""
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8", newline="\n")
    return path


def write_fixture_json(path: Path, value: object) -> Path:
    """@p value 를 JSON 으로 쓴다(`write_fixture_file` 과 같은 규칙)."""
    return write_fixture_file(path, json.dumps(value))


def run_fixture_git(root: Path, *list_argument: str, check: bool = True) -> str:
    """임시 저장소 @p root 에서 git 을 돌려 표준 출력을 돌려준다. @p check 면 진 명령에서 멈춘다(충돌을 일부러 내는 병합만 끈다)."""
    result = run_git([*FIXTURE_GIT_CONFIG, *list_argument], cwd=root)
    if check and result.return_code != 0:
        raise RuntimeError(f"git {' '.join(list_argument)} 실패: {result.stderr.strip() or result.stdout.strip()}")
    return result.stdout
