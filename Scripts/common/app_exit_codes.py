"""
Scripts/common/app_exit_codes.py

`Config/Engine/ProcessExitCodes.json`(프로세스 종료 코드 표의 단일 출처) 읽기. C++ 열거형 `ProcessExitCode` · CMake `SW_EXIT_CODE_<이름>` 을 만드는
생성기(`generators/exit_codes_header.py`)와 종료 코드 · 결과 이름을 읽는 스크립트가 함께 쓴다. 숫자와 이름을 스크립트마다 다시 적지 않는다
(`AppExitCode.TimedOut == 12`, `AppExitLabel.Skipped == "skipped"` — 표에 없는 이름이면 AttributeError 로 멈춘다).
칸이 없거나 꼴이 틀리면 `ConfigError` 로 멈춘다(폴백 없음). 범위 · 예약 코드 검사는 생성기가 한다.
"""

from __future__ import annotations

from pathlib import Path
from types import SimpleNamespace

from .config_file import ConfigError, require_config, require_value
from .project_paths import get_project_root

EXIT_CODES_PATH = Path("Config") / "Engine" / "ProcessExitCodes.json"


def read_exit_codes(project_root: Path | None = None, path: Path | None = None) -> list[tuple[str, int, str]]:
    """(name, code, label) 줄 목록 — 표의 차례 그대로."""
    path = path or (project_root or get_project_root()) / EXIT_CODES_PATH
    list_row = []
    for row in require_value(require_config(path), "exit_codes", list, path):
        try:
            name, code, label = row["name"], row["code"], row["label"]
        except (KeyError, TypeError) as exception:
            raise ConfigError(path, f"exit_codes 줄의 칸이 없거나 꼴이 틀렸다({exception!r})") from exception
        if not isinstance(name, str) or not isinstance(label, str) or not isinstance(code, int) or isinstance(code, bool):
            raise ConfigError(path, f"exit_codes 줄 {row!r} 은 name · label 이 글, code 가 정수여야 한다")
        list_row.append((name, code, label))
    return list_row


_ROWS = read_exit_codes()
#: 종료 코드 — 이름은 C++ `ProcessExitCode` 열거자와 같다.
AppExitCode = SimpleNamespace(**{name: code for name, code, _ in _ROWS})
#: 부모 보고 · 요약 줄의 결과 이름(`findProcessExitCodeLabel`).
AppExitLabel = SimpleNamespace(**{name: label for name, _, label in _ROWS})
