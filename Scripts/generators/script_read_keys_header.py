"""
Scripts/generators/script_read_keys_header.py

Config/Dev/ScriptReadKeys.json(C++ 와 파이썬이 JSON · XML 로 주고받는 칸 이름의 정본)을 C++ 헤더로 옮긴다.
- sw/config/ScriptReadKeys.gen.h: `_keys` 묶음마다 상수(C++ 가 손으로 쓰는 키).
- sw/config/ScriptReadMembers/<C++ 헤더 줄기>.gen.h: `_members` 멤버마다 명시적 인스턴스화(C++ 에서 이름을 바꾸면 컴파일이 멈춘다)와 이름 배열(직렬화 결과 테스트용).
  표의 `source` 가 include 한다. 헤더마다 나누는 까닭은 층이다 — Engine 의 .cpp 하나가 GameFramework · 키트 · Dev 헤더를 볼 수 없다.
  멤버는 대부분 비공개라 `decltype( &형식::멤버 )` 를 바로 쓰지 못한다. 접근 검사를 하지 않는 명시적 인스턴스화의 인자([temp.explicit])로 이름을 적는다.
파이썬(`common/script_read_keys.py`)도 같은 표를 읽는다.
"""

from __future__ import annotations

from pathlib import Path, PurePosixPath

from common.script_read_keys import SCRIPT_KEYS_PATH, MemberHeader, read_script_read_keys
from generators.generator_output import CodeGenerator, make_generated_header, to_constant_name, write_generated_file

TAG = "ScriptReadKeys"
MEMBER_HEADER_FOLDER = "ScriptReadMembers"
MEMBER_PREFIX = "_"   # 데이터 칸 이름의 앞 글자. 상수 이름에는 넣지 않는다(`_derivedData` → `kDerivedData`)


def make_keys_header_text(map_key: dict[str, list[str]]) -> str:
    list_block = []
    for group, names in map_key.items():
        body = "\n".join(f'    inline constexpr const char* {to_constant_name(name.lstrip(MEMBER_PREFIX))} = "{name}";' for name in names)
        list_block.append(f"namespace sw::{group}\n{{\n{body}\n}} // namespace sw::{group}\n")
    return make_generated_header("script_read_keys_header", SCRIPT_KEYS_PATH.as_posix(), "\n" + "\n".join(list_block))


def get_member_header_name(header: str) -> str:
    """C++ 헤더 @p header 의 멤버 이름을 검사하는 생성 헤더의 파일 이름입니다."""
    return f"{PurePosixPath(header).stem}.gen.h"


def make_members_header_text(header: str, row: MemberHeader) -> str:
    check_name = f"{PurePosixPath(header).stem}Check"
    check = "\n".join(f"template struct sw::ScriptReadMember::{check_name}<&sw::{type_name}::{name}>;" for type_name, names in row.types.items() for name in names)
    array = "\n".join(f"    inline constexpr const char* {to_constant_name(type_name)}[] = {{ " + ", ".join(f'"{name}"' for name in names) + " };"
                      for type_name, names in row.types.items())
    return make_generated_header("script_read_keys_header", SCRIPT_KEYS_PATH.as_posix(), f"""
#include <type_traits>

#include "{header}"

namespace sw::ScriptReadMember
{{
    template <auto kMember>
    struct {check_name}
    {{
        static_assert( std::is_member_object_pointer_v<decltype( kMember )>, "{SCRIPT_KEYS_PATH.as_posix()} 의 이름은 데이터 멤버여야 한다" );
    }};

{array}
}} // namespace sw::ScriptReadMember

// 여기서 컴파일이 멈추면 C++ 멤버 이름을 바꾼 것이다. {SCRIPT_KEYS_PATH.as_posix()} 와 그 이름을 쓰는 스크립트 · 데이터를 함께 고친다.
{check}
""")


class ScriptReadKeysGenerator(CodeGenerator):
    def generate(self, header_dir: Path, table_dir: Path) -> None:
        map_key, map_header = read_script_read_keys()
        write_generated_file(header_dir / "ScriptReadKeys.gen.h", make_keys_header_text(map_key), tag=TAG)
        for header, row in map_header.items():
            write_generated_file(header_dir / MEMBER_HEADER_FOLDER / get_member_header_name(header), make_members_header_text(header, row), tag=TAG)
