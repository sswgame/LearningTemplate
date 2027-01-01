"""
Scripts/common/config_file.py

설정 파일을 읽고 엔진과 같은 XML 글을 짓는 자리.
"""

from __future__ import annotations

import json
import re
import tomllib
from pathlib import Path
from typing import Any, Mapping

from common.command_output import Problem
from common.project_paths import get_project_root


# ------------------------------------------------------------------------------
# 설정 파일(`Config/` 의 정책 값 · 규칙 표 JSON · 층 표 TOML, 게임 프리셋, 모듈 매니페스트) 읽기 한 곳. 필수 설정이 없거나 깨졌거나 객체가 아니면 `ConfigError` 로 멈춘다(폴백 없음).
# 오류는 그 파일의 문제 줄(`common.command_output.Problem`)이다.
#
# 표 JSON(린트 규칙 표 · 검증 정책 · 훅 규칙)은 머리 꼴이 하나다: `_comment`(무엇을 담고 누가 읽는가)가 있고 칸 키가 모두 `_` 접두 camelCase 다. `require_table` 이 읽으면서 확인한다.
#
# 필수인지 선택인지는 함수 이름이 말한다(`require_config` · `read_optional_config`). "없으면 빈 사전" 을 돌려주는 읽기가 있으면 필수 설정이 빠져도
# 호출부의 `.get(키, 기본값)` 이 조용히 기본값으로 돌아 아무도 모른다.
# ------------------------------------------------------------------------------
CONFIG_BASE_KEY = "_base"  # 바탕 파일을 가리키는 칸(C++ `PlatformConfigOverride` 의 `kBaseKey`)
TABLE_KEY_SHAPE = re.compile(r"_[a-z][A-Za-z0-9]*")


class ConfigError(SystemExit):
    """설정 결함. 고칠 자리가 코드가 아니라 설정 파일이라 트레이스백 없이 한 줄로 멈춘다(`SystemExit` 라 `except Exception` 이 삼키지 못한다)."""

    def __init__(self, path: Path, problem: str) -> None:
        super().__init__(Problem(problem, describe_path(path)))
        self.path = path
        self.problem = problem

    def __reduce__(self) -> tuple[type[ConfigError], tuple[Path, str]]:
        # 린트 작업자 프로세스에서 나면 부모가 피클로 되살린다 — 인자 둘을 되돌려 주지 않으면 부모는 BrokenProcessPool 만 보고 까닭을 잃는다.
        return (ConfigError, (self.path, self.problem))


def describe_path(path: Path) -> str:
    """저장소 안이면 저장소 기준 경로, 밖이면 그대로."""
    if not path.is_absolute():
        return path.as_posix()
    try:
        return path.resolve().relative_to(get_project_root()).as_posix()
    except ValueError:
        return str(path)


class DuplicateKeyError(ValueError):
    """JSON 객체에 같은 키가 두 번 나왔다 — 린트 `json-duplicate-keys` 가 다른 파싱 오류와 가르려고 따로 둔다."""


def reject_duplicate_keys(pairs: list[tuple[str, Any]]) -> dict[str, Any]:
    """같은 키가 두 번이면 멈춘다 — 표준 json 은 뒤 값을 조용히 남기지만 엔진의 JSON 읽기(JSONDocument)는 거절해, 린트는 통과하고 엔진 테스트만 지던 표가 생겼다."""
    data = dict(pairs)
    if len(data) != len(pairs):   # 객체마다 한 번 묻고, 겹친 객체에서만 키를 하나씩 본다(이름 이력 표의 1 만 2 천 줄을 커밋 훅마다 읽는다)
        set_seen: set[str] = set()
        for key, _ in pairs:
            if key in set_seen:
                raise DuplicateKeyError(f"같은 키가 두 번 나온다: {key!r}")
            set_seen.add(key)
    return data


def _parse_object(path: Path) -> dict[str, Any]:
    try:
        text = path.read_bytes().decode("utf-8")   # `read_text` 의 줄 끝 변환은 2 MB 표 하나에 8 ms 다. JSON · TOML 은 CRLF 를 그대로 읽는다
        data = tomllib.loads(text) if path.suffix == ".toml" else json.loads(text, object_pairs_hook=reject_duplicate_keys)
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


def require_config_copy(path: Path) -> dict[str, Any]:
    """
    다른 폴더에 사본으로 쓸 필수 설정. 엔진은 `_base` 를 적은 파일의 폴더 기준으로 풀어(`PlatformConfigOverride::applyBaseFile`) 그대로 베낀 사본은 `Config.BaseMissing` 으로 읽히지 않는다.
    그래서 원본이 가리키던 바탕의 절대 경로로 바꿔 돌려준다. 설정 사본을 쓰는 곳은 `require_config` 대신 이것으로 읽는다.
    """
    config = require_config(path)
    if CONFIG_BASE_KEY in config:
        config[CONFIG_BASE_KEY] = (path.parent / config[CONFIG_BASE_KEY]).resolve().as_posix()
    return config


def require_standalone_config(path: Path) -> dict[str, Any]:
    """다른 기계로 보낼 필수 설정. 바탕(`_base`)을 가리키면 멈춘다 — 바탕 파일은 받는 기계에 없어 그 설정이 읽히지 않는다."""
    config = require_config(path)
    if CONFIG_BASE_KEY in config:
        raise ConfigError(path, f"`{CONFIG_BASE_KEY}` 를 쓰는 설정은 묶지 않는다. 바탕의 칸을 합친 파일 하나로 준다")
    return config


def require_table_head(path: Path | str, data: object) -> None:
    """표 머리 — 객체이고, `_comment` 가 비지 않았고, 칸 키가 모두 `_` 접두 camelCase 다. 어기면 `ConfigError` 로 멈춘다(폴백 없음)."""
    path = Path(path)
    if not isinstance(data, dict):
        raise ConfigError(path, "표는 JSON 객체여야 한다")
    comment = data.get("_comment")
    if not isinstance(comment, str) or not comment.strip():
        raise ConfigError(path, "머리 칸 `_comment` 가 없거나 비었다 — 무엇을 담고 누가 읽는지 적는다")
    list_bad = [key for key in data if TABLE_KEY_SHAPE.fullmatch(key) is None]
    if list_bad:
        raise ConfigError(path, f"칸 키 {', '.join(list_bad)} 는 `_` 접두 camelCase 가 아니다")


def require_table(path: Path) -> dict[str, Any]:
    """필수 표(`.json`). `require_config` 에 머리 확인(`require_table_head`)을 더한 것 — 린트 규칙 표 · 검증 정책 · 훅 규칙이 이것으로 읽는다."""
    data = require_config(path)
    require_table_head(path, data)
    return data


def read_optional_config(path: Path) -> dict[str, Any] | None:
    """선택 설정. 파일이 없으면 None(호출부가 "없음" 을 직접 다룬다), 있는데 깨졌으면 멈춘다."""
    if not path.is_file():
        return None
    return _parse_object(path)


def read_json(path: Path) -> Any:
    """설정이 아닌 JSON 파일(캐시 · 보고 · 컴파일 DB · 외부 도구 파일)을 읽는다. 오류는 `OSError` · `ValueError` 그대로다 — 깨진 파일을 멈출지 무시할지는 호출부가 고른다."""
    return json.loads(path.read_bytes().decode("utf-8"))


def require_value(data: Mapping[str, Any], key: str, category: type | tuple[type, ...], path: Path) -> Any:
    """@p data 의 @p key 칸. 없거나 @p type 가 아니면 멈춘다. bool 은 수로 치지 않는다(JSON 의 true 가 1 로 읽히지 않게)."""
    value = data.get(key)
    categories = category if isinstance(category, tuple) else (category,)
    if not isinstance(value, categories) or (isinstance(value, bool) and bool not in categories):
        raise ConfigError(path, f"`{key}` 가 없거나 {' · '.join(item.__name__ for item in categories)} 가 아니다")
    return value


# ------------------------------------------------------------------------------
# C++ 직렬화기(pugixml · `XMLDocument`)와 바이트까지 같은 XML 글을 짓는 도우미 — 현지화 표(`rewrite-localization`)와 `.meta`(`asset_guid`)가 함께 쓴다.
# ------------------------------------------------------------------------------
WRAP_COLUMN = 120   # `XMLDocument.cpp` 의 kXMLWrapColumn


def escape_xml(text: str, attribute: bool) -> str:
    """pugixml `text_output_escaped` 과 같다: 속성은 `"` 와 32 미만 글자를, 본문은 `>` 와 탭 · 줄바꿈 밖의 32 미만 글자를 더 바꾼다."""
    list_part = []
    for character in text:
        code = ord(character)
        if character == "&":
            list_part.append("&amp;")
        elif character == "<":
            list_part.append("&lt;")
        elif character == ">" and not attribute:
            list_part.append("&gt;")
        elif character == '"' and attribute:
            list_part.append("&quot;")
        elif code < 32 and (attribute or character not in "\t\r\n"):
            list_part.append(f"&#{code // 10}{code % 10};")
        else:
            list_part.append(character)
    return "".join(list_part)


def wrap_long_line(line: str) -> str:
    """`wrapLongElementLines` 의 한 줄: 120 바이트를 넘고 속성이 둘 이상인 여는 태그는 첫 속성 뒤의 속성을 한 줄에 하나씩, 첫 속성 열에 맞춰 내린다."""
    indent_length = len(line) - len(line.lstrip("\t "))
    is_open_tag = line[indent_length:indent_length + 1] == "<" and line[indent_length + 1:indent_length + 2] not in ("/", "!", "?", "")
    first_space = line.find(" ", indent_length)
    if len(line.encode("utf-8")) <= WRAP_COLUMN or not is_open_tag or first_space < 0:
        return line
    tag_end, in_quotes = -1, False
    for index in range(indent_length, len(line)):
        if line[index] == '"':
            in_quotes = not in_quotes
        elif line[index] == ">" and not in_quotes:
            tag_end = index
            break
    if tag_end < 0 or first_space >= tag_end:
        return line
    list_end, in_quotes = [], False
    for index in range(first_space, tag_end):
        if line[index] == '"':
            in_quotes = not in_quotes
            if not in_quotes:
                list_end.append(index + 1)
    if len(list_end) < 2:
        return line
    padding = line[:indent_length] + " " * (first_space + 1 - indent_length)
    list_line = [line[:list_end[0]]]
    for start, end in zip(list_end, list_end[1:]):
        list_line.append(padding + line[start:end].lstrip(" "))
    return "\n".join(list_line) + line[list_end[-1]:]
