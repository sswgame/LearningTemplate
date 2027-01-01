"""
Scripts/assets/rewrite_localization.py

손으로 고친 현지화 표를 글 수집(`App --gather-text`)이 쓰는 꼴로 다시 쓴다. 빌드 없이 원문 표에 키를 더한 작업자가 이 명령으로 표를 맞춘다.

  py -3 -m Scripts rewrite-localization            # Content 의 모든 `*.locproject.xml` 프로젝트
  py -3 -m Scripts rewrite-localization --check    # 쓰지 않고 바뀔 파일만 대고, 있으면 실패
  py -3 -m Scripts rewrite-localization Content/editor/resource/localization/editor.locproject.xml

한 프로젝트에서 하는 일(C++ `LocalizationTools` 의 같은 단계를 따른다):
  - 원문 표(`*.strings.xml`): 키 순서로 다시 쓴다. 출처(origins)는 있는 그대로 둔다.
  - 번역 표(`<culture>.translation.xml`): sourceHash 가 없는 줄은 지금 원문의 해시로 채우고(`reconcileTranslation`), 원문에 없는 키는 빼고, 키 순서로 쓴다.
  - 번역 메모리(`tm/<culture>.tm.xml`): 지금 원문과 맞는 번역(검토 표시 없음 · 해시 일치)을 더하고 원문 순서로 쓴다.
  - PO(`po/<culture>.po`): 있는 파일만 표에서 다시 만든다(`makePortableObject`). 표에도 번역 메모리에도 없는 번역이 PO 에 있으면 번역가가 고치고 들이지 않은 것이라
    아무것도 쓰지 않고 멈춘다. `App --import-po` 로 먼저 들인다(버릴 편집이면 `--discard-po-edits`).
표를 쓰는 App 의 길(수집 · PO 가져오기 · 에디터 저장)도 PO 를 함께 쓴다(`LocalizationTools::refreshProjectPo`). 손으로 표를 고친 커밋은 `check-content` 가 잡는다(`find_localization_problems`).
코드 · 에셋을 훑어 출처를 모으는 일과 메모리로 번역을 미리 채우는 일은 하지 않는다. 그 일은 빌드한 App 의 `--gather-text` 가 하고, 이 명령이 쓴 표를 그대로 이어받는다.
쓰는 꼴은 C++ 직렬화기와 바이트까지 같다(pugixml 들여쓰기 · 이스케이프, `XMLDocument` 의 120 바이트 줄 접기). 새 파일은 만들지 않는다(GUID 를 받는 첫 수집이 만든다).
"""

from __future__ import annotations

import argparse
import re
import xml.etree.ElementTree as ElementTree
from dataclasses import dataclass, field
from pathlib import Path

from common.command_output import Problem, output
from common.content_layout import AUTHORED, DEVELOPMENT
from common.repo_index import LintScope, list_staged_with_unstaged_changes
from common.run_process import ExitCode
from common.script_command import Command, CommandError, ScriptContext
from common.config_file import escape_xml, wrap_long_line
from assets.asset_guid import LAYOUT, fnv1a64

PO_LINE = re.compile(r'(msgctxt|msgid|msgstr)?\s*"(.*)"')
PO_ESCAPE = {"n": "\n", "t": "\t", "r": "\r"}
COMMENT = re.compile(r"<!--.*?-->", re.S)
LONE_QUOTE_BEFORE_ARGUMENT = re.compile(r"(?<!')'\{")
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
    return fnv1a64(text.encode("utf-8")) or 1


def _write_table(root_name: str, culture: str, list_entry: list[tuple[list[tuple[str, str]], list[str]]]) -> str:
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


def _read_root(path: Path) -> ElementTree.Element:
    """표 파일의 문서 루트."""
    text = path.read_bytes().decode("utf-8")
    try:
        # 주석은 버린다. pugixml 은 주석 속 `--`(`--gather-text`)를 받지만 ElementTree 는 거절한다
        return ElementTree.fromstring(COMMENT.sub("", text))
    except ElementTree.ParseError as error:
        raise CommandError(f"XML 을 읽지 못했다 ({error})", path.as_posix()) from error


def _read_entries(path: Path, root_name: str, key_name: str) -> tuple[str, dict[str, ElementTree.Element]]:
    """(문화권, 키 → entry 요소). 루트가 다르거나 키가 겹치면 멈춘다."""
    root = _read_root(path)
    if root.tag != root_name:
        raise CommandError(f"루트가 <{root_name}> 가 아니다", path.as_posix())
    map_element: dict[str, ElementTree.Element] = {}
    for element in root.iterfind("entries/entry"):
        key = element.get(key_name, "")
        if key in map_element:
            raise CommandError(f"{key_name} '{key}' 가 두 번 있다", path.as_posix())
        map_element[key] = element
    return root.get("culture", ""), map_element


def _require_unquoted_arguments(path: Path, map_element: dict[str, ElementTree.Element], attribute: str) -> None:
    """
    `TextFormatter` 는 ICU 따옴표 규칙이라 `{` 바로 앞의 홑따옴표가 다음 따옴표까지를 글자로 둬 `'{path}'` 가 인자 대신 "{path}" 를 보인다.
    인자를 따옴표로 감쌀 때는 `''{path}''` 로 쓴다. 글자 그대로의 `{` 를 보이는 표 줄은 없어 홑따옴표 뒤 `{` 는 모두 거절한다.
    """
    for key, element in map_element.items():
        if LONE_QUOTE_BEFORE_ARGUMENT.search(element.get(attribute, "")):
            raise CommandError(f"'{key}' 의 {attribute} 에 홑따옴표 바로 뒤 {{ 가 있다 — 인자를 감싸려면 ''{{x}}'' 로 쓴다", path.as_posix())


def read_sources(path: Path) -> tuple[str, dict[str, SourceRow]]:
    """원문 표 하나: (문화권, 키 → 줄)."""
    culture, map_element = _read_entries(path, "SourceStringTable", "key")
    _require_unquoted_arguments(path, map_element, "source")
    map_row = {key: SourceRow(element.get("source", ""), element.get("context", ""), element.get("comment", ""), int(element.get("maxLength", "0")),
                              [item.text or "" for item in element.iterfind("origins/item")]) for key, element in map_element.items()}
    return culture, map_row


def _write_sources(culture: str, map_row: dict[str, SourceRow]) -> str:
    """`SourceStringTable::saveToString`."""
    list_entry = []
    for key, row in sorted(map_row.items()):
        list_attribute = [("key", key), ("source", row.source)]
        list_attribute += [(name, value) for name, value in (("context", row.context), ("comment", row.comment)) if value]
        list_attribute += [("maxLength", str(row.max_length))] if row.max_length else []
        list_entry.append((list_attribute, row.list_origin))
    return _write_table("SourceStringTable", culture, list_entry)


def read_translations(path: Path) -> tuple[str, dict[str, TranslationRow]]:
    """번역 표 하나: (문화권, 키 → 줄)."""
    culture, map_element = _read_entries(path, "TranslationTable", "key")
    _require_unquoted_arguments(path, map_element, "text")
    map_row = {key: TranslationRow(element.get("text", ""), int(element.get("sourceHash", "0"), 16), element.get("review") == "true", element.get("translatorComment", ""))
               for key, element in map_element.items()}
    return culture, map_row


def _write_translations(culture: str, map_row: dict[str, TranslationRow]) -> str:
    """`TranslationTable::saveToString`."""
    list_entry = []
    for key, row in sorted(map_row.items()):
        list_attribute = [("key", key), ("text", row.text)]
        list_attribute += [("sourceHash", f"{row.source_hash:016x}")] if row.source_hash else []
        list_attribute += [("review", "true")] if row.review else []
        list_attribute += [("translatorComment", row.translator_comment)] if row.translator_comment else []
        list_entry.append((list_attribute, []))
    return _write_table("TranslationTable", culture, list_entry)


def _read_memory(path: Path) -> tuple[str, dict[str, str]]:
    """번역 메모리 하나: (문화권, 원문 → 번역)."""
    culture, map_element = _read_entries(path, "TranslationMemory", "source")
    return culture, {source: element.get("text", "") for source, element in map_element.items()}


def _write_memory(culture: str, map_text: dict[str, str]) -> str:
    """`TranslationMemory::saveToString`."""
    return _write_table("TranslationMemory", culture, [([("source", source), ("text", text)], []) for source, text in sorted(map_text.items())])


def _is_current(row: TranslationRow, source: SourceRow) -> bool:
    """`TranslationTable::computeState` 가 Current 인가."""
    return not row.review and row.source_hash in (0, compute_source_hash(source.source))


def _reconcile(map_source: dict[str, SourceRow], map_translation: dict[str, TranslationRow], map_memory: dict[str, str]) -> None:
    """`reconcileTranslation`: 해시가 없는 줄을 채우고, 지금 번역을 메모리에 쌓고(`TranslationMemory::addPair`), 원문 없는 키를 뺀다."""
    for key in list(map_translation):
        source = map_source.get(key)
        if source is None:
            del map_translation[key]
            continue
        row = map_translation[key]
        row.source_hash = row.source_hash or compute_source_hash(source.source)
        if _is_current(row, source) and source.source and row.text:
            map_memory[source.source] = row.text


def _escape_po(text: str) -> str:
    """`PortableObjectFile::escapeText`."""
    return text.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n").replace("\t", "\\t").replace("\r", "\\r")


def _write_po(project_name: str, culture: str, map_source: dict[str, SourceRow], map_translation: dict[str, TranslationRow], map_memory: dict[str, str]) -> str:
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
        if row is not None and not _is_current(row, source):
            list_part.append("#, fuzzy\n")
            stale = not row.review   # 이전 원문(`#|`)은 오래된 번역에만 단다
            previous = map_previous.get(row.text, "") if stale else ""
            list_part += [f'#| msgid "{_escape_po(previous)}"\n'] if previous else []
        list_part.append(f'msgctxt "{_escape_po(key)}"\nmsgid "{_escape_po(source.source)}"\nmsgstr "{_escape_po(row.text if row else "")}"\n')
    return "".join(list_part)


def _find_po_edits(po_text: str, map_source: dict[str, SourceRow], map_translation: dict[str, TranslationRow], map_memory: dict[str, str]) -> list[str]:
    """
    PO 에만 있는 편집의 키들(C++ `isPoOnlyEdit`). 이 명령은 표를 손으로 고친 뒤에 돌므로 PO 의 글이 표와 달라도 번역 메모리의 것이면 고치기 전 번역이다.
    충돌 표시처럼 모르는 줄은 건너뛴다 — PO 는 표에서 다시 만들어진다.
    """
    list_key = []
    for block in re.split(r"\n[ \t]*\n", po_text.replace("\r\n", "\n")):
        map_part = {"msgctxt": "", "msgid": "", "msgstr": ""}
        list_comment, fuzzy, part = [], False, ""
        for line in (line.strip() for line in block.split("\n")):
            if line.startswith("#"):
                fuzzy = fuzzy or (line.startswith("#,") and "fuzzy" in line)
                list_comment += [line[1:].strip()] if line[1:2] in ("", " ") else []
            elif matched := PO_LINE.fullmatch(line):
                if matched[1]:
                    part = matched[1]
                    map_part[part] = ""
                if part:
                    map_part[part] += re.sub(r"\\(.)", lambda escape: PO_ESCAPE.get(escape[1], escape[1]), matched[2])
        key, source_text, text = map_part["msgctxt"], map_part["msgid"], map_part["msgstr"]
        if not key or not text:
            continue
        row, source, comment = map_translation.get(key), map_source.get(key), "\n".join(list_comment)
        if row is None or row.text != text:
            edited = map_memory.get(source_text) != text
        else:
            confirmed = not fuzzy and source is not None and source.source == source_text and not _is_current(row, source)
            edited = confirmed or (comment != "" and comment != row.translator_comment)
        list_key += [key] if edited else []
    return list_key


def make_project_files(project_path: Path, po_edits: dict[Path, list[str]] | None = None) -> dict[Path, str]:
    """프로젝트 하나에서 다시 쓴 파일 → 글. 있는 파일만 담는다. @p po_edits 를 주면 들이지 않은 편집이 있는 PO → 그 키들을 담는다(`_find_po_edits`)."""
    root = _read_root(project_path)
    folder = project_path.parent
    project_name = root.get("name", "")
    map_output: dict[Path, str] = {}
    map_source: dict[str, SourceRow] = {}
    for item in root.iterfind("stringTables/item"):
        table_path = folder / (item.text or "")
        culture, map_row = read_sources(table_path)
        map_output[table_path] = _write_sources(culture, map_row)
        for key, row in map_row.items():
            map_source.setdefault(key, row)   # 같은 키는 앞 표의 것(`collectSourceEntries`)
    for item in root.iterfind("cultures/item"):
        culture = (item.text or "").strip()
        translation_path = folder / f"{culture}.translation.xml"
        memory_path = folder / "tm" / f"{culture}.tm.xml"
        po_path = folder / "po" / f"{culture}.po"
        translation_culture, map_translation = read_translations(translation_path) if translation_path.is_file() else (culture, {})
        memory_culture, map_memory = _read_memory(memory_path) if memory_path.is_file() else (culture, {})
        if po_edits is not None and po_path.is_file():
            list_key = _find_po_edits(po_path.read_bytes().decode("utf-8"), map_source, map_translation, map_memory)   # 메모리에 표를 더하기 앞이다
            po_edits.update({po_path: list_key} if list_key else {})
        _reconcile(map_source, map_translation, map_memory)
        if translation_path.is_file():
            map_output[translation_path] = _write_translations(translation_culture, map_translation)
        if memory_path.is_file():
            map_output[memory_path] = _write_memory(memory_culture, map_memory)
        if po_path.is_file():
            map_output[po_path] = _write_po(project_name, culture, map_source, map_translation, map_memory)
    return map_output


def find_changed_files(list_project: list[Path], po_edits: dict[Path, list[str]] | None = None) -> dict[Path, str]:
    """프로젝트들에서 지금 글과 다른 파일 → 새 글. @p po_edits 는 `make_project_files` 의 것이다."""
    map_changed: dict[Path, str] = {}
    for project_path in list_project:
        for path, text in make_project_files(project_path, po_edits).items():
            if path.read_bytes() != text.encode("utf-8"):
                map_changed[path] = text
    return map_changed


def _list_projects(root: Path) -> list[Path]:
    """Content 의 모든 `*.locproject.xml`."""
    return sorted(path for folder in LAYOUT.list_type_folders(root, AUTHORED, DEVELOPMENT) for path in (root / folder).rglob("*.locproject.xml"))


def _list_touched_projects(root: Path, list_relative: tuple[str, ...]) -> list[Path]:
    """@p list_relative 의 현지화 파일이 든 프로젝트 — 파일에서 위로 올라가며 처음 만나는 `*.locproject.xml` 이다(표 · `tm/` · `po/` 는 프로젝트 파일 폴더 아래다)."""
    found: set[Path] = set()
    for relative in list_relative:
        if "/localization/" not in relative:
            continue
        for folder in (root / relative).parents:
            list_project = list(folder.glob("*.locproject.xml"))
            if list_project or folder.name == "localization":
                found.update(list_project)
                break
    return sorted(found)


def find_localization_problems(root: Path, scope: LintScope) -> list[Problem]:
    """
    `check-content` 의 현지화 단계(`--check` 와 같은 판정). 저장소 전체가 아니면 @p scope 가 닿은 프로젝트만 본다.
    검사(`check-content`)는 작업 폴더 글을 읽으므로, 다시 쓴 PO 를 git add 하지 않은 커밋(표만 새것)은 스테이지 안 된 변경으로 잡는다.
    """
    whole = scope.whole_repo or "Scripts/assets/rewrite_localization.py" in scope.list_file
    list_project = _list_projects(root) if whole else _list_touched_projects(root, (*scope.list_file, *scope.list_removed))
    map_output: dict[Path, str] = {}
    for project_path in list_project:
        map_output.update(make_project_files(project_path))
    list_problem = [Problem("표에서 다시 쓴 글과 다르다", path.relative_to(root).as_posix()) for path, text in sorted(map_output.items()) if path.read_bytes() != text.encode("utf-8")]
    if not scope.whole_repo:
        outputs = LintScope(tuple(sorted(path.relative_to(root).as_posix() for path in map_output)), (), False)
        list_problem += [Problem("스테이지 안 된 변경이 있다 — 표와 PO 를 함께 git add 한다", relative) for relative in list_staged_with_unstaged_changes(root, outputs)]
    return list_problem


class RewriteLocalizationCommand(Command):
    name = "rewrite-localization"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        """프로젝트 경로와 `--check` · `--discard-po-edits`."""
        parser.add_argument("projects", nargs="*", type=Path, help="`*.locproject.xml` 경로(없으면 Content 의 모든 프로젝트)")
        parser.add_argument("--check", action="store_true", help="쓰지 않는다. 바뀔 파일이 있으면 대고 실패한다")
        parser.add_argument("--discard-po-edits", action="store_true", help="들이지 않은 PO 편집을 버리고 표에서 다시 쓴다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        """바뀔 파일을 대고 `--check` 가 아니면 쓴다."""
        list_project = [path if path.is_absolute() else context.root / path for path in args.projects] or _list_projects(context.root)
        po_edits: dict[Path, list[str]] = {}
        map_changed = find_changed_files(list_project, po_edits)
        if po_edits and not args.check and not args.discard_po_edits:
            list_line = [f"  - {path.relative_to(context.root).as_posix()}: {len(list_key)} 줄(첫 키 '{list_key[0]}')" for path, list_key in sorted(po_edits.items())]
            raise CommandError("번역 표로 들이지 않은 PO 편집이 있다 — 다시 쓰면 사라지므로 아무것도 쓰지 않았다. `App --import-po=<파일>` 로 먼저 들이고, 버릴 편집이면 `--discard-po-edits` 를 준다\n"
                               + "\n".join(list_line))
        for path in sorted(map_changed):
            if args.check:
                output.problem(Problem("글 수집 꼴과 다르다", path.as_posix(), fix="py -3 -m Scripts rewrite-localization"))
            else:
                path.write_bytes(map_changed[path].encode("utf-8"))
        output.add_summary(f"프로젝트 {len(list_project)} 개, 바뀐 파일 {len(map_changed)} 개")
        return ExitCode.FAILURE if args.check and map_changed else ExitCode.PASSED
