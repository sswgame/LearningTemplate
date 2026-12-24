"""
Scripts/generators/script_read_keys_header.py

Config/Dev/ScriptReadKeys.json(C++ 가 쓰고 파이썬이 읽는 JSON 칸 이름의 정본)을 C++ 헤더 둘로 옮긴다.
- sw/config/ScriptReadKeys.gen.h: `_keys` 묶음마다 상수(C++ 가 손으로 쓰는 키).
- sw/config/ScriptReadMembers.gen.h: `_members` 멤버마다 static_assert(C++ 에서 이름을 바꾸면 컴파일이 멈춘다)와 이름 배열(직렬화 결과 테스트용).
파이썬(`common/script_read_keys.py`)도 같은 표를 읽는다.
"""

from __future__ import annotations

from pathlib import Path

from common.script_read_keys import SCRIPT_KEYS_PATH, MemberRow, read_script_read_keys
from generators.generator_output import CodeGenerator, make_generated_header, to_constant_name, write_generated_file

TAG = "ScriptReadKeys"


def make_keys_header_text(map_key: dict[str, list[str]]) -> str:
    list_block = []
    for group, names in map_key.items():
        body = "\n".join(f'    inline constexpr const char* {to_constant_name(name)} = "{name}";' for name in names)
        list_block.append(f"namespace sw::{group}\n{{\n{body}\n}} // namespace sw::{group}\n")
    return make_generated_header("script_read_keys_header", SCRIPT_KEYS_PATH.as_posix(), "\n" + "\n".join(list_block))


def make_members_header_text(map_member: dict[str, MemberRow]) -> str:
    include = "".join(f'#include "{header}"\n' for header in sorted({row.header for row in map_member.values()}))
    check = "\n".join(f'static_assert( std::is_member_object_pointer_v<decltype( &sw::{type_name}::{name} )>, "{SCRIPT_KEYS_PATH.as_posix()}: {type_name}::{name}" );'
                      for type_name, row in map_member.items() for name in row.fields)
    array = "\n".join(f"    inline constexpr const char* {to_constant_name(type_name)}[] = {{ " + ", ".join(f'"{name}"' for name in row.fields) + " };"
                      for type_name, row in map_member.items())
    return make_generated_header("script_read_keys_header", SCRIPT_KEYS_PATH.as_posix(), f"""
#include <type_traits>

{include}
{check}

namespace sw::ScriptReadMember
{{
{array}
}} // namespace sw::ScriptReadMember
""")


class ScriptReadKeysGenerator(CodeGenerator):
    def generate(self, header_dir: Path, table_dir: Path) -> None:
        map_key, map_member = read_script_read_keys()
        write_generated_file(header_dir / "ScriptReadKeys.gen.h", make_keys_header_text(map_key), tag=TAG)
        write_generated_file(header_dir / "ScriptReadMembers.gen.h", make_members_header_text(map_member), tag=TAG)
