"""
Scripts/common/config_file.py

설정 파일(`Config/` 의 정책 값 · 규칙 표 JSON · 층 표 TOML, 게임 프리셋, 모듈 매니페스트) 읽기 한 곳. 필수 설정이 없거나 깨졌거나 객체가 아니면 `ConfigError` 로 멈춘다(폴백 없음).
오류 글은 `[Config] <경로>: <까닭>` 한 꼴이다.

필수인지 선택인지는 함수 이름이 말한다(`require_config` · `read_optional_config`). "없으면 빈 사전" 을 돌려주는 읽기가 있으면 필수 설정이 빠져도
호출부의 `.get(키, 기본값)` 이 조용히 기본값으로 돌아 아무도 모른다.
"""

from __future__ import annotations

import json
import tomllib
from pathlib import Path
from typing import Any, Mapping

from .paths import get_project_root


class ConfigError(SystemExit):
    """설정 결함. 고칠 자리가 코드가 아니라 설정 파일이라 트레이스백 없이 한 줄로 멈춘다(`SystemExit` 라 `except Exception` 이 삼키지 못한다)."""

    def __init__(self, path: Path, problem: str) -> None:
        super().__init__(f"[Config] {describe_path(path)}: {problem}")
        self.path = path
        self.problem = problem

    def __reduce__(self):
        # 린트 작업자 프로세스에서 나면 부모가 피클로 되살린다 — 인자 둘을 되돌려 주지 않으면 부모는 BrokenProcessPool 만 보고 까닭을 잃는다.
        return (ConfigError, (self.path, self.problem))


def describe_path(path: Path) -> str:
    """저장소 안이면 저장소 기준 경로, 밖이면 그대로."""
    try:
        return path.resolve().relative_to(get_project_root()).as_posix()
    except ValueError:
        return str(path)


def _reject_duplicate_keys(pairs: list[tuple[str, Any]]) -> dict[str, Any]:
    """같은 키가 두 번이면 멈춘다 — 표준 json 은 뒤 값을 조용히 남기지만 엔진의 JSON 읽기(JSONDocument)는 거절해, 린트는 통과하고 엔진 테스트만 지던 표가 생겼다."""
    data: dict[str, Any] = {}
    for key, value in pairs:
        if key in data:
            raise ValueError(f"같은 키가 두 번 나온다: {key!r}")
        data[key] = value
    return data


def _parse_object(path: Path) -> dict[str, Any]:
    try:
        text = path.read_text(encoding="utf-8")
        data = tomllib.loads(text) if path.suffix == ".toml" else json.loads(text, object_pairs_hook=_reject_duplicate_keys)
    except (OSError, ValueError) as error:   # TOMLDecodeError 도 ValueError 다
        raise ConfigError(path, f"읽지 못했다({error})") from error
    if not isinstance(data, dict):
        raise ConfigError(path, "객체(JSON 객체 · TOML 표)여야 한다")
    return data


def require_config(path: Path) -> dict[str, Any]:
    """필수 설정(`.json` · `.toml`). 없거나 깨졌거나 객체가 아니면 멈춘다."""
    if not path.is_file():
        raise ConfigError(path, "필수 설정이 없다")
    return _parse_object(path)


def read_optional_config(path: Path) -> dict[str, Any] | None:
    """선택 설정. 파일이 없으면 None(호출부가 "없음" 을 직접 다룬다), 있는데 깨졌으면 멈춘다."""
    if not path.is_file():
        return None
    return _parse_object(path)


def read_json(path: Path) -> Any:
    """설정이 아닌 JSON 파일(캐시 · 보고 · 컴파일 DB · 외부 도구 파일)을 읽는다. 오류는 `OSError` · `ValueError` 그대로다 — 깨진 파일을 멈출지 무시할지는 호출부가 고른다."""
    return json.loads(path.read_text(encoding="utf-8"))


def require_value(data: Mapping[str, Any], key: str, kind: type | tuple[type, ...], path: Path) -> Any:
    """@p data 의 @p key 칸. 없거나 @p kind 가 아니면 멈춘다. bool 은 수로 치지 않는다(JSON 의 true 가 1 로 읽히지 않게)."""
    value = data.get(key)
    kinds = kind if isinstance(kind, tuple) else (kind,)
    if not isinstance(value, kinds) or (isinstance(value, bool) and bool not in kinds):
        raise ConfigError(path, f"`{key}` 가 없거나 {' · '.join(item.__name__ for item in kinds)} 가 아니다")
    return value
