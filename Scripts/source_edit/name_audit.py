"""
Scripts/source_edit/name_audit.py

이름 전수 조사 — 저장소의 C++ 선언(형식 · 함수 · 변수)과 소스 파일 · 폴더 이름 전부를 이름 규칙(docs/agents/NamingCpp.md)과 견줘 개명 표(`rename_table.py`)의 줄로 낸다. `naming-census` 가 부른다.
파일 · 폴더 줄의 `old` 는 저장소 기준 경로라 이름 줄과 섞어 그대로 적용한다.
기계가 판정하는 것은 `violations-*.tsv`(이름 · 폴더 린트의 판정과 접두어 꼴), 사람이 정할 것은 묶음마다 `candidates-<묶음>-*.tsv` 다.
이름 린트는 기준선에 둔 옛 위반을 통과시키지만 조사는 모두 낸다.
"""

from __future__ import annotations

import functools
import re
from collections import Counter, defaultdict
from pathlib import Path
from typing import Collection, Iterable, Mapping, NamedTuple, Sequence

from common.cpp_text import CPP_IDENTIFIER, is_our_cpp
from common.repo_index import LintScope, is_under
from common.run_process import flat_map_in_interpreters
from common.script_command import CommandError
from lint.lint_rule import find_rules, get_banned_new_name, inspect_files
from lint.rules.file_rules import KEPT
from lint.source_facts import BYTE_TYPES, CONTAINER_PREFIXES, split_words
from source_edit.rename_table import NO_PATHS, TABLE_SUFFIX, TableRow, read_rename_rows, write_rename_table
from source_edit.scoped_names import ScopedName, collect_scoped_names, normalize_type

NAMING_DOCUMENT = "docs/agents/NamingCpp.md"
VERB_TABLE_TITLE = "#### One verb per concept"
VARIABLE_CATEGORIES = ("member", "global", "parameter", "local")
#: 선언 범위만 보면 되는 이름 — 다른 파일이 이 이름으로 부르지 않는다
LOCAL_CATEGORIES = ("parameter", "local")
#: 좌표 · 색 성분 · 축처럼 한두 글자가 업계 표기인 이름
SHORT_NAMES = {"x", "y", "z", "w", "u", "v", "r", "g", "b", "a", "id", "dt", "ui", "ok", "it", "to"}
STANDARD_NAMES = {"argv", "argc", "lhs", "rhs", "init", "ilist", "npos", "nullopt", "first", "second"}   # 표준 라이브러리 · `main` 의 철자
LOOP_NAMES = {"i", "j", "k", "ii", "jj"}
VERB_LIKE_PREFIXES = {"on", "to", "from", "try", "with", "operator"}   # 알림 처리기 · 변환 · `tryX` — 뒤 낱말이 동사이거나 동사를 쓰지 않는 꼴이다
OUTPUT_VALUE_TYPES = re.compile(r"(?:u?int\d+|float\d+|bool|size_t|string|hashed_string|(?:" + "|".join(CONTAINER_PREFIXES) + r")<.*>)&")
NAME_PARTS = re.compile(r"(_s_|_t_|gv_|s_|t_|_)?(.*)")


class Finding(NamedTuple):
    group: str
    is_violation: bool
    name: str
    path: str
    line: int
    owner: str
    category: str   # `ScopedName` 의 종류. 린트 판정은 빈 글이다(저장소 전체에서 바꾼다)
    suggest: str
    hint: str


def _upper_first(name: str) -> str:
    return name[:1].upper() + name[1:]


def _find_container_prefix(cpp_type: str) -> str | None:
    """컨테이너 형식이면 그 접두어. 바이트 벡터는 접두어가 없다."""
    match = re.match(r"(\w+)<(.*)>&?$", cpp_type)
    if match is None or match.group(1) not in CONTAINER_PREFIXES or match.group(2).split(",")[0] in BYTE_TYPES:
        return None
    return CONTAINER_PREFIXES[match.group(1)]


def classify_variable(item: ScopedName) -> tuple[str, bool, str, str] | None:
    """변수 선언 하나의 (묶음, 위반인가, 제안, 까닭). 처음 걸린 것 하나다 — 접두어 차례(범위 → 형식)대로 본다."""
    name, raw_type = item.name, normalize_type(item.cpp_type)
    words = raw_type.split(" ")
    cpp_type = words[-1]
    scope_prefix, body = NAME_PARTS.fullmatch(name).groups(default="")
    is_constant = re.match(r"_?k[A-Z0-9]", name) is not None or name.endswith("_v")   # `HasX_v` 는 표준 형식 특성의 꼴이다
    if name in LOOP_NAMES:
        return "loop-name", True, "index", "반복 변수도 뜻을 적는다(최소 index)"
    if item.category in LOCAL_CATEGORIES and scope_prefix == "_" and body:
        return "scope-prefix", True, body, "앞 `_` 는 멤버만 쓴다"
    if item.category == "local" and "thread_local" in words and scope_prefix != "t_" and not is_constant:
        return "scope-prefix", True, f"t_{body}", "thread_local 은 t_ 로 시작한다"
    if item.category == "local" and "static" in words and not {"const", "constexpr", "thread_local"} & set(item.cpp_type.split()) and scope_prefix != "s_" and not is_constant:
        return "scope-prefix", True, f"s_{body}", "정적 지역은 s_ 로 시작한다"
    if is_constant or name in STANDARD_NAMES or not body[:1].islower():   # 대문자로 시작하면 템플릿 인자 · 형식이다
        return None
    if re.fullmatch(r"[a-z]+(?:_[a-z]+)+", body):   # 표준 라이브러리의 철자를 따른 것이다(`dynamic_extent`)
        return None
    if "constexpr" in words:
        return "constant-prefix", True, f"k{_upper_first(re.sub(r'^(?:b|p)(?=[A-Z])', '', body))}", "상수는 k 로 시작한다"

    def make_prefixed(prefix: str) -> str:
        if len(body) <= 2:
            return ""   # `p` → `pP` 는 뜻이 없다
        output = re.match(r"(inout|out)(?=[A-Z])", body)   # 출력 인자는 `out` 뒤에 형식 접두어가 온다. 포인터만 앞이다(`pOutBuffer`)
        if output is not None and not prefix.startswith("p"):
            return f"{scope_prefix}{output.group()}{prefix if prefix == 'b' else _upper_first(prefix)}{body[output.end():]}"
        return scope_prefix + (f"p{body}" if prefix == "pp" and re.match(r"p[A-Z]", body) else prefix + _upper_first(body))

    container = r"(?:in|out|inout)?(?:[lL]ist|[aA]rr|[mM]ap|[uU]nique)(?=[A-Z0-9]|$)"
    if re.match(container, body) is not None:   # `T* _arrSlot[4]` 은 배열 접두어가 앞선다
        return None
    if cpp_type.endswith("**"):
        return None if re.match(r"pp[A-Z]", body) else ("type-prefix", True, make_prefixed("pp"), "이중 포인터는 pp 로 시작한다")
    if cpp_type.endswith("*"):
        return None if re.match(r"p[pb]?(?:fn)?[A-Z]", body) else ("type-prefix", True, make_prefixed("p"), "원시 포인터는 p 로 시작한다")
    if cpp_type in ("bool", "atomic<bool>"):
        return None if re.match(r"(?:out|inout)?b[A-Z0-9]", body) else ("type-prefix", True, make_prefixed("b"), "bool 은 b 로 시작한다")
    if (prefix := _find_container_prefix(cpp_type)) is not None:   # 복수 이름은 린트가 막는다. 나머지(`_queue` · `history`)는 컨테이너 자체를 부르는 낱말일 수 있다
        return "container-prefix", False, make_prefixed(prefix), f"{cpp_type} 인데 {prefix} 접두어가 없다"
    if item.category == "parameter" and "const" not in item.cpp_type.split() and OUTPUT_VALUE_TYPES.fullmatch(cpp_type) and not re.match(r"(?:in)?out(?=[A-Zb]|$)", body):
        return "out-parameter", False, make_prefixed("out") if cpp_type != "bool&" else f"out{body}", f"고칠 수 있는 {cpp_type} 인자다 — 출력이면 out, 입출력이면 inout"
    if item.category == "member" and not scope_prefix:
        return "scope-prefix", True, f"_{body}", "멤버는 `_` 로 시작한다"
    if len(body) <= 2 and body.lower() not in SHORT_NAMES:
        return "short-name", False, "", "한두 글자로는 뜻이 보이지 않는다"
    return None


class VerbTable(NamedTuple):
    """NamingCpp 가 정한 동사와 술어 낱말."""

    set_allowed: frozenset[str]    # "동사 하나당 뜻 하나" 표가 고른 것과, 문서의 다른 절이 뜻을 적은 것(`record` · `start`)
    map_replaced: dict[str, list[str]]   # 쓰지 않는 동사(`getOrLoad` · `add*Handler`) → 그 줄이 고른 동사들
    set_predicate: frozenset[str]


def read_verb_table(text: str, predicate_words: Iterable[str]) -> VerbTable:
    """@p text(NamingCpp)의 동사 표. 셋째 칸의 조건 붙은 낱말(`값을 돌려주는 ensure`)은 이름만으로 판정할 수 없어 뺀다."""
    section = text.partition(VERB_TABLE_TITLE + "\n")[2].partition("\n#")[0]
    allowed = set(re.findall(r"`([a-z]+)(?:\*|\([^`]*\))?`", text))
    map_replaced: dict[str, list[str]] = {}
    for line in section.splitlines():
        cells = [cell.strip() for cell in line.strip().strip("|").split("|")]
        if len(cells) != 3 or not (verbs := re.findall(r"`([a-z]\w*)", cells[1])):
            continue
        allowed.update(verbs)
        map_replaced.update({word.strip("` "): verbs for word in cells[2].split(",") if re.fullmatch(r"\s*`[a-z][\w*]*`\s*", word)})
    allowed -= map_replaced.keys()
    if not map_replaced:
        raise CommandError(f"{NAMING_DOCUMENT} 의 '{VERB_TABLE_TITLE}' 표를 읽지 못했다 — 제목이나 표의 칸이 바뀌었다")
    return VerbTable(frozenset(allowed), map_replaced, frozenset(predicate_words))


def classify_function(item: ScopedName, verbs: VerbTable) -> tuple[str, bool, str, str] | None:
    """함수 선언 하나의 (묶음, 위반인가, 제안, 까닭)."""
    name = item.name
    words = split_words(name, function=True)
    if not words or not name[:1].islower() or "_" in name:   # 밑줄 이름은 표준 라이브러리의 철자를 따른 것이다(`fetch_add`)
        return None
    first = words[0].lower()
    for pattern, list_verb in verbs.map_replaced.items():
        if re.fullmatch(pattern.replace("*", r"\w*") + ("" if "*" in pattern else r"(?![a-z])\w*"), name):
            suggest = list_verb[0] + name[len(pattern):] if "*" not in pattern and len(list_verb) == 1 else ""
            return "verb-table", True, suggest, f"{pattern} 대신 {' · '.join(list_verb)} 를 쓴다"
    if words[-1] in ("Of", "For") and len(words) > 2:
        return "trailing-preposition", False, "", f"꼬리 {words[-1]} 뒤에 무엇인지가 없다 — 열쇠로 찾으면 …By<열쇠>"
    is_predicate = first in verbs.set_predicate or re.search(r"[^aiosu]s$", first) is not None
    if normalize_type(item.cpp_type) == "bool" and first in ("get", "find", "compute", "check"):
        return "bool-query", False, "", "bool 을 묻는 함수는 is · has · can · should 로 시작한다"
    if first not in verbs.set_allowed and not is_predicate and first not in VERB_LIKE_PREFIXES:
        return f"verb-{first}", False, "", "NamingCpp 가 적지 않은 첫 낱말이다 — 적힌 동사 가운데 같은 뜻이 있으면 그것을, 명사로 시작하면 동사를 앞에 둔다"
    return None


def read_type_suffixes(text: str) -> frozenset[str]:
    """@p text(NamingCpp)가 백틱 안에 적은 형식 이름 · 끝말의 마지막 낱말(`…Manager` · `I…Listener` · `XxxUtil`) — 문서가 뜻을 정한 끝말로 본다."""
    list_name = [names[-1] for token in re.findall(r"`([^`\n]+)`", text) if (names := re.findall(r"[A-Z][A-Za-z0-9]*", token))]
    return frozenset(split_words(name)[-1] for name in list_name)


def classify_type(item: ScopedName, set_suffix: Collection[str]) -> tuple[str, bool, str, str] | None:
    """형식 선언 하나의 (묶음, 위반인가, 제안, 까닭). 꼴 · 금지 낱말은 린트가 보고, 여기서는 문서가 뜻을 정하지 않은 끝말을 끝말마다 모은다."""
    words = split_words(item.name)
    if len(words) < 2 or not item.name[:1].isupper() or words[-1] in set_suffix:
        return None
    return f"suffix-{words[-1]}", False, "", "NamingCpp 가 적지 않은 형식 끝말이다 — 적힌 끝말 가운데 같은 뜻이 있으면 그것을 쓴다"


def make_path_rows(map_layout_row: Mapping[str, Sequence[tuple[str, str]]], list_word_row: Iterable[tuple[str, str, str, str]], map_type: Mapping[str, Sequence[str]]) -> list[tuple[bool, TableRow]]:
    """
    파일 · 폴더 이름의 위반 줄. @p map_layout_row 는 `folder-layout` 의 (종류, 안내), @p list_word_row 는 `naming-words` 의 (파일, 걸린 이름, 종류, 안내),
    @p map_type 은 파일 → 그 파일이 이름공간에서 정의한 형식이다.
    """
    map_row: dict[tuple[str, str], TableRow] = {}

    def add(group: str, path: str, suggest: str, hint: str) -> None:
        map_row.setdefault((group, path), TableRow(path, group=group, suggest=suggest, declared=path, hint=hint))

    for path, list_row in map_layout_row.items():
        for category, hint in list_row:
            if category != KEPT:
                name = path.rpartition("/")[2]
                suggest = f"{map_type[path][0]}.{name.partition('.')[2]}" if len(map_type.get(path, ())) == 1 else ""   # 형식이 하나뿐이면 그것이 주 형식이다
                add(f"file-{category.partition(':')[0]}", path, suggest, hint.removeprefix(f"{path}: "))
    for path, name, category, hint in list_word_row:
        folders = path.split("/")[:-1]
        target = "/".join(folders[:folders.index(name) + 1]) if name in folders else path
        add(f"{'file' if target == path else 'folder'}-{category.partition(':')[0]}", target, "", hint.removeprefix(f"{path}: "))
    return [(True, map_row[key]) for key in sorted(map_row)]


def _find_path_rows(root: Path, list_code: Sequence[str], map_type: Mapping[str, Sequence[str]]) -> list[tuple[bool, TableRow]]:
    """린트 둘의 판정에서 파일 · 폴더 줄을 짓는다. 기준선에 둔 것도 낸다."""
    map_rule = find_rules(root)
    layout, words = map_rule["folder-layout"], map_rule["naming-words"]
    map_found, _ = inspect_files(root, {layout: LintScope(tuple(list_code), (), True)})
    return make_path_rows(layout.resolve_rows(map_found["folder-layout"]), [(path, row.name, row.category, row.hint) for path in list_code for row in words.names.classify_path(path)], map_type)


def _collect_job(root: Path, relative: str) -> list[tuple[str, ScopedName]]:
    return [(relative, item) for item in collect_scoped_names((root / relative).read_text(encoding="utf-8-sig"))[0]]


def _find_lint_findings(root: Path, list_file: Sequence[str]) -> list[Finding]:
    """이름 린트 둘의 판정 — 기준선을 대기 전의 것 전부."""
    map_rule = find_rules(root)
    scope = LintScope(tuple(list_file), (), True)
    map_found, _ = inspect_files(root, {map_rule[rule]: scope for rule in ("naming-words", "naming-contracts")})
    list_finding: list[Finding] = []
    for path, list_row in map_found["naming-words"].items():
        for row in list_row:
            if row.rule == "kept" or CPP_IDENTIFIER.fullmatch(row.name) is None:
                continue
            hint = row.hint.removeprefix(f"{path}: ")
            suggest = get_banned_new_name(hint) if row.rule == "banned" else ""
            list_finding.append(Finding(row.category.replace(":", "-"), True, row.name, path, 0, "", "", suggest or "", hint))
    for path, list_contract in map_found["naming-contracts"].items():
        for contract in list_contract:
            owner, _, name = contract.label.rpartition("::")
            list_finding.append(Finding(contract.category, True, name, path, contract.line, owner, "function", "", "동사의 약속과 선언이 어긋난다(naming-contracts)"))
    return list_finding


def _is_unique_spelling(name: str) -> bool:
    """저장소 전체에서 낱말로 바꿔도 엉뚱한 이름이 걸리지 않을 이름인가."""
    return len(name) >= 4 if name.startswith("_") else len(name) >= 6 and len(split_words(name)) >= 2


def _list_partner_files(set_path: Iterable[str], set_file: set[str]) -> set[str]:
    return {partner for path in set_path for suffix in (".h", ".cpp") if (partner := path.rpartition(".")[0] + suffix) in set_file}


def make_rows(list_finding: Iterable[Finding], map_declared: Mapping[str, Mapping[str, int]], set_file: set[str]) -> list[tuple[bool, TableRow]]:
    """
    묶음 · 이름마다 한 줄. 그 이름의 선언이 모두 걸렸으면 저장소 전체, 아니면 걸린 파일과 그 짝 파일(.h ↔ .cpp)로 좁힌다.
    개명은 파일의 그 낱말을 모두 바꾸므로, 걸리지 않은 같은 이름의 선언이 함께 있는 파일은 손으로 고칠 칸에 적는다.
    """
    map_group: dict[tuple[str, str], list[Finding]] = defaultdict(list)
    for finding in list_finding:
        map_group[finding.group, finding.name].append(finding)
    list_row: list[tuple[bool, TableRow]] = []
    for (group, name), found in sorted(map_group.items()):
        declared_count = sum(map_declared.get(name, {}).values())
        is_whole = _is_unique_spelling(name) and not any(item.category in LOCAL_CATEGORIES for item in found) and (not found[0].category or len(found) >= declared_count)
        found_count = Counter(item.path for item in found)
        set_by_hand = {path for path, count in found_count.items() if map_declared.get(name, {}).get(path, 0) > count}
        set_path = found_count.keys() - set_by_hand
        if any(item.category not in LOCAL_CATEGORIES for item in found):   # 손으로 고칠 선언의 짝 파일도 손으로 고친다
            set_by_hand |= _list_partner_files(set_by_hand, set_file)
            set_path |= {path for path in _list_partner_files(set_path, set_file) if path not in map_declared.get(name, {})}
        first = min(found, key=lambda item: (item.path, item.line))
        list_row.append((first.is_violation, TableRow(
            name, paths="" if is_whole else ";".join(sorted(set_path - set_by_hand)) or NO_PATHS, group=group, by_hand="" if is_whole else ";".join(sorted(set_by_hand)),
            owners=",".join(sorted({item.owner for item in found if item.owner and item.category not in LOCAL_CATEGORIES})),
            suggest=first.suggest, declared=f"{first.path}:{first.line or 1}", places=f"{len(found)}/{max(declared_count, len(found))}", hint=first.hint)))
    return list_row


def audit_names(root: Path, list_file: Sequence[str], list_path: Sequence[str], list_group: Sequence[str], predicate_words: Iterable[str]) -> list[tuple[bool, TableRow]]:
    """@p list_file 의 C++ 선언을 규칙과 견준 (위반인가, 표의 줄). 빈 @p list_path · @p list_group 은 거르지 않는다. 선언은 늘 모두 센다 — 좁혀 세면 다른 파일도 쓰는 이름이 저장소 전체 줄이 된다."""
    verbs = read_verb_table((root / NAMING_DOCUMENT).read_text(encoding="utf-8"), predicate_words)
    set_suffix = read_type_suffixes((root / NAMING_DOCUMENT).read_text(encoding="utf-8"))
    list_code = [path for path in list_file if is_our_cpp(path)]
    list_finding = _find_lint_findings(root, list_code)
    set_judged = {(finding.path, finding.name) for finding in list_finding}   # 린트가 이미 말한 이름은 꼴 판정을 겹쳐 내지 않는다
    map_declared: dict[str, Counter[str]] = defaultdict(Counter)
    map_type: dict[str, list[str]] = defaultdict(list)
    for path, item in flat_map_in_interpreters(functools.partial(_collect_job, root), list_code):
        map_declared[item.name][path] += 1
        if item.category == "type" and not item.owner:
            map_type[path].append(item.name)
        found = (classify_variable(item) if item.category in VARIABLE_CATEGORIES else classify_function(item, verbs) if item.category == "function"
                 else classify_type(item, set_suffix) if item.category == "type" else None)
        if found is not None and (path, item.name) not in set_judged:
            group, is_violation, suggest, hint = found
            list_finding.append(Finding(group, is_violation, item.name, path, item.line, item.owner, item.category, suggest, hint))

    def is_selected(path: str, group: str) -> bool:
        return (not list_path or is_under(path, list_path)) and (not list_group or group.startswith(tuple(list_group)))

    return (make_rows([item for item in list_finding if is_selected(item.path, item.group)], map_declared, set(list_code))
            + [(is_violation, row) for is_violation, row in _find_path_rows(root, list_code, map_type) if is_selected(row.old, row.group)])


def write_audit(out_dir: Path, list_row: Sequence[tuple[bool, TableRow]], rows_per_file: int) -> list[tuple[str, int, int]]:
    """
    위반은 `violations-<부분>.tsv`, 후보는 `candidates-<묶음>-<부분>.tsv`(동사 · 형식 끝말 묶음은 한 벌)로 나눠 쓰고, 묶음마다 수와 예를 `summary.tsv` 에 쓴다.
    앞 조사의 표는 지운다 — 줄이 준 묶음의 옛 부분이 남으면 이미 고친 이름이 다시 보인다. 사람이 채운 표가 있으면 멈춘다.
    """
    out_dir.mkdir(parents=True, exist_ok=True)
    list_old = [*out_dir.glob("violations-*.tsv"), *out_dir.glob("candidates-*.tsv")]
    if list_filled := [path.as_posix() for path in list_old if any(row.new for _, row in read_rename_rows(path))]:
        raise CommandError(f"새 이름을 채운 표가 있다 — 적용하거나 다른 --out 폴더를 준다: {', '.join(list_filled)}")
    for path in list_old:
        path.unlink()
    map_file: dict[str, list[TableRow]] = defaultdict(list)
    map_group: dict[tuple[str, str], list[TableRow]] = defaultdict(list)
    for is_violation, row in list_row:
        map_file["violations" if is_violation else "candidates-" + next((stem for stem in ("verb", "suffix") if row.group.startswith(f"{stem}-")), row.group)].append(row)
        map_group["위반" if is_violation else "후보", row.group].append(row)
    for stem, rows in map_file.items():
        for start in range(0, len(rows), rows_per_file):
            write_rename_table(out_dir / f"{stem}-{start // rows_per_file + 1:02}{TABLE_SUFFIX}", rows[start:start + rows_per_file])
    list_summary = sorted(((verdict, group, rows) for (verdict, group), rows in map_group.items()), key=lambda item: (item[0] != "위반", -len(item[2]), item[1]))
    lines = ["verdict\tgroup\tnames\tsamples\tdeclared"] + [f"{verdict}\t{group}\t{len(rows)}\t{' '.join(row.old for row in rows[:4])}\t{rows[0].declared}" for verdict, group, rows in list_summary]
    (out_dir / "summary.tsv").write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    return [(stem, len(rows), -(-len(rows) // rows_per_file)) for stem, rows in sorted(map_file.items(), key=lambda item: (item[0] != "violations", item[0]))]
