"""
Scripts/verify/struct_padding.py

칸 순서를 바꾸면 작아지는 형식을 잰다(`struct-padding`) — libclang 으로 본 트리 컴파일 DB 의 TU 를 파싱만 해 칸 배치를 읽는다.
"""

from __future__ import annotations

import argparse
import ctypes
import functools
import math
import os
import re
import time
from collections.abc import Callable, Iterator, Sequence
from dataclasses import dataclass
from pathlib import Path

from common.command_output import Problem, format_duration, output
from common.config_file import require_table
from common.include_graph import expand_pch_headers, list_carried_inputs, lower_priority, read_database, require_current_build, rewrite_command
from common.project_constants import KEY_LLVM_TOOLS_SUBDIR, RELEASE_PRESET
from common.project_paths import SOURCE_FOLDER
from common.run_process import ExitCode, flat_map_in_interpreters
from common.script_command import Command, CommandError, ScriptContext
from common.tool_download import load_search_paths
from common.verify_config import count_memory_jobs
from environment_setup.tool_install import find_lib_clang_dll_path
from lint.lint_rule import ExceptionTable

#: 줄일 수 있는데 그대로 두는 형식 → 까닭.
KEPT_TABLE_PATH = "Scripts/verify/StructPadding.json"
KEPT_SECTION = "_kept"
#: 파싱에 닿는 명령 인자의 앞말. 코드 생성 깃발이 섞이면 libclang 이 TU 를 만들지 못한다.
PARSE_ARGUMENT_PREFIXES = ("-I", "-D", "/D", "/FI", "-std", "/imsvc", "/external:I", "/EHsc", "/arch:", "/utf-8", "/GR-", "/vmg", "-clang:-fno-delayed")
SYSTEM_INCLUDE_ARGUMENT = "/imsvc"   # 폴더를 다음 낱말로 받는 하나뿐인 인자
COMMAND_WORD = re.compile(r'(?:\\"|"(?:\\.|[^"\\])*"|[^\s"\\]|\\(?!"))+')
BITS_PER_BYTE = 8
POINTER_SIZE = 8   # 재는 대상은 64 비트 구성이다


# ------------------------------------------------------------------------------
# 배치 계산 — libclang 을 모르는 값과 함수. 칸은 선언 순서다.
# ------------------------------------------------------------------------------
@dataclass(frozen=True)
class FieldLayout:
    name: str
    offset: int            # 비트
    size: int              # 바이트(비트 필드는 저장 단위)
    align: int
    bit_width: int = 0     # 0 이면 비트 필드가 아니다
    over_aligned: bool = False   # 선언에 alignas 가 있다


@dataclass(frozen=True)
class RecordLayout:
    name: str
    path: str
    line: int
    size: int
    align: int
    start: int             # 첫 칸이 올 수 있는 자리(가상 표 포인터 · 기반 뒤)
    fields: tuple[FieldLayout, ...]


def _round_up(value: int, align: int) -> int:
    return (value + align - 1) // align * align


def _list_storage(record: RecordLayout) -> list[tuple[int, int]]:
    """옮길 수 있는 덩어리의 (크기, 정렬) — 같은 형식의 비트 필드는 저장 단위로 모으고, 자리를 차지하지 않는 빈 멤버(no_unique_address)는 뺀다."""
    list_item: list[tuple[int, int]] = []
    map_bits: dict[int, int] = {}
    set_occupied = {(field.offset, field.offset + field.size * BITS_PER_BYTE) for field in record.fields if not field.bit_width and field.size > 1}
    if record.start:
        set_occupied.add((0, BITS_PER_BYTE))  # 0 은 기반의 자리다 — 거기 놓인 1 바이트 칸은 겹친 빈 멤버다
    for field in record.fields:
        if field.bit_width:
            map_bits[field.size] = map_bits.get(field.size, 0) + field.bit_width
        elif field.size > 1 or not any(begin <= field.offset < end for begin, end in set_occupied):
            list_item.append((field.size, field.align))
    for size, bits in map_bits.items():
        list_item += [(size, size)] * math.ceil(bits / (size * BITS_PER_BYTE))
    return list_item


def compute_packed_size(record: RecordLayout) -> int:
    """칸 순서만 바꿔 닿는 크기. 지금 자리에 패딩 없이 놓이는 칸 가운데 정렬이 큰 것부터 놓는다. alignas 칸이 있으면 일부러 띄운 배치라 지금 크기 그대로다."""
    if any(field.over_aligned for field in record.fields):
        return record.size
    remaining = sorted(_list_storage(record), key=lambda item: (-item[1], -item[0]))
    position = record.start
    while remaining:
        index = next((i for i, (_, align) in enumerate(remaining) if position % align == 0), None)
        if index is None:
            index = min(range(len(remaining)), key=lambda i: _round_up(position, remaining[i][1]))
        size, align = remaining.pop(index)
        position = _round_up(position, align) + size
    return min(record.size, max(1, _round_up(position, record.align)))


# ------------------------------------------------------------------------------
# libclang C API(clang-c/Index.h)의 쓰는 몫. 파이썬 바인딩 꾸러미는 받은 키트에 없다.
# ------------------------------------------------------------------------------
class _Cursor(ctypes.Structure):
    _fields_ = [("kind", ctypes.c_int), ("xdata", ctypes.c_int), ("data", ctypes.c_void_p * 3)]


class _Type(ctypes.Structure):
    _fields_ = [("kind", ctypes.c_int), ("data", ctypes.c_void_p * 2)]


class _String(ctypes.Structure):
    _fields_ = [("data", ctypes.c_void_p), ("private_flags", ctypes.c_uint)]


class _Location(ctypes.Structure):
    _fields_ = [("pointer", ctypes.c_void_p * 2), ("number", ctypes.c_uint)]


class _UnsavedFile(ctypes.Structure):
    _fields_ = [("filename", ctypes.c_char_p), ("contents", ctypes.c_char_p), ("length", ctypes.c_ulong)]


VISIT_CHILDREN = ctypes.CFUNCTYPE(ctypes.c_int, _Cursor, _Cursor, ctypes.c_void_p)
VISIT_FIELD = ctypes.CFUNCTYPE(ctypes.c_int, _Cursor, ctypes.c_void_p)
VISIT_CONTINUE, VISIT_RECURSE = 1, 2
FIELD_VISIT_CONTINUE = 1
CURSOR_RECORDS = (2, 3, 4)   # struct · union · class
CURSOR_UNION = 3
CURSOR_ALIGNED_ATTRIBUTE = 441
TYPE_RECORD = 105
TYPE_REFERENCES = (103, 104)
TYPE_CONSTANT_ARRAY = 112
SEVERITY_ERROR = 3
ERROR_SUCCESS = 0


class _LibClang:
    """libclang 한 벌과, 이 프로세스가 이미 훑은 헤더 · 형식. 같은 헤더의 선언은 어느 TU 에서 보아도 배치가 같아 한 번만 훑는다."""

    def __init__(self, library_path: str) -> None:
        self.library = ctypes.CDLL(library_path)
        pointer = ctypes.c_void_p
        for name, result, arguments in (
                ("clang_createIndex", pointer, (ctypes.c_int, ctypes.c_int)),
                ("clang_parseTranslationUnit2FullArgv", ctypes.c_int, (pointer, ctypes.c_char_p, ctypes.POINTER(ctypes.c_char_p), ctypes.c_int, ctypes.POINTER(_UnsavedFile),
                                                                      ctypes.c_uint, ctypes.c_uint, ctypes.POINTER(pointer))),
                ("clang_disposeTranslationUnit", None, (pointer,)),
                ("clang_disposeIndex", None, (pointer,)),
                ("clang_getTranslationUnitCursor", _Cursor, (pointer,)),
                ("clang_visitChildren", ctypes.c_uint, (_Cursor, VISIT_CHILDREN, pointer)),
                ("clang_Type_visitFields", ctypes.c_uint, (_Type, VISIT_FIELD, pointer)),
                ("clang_visitCXXBaseClasses", ctypes.c_uint, (_Type, VISIT_FIELD, pointer)),
                ("clang_getCursorSpelling", _String, (_Cursor,)),
                ("clang_getTypeSpelling", _String, (_Type,)),
                ("clang_getCString", ctypes.c_char_p, (_String,)),
                ("clang_disposeString", None, (_String,)),
                ("clang_getCursorType", _Type, (_Cursor,)),
                ("clang_getCanonicalType", _Type, (_Type,)),
                ("clang_getTypeDeclaration", _Cursor, (_Type,)),
                ("clang_getCursorDefinition", _Cursor, (_Cursor,)),
                ("clang_getArrayElementType", _Type, (_Type,)),
                ("clang_Type_getSizeOf", ctypes.c_longlong, (_Type,)),
                ("clang_Type_getAlignOf", ctypes.c_longlong, (_Type,)),
                ("clang_Cursor_getOffsetOfField", ctypes.c_longlong, (_Cursor,)),
                ("clang_Cursor_isBitField", ctypes.c_uint, (_Cursor,)),
                ("clang_getFieldDeclBitWidth", ctypes.c_int, (_Cursor,)),
                ("clang_getCursorLocation", _Location, (_Cursor,)),
                ("clang_getExpansionLocation", None, (_Location, ctypes.POINTER(pointer), ctypes.POINTER(ctypes.c_uint), ctypes.POINTER(ctypes.c_uint), ctypes.POINTER(ctypes.c_uint))),
                ("clang_getFileName", _String, (pointer,)),
                ("clang_isCursorDefinition", ctypes.c_uint, (_Cursor,)),
                ("clang_getNumDiagnostics", ctypes.c_uint, (pointer,)),
                ("clang_getDiagnostic", pointer, (pointer, ctypes.c_uint)),
                ("clang_disposeDiagnostic", None, (pointer,)),
                ("clang_getDiagnosticSeverity", ctypes.c_int, (pointer,)),
                ("clang_getDiagnosticSpelling", _String, (pointer,)),
        ):
            function = getattr(self.library, name)
            function.restype = result
            function.argtypes = arguments
        self.set_seen_file: set[str] = set()
        self.set_seen_type: set[tuple[str, str, int]] = set()

    def text(self, value: _String) -> str:
        raw = self.library.clang_getCString(value)
        self_text = raw.decode("utf-8", "replace") if raw else ""
        self.library.clang_disposeString(value)
        return self_text

    def get_position(self, cursor: _Cursor) -> tuple[str, int]:
        """커서의 (파일, 줄) — 매크로는 펼친 자리다."""
        file, line, column, offset = ctypes.c_void_p(), ctypes.c_uint(), ctypes.c_uint(), ctypes.c_uint()
        self.library.clang_getExpansionLocation(self.library.clang_getCursorLocation(cursor), ctypes.byref(file), ctypes.byref(line), ctypes.byref(column), ctypes.byref(offset))
        return (os.path.normpath(self.text(self.library.clang_getFileName(file))).replace("\\", "/"), line.value) if file.value else ("", 0)

    def list_members(self, visit: Callable[..., int], record_type: _Type) -> list[_Cursor]:
        list_cursor: list[_Cursor] = []

        def collect(cursor: _Cursor, _: object) -> int:
            list_cursor.append(_Cursor.from_buffer_copy(cursor))
            return FIELD_VISIT_CONTINUE

        visit(record_type, VISIT_FIELD(collect), None)
        return list_cursor

    def has_child(self, cursor: _Cursor, child_type: int) -> bool:
        list_found: list[bool] = []

        def look(child: _Cursor, _parent: _Cursor, _: object) -> int:
            list_found.append(child.kind == child_type)
            return VISIT_CONTINUE

        self.library.clang_visitChildren(cursor, VISIT_CHILDREN(look), None)
        return any(list_found)

    def read_field(self, cursor: _Cursor) -> tuple[FieldLayout, _Type]:
        """칸 하나와, 칸이 담은 원소의 형식(배열이면 벗긴 것)."""
        library = self.library
        field_type = library.clang_getCanonicalType(library.clang_getCursorType(cursor))
        element = field_type
        while element.kind == TYPE_CONSTANT_ARRAY:
            element = library.clang_getCanonicalType(library.clang_getArrayElementType(element))
        is_reference = field_type.kind in TYPE_REFERENCES
        return FieldLayout(
            name=self.text(library.clang_getCursorSpelling(cursor)),
            offset=library.clang_Cursor_getOffsetOfField(cursor),
            size=POINTER_SIZE if is_reference else library.clang_Type_getSizeOf(field_type),
            align=POINTER_SIZE if is_reference else library.clang_Type_getAlignOf(field_type),
            bit_width=library.clang_getFieldDeclBitWidth(cursor) if library.clang_Cursor_isBitField(cursor) else 0,
            over_aligned=self.has_child(cursor, CURSOR_ALIGNED_ATTRIBUTE)), element

    def compute_start(self, record_type: _Type, list_field: Sequence[FieldLayout]) -> int:
        """첫 칸이 올 수 있는 자리 — 빈 기반이 아닌 기반의 합, 기반 없이 첫 칸이 뒤에 있으면 가상 표 포인터다."""
        library = self.library
        base_size = 0
        for base in self.list_members(library.clang_visitCXXBaseClasses, record_type):
            base_type = library.clang_getCanonicalType(library.clang_getCursorType(base))
            if library.clang_Type_getSizeOf(base_type) > 1 or self.list_members(library.clang_Type_visitFields, base_type):
                base_size += library.clang_Type_getSizeOf(base_type)
        # 기반이 있는데 0 에 놓인 칸은 기반에 겹친 빈 멤버(no_unique_address)다. 첫 칸으로 세면 기반이 통째로 줄일 자리가 된다.
        first = min((field.offset for field in list_field if field.offset or not base_size), default=base_size * BITS_PER_BYTE) // BITS_PER_BYTE
        return min(first, base_size or POINTER_SIZE)

    def add_record(self, record_type: _Type, source_prefix: str, list_record: list[RecordLayout]) -> None:
        """레코드 형식 하나를 적고 칸 · 기반의 형식을 따라간다(템플릿 인스턴스는 칸으로만 만난다)."""
        library = self.library
        size = library.clang_Type_getSizeOf(record_type)
        if size < 0:   # 템플릿 인자에 기대거나 정의가 없다
            return
        definition = library.clang_getCursorDefinition(library.clang_getTypeDeclaration(record_type))
        path, line = self.get_position(definition)
        name = self.text(library.clang_getTypeSpelling(record_type))
        if (name, path, line) in self.set_seen_type:
            return
        self.set_seen_type.add((name, path, line))
        list_field: list[FieldLayout] = []
        for cursor in self.list_members(library.clang_Type_visitFields, record_type):
            field, element = self.read_field(cursor)
            list_field.append(field)
            if element.kind == TYPE_RECORD:
                self.add_record(element, source_prefix, list_record)
        for base in self.list_members(library.clang_visitCXXBaseClasses, record_type):
            self.add_record(library.clang_getCanonicalType(library.clang_getCursorType(base)), source_prefix, list_record)
        is_measured = path.lower().startswith(source_prefix) and definition.kind != CURSOR_UNION and list_field
        if is_measured and all(field.size > 0 and field.align > 0 and field.offset >= 0 for field in list_field):
            list_record.append(RecordLayout(name, path[len(source_prefix):], line, size, library.clang_Type_getAlignOf(record_type),
                                            self.compute_start(record_type, list_field), tuple(list_field)))

    def list_records(self, unit: ctypes.c_void_p, source_prefix: str) -> list[RecordLayout]:
        """TU 의 선언 가운데 @p source_prefix 아래 파일의 레코드 정의를 모은다(함수 안 지역 형식도)."""
        library = self.library
        list_record: list[RecordLayout] = []
        set_file: set[str] = set()

        def visit_nested(cursor: _Cursor, _parent: _Cursor, _: object) -> int:
            if cursor.kind in CURSOR_RECORDS and library.clang_isCursorDefinition(cursor):
                record_type = library.clang_getCanonicalType(library.clang_getCursorType(cursor))
                if record_type.kind == TYPE_RECORD:
                    self.add_record(record_type, source_prefix, list_record)
            return VISIT_RECURSE

        nested = VISIT_CHILDREN(visit_nested)

        def visit_top(cursor: _Cursor, parent: _Cursor, data: object) -> int:
            path = self.get_position(cursor)[0].lower()
            if not path.startswith(source_prefix) or path in self.set_seen_file:
                return VISIT_CONTINUE
            set_file.add(path)
            visit_nested(cursor, parent, data)
            library.clang_visitChildren(cursor, nested, None)
            return VISIT_CONTINUE

        library.clang_visitChildren(library.clang_getTranslationUnitCursor(unit), VISIT_CHILDREN(visit_top), None)
        self.set_seen_file |= set_file
        return list_record

    @staticmethod
    def make_unsaved(path: str, text: str) -> _UnsavedFile:
        contents = text.encode()
        return _UnsavedFile(path.encode(), contents, len(contents))


_load_clang = functools.lru_cache(maxsize=None)(_LibClang)


# ------------------------------------------------------------------------------
# TU 고르기와 파싱
# ------------------------------------------------------------------------------
@dataclass(frozen=True)
class ParseJob:
    """프로세스로 넘기는 TU 하나."""

    library_path: str
    arguments: tuple[str, ...]
    file: str
    text: str | None       # 유니티 묶음의 글(이 트리 경로로 바꾼 것) — 디스크의 것 대신 읽는다. 묶음이 아니면 None
    source_prefix: str     # 잴 폴더(소문자, `/` 로 끝난다)


@dataclass(frozen=True)
class ParseResult:
    file: str
    error: str
    records: tuple[RecordLayout, ...]


def parse_unit(job: ParseJob) -> Iterator[ParseResult]:
    """TU 하나를 파싱해 배치를 낸다. 오류 진단이 하나라도 있으면 `error` 에 앞의 몇 개를 적는다(칸 형식이 정수로 바뀌어 배치가 거짓일 수 있다)."""
    clang = _load_clang(job.library_path)
    library = clang.library
    index = library.clang_createIndex(0, 0)
    unit = ctypes.c_void_p()
    list_argument = [argument.encode() for argument in job.arguments]
    unsaved = (_UnsavedFile * 1)(clang.make_unsaved(job.file, job.text)) if job.text is not None else None
    code = library.clang_parseTranslationUnit2FullArgv(index, None, (ctypes.c_char_p * len(list_argument))(*list_argument), len(list_argument), unsaved, 1 if unsaved else 0, 0,
                                                       ctypes.byref(unit))
    if code != ERROR_SUCCESS or not unit:
        yield ParseResult(job.file, f"libclang 오류 {code}", ())
        return
    list_error: list[str] = []
    for number in range(library.clang_getNumDiagnostics(unit)):
        diagnostic = library.clang_getDiagnostic(unit, number)
        if library.clang_getDiagnosticSeverity(diagnostic) >= SEVERITY_ERROR:
            list_error.append(clang.text(library.clang_getDiagnosticSpelling(diagnostic)))
        library.clang_disposeDiagnostic(diagnostic)
    records = () if list_error else tuple(clang.list_records(unit, job.source_prefix))
    library.clang_disposeTranslationUnit(unit)
    library.clang_disposeIndex(index)
    yield ParseResult(job.file, "; ".join(list_error[:3]), records)


def list_parse_arguments(command: str) -> list[str]:
    """컴파일 명령에서 컴파일러와 파싱에 닿는 인자만(`PARSE_ARGUMENT_PREFIXES`). 입력 파일은 뺀다."""
    list_word = [word.replace('\\"', "\0").replace('"', "").replace("\0", '"') for word in COMMAND_WORD.findall(command)]
    return [list_word[0], *(word for previous, word in zip(list_word, list_word[1:]) if word.startswith(PARSE_ARGUMENT_PREFIXES) or previous == SYSTEM_INCLUDE_ARGUMENT)]


def _list_parse_jobs(main_root: Path, tree_root: Path, preset: str, library_path: str, list_folder: Sequence[str]) -> list[ParseJob]:
    """
    본 트리 컴파일 DB 의 TU 가운데 `Source/<@p list_folder>` 의 원본을 담은 것(빈 목록이면 Source 전체). 유니티 묶음은 묶음째 한 번만 파싱한다 —
    원본마다 파싱하면(`tidy`) TU 가 일곱 배다. 같은 원본을 담은 묶음이 대상마다 있으면 하나만 남긴다.
    """
    list_carried = list_carried_inputs(main_root, tree_root, preset)
    source_prefix = (tree_root / SOURCE_FOLDER).as_posix().lower() + "/"
    list_wanted = [f"{source_prefix}{folder.strip('/').lower()}/" for folder in list_folder] or [source_prefix]
    set_unit: set[str] = set()
    list_job: list[ParseJob] = []
    list_command: list[str] = []
    for entry in read_database(main_root, preset):
        file = entry["file"].replace("\\", "/")
        text = None
        if "/unity/" in file.lower():
            text = rewrite_command(Path(file).read_text(encoding="utf-8", errors="replace"), main_root, tree_root)
        else:
            file = rewrite_command(file, main_root, tree_root)
        content = (text or file).replace("\\", "/").lower()
        if Path(file).suffix.lower() == ".rc" or content in set_unit or not any(wanted in content for wanted in list_wanted):
            continue
        set_unit.add(content)
        command = expand_pch_headers(rewrite_command(entry["command"], main_root, tree_root, list_carried))
        list_command.append(command)
        list_job.append(ParseJob(library_path, (*list_parse_arguments(command), "--", file), file, text, source_prefix))
    require_current_build(list_command, main_root, tree_root, preset)
    return list_job


def merge_records(list_result: Sequence[ParseResult]) -> list[RecordLayout]:
    """워커마다 본 같은 정의를 하나로 — 템플릿은 정의마다 가장 많이 줄어드는 인스턴스 하나만 남긴다."""
    map_record: dict[tuple[str, int], RecordLayout] = {}
    for record in (record for result in list_result for record in result.records):
        kept = map_record.get((record.path, record.line))
        if kept is None or record.size - compute_packed_size(record) > kept.size - compute_packed_size(kept):
            map_record[(record.path, record.line)] = record
    return sorted(map_record.values(), key=lambda record: (record.path, record.line))


class StructPaddingCommand(Command):
    """
    칸 순서만 바꾸면 작아지는 형식을 찍는다(CppStyle "Bit packing"). 줄이지 않기로 한 형식은 `Scripts/verify/StructPadding.json` 의 `_kept` 에 까닭과 함께 적는다.

      py -3 -m Scripts struct-padding                       # Source 의 모든 TU
      py -3 -m Scripts struct-padding --folders Core Editor # 그 폴더의 원본을 담은 TU 와 그 폴더의 형식만
      py -3 -m Scripts struct-padding --preset Ninja-Debug  # 다른 구성의 배치

    본 트리 `build/<프리셋>/compile_commands.json` 을 읽기만 한다. 워크트리에서 돌리면 이 트리의 소스를 잰다.
    커밋 린트 · preflight 에는 넣지 않는다: 전체가 몇 분 걸려 검증 시간 목표와 어긋난다. 형식을 많이 더한 묶음 뒤에 손으로 돌린다.
    clang-tidy 의 `optin.performance.Padding` 은 문턱(24 B) 아래를 말하지 않고 두는 까닭을 형식마다 적을 수 없어 쓰지 않는다.
    alignas 칸이 있는 형식(캐시 라인 분리)과 공용체는 재지 않는다. 다른 플랫폼 폴더의 형식은 이 DB 에 없다.

    종료 코드: 표에 없는 줄어드는 형식 · 낡은 표 줄 · 파싱하지 못한 TU 가 있으면 FAILURE.
    """

    name = "struct-padding"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--folders", nargs="+", default=[], metavar="폴더", help="Source 아래 폴더(기본: 전체)")
        parser.add_argument("--preset", default=RELEASE_PRESET, help=f"컴파일 DB 의 프리셋(기본 {RELEASE_PRESET})")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        started = time.monotonic()
        table = ExceptionTable(KEPT_TABLE_PATH, require_table(context.root / KEPT_TABLE_PATH), (KEPT_SECTION,))
        library_path = find_lib_clang_dll_path(str(context.main_root / load_search_paths()[KEY_LLVM_TOOLS_SUBDIR]))
        if not library_path:
            raise CommandError("libclang 이 없다 — `py -3 -m Scripts setup --install` 로 LLVM 키트를 받는다")
        list_job = _list_parse_jobs(context.main_root, context.root, args.preset, library_path, args.folders)
        if not list_job:
            raise CommandError(f"컴파일 DB 에 {' '.join(args.folders)} 의 TU 가 없다")
        lower_priority(idle=True)
        list_result = flat_map_in_interpreters(parse_unit, list_job, worker_count=count_memory_jobs("tidy", (os.cpu_count() or 2) - 2, context.root), items_per_worker=1)
        list_failed = [result for result in list_result if result.error]
        for result in list_failed:
            output.problem(Problem(f"파싱 실패: {result.error}", result.file))

        list_folder = [folder.strip("/").lower() + "/" for folder in args.folders]
        list_record = [record for record in merge_records(list_result) if not list_folder or record.path.lower().startswith(tuple(list_folder))]
        list_shrinkable = [(record, compute_packed_size(record)) for record in list_record if compute_packed_size(record) < record.size]
        list_open = [(record, packed) for record, packed in list_shrinkable if not table.allows(KEPT_SECTION, record.name)]
        for record, packed in list_open:
            output.problem(Problem(f"멤버 차례를 바꾸면 {record.size} -> {packed} B", f"{SOURCE_FOLDER}/{record.path}", record.line, code=record.name))
        list_problem = table.list_problems(whole_repo=not args.folders and not list_failed)
        for problem in list_problem:
            output.problem(problem)
        output.add_summary(f"TU {len(list_job)}(실패 {len(list_failed)}), 형식 {len(list_record)}, 줄어드는 형식 {len(list_open)}"
                           f"({sum(record.size - packed for record, packed in list_open)} B), 표에 둔 형식 {len(list_shrinkable) - len(list_open)}, {format_duration(time.monotonic() - started)}")
        return ExitCode.FAILURE if list_open or list_problem or list_failed else ExitCode.PASSED
