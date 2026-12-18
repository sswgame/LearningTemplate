"""
Scripts/assets/rewrite_localization.py

손으로 고친 현지화 표를 글 수집(`App --gather-text`)이 쓰는 꼴로 다시 쓴다. 빌드 없이 원문 표에 키를 더한 작업자가 이 명령으로 표를 맞춘다.

  py -3 -m Scripts rewrite-localization            # Content 의 모든 `*.locproject.xml` 프로젝트
  py -3 -m Scripts rewrite-localization --check    # 쓰지 않고 바뀔 파일만 대고, 있으면 실패
  py -3 -m Scripts rewrite-localization Content/editor/localization/editor.locproject.xml

한 프로젝트에서 하는 일(C++ `LocalizationTools` 의 같은 단계를 따른다):
  - 원문 표(`*.strings.xml`): 키 순서로 다시 쓴다. 출처(origins)는 있는 그대로 둔다.
  - 번역 표(`<culture>.translation.xml`): sourceHash 가 없는 줄은 지금 원문의 해시로 채우고(`reconcileTranslation`), 원문에 없는 키는 빼고, 키 순서로 쓴다.
  - 번역 메모리(`tm/<culture>.tm.xml`): 지금 원문과 맞는 번역(검토 표시 없음 · 해시 일치)을 더하고 원문 순서로 쓴다.
  - PO(`po/<culture>.po`): 있는 파일만 표에서 다시 만든다(`makePortableObject`).
코드 · 에셋을 훑어 출처를 모으는 일과 메모리로 번역을 미리 채우는 일은 하지 않는다. 그 일은 빌드한 App 의 `--gather-text` 가 하고, 이 명령이 쓴 표를 그대로 이어받는다.
쓰는 꼴은 C++ 직렬화기와 바이트까지 같다(pugixml 들여쓰기 · 이스케이프, `XMLDocument` 의 120 바이트 줄 접기, 정체성 머리 줄). 새 파일은 만들지 않는다(GUID 를 받는 첫 수집이 만든다).
"""

from __future__ import annotations

import argparse
import re
import xml.etree.ElementTree as ElementTree
from dataclasses import dataclass, field
from pathlib import Path

from common.exit_code import ExitCode
from common.script_command import Command, CommandError, ScriptContext
from assets.asset_guid import CONTENT_FOLDER

HEADER = re.compile(r'<\?asset guid="[0-9a-f]+"\?>\n')
COMMENT = re.compile(r"<!--.*?-->", re.S)
LONE_QUOTE_BEFORE_ARGUMENT = re.compile(r"(?<!')'\{")
WRAP_COLUMN = 120   # `XMLDocument.cpp` 의 kXMLWrapColumn
FNV_OFFSET = 0xCBF29CE484222325
FNV_PRIME = 0x100000001B3
PO_HEADER = ('"MIME-Version: 1.0\\n"\n"Content-Type: text/plain; charset=UTF-8\\n"\n"Content-Transfer-Encoding: 8bit\\n"\n'
             '"X-Message-Format: ICU\\n"\n"X-Generator: SWEngine LocalizationTools\\n"\n')


@dataclass
class SourceRow:
    """원문 표 한 줄(`SourceTextEntry`)."""

    source: str
    context: str = ""
    comment: str = ""
    max_length: int = 0
    list_origin: list[str] = field(default_factory=list)


@dataclass
class TranslationRow:
    """번역 표 한 줄(`TranslationEntry`)."""

    text: str
    source_hash: int = 0
    review: bool = False
    translator_comment: str = ""


def compute_source_hash(text: str) -> int:
    """`SourceTextEntry::computeSourceHash` — UTF-8 바이트의 64 비트 FNV-1a, 0 은 1 로 바꾼다."""
    value = FNV_OFFSET
    for byte in text.encode("utf-8"):
        value = ((value ^ byte) * FNV_PRIME) & 0xFFFFFFFFFFFFFFFF
    return value or 1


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


def write_table(root_name: str, culture: str, list_entry: list[tuple[list[tuple[str, str]], list[str]]]) -> str:
    """표 문서 하나의 글(머리 줄 없이). 항목은 (속성 목록, 출처 목록)이고 출처가 있으면 `<origins><item>` 자식을 단다."""
    list_line = [f'<{root_name} culture="{escape_xml(culture, True)}">']
    if not list_entry:
        list_line.append("\t<entries />")
    else:
        list_line.append("\t<entries>")
        for list_attribute, list_origin in list_entry:
            head = "\t\t<entry" + "".join(f' {name}="{escape_xml(value, True)}"' for name, value in list_attribute)
            if not list_origin:
                list_line.append(head + " />")
                continue
            list_line += [head + ">", "\t\t\t<origins>"]
            list_line += [f"\t\t\t\t<item>{escape_xml(origin, False)}</item>" if origin else "\t\t\t\t<item />" for origin in list_origin]
            list_line += ["\t\t\t</origins>", "\t\t</entry>"]
        list_line.append("\t</entries>")
    list_line.append(f"</{root_name}>")
    return "".join(wrap_long_line(line) + "\n" for line in list_line)


def _split_header(path: Path) -> tuple[str, ElementTree.Element]:
    """정체성 머리 줄과 문서 루트. 머리가 없으면 멈춘다(머리를 새로 만드는 것은 수집의 일이다)."""
    text = path.read_bytes().decode("utf-8")
    match = HEADER.match(text)
    if match is None:
        raise CommandError(f"{path}: 첫 줄에 정체성 머리 `<?asset guid=...?>` 가 없다")
    try:
        # 주석은 버린다. pugixml 은 주석 속 `--`(`--gather-text`)를 받지만 ElementTree 는 거절한다
        return match.group(0), ElementTree.fromstring(COMMENT.sub("", text[match.end():]))
    except ElementTree.ParseError as error:
        raise CommandError(f"{path}: XML 을 읽지 못했다 ({error})") from error


def _read_entries(path: Path, root_name: str, key_name: str) -> tuple[str, str, dict[str, ElementTree.Element]]:
    """(머리 줄, 문화권, 키 → entry 요소). 루트가 다르거나 키가 겹치면 멈춘다."""
    header, root = _split_header(path)
    if root.tag != root_name:
        raise CommandError(f"{path}: 루트가 <{root_name}> 가 아니다")
    map_element: dict[str, ElementTree.Element] = {}
    for element in root.iterfind("entries/entry"):
        key = element.get(key_name, "")
        if key in map_element:
            raise CommandError(f"{path}: {key_name} '{key}' 가 두 번 있다")
        map_element[key] = element
    return header, root.get("culture", ""), map_element


def _require_unquoted_arguments(path: Path, map_element: dict[str, ElementTree.Element], attribute: str) -> None:
    """
    `TextFormatter` 는 ICU 따옴표 규칙이라 `{` 바로 앞의 홑따옴표가 다음 따옴표까지를 글자로 둬 `'{path}'` 가 인자 대신 "{path}" 를 보인다.
    인자를 따옴표로 감쌀 때는 `''{path}''` 로 쓴다. 글자 그대로의 `{` 를 보이는 표 줄은 없어 홑따옴표 뒤 `{` 는 모두 거절한다.
    """
    for key, element in map_element.items():
        if LONE_QUOTE_BEFORE_ARGUMENT.search(element.get(attribute, "")):
            raise CommandError(f"{path}: '{key}' 의 {attribute} 에 홑따옴표 바로 뒤 {{ 가 있다 — 인자를 감싸려면 ''{{x}}'' 로 쓴다")


def read_sources(path: Path) -> tuple[str, str, dict[str, SourceRow]]:
    """원문 표 하나: (머리 줄, 문화권, 키 → 줄)."""
    header, culture, map_element = _read_entries(path, "SourceStringTable", "key")
    _require_unquoted_arguments(path, map_element, "source")
    map_row = {key: SourceRow(element.get("source", ""), element.get("context", ""), element.get("comment", ""), int(element.get("maxLength", "0")),
                              [item.text or "" for item in element.iterfind("origins/item")]) for key, element in map_element.items()}
    return header, culture, map_row


def write_sources(culture: str, map_row: dict[str, SourceRow]) -> str:
    """`SourceStringTable::saveToString`."""
    list_entry = []
    for key, row in sorted(map_row.items()):
        list_attribute = [("key", key), ("source", row.source)]
        list_attribute += [(name, value) for name, value in (("context", row.context), ("comment", row.comment)) if value]
        list_attribute += [("maxLength", str(row.max_length))] if row.max_length else []
        list_entry.append((list_attribute, row.list_origin))
    return write_table("SourceStringTable", culture, list_entry)


def read_translations(path: Path) -> tuple[str, str, dict[str, TranslationRow]]:
    """번역 표 하나: (머리 줄, 문화권, 키 → 줄)."""
    header, culture, map_element = _read_entries(path, "TranslationTable", "key")
    _require_unquoted_arguments(path, map_element, "text")
    map_row = {key: TranslationRow(element.get("text", ""), int(element.get("sourceHash", "0"), 16), element.get("review") == "true", element.get("translatorComment", ""))
               for key, element in map_element.items()}
    return header, culture, map_row


def write_translations(culture: str, map_row: dict[str, TranslationRow]) -> str:
    """`TranslationTable::saveToString`."""
    list_entry = []
    for key, row in sorted(map_row.items()):
        list_attribute = [("key", key), ("text", row.text)]
        list_attribute += [("sourceHash", f"{row.source_hash:016x}")] if row.source_hash else []
        list_attribute += [("review", "true")] if row.review else []
        list_attribute += [("translatorComment", row.translator_comment)] if row.translator_comment else []
        list_entry.append((list_attribute, []))
    return write_table("TranslationTable", culture, list_entry)


def read_memory(path: Path) -> tuple[str, str, dict[str, str]]:
    """번역 메모리 하나: (머리 줄, 문화권, 원문 → 번역)."""
    header, culture, map_element = _read_entries(path, "TranslationMemory", "source")
    return header, culture, {source: element.get("text", "") for source, element in map_element.items()}


def write_memory(culture: str, map_text: dict[str, str]) -> str:
    """`TranslationMemory::saveToString`."""
    return write_table("TranslationMemory", culture, [([("source", source), ("text", text)], []) for source, text in sorted(map_text.items())])


def is_current(row: TranslationRow, source: SourceRow) -> bool:
    """`TranslationTable::computeState` 가 Current 인가."""
    return not row.review and row.source_hash in (0, compute_source_hash(source.source))


def reconcile(map_source: dict[str, SourceRow], map_translation: dict[str, TranslationRow], map_memory: dict[str, str]) -> None:
    """`reconcileTranslation`: 해시가 없는 줄을 채우고, 지금 번역을 메모리에 쌓고(`TranslationMemory::addPair`), 원문 없는 키를 뺀다."""
    for key in list(map_translation):
        source = map_source.get(key)
        if source is None:
            del map_translation[key]
            continue
        row = map_translation[key]
        row.source_hash = row.source_hash or compute_source_hash(source.source)
        if is_current(row, source) and source.source and row.text:
            map_memory[source.source] = row.text


def _escape_po(text: str) -> str:
    """`PortableObjectFile::escapeText`."""
    return text.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n").replace("\t", "\\t").replace("\r", "\\r")


def write_po(project_name: str, culture: str, map_source: dict[str, SourceRow], map_translation: dict[str, TranslationRow], map_memory: dict[str, str]) -> str:
    """`makePortableObject` 다음 `PortableObjectFile::toText`."""
    list_part = [f'msgid ""\nmsgstr ""\n"Language: {_escape_po(culture)}\\n"\n"X-Localization-Project: {_escape_po(project_name)}\\n"\n', PO_HEADER]
    map_previous: dict[str, str] = {}   # 번역 → 그 번역을 가진 원문 가운데 정렬 첫 것. 오래된 줄마다 메모리 전체를 정렬하면 줄 수 × 메모리 크기였다
    for memory_source, text in sorted(map_memory.items()):
        map_previous.setdefault(text, memory_source)
    for key, source in sorted(map_source.items()):
        list_part.append("\n")
        row = map_translation.get(key)
        if row is not None and row.translator_comment:
            list_part += [f"# {line}\n" for line in row.translator_comment.split("\n")]
        list_comment = ([f"Context: {source.context}"] if source.context else []) + ([source.comment] if source.comment else [])
        list_comment += [f"Max length: {source.max_length}"] if source.max_length else []
        list_part += [f"#. {comment}\n" for comment in list_comment]
        list_part += [f"#: {origin}\n" for origin in source.list_origin]
        if row is not None and not is_current(row, source):
            list_part.append("#, fuzzy\n")
            stale = not row.review   # 이전 원문(`#|`)은 오래된 번역에만 단다
            previous = map_previous.get(row.text, "") if stale else ""
            list_part += [f'#| msgid "{_escape_po(previous)}"\n'] if previous else []
        list_part.append(f'msgctxt "{_escape_po(key)}"\nmsgid "{_escape_po(source.source)}"\nmsgstr "{_escape_po(row.text if row else "")}"\n')
    return "".join(list_part)


def make_project_files(project_path: Path) -> dict[Path, str]:
    """프로젝트 하나에서 다시 쓴 파일 → 글. 있는 파일만 담는다."""
    _, root = _split_header(project_path)
    folder = project_path.parent
    project_name = root.get("name", "")
    map_output: dict[Path, str] = {}
    map_source: dict[str, SourceRow] = {}
    for item in root.iterfind("stringTables/item"):
        table_path = folder / (item.text or "")
        header, culture, map_row = read_sources(table_path)
        map_output[table_path] = header + write_sources(culture, map_row)
        for key, row in map_row.items():
            map_source.setdefault(key, row)   # 같은 키는 앞 표의 것(`collectSourceEntries`)
    for item in root.iterfind("cultures/item"):
        culture = (item.text or "").strip()
        translation_path = folder / f"{culture}.translation.xml"
        memory_path = folder / "tm" / f"{culture}.tm.xml"
        po_path = folder / "po" / f"{culture}.po"
        translation_header, translation_culture, map_translation = read_translations(translation_path) if translation_path.is_file() else ("", culture, {})
        memory_header, memory_culture, map_memory = read_memory(memory_path) if memory_path.is_file() else ("", culture, {})
        reconcile(map_source, map_translation, map_memory)
        if translation_header:
            map_output[translation_path] = translation_header + write_translations(translation_culture, map_translation)
        if memory_header:
            map_output[memory_path] = memory_header + write_memory(memory_culture, map_memory)
        if po_path.is_file():
            map_output[po_path] = write_po(project_name, culture, map_source, map_translation, map_memory)
    return map_output


def find_changed_files(list_project: list[Path]) -> dict[Path, str]:
    """프로젝트들에서 지금 글과 다른 파일 → 새 글."""
    map_changed: dict[Path, str] = {}
    for project_path in list_project:
        for path, text in make_project_files(project_path).items():
            if path.read_bytes() != text.encode("utf-8"):
                map_changed[path] = text
    return map_changed


class RewriteLocalizationCommand(Command):
    name = "rewrite-localization"
    help = "현지화 표(원문 · 번역 · 번역 메모리 · PO)를 글 수집 꼴(키 순서 · sourceHash)로 다시 쓴다"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        """프로젝트 경로와 `--check`."""
        parser.add_argument("projects", nargs="*", type=Path, help="`*.locproject.xml` 경로(없으면 Content 의 모든 프로젝트)")
        parser.add_argument("--check", action="store_true", help="쓰지 않는다. 바뀔 파일이 있으면 대고 실패한다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        """바뀔 파일을 대고 `--check` 가 아니면 쓴다."""
        list_project = [path if path.is_absolute() else context.root / path for path in args.projects] or sorted((context.root / CONTENT_FOLDER).rglob("*.locproject.xml"))
        map_changed = find_changed_files(list_project)
        for path in sorted(map_changed):
            print(f"{'다름' if args.check else '씀'}: {path.relative_to(context.root).as_posix()}")
            if not args.check:
                path.write_bytes(map_changed[path].encode("utf-8"))
        print(f"[{self.name}] 프로젝트 {len(list_project)} 개, 바뀐 파일 {len(map_changed)} 개")
        return ExitCode.FAILURE if args.check and map_changed else ExitCode.PASSED
