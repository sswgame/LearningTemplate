"""
Scripts/assets/asset_guid.py

에셋 정체성(GUID) 검사와 정리 — C++ `AssetDatabase`(Source/Engine/Serialization/Reference/AssetDatabase.h)와 같은 규칙 · 같은 규칙 파일(`Config/Dev/AssetIdentity.json`)이다.

  py -3 -m Scripts asset-ids              # 작업 트리 검사(결함을 찍는다)
  py -3 -m Scripts asset-ids --fix        # 없는 GUID 를 만들고, 짝 잃은 .meta 를 새 자리 원본에 다시 붙이고, 복사본에 새 GUID 를 준다
  py -3 -m Scripts asset-ids --redirect <지울 id> <남길 id>  # 두 에셋을 합친다 — 지울 쪽을 가리키던 참조가 남길 쪽으로 풀리는 줄을 리다이렉트 표에 적는다(그 뒤 지울 쪽을 지운다)

- 우리 형식 글(`_listHeaderSuffix` — XML)은 맨 앞 처리 지시 `<?asset guid="…"?>`(XML 선언 바로 뒤)에, 원본(png · ogg · glb …)은 곁의 `<파일>.meta`
  (`<AssetMeta _guid="…" _source="<파일 이름>" />`, 원본이 저장소 밖에 있으면 `_source="store:<SHA-256>/<파일 이름>"`, 그 에셋만의 임포트 예외는 자식 `<_listImportOverride>` 의 `<AssetImportOverride _key _value/>`,
  임포트 산출물 표는 자식 `<_listOutput>` 의 `<AssetImportOutput _name _guid/>`)에 정체성을 든다. GUID 는 소문자 16진 32 자 하나의 철자다.
  임포트 산출물(원본과 같은 콘텐츠 경로에 두고 LFS 로 커밋한다)의 GUID 는 원본 `.meta` 의 산출물 표 줄이다(유니티 `.meta` 의 하위 에셋 표 자리) — 임포터가 결과에 맞춰 쓴다.
  표와 산출물의 어긋남은 `import-outputs` 가 찾는다.
- `--fix` 는 조용히 새 GUID 를 만들지 않는다: 머리를 잃은 글은 HEAD 의 같은 경로에 있던 GUID 를 되살리고, 짝 잃은 `.meta` 는 원본을 내용(HEAD 의 블롭 해시)
  · 이름으로 찾아 다시 붙인다. 붙일 곳이 하나로 정해지지 않으면 오류다. 새 GUID 는 정체성이 처음 생기는 파일(새 글 · 새 원본)과 복사본에만 준다.
- 커밋 훅(린트 규칙 `assets` 의 identity 갈래, `lint/rules/assets.py`): 바뀐 파일과 그 짝의 머리 없음 · 짝 없음, 새 GUID 와 인덱스의 겹침(정체성 색인 `index_cache`), 그리고 HEAD 에 있던
  경로의 GUID 가 바뀐 것(한 커밋에서 같은 경로를 지우고 다시 만들었다 — 내용 바꾸기는 GUID 를 지킨다)을 막는다. 저장소 전체는 `asset-ids` 가 본다.
"""

from __future__ import annotations

import fnmatch
import re
import secrets
import xml.etree.ElementTree as ElementTree
from dataclasses import dataclass
from pathlib import Path
from typing import Iterator

from common.config_file import require_config
from common.content_roots import load_content_roots
from common.git import read_blobs, run_git_bytes_or_raise, run_git_in_hook_repository
from common.project_paths import get_project_root
from lint.index_cache import Facts, decode_text, get_dirty_files, get_index_keys, open_facts, read_index_blobs
from lint.lint_scope import LintScope, read_checkout_changes, read_index_keys, read_text

RULES_PATH = "Config/Dev/AssetIdentity.json"
# 콘텐츠 뿌리 셋(폴더 · 종류 · id 도메인)은 `Config/Rules/Lint/ContentFolders.json` 의 `_roots` 하나다 — C++ `AssetPaths`(`ContentRootKind`)가 같은 표를 생성 헤더로 읽는다.
CONTENT_ROOTS = load_content_roots(get_project_root())
CONTENT_FOLDER = CONTENT_ROOTS[0].folder         # 사람이 적는 뿌리(맨 id)
CONTENT_RAW_FOLDER = CONTENT_ROOTS[1].folder     # 임포트 원본 뿌리
IMPORT_SOURCE_DOMAIN = CONTENT_ROOTS[1].domain   # C++ `AssetPaths::getDomainName( AssetDomainRole::ImportSource )`
META_EXTENSION = ".meta"
REDIRECT_FILE_NAME = "redirects.xml"   # 런타임 `AssetRedirect::kFileName` 과 같은 이름 — 도메인 뿌리마다 하나
DECLARATION = "<?xml"
OPENING = "<?asset"
END_PI = "?>"
GUID_KEY = 'guid="'
GUID_LENGTH = 32
HEX_DIGITS = frozenset("0123456789abcdef")

SKIP, HEADER, SIDECAR, SOURCE = "skip", "header", "sidecar", "source"
FOUND, MISSING, INVALID = "found", "missing", "invalid"


@dataclass(frozen=True)
class ImportedFolder:
    """임포트 원본 종류 하나 — 원본 폴더 이름 · 원본 확장자 · 산출물 접미사(C++ `AssetImportedFolder`).

    산출물은 원본과 같은 콘텐츠 경로(`Content/`)에 두고 커밋한다. 자기 정체성(머리 · .meta)이 없고 그 자리의 원본 서술이 있는 파일이 산출물이다.
    원본은 원본 도메인(`raw/`)에 있고, `packed_source` 줄(음성)만 원본을 콘텐츠 트리에 두고 팩에 담는다."""

    folder: str   # 원본이 놓이는 폴더 이름 — 임포터가 자기 원본 확장자를 묻는 열쇠
    list_source_extension: tuple[str, ...]
    list_output_suffix: tuple[str, ...]   # 그 원본에서 나오는 산출물의 접미사 — 나오지 않는 종류(손으로 적은 표정 · 리그 표)는 산출물로 풀리지 않는다
    generated_referrers: bool   # 산출물 안의 글 에셋(임포터가 쓴 머티리얼 · 프리팹)은 참조자로 훑지 않는다 — 임포터의 몫이다
    packed_source: bool = False   # 원본이 원본 도메인이 아니라 콘텐츠 트리의 `folder` 에 있고 원본도 팩에 담는다(C++ `AssetImportedFolder::isExcludedFromPack`)

    # 원본 폴더 자리는 아래 두 메서드에만 둔다. move-asset · 참조 검사 사례가 이 둘을 거친다.
    def make_source_path(self, head: str, tail: str) -> str:
        """콘텐츠 경로 `<head>/<folder>/<tail>` 의 원본 자리(`raw/<head>/<folder>/<tail>`, 팩 포함 줄은 `raw/` 없이). @p tail 이 비면 원본 폴더 뿌리다."""
        prefix = "" if self.packed_source else IMPORT_SOURCE_DOMAIN + "/"
        return f"{prefix}{head}/{self.folder}" + (f"/{tail}" if tail else "")

    def split_source_path(self, source_id: str) -> tuple[str, str] | None:
        """`make_source_path` 의 짝: 원본 자리(소문자로 본다)를 (head, tail) 로. 이 줄의 원본 폴더 아래가 아니면 None, 원본 폴더 뿌리면 tail 은 빈 글."""
        content_id = find_import_source_content_id(source_id.lower())
        lowered = ("" if content_id else source_id.lower()) if self.packed_source else content_id
        marker = f"/{self.folder}/"
        if lowered.endswith(marker[:-1]) and len(lowered) > len(marker) - 1:
            return lowered[:-len(marker) + 1], ""
        position = lowered.rfind(marker)
        return (lowered[:position], lowered[position + len(marker):]) if position > 0 else None


@dataclass(frozen=True)
class Rules:
    """`Config/Dev/AssetIdentity.json` 의 내용(C++ `AssetIdentityRules`)."""

    list_header_suffix: tuple[str, ...]
    list_skip_pattern: tuple[str, ...]
    list_pack_domain: tuple[str, ...]   # 도메인이 두 마디인 뿌리(`game/<팩>` · `dlc/<묶음>`) — 리다이렉트 표 자리(`make_redirect_table_id`)
    list_imported: tuple[ImportedFolder, ...]


@dataclass(frozen=True)
class Issue:
    """결함 하나(C++ `AssetIdentityIssue`). `asset_id` 는 Content 기준 에셋 id."""

    kind: str
    asset_id: str
    other: str = ""

    def __str__(self) -> str:
        path = make_source_disk_path(self.asset_id)
        return {
            "duplicate": f"{path}: GUID 가 {make_source_disk_path(self.other)} 와 겹친다 — 복사본에는 새 GUID 를 준다(`asset-ids --fix`)",
            "missing-header": f"{path}: 머리 `<?asset guid?>` 가 없다(`asset-ids --fix`)",
            "invalid-header": f"{path}: 머리 `<?asset guid?>` 를 읽지 못했다(꼴 · GUID 표기) — 손으로 고친다",
            "missing-meta": f"{path}: 곁에 .meta 가 없다(`asset-ids --fix`)",
            "orphan-meta": f"{path}: 원본이 없다 — 원본과 함께 옮기거나 지운다(`asset-ids --fix` 가 옮긴 원본을 내용 · 이름으로 찾아 다시 붙인다)",
            "invalid-meta": f"{path}: .meta 를 읽지 못했거나 다른 원본을 적었다(임포트하지 않는 자리의 원본에 산출물 표가 있어도 그렇다) — 손으로 고친다",
            "invalid-redirect": f"{path}: 리다이렉트 표의 정체성 대체 줄이 틀렸다(<IdentityRedirect from to> — 다른 두 GUID, from 은 한 번씩) — 손으로 고친다",
            "unreadable": f"{path}: 읽지 못했다(UTF-8 이 아니다)",
            "uppercase-name": f"{path}: {CONTENT_FOLDER} · {CONTENT_RAW_FOLDER} 아래 파일 · 폴더 이름은 소문자다(에셋 id 가 소문자라 Linux 에서 다시 찾지 못한다) — 소문자 이름으로 옮긴다(`move-asset`)",
            "changed": f"{path}: HEAD 의 GUID {self.other} 가 바뀌었다 — 같은 경로를 지우고 다시 만들었나? 내용 바꾸기는 GUID 를 지킨다(`asset-ids --fix` 는 바뀐 GUID 를 되돌리지 않는다 — HEAD 의 머리 · .meta 를 되살린다)",
        }[self.kind]


def load_rules(project_root: Path) -> Rules:
    document = require_config(project_root / RULES_PATH)
    list_value = []
    for key in ("_listHeaderSuffix", "_listSkipPattern", "_listPackDomain"):
        value = document.get(key)
        if not isinstance(value, list) or not value or not all(isinstance(item, str) and item for item in value):
            raise ValueError(f"{RULES_PATH}: '{key}' 는 빈 글이 없는 목록이어야 한다")
        list_value.append(tuple(item.lower() for item in value))
    list_imported = []
    for entry in document.get("_listImportedFolder") or []:
        required = {"_folder", "_listSourceExtension", "_listOutputSuffix", "_bGeneratedReferrers"}
        packed = entry.get("_bPackedSource", False) if isinstance(entry, dict) else False
        if not (isinstance(entry, dict) and required <= set(entry) <= required | {"_bPackedSource"}
                and isinstance(entry["_bGeneratedReferrers"], bool) and isinstance(packed, bool)
                and all(isinstance(text, str) and text for text in (entry["_folder"], *entry["_listSourceExtension"], *entry["_listOutputSuffix"]))):
            raise ValueError(f"{RULES_PATH}: _listImportedFolder 의 원소가 틀렸다: {entry}")
        list_imported.append(ImportedFolder(entry["_folder"], tuple(entry["_listSourceExtension"]), tuple(entry["_listOutputSuffix"]), entry["_bGeneratedReferrers"], packed))
    if not list_imported:
        raise ValueError(f"{RULES_PATH}: _listImportedFolder 가 없다")
    return Rules(*list_value, tuple(list_imported))


def _find_under_domain(asset_id: str, domain: str) -> str:
    """에셋 id 가 도메인 아래(`<도메인>/…`, 도메인 이름은 대소문자 무시)면 그 아래 부분, 아니면 빈 글 — C++ `AssetPaths::findUnderDomain`."""
    normalized = asset_id.replace("\\", "/")
    return normalized[len(domain) + 1:] if len(normalized) > len(domain) + 1 and normalized[:len(domain) + 1].lower() == domain + "/" else ""


def make_import_source_id(content_id: str) -> str:
    """콘텐츠 id(`engine/textures/a.png`)의 원본 id(`raw/engine/textures/a.png`) — C++ `AssetIdentityRules::makeImportSourceID`."""
    return f"{IMPORT_SOURCE_DOMAIN}/{content_id.lower()}"


def find_import_source_content_id(source_id: str) -> str:
    """원본 id(`raw/engine/textures/a.png`)의 콘텐츠 쪽 같은 자리. 원본 도메인 아래가 아니면 빈 글 — C++ `AssetIdentityRules::findImportSourceContentID`."""
    return _find_under_domain(source_id, IMPORT_SOURCE_DOMAIN)


def make_source_disk_path(asset_id: str) -> str:
    """에셋 id 의 저장소 기준 경로 — 뿌리 표의 도메인(`raw/…`)은 그 뿌리 폴더, 나머지는 `Content/…`(C++ `AssetPaths::joinContentPath`)."""
    for content_root in CONTENT_ROOTS[1:]:
        rest = _find_under_domain(asset_id, content_root.domain)
        if rest:
            return f"{content_root.folder}/{rest}"
    return f"{CONTENT_FOLDER}/{asset_id}"


def find_asset_id(relative_path: str) -> str | None:
    """저장소 기준 경로의 에셋 id — `make_source_disk_path` 의 짝. 뿌리 셋 밖이면 None."""
    normalized = relative_path.replace("\\", "/")
    for content_root in CONTENT_ROOTS:
        folder, prefix = content_root.folder, content_root.domain + "/" if content_root.domain else ""
        if normalized[:len(folder) + 1].lower() == folder.lower() + "/" and len(normalized) > len(folder) + 1:
            return prefix + normalized[len(folder) + 1:]
    return None


def iterate_imported_sources(output_id: str, list_imported: tuple[ImportedFolder, ...]) -> Iterator[tuple[str, str]]:
    """산출물 자리의 (원본 후보 에셋 id, 산출물 이름)을 가까운 것부터 낸다(있는지는 보지 않는다) — C++ `AssetIdentityRules::collectImportedSources` 와 같은 규칙.

    산출물 자리는 사람이 적는 뿌리의 맨 id 이고 원본은 그 콘텐츠 경로의 어느 조상이다: `x/models/a/b/c.mesh` 는 `raw/x/models/a/b/c.glb` → `…/a/b.glb` → `…/a.glb` 순서다.
    그 원본에서 나오지 않는 종류의 파일(`_listOutputSuffix` 밖)은 내지 않는다. 폴더 이름은 보지 않고, 폴더는 접미사를 보지 않는다."""
    content_id = output_id.lower()
    if not content_id or find_import_source_content_id(content_id) or content_id == IMPORT_SOURCE_DOMAIN:
        return
    file_name = content_id.rsplit("/", 1)[-1]
    for imported in list_imported:
        if "." in file_name and not file_name.endswith(imported.list_output_suffix):
            continue
        segment_end = len(content_id)
        while segment_end > 0:
            slash = content_id.rfind("/", 0, segment_end)
            segment = content_id[slash + 1:segment_end]
            for stem_length in dict.fromkeys(end if end >= 0 else len(segment) for end in (segment.find("."), segment.rfind("."))):
                if stem_length == 0:
                    continue
                stem_end = slash + 1 + stem_length
                for extension in imported.list_source_extension:
                    stem_source = content_id[:stem_end] + extension
                    yield stem_source if imported.packed_source else make_import_source_id(stem_source), content_id[stem_end:]
            if slash < 0:
                break
            segment_end = slash


_MASK64 = (1 << 64) - 1
FNV_OFFSET64 = 0xCBF29CE484222325
FNV_PRIME64 = 0x100000001B3
_GOLDEN_RATIO64 = 0x9E3779B97F4A7C15


def fnv1a64(data: bytes, seed: int = FNV_OFFSET64) -> int:
    """64 비트 FNV-1a. 에셋 이름 GUID(`AssetGUID::fromName`)와 번역 원문 해시(`SourceTextEntry::computeSourceHash`)가 함께 쓴다."""
    value = seed
    for byte in data:
        value = ((value ^ byte) * FNV_PRIME64) & _MASK64
    return value


def _mix64(value: int) -> int:
    value = ((value ^ (value >> 30)) * 0xBF58476D1CE4E5B9) & _MASK64
    value = ((value ^ (value >> 27)) * 0x94D049BB133111EB) & _MASK64
    return value ^ (value >> 31)


def make_name_guid(name: str) -> str:
    """C++ `AssetGUID::fromName( name )` — 씨앗이 다른 FNV-1a 64 두 개를 섞은 값(ASCII 대소문자 무시)."""
    data = bytes(byte + 32 if 0x41 <= byte <= 0x5A else byte for byte in name.encode("utf-8"))
    high, low = _mix64(fnv1a64(data)), _mix64(fnv1a64(data, FNV_OFFSET64 ^ _GOLDEN_RATIO64))
    return f"{high:016x}{low if high or low else _GOLDEN_RATIO64:016x}"


def make_output_guid(source_guid: str, output_name: str) -> str:
    """산출물 표에 처음 드는 이름의 GUID — C++ 임포터가 새 줄에 주는 `AssetGUID::fromName( 원본 GUID, 산출물 이름 )`. 있던 줄은 표의 GUID 가 그대로 정체성이다."""
    return make_name_guid(source_guid + output_name)


def make_output_id(source_id: str, output_name: str, list_imported: tuple[ImportedFolder, ...]) -> str | None:
    """원본 에셋 id 와 산출물 표의 이름이 가리키는 산출물 자리(소문자) — `iterate_imported_sources` 의 짝이다. 그 원본에서 나올 수 없는 이름(접미사 · 자리)이면 None.

    `raw/<…>/models/a/b.glb` + `/materials/x.material` → `<…>/models/a/b/materials/x.material`. 자리가 바뀌어도 GUID(`make_output_guid`)는 같다. 산출물이 디스크에 없어도 된다."""
    lowered = source_id.lower()
    content_id = find_import_source_content_id(lowered)
    in_source_root = bool(content_id)
    for imported in list_imported:
        body = lowered if imported.packed_source else content_id
        if imported.packed_source == in_source_root or not body:
            continue
        extension = next((extension for extension in imported.list_source_extension if body.endswith(extension)), None)
        if extension is None or len(body) <= len(extension):
            continue
        if imported.packed_source and f"/{imported.folder}/" not in "/" + body:
            continue   # 팩 포함 원본은 콘텐츠 트리의 `folder` 안에만 있다(C++ `AssetImportedFolder::makePackedOutputID`)
        output_id = body[:-len(extension)] + output_name.lower()
        if (lowered, output_name.lower()) in iterate_imported_sources(output_id, (imported,)):
            return output_id
    return None


def classify(asset_id: str, rules: Rules) -> str:
    """정체성 자리 — 건너뛰는 패턴이 먼저다(C++ `AssetIdentityRules::classify`). 산출물인지는 자리가 아니라 정체성 유무와 원본 서술로 가른다(`evaluate_identities`)."""
    lower = asset_id.lower()
    if any(fnmatch.fnmatchcase(lower, pattern) for pattern in rules.list_skip_pattern):
        return SKIP
    if lower.endswith(META_EXTENSION):
        return SIDECAR
    if lower.endswith(rules.list_header_suffix):
        return HEADER
    return SOURCE


def make_redirect_table_id(asset_id: str, list_pack_domain: tuple[str, ...]) -> str:
    """에셋 id 가 속한 도메인의 리다이렉트 표 id(`<도메인>/redirects.xml`) — 첫 마디가 팩 · 묶음 뿌리(`_listPackDomain` — `game/<팩>` · `dlc/<묶음>`)면 두 마디(C++ `AssetRedirect::makeTableID`)."""
    parts = asset_id.split("/")
    return "/".join(parts[:2] if parts[0] in list_pack_domain and len(parts) > 1 else parts[:1]) + "/" + REDIRECT_FILE_NAME


def is_valid_redirect_table(text: str) -> bool:
    """리다이렉트 표의 정체성 대체 줄 — 뿌리 `<Redirects>` 아래가 모두 `<IdentityRedirect from to>` 이고 두 GUID 가 다르며 `from` 이 한 번씩이다(C++ `AssetRedirect::parseIdentityRows`)."""
    try:
        root = ElementTree.fromstring(text)
    except ElementTree.ParseError:
        return False
    if root.tag != "Redirects":
        return False
    set_from: set[str] = set()
    for node in root:
        source, target = node.get("from", ""), node.get("to", "")
        if node.tag != IDENTITY_REDIRECT_ELEMENT or not is_guid(source) or not is_guid(target) or source == target or source in set_from:
            return False
        set_from.add(source)
    return True


def is_guid(text: str) -> bool:
    return len(text) == GUID_LENGTH and set(text) <= HEX_DIGITS and set(text) != {"0"}


def create_guid() -> str:
    while True:
        guid = secrets.token_hex(GUID_LENGTH // 2)
        if is_guid(guid):
            return guid


def _skip_space(text: str, position: int) -> int:
    while position < len(text) and text[position] in " \t\r\n":
        position += 1
    return position


def _starts_pi(text: str, position: int, opening: str) -> bool:
    after = position + len(opening)
    return text.startswith(opening, position) and after < len(text) and (text[after] in " \t\r\n?")


def _find_head(text: str) -> tuple[int, int, int] | None:
    """
    (넣을 자리, 머리 시작, 머리 끝) — 머리가 없으면 시작 · 끝은 -1. XML 선언이나 맨 앞 `<?asset` 이 닫히지 않았으면 None.
    닫히지 않은 머리를 "없음" 으로 읽으면 `--fix` 가 그 앞에 새 GUID 머리를 하나 더 넣어, 사람이 고칠 옛 GUID 를 버리고 글을 더 깨뜨린다.
    """
    position = _skip_space(text, 1 if text.startswith("﻿") else 0)
    if _starts_pi(text, position, DECLARATION):
        end = text.find(END_PI, position)
        if end < 0:
            return None
        position = end + len(END_PI)
        if text.startswith("\r", position):
            position += 1
        if text.startswith("\n", position):
            position += 1
    insert_at = position
    position = _skip_space(text, position)
    if _starts_pi(text, position, OPENING):
        end = text.find(END_PI, position)
        return (insert_at, position, end + len(END_PI)) if end >= 0 else None
    return insert_at, -1, -1


def read_header(text: str) -> tuple[str, str | None]:
    """C++ `AssetGUIDHeader::read` 와 같은 규칙 — (found · missing · invalid, GUID)."""
    head = _find_head(text)
    if head is None:
        return INVALID, None
    _, begin, end = head
    if begin < 0:   # 머리는 맨 앞 자리의 것 하나다 — 그 뒤의 글(주석이 적은 머리 모양)은 보지 않는다
        return MISSING, None
    body = text[begin + len(OPENING):end - len(END_PI)]
    position = _skip_space(body, 0)
    if not body.startswith(GUID_KEY, position):
        return INVALID, None
    position += len(GUID_KEY)
    quote = body.find('"', position)
    if quote < 0 or _skip_space(body, quote + 1) != len(body) or not is_guid(body[position:quote]):
        return INVALID, None
    return FOUND, body[position:quote]


def write_header(text: str, guid: str) -> str:
    """C++ `AssetGUIDHeader::write` 와 같은 규칙 — 머리가 있으면 그 자리를, 없으면 선언 뒤(없으면 맨 앞)에 한 줄."""
    head = _find_head(text)
    if head is None:
        raise ValueError("XML 선언이나 머리 `<?asset` 이 닫히지 않았다")
    insert_at, begin, end = head
    header = f'{OPENING} guid="{guid}"{END_PI}'
    if begin >= 0:
        return text[:begin] + header + text[end:]
    new_line = "\r\n" if "\r\n" in text else "\n"
    return text[:insert_at] + header + new_line + text[insert_at:]


Overrides = tuple[tuple[str, str], ...]   # 임포트 예외 (칸 이름, 값 글) — C++ `AssetImportOverride`
Outputs = tuple[tuple[str, str], ...]     # 임포트 산출물 표 (산출물 이름, GUID) — C++ `AssetImportOutput`
Remaps = tuple[tuple[str, str], ...]      # 머티리얼 리맵 (슬롯 이름, `guid:` 참조) — C++ `AssetMaterialRemap`
GUID_REFERENCE_PREFIX = "guid:"           # C++ `AssetIndex::kReferencePrefix`

# 원본의 자리 — C++ `AssetSourceAddress` 와 같은 두 꼴: 곁의 파일 이름, 저장소 밖 원본의 내용 주소 `store:<SHA-256>/<이름>`.
SOURCE_ADDRESS = re.compile(r"(store:[0-9a-f]{64}/)?([^/\\:]+)")


def split_source(source: str) -> tuple[str, str] | None:
    """(내용 주소 머리 — 곁의 파일이면 빈 글, 파일 이름). 두 꼴이 아니면 None."""
    match = SOURCE_ADDRESS.fullmatch(source)
    if match is None or match.group(2) in (".", ".."):
        return None
    return match.group(1) or "", match.group(2)


def make_meta_text(source_id: str, guid: str, overrides: Overrides = (), old_source: str = "", outputs: Outputs = (), remaps: Remaps = ()) -> str:
    """C++ `AssetMeta::toXML`(리플렉션 직렬화)과 같은 글. 빈 목록은 칸을 쓰지 않는다(`SkipIfEmpty`). `old_source` 를 주면 그 내용 주소를 지키고 이름만 바꾼다(C++ `renameSource`)."""
    from assets.rewrite_localization import escape_xml, wrap_long_line   # 쓸 때만 — 린트 assets 규칙의 import 를 키우지 않는다

    def quote_attribute(value: str) -> str:
        return f'"{escape_xml(value, True)}"'   # C++ 처럼 늘 큰따옴표다(`saxutils.quoteattr` 는 값에 `"` 가 있으면 작은따옴표를 써 바이트가 갈렸다)

    address = split_source(old_source) if old_source else None
    head =f"<AssetMeta _guid={quote_attribute(guid)} _source={quote_attribute((address[0] if address else '') + source_id.rsplit('/', 1)[-1])}"
    if not overrides and not outputs and not remaps:
        return head + " />"
    blocks = ""
    if overrides:
        items = "".join(f"\t\t<AssetImportOverride _key={quote_attribute(key)} _value={quote_attribute(value)} />\n" for key, value in overrides)
        blocks += f"\t<_listImportOverride>\n{items}\t</_listImportOverride>\n"
    if outputs:
        items = "".join(f"\t\t<AssetImportOutput _name={quote_attribute(name)} _guid={quote_attribute(output_guid)} />\n" for name, output_guid in outputs)
        blocks += f"\t<_listOutput>\n{items}\t</_listOutput>\n"
    if remaps:
        items = "".join(f"\t\t<AssetMaterialRemap _slot={quote_attribute(slot)} _material={quote_attribute(material)} />\n" for slot, material in remaps)
        blocks += f"\t<_listMaterialRemap>\n{items}\t</_listMaterialRemap>\n"
    return "\n".join(wrap_long_line(line) for line in f"{head}>\n{blocks}</AssetMeta>".split("\n"))


def parse_meta(text: str) -> tuple[str, str, Overrides, Outputs, Remaps] | None:
    """(GUID, 원본, 임포트 예외, 산출물 표, 머티리얼 리맵) — 다른 꼴(모르는 속성 · 자식 · 순서 · 틀린 GUID · 틀린 원본 자리 · 겹친 산출물 이름 · 겹친 슬롯 ·
    `guid:` 참조가 아닌 리맵)이면 None(C++ 은 엄격한 리플렉션 읽기와 `AssetMeta::parseXML` 의 검사)."""
    try:
        root = ElementTree.fromstring(text)
    except ElementTree.ParseError:
        return None
    if root.tag != "AssetMeta" or set(root.attrib) != {"_guid", "_source"} or not is_guid(root.attrib["_guid"]) or split_source(root.attrib["_source"]) is None:
        return None
    list_block = list(root)
    order = ("_listImportOverride", "_listOutput", "_listMaterialRemap")   # C++ 칸 순서
    list_tag = [block.tag for block in list_block]
    if any(tag not in order for tag in list_tag) or list_tag != sorted(set(list_tag), key=order.index) or any(block.attrib for block in list_block):
        return None
    overrides: Overrides = ()
    outputs: Outputs = ()
    remaps: Remaps = ()
    for block in list_block:
        if block.tag == "_listImportOverride":
            if any(item.tag != "AssetImportOverride" or set(item.attrib) != {"_key", "_value"} or len(item) for item in block):
                return None
            overrides = tuple((item.attrib["_key"], item.attrib["_value"]) for item in block)
        elif block.tag == "_listOutput":
            if any(item.tag != "AssetImportOutput" or set(item.attrib) != {"_name", "_guid"} or len(item) or not item.attrib["_name"] or not is_guid(item.attrib["_guid"]) for item in block):
                return None
            outputs = tuple((item.attrib["_name"], item.attrib["_guid"]) for item in block)
            if len({name.lower() for name, _ in outputs}) != len(outputs):
                return None
        else:
            if any(item.tag != "AssetMaterialRemap" or set(item.attrib) != {"_slot", "_material"} or len(item) or not item.attrib["_slot"]
                   or not item.attrib["_material"].startswith(GUID_REFERENCE_PREFIX) or not is_guid(item.attrib["_material"][len(GUID_REFERENCE_PREFIX):]) for item in block):
                return None
            remaps = tuple((item.attrib["_slot"], item.attrib["_material"]) for item in block)
            if len({slot for slot, _ in remaps}) != len(remaps):
                return None
    return root.attrib["_guid"], root.attrib["_source"], overrides, outputs, remaps


def read_identity(asset_id: str, text: str | None, rules: Rules) -> str | None:
    """정체성을 드는 파일(머리 글 · .meta)의 GUID — 없거나 읽지 못하면 None."""
    kind = classify(asset_id, rules)
    if text is None:
        return None
    if kind == HEADER:
        state, guid = read_header(text)
        return guid if state == FOUND else None
    if kind == SIDECAR:
        meta = parse_meta(text)
        return meta[0] if meta else None
    return None


def collect_issues(map_text: dict[str, str | None], rules: Rules) -> tuple[list[Issue], dict[str, str]]:
    """git 이 추적하는 파일 목록의 결함 — 정체성 판정(`evaluate_identities`)에 대문자 이름(uppercase-name)을 더한다.
    "git 에 무엇이 들어오는가" 를 묻는 판정이라 디스크를 훑는 C++ 색인에는 없다. 대문자는 C++ 가 새 파일을 만들 때 막고(`AssetPaths::validateLowercaseAssetName`),
    손으로 넣은 파일은 여기서 막는다 — 같은 규칙(콘텐츠 뿌리 아래 경로에 A-Z 가 없다)이다."""
    list_issue, map_guid = evaluate_identities(map_text, rules)
    list_issue += [Issue("uppercase-name", asset_id) for asset_id in sorted(map_text) if any("A" <= ch <= "Z" for ch in asset_id)]
    return list_issue, map_guid


def evaluate_identities(map_text: dict[str, str | None], rules: Rules) -> tuple[list[Issue], dict[str, str]]:
    """C++ `AssetDatabase::build` 와 같은 판정 — 두 쪽이 같은 사례 파일(`Test/Unit/Engine/Asset/AssetIdentityCases.json`)로 같은 답을 내는지 테스트가 본다.
    `mapText` 는 에셋 id → 글(머리 글 · .meta 만, 읽지 못하면 None). 반환은 (결함, GUID → 에셋 id)."""
    list_issue: list[Issue] = []
    map_guid: dict[str, str] = {}
    set_source = {asset_id.lower() for asset_id in map_text if classify(asset_id, rules) == SOURCE}
    set_sidecar = {asset_id.lower() for asset_id in map_text if classify(asset_id, rules) == SIDECAR}
    map_source_meta: dict[str, tuple[str, Outputs]] = {}   # 원본 에셋 id(소문자) → (원본 GUID, 산출물 표)
    list_candidate: list[Issue] = []           # 자기 정체성이 없는 파일 — 원본이 모두 오른 뒤에 산출물인지 보고, 아니면 이 결함이다
    list_row: list[tuple[str, str]] = []       # 산출물 표의 줄(GUID, 산출물 에셋 id) — 머리 · 서술이 모두 오른 뒤에 올린다

    def register(guid: str, asset_id: str) -> None:
        if guid in map_guid:
            list_issue.append(Issue("duplicate", asset_id, map_guid[guid]))
        else:
            map_guid[guid] = asset_id

    for asset_id in sorted(map_text):
        kind = classify(asset_id, rules)
        text = map_text[asset_id]
        if kind == SKIP:
            continue
        if kind in (HEADER, SIDECAR) and text is None:
            list_issue.append(Issue("unreadable", asset_id))
        elif kind == HEADER:
            if asset_id.rsplit("/", 1)[-1] == REDIRECT_FILE_NAME and make_redirect_table_id(asset_id, rules.list_pack_domain) == asset_id and not is_valid_redirect_table(text):
                list_issue.append(Issue("invalid-redirect", asset_id))
            state, guid = read_header(text)
            if state == FOUND:
                register(guid, asset_id)
            elif state == MISSING:
                list_candidate.append(Issue("missing-header", asset_id))
            else:
                list_issue.append(Issue("invalid-header", asset_id))
        elif kind == SIDECAR:
            source_id = asset_id[:-len(META_EXTENSION)]
            beside = source_id.lower() in set_source
            meta = parse_meta(text) if classify(source_id, rules) == SOURCE else None
            address = split_source(meta[1]) if meta else None
            if classify(source_id, rules) != SOURCE or (address is not None and not address[0] and not beside):
                list_issue.append(Issue("orphan-meta", asset_id))
                continue
            list_output_id = [make_output_id(source_id, name, rules.list_imported) for name, _ in meta[3]] if meta else []
            if meta is None or address is None or address[1] != source_id.rsplit("/", 1)[-1] or bool(address[0]) == beside or None in list_output_id:
                list_issue.append(Issue("invalid-meta", asset_id))
                continue
            register(meta[0], source_id)
            map_source_meta[source_id.lower()] = (meta[0], meta[3])
            list_row += [(output_guid, output_id) for (_, output_guid), output_id in zip(meta[3], list_output_id)]
        elif (asset_id + META_EXTENSION).lower() not in set_sidecar:
            list_candidate.append(Issue("missing-meta", asset_id))
    # 산출물 표의 줄 — 산출물이 디스크에 없어도 정체성이다. 그 자리에 자기 정체성(머리 · 곁 .meta)을 든 파일이 있으면 그 파일이 이기고 줄은 오르지 않는다.
    # 머리 · 서술을 모두 올린 뒤에 봐야 에셋 id 순서와 무관하다(C++ `AssetDatabase::build` 와 같다).
    set_own_id = {own_id.lower() for own_id in map_guid.values()}
    for output_guid, output_id in list_row:
        if output_id.lower() not in set_own_id:
            register(output_guid, output_id)
    for candidate in list_candidate:
        # 가까운 원본부터. .meta 가 있는 첫 원본의 표에 이름이 없으면 임포트가 그 줄에 적을 GUID(원본 GUID + 이름)다 — C++ `AssetMeta::findOutputGUID`.
        # 서술이 있는 원본이 없으면 머리 · .meta 가 빠진 손 에셋이거나 원본을 잃은 산출물이다.
        source = next(((source_meta, output_name) for source_id, output_name in iterate_imported_sources(candidate.asset_id, rules.list_imported)
                       if (source_meta := map_source_meta.get(source_id)) is not None), None)
        if source is None:
            list_issue.append(candidate)
            continue
        (source_guid, outputs), output_name = source
        if output_name not in {name.lower() for name, _ in outputs}:
            register(make_output_guid(source_guid, output_name), candidate.asset_id)
    return list_issue, map_guid


# --- git ------------------------------------------------------------------------------------------------------------------------


def _decode(data: bytes | None) -> str | None:
    if data is None:
        return None
    try:
        return data.decode("utf-8")
    except UnicodeDecodeError:
        return None


def list_worktree_ids(project_root: Path) -> list[str]:
    """작업 트리에 있는 Content · Content_Raw 파일(추적 + 무시하지 않는 새 파일)의 에셋 id."""
    output = run_git_bytes_or_raise(["ls-files", "-z", "--cached", "--others", "--exclude-standard", "--", CONTENT_FOLDER, CONTENT_RAW_FOLDER], cwd=project_root, hook_repository=True)
    list_id = {asset_id for path in output.decode("utf-8").split("\0") if (asset_id := find_asset_id(path)) is not None}
    return sorted(asset_id for asset_id in list_id if (project_root / make_source_disk_path(asset_id)).is_file())


def read_worktree_texts(project_root: Path, list_id: list[str], rules: Rules) -> dict[str, str | None]:
    """
    머리 글 · .meta 의 작업 트리 글(다른 종류는 빈 글). 인덱스와 같은 파일은 `git cat-file --batch` 한 번으로 블롭을 읽고(바이트가 같다) 바뀐 · 새 파일만 연다.
    파일마다 열면 Windows 실시간 검사가 열기마다 약 4 ms 라 `lint --all` 에서 Content 5,500 파일에 20 초가 넘었다.
    바뀐 파일은 프로세스가 처음 물은 `git status`(`get_dirty_files`)로 가른다. 그 뒤에 파일을 쓴 쪽은 다시 읽기 전에 그 캐시를 비운다(`fix_worktree`).
    """
    map_path = {asset_id: make_source_disk_path(asset_id) for asset_id in list_id if classify(asset_id, rules) in (HEADER, SIDECAR)}
    set_dirty = get_dirty_files(project_root)
    map_blob = read_index_blobs(project_root, [path for path in map_path.values() if path not in set_dirty])
    return {asset_id: _decode(map_blob[map_path[asset_id]] if map_path[asset_id] in map_blob else (project_root / map_path[asset_id]).read_bytes())
            if asset_id in map_path else "" for asset_id in list_id}


def read_head_identities(project_root: Path, list_id: list[str], rules: Rules) -> dict[str, str]:
    """HEAD 의 같은 경로에 있던 GUID — 에셋 id(머리 글 · .meta) → GUID."""
    list_spec = [f"HEAD:{make_source_disk_path(asset_id)}" for asset_id in list_id]
    map_blob = read_blobs(project_root, list_spec)
    map_guid: dict[str, str] = {}
    for asset_id, spec in zip(list_id, list_spec):
        guid = read_identity(asset_id, _decode(map_blob[spec]), rules)
        if guid:
            map_guid[asset_id] = guid
    return map_guid


# --- 커밋 훅 --------------------------------------------------------------------------------------------------------------------


def _pair_of(asset_id: str, rules: Rules) -> str | None:
    """원본 ↔ 곁의 .meta 짝 — 머리 글 · 건너뛰는 파일은 짝이 없다."""
    kind = classify(asset_id, rules)
    if kind == SOURCE:
        return asset_id + META_EXTENSION
    if kind == SIDECAR:
        return asset_id[:-len(META_EXTENSION)]
    return None


def open_index_identities(project_root: Path, rules: Rules, *, every_fact: bool = False) -> Facts:
    """
    인덱스의 정체성 파일(머리 글 · .meta)마다 든 GUID 색인(`index_cache`). 요약은 GUID → 그 GUID 를 정체성으로 든 파일 수다.
    GUID 글로 찾으면(`git grep`) 그 에셋을 `guid:` 로 가리키는 참조 파일(씬 · 프리팹)까지 걸려 그 파일들을 읽어야 한다. 요약은 manifest 만 읽는다.
    `every_fact` 는 겹침이 걸렸을 때 겹친 파일 이름을 내려고 모든 조각을 읽는다.
    """
    map_key = get_index_keys(project_root)
    list_carrier = [path for path in map_key if (asset_id := find_asset_id(path)) is not None and classify(asset_id, rules) in (HEADER, SIDECAR)]
    return open_facts(project_root, "assets-identities", [__file__, str(project_root / RULES_PATH)], list_carrier,
                      lambda path, text: read_identity(find_asset_id(path) or "", text, rules), map_key=map_key,
                      read_texts=lambda list_path: {path: decode_text(data, "strict") for path, data in read_index_blobs(project_root, list_path).items()},
                      contribute=lambda _, guid: [guid] if guid else [], want=list_carrier if every_fact else ())


def read_output_ids(source_id: str, text: str | None, rules: Rules) -> list[str]:
    """원본 `.meta` 글 @p text 의 산출물 표가 가리키는 산출물 id(원본과 같은 콘텐츠 경로)입니다. 읽지 못하거나 자리를 풀지 못하는 줄은 뺀다(그 결함은 `evaluate_identities` 가 낸다)."""
    meta = parse_meta(text) if text else None
    if meta is None:
        return []
    return [output_id for name, _ in meta[3] if (output_id := make_output_id(source_id, name, rules.list_imported)) is not None]


def open_index_outputs(project_root: Path, rules: Rules) -> Facts:
    """
    인덱스의 원본 `.meta` 마다 산출물 표가 가리키는 산출물 id 의 색인(`index_cache`). 요약의 열쇠가 표에 오른 산출물 id 다.
    커밋 전 참조 검사는 이 표를 "있는 산출물" 로 친다(산출물을 원본보다 늦게 커밋해도 참조가 풀린다). 원본이 있다는 것만으로 산출물을 치면 원본에서 나오지 않는 이름도 통과했다.
    """
    map_key = get_index_keys(project_root)
    # 접미사를 먼저 본다 — 곁 서술은 `.meta` 로 끝나므로 같은 결과이고, 저장소 경로 2 만 개마다 건너뛰는 패턴(fnmatch)을 돌리지 않는다.
    list_meta = [path for path in map_key if path.lower().endswith(META_EXTENSION) and (asset_id := find_asset_id(path)) is not None and classify(asset_id, rules) == SIDECAR]
    return open_facts(project_root, "assets-outputs", [__file__, str(project_root / RULES_PATH)], list_meta,
                      lambda path, text: read_output_ids((find_asset_id(path) or "")[:-len(META_EXTENSION)], text, rules), map_key=map_key,
                      read_texts=lambda list_path: {path: decode_text(data, "strict") for path, data in read_index_blobs(project_root, list_path).items()},
                      contribute=lambda _, list_output: list_output)


def read_guid_rows(asset_id: str, text: str | None, rules: Rules) -> list[list[str]]:
    """머리 글 · 원본 `.meta` 한 파일이 든 [GUID, 에셋 id] 줄 — 머리는 제 줄 하나, `.meta` 는 원본 줄과 산출물 표의 줄마다(산출물 id 는 원본과 같은 콘텐츠 경로)."""
    kind = classify(asset_id, rules)
    if kind == HEADER:
        guid = read_identity(asset_id, text, rules)
        return [[guid, asset_id]] if guid else []
    meta = parse_meta(text) if text and kind == SIDECAR else None
    if meta is None:
        return []
    source_id = asset_id[:-len(META_EXTENSION)]
    return [[meta[0], source_id]] + [[guid, output_id] for name, guid in meta[3] if (output_id := make_output_id(source_id, name, rules.list_imported)) is not None]


def open_index_guid_rows(project_root: Path, rules: Rules) -> Facts:
    """인덱스의 정체성 파일(머리 글 · .meta)마다 든 [GUID, 에셋 id] 줄의 색인(`index_cache`) — 참조의 `guid:` 를 에셋 id 로 푸는 지도의 재료다. 사실은 파일마다 줄 목록이다."""
    map_key = get_index_keys(project_root)
    list_carrier = [path for path in map_key if (asset_id := find_asset_id(path)) is not None and classify(asset_id, rules) in (HEADER, SIDECAR)]
    return open_facts(project_root, "assets-guid-rows", [__file__, str(project_root / RULES_PATH)], list_carrier,
                      lambda path, text: read_guid_rows(find_asset_id(path) or "", text, rules), map_key=map_key,
                      read_texts=lambda list_path: {path: decode_text(data, "strict") for path, data in read_index_blobs(project_root, list_path).items()},
                      contribute=lambda _, list_row: [row[0] for row in list_row], want=list_carrier)


def _find_guid_owners(project_root: Path, list_guid: list[str], set_own: set[str], rules: Rules) -> dict[str, list[str]]:
    """
    인덱스에서 GUID 들을 정체성으로 든 파일: GUID → 에셋 id 목록. @p set_own 은 이 커밋의 파일이 든 GUID 다(색인에 한 번씩 들어 있다).
    색인 요약으로 그보다 많은 GUID 가 없으면 조각을 읽지 않는다.
    """
    summary = open_index_identities(project_root, rules).summary
    if not any(summary[guid] > (guid in set_own) for guid in list_guid):
        return {}
    set_wanted = set(list_guid)
    map_holder: dict[str, list[str]] = {}
    for path, guid in open_index_identities(project_root, rules, every_fact=True).map_fact.items():
        if guid in set_wanted:
            asset_id = find_asset_id(path) or ""
            map_holder.setdefault(guid, []).append(asset_id if classify(asset_id, rules) == HEADER else asset_id[:-len(META_EXTENSION)])
    return map_holder


def find_staged_asset_guid_problems(project_root: Path, scope: LintScope | None = None) -> list[str] | None:
    """
    커밋 전 검사: 스테이지에 Content 변경이 없으면 None. 있으면 바뀐 파일과 그 짝만 본다(인덱스 전체를 읽지 않으므로 에셋 수가 수십만이 되어도 커밋마다 돈다):
    머리 없음 · 깨짐, 원본만 지우거나 옮겨 남은 .meta, .meta 없는 새 원본, 새 GUID 가 인덱스의 다른 파일과 겹침(정체성 색인), HEAD 에 있던 경로의 GUID 가 바뀜.
    저장소 전체는 `py -3 -m Scripts asset-ids` 가 본다(묶음 검증).
    """
    if scope is not None and not any(find_asset_id(path) is not None for path in (*scope.list_file, *scope.list_removed)):
        return None   # 범위에 Content · Content_Raw 가 없으면 git 을 띄우지 않는다
    status = run_git_in_hook_repository(["diff", "--cached", "--name-status", "--no-renames"], cwd=project_root)
    if status.return_code != 0:
        raise RuntimeError(f"git diff --cached 실패: {status.stderr.strip()}")
    list_change = [line.split("\t", 1) for line in status.stdout.splitlines() if "\t" in line]
    list_change = [(code.strip(), path.strip().replace("\\", "/")) for code, path in list_change]
    # 범위가 주어지면 그 파일만 본다. 변경 종류(A · M · D)는 인덱스에서 읽고, 판정 대상은 커밋 훅이 넘긴 범위다(범위 밖 스테이지 파일을 읽지 않는다, lint-shape 의 읽기 상한).
    if scope is not None:
        set_scope = {*scope.list_file, *scope.list_removed}
        list_change = [(code, path) for code, path in list_change if path in set_scope]
    list_change = [(code, asset_id) for code, path in list_change if (asset_id := find_asset_id(path)) is not None]
    if not list_change:
        return None
    rules = load_rules(project_root)
    set_index = read_index_keys(project_root).keys()   # 다른 규칙과 함께 쓰는 `ls-files -s` 한 번
    set_local: set[str] = set()
    for _, asset_id in list_change:
        for candidate in (asset_id, _pair_of(asset_id, rules)):
            if candidate and make_source_disk_path(candidate) in set_index:
                set_local.add(candidate)
        # 산출물의 정체성은 가장 가까운 원본 .meta 의 산출물 표다. 그 원본 짝을 함께 읽지 않으면 산출물이 머리 · .meta 없음으로 걸린다.
        source_id = next((source_id for source_id, _ in iterate_imported_sources(asset_id, rules.list_imported) if make_source_disk_path(source_id + META_EXTENSION) in set_index), None)
        if source_id is not None:
            set_local.update(candidate for candidate in (source_id, source_id + META_EXTENSION) if make_source_disk_path(candidate) in set_index)
    list_carrier = sorted(asset_id for asset_id in set_local if classify(asset_id, rules) in (HEADER, SIDECAR))
    # 범위의 파일은 다른 규칙과 함께 쓰는 작업 트리 읽기로 연다. 커밋 훅은 스테이지 안 된 변경이 있으면 멈추므로(`list_staged_with_unstaged_changes`) 인덱스와 같다.
    # 범위 밖의 짝만 인덱스 블롭으로 읽는다.
    set_scope = set(scope.list_file) if scope is not None else set()
    map_blob = read_blobs(project_root, [f":{make_source_disk_path(asset_id)}" for asset_id in list_carrier if make_source_disk_path(asset_id) not in set_scope])
    map_text: dict[str, str | None] = {asset_id: "" for asset_id in set_local}
    for asset_id in list_carrier:
        path = make_source_disk_path(asset_id)
        map_text[asset_id] = read_text(project_root / path) if path in set_scope else _decode(map_blob[f":{path}"])
    list_issue, map_guid = collect_issues(map_text, rules)
    # 이 커밋의 GUID 가 인덱스의 다른 파일과 겹치는가(복사).
    set_own = {guid for asset_id in list_carrier if (guid := read_identity(asset_id, map_text[asset_id], rules))}
    for guid, list_holder in _find_guid_owners(project_root, sorted(map_guid), set_own, rules).items():
        for holder in sorted(list_holder):
            if holder != map_guid[guid] and not any(issue.kind == "duplicate" and issue.asset_id == holder for issue in list_issue):
                list_issue.append(Issue("duplicate", max(holder, map_guid[guid]), min(holder, map_guid[guid])))
    # HEAD 에 있던 경로의 GUID 가 바뀌었는가 — 고친(M) 파일만 본다(같은 경로를 지우고 다시 만들면 git 에는 고침으로 보인다).
    list_modified = [asset_id for code, asset_id in list_change if code == "M" and classify(asset_id, rules) in (HEADER, SIDECAR)]
    map_head = read_head_identities(project_root, list_modified, rules)
    for asset_id in list_modified:
        current = read_identity(asset_id, map_text.get(asset_id), rules)
        if asset_id in map_head and current and current != map_head[asset_id]:
            list_issue.append(Issue("changed", asset_id, map_head[asset_id]))
    return [str(issue) for issue in list_issue]


# --- 고치기 ---------------------------------------------------------------------------------------------------------------------


def _hash_objects(project_root: Path, list_path: list[str]) -> dict[str, str]:
    """작업 트리 파일의 git 블롭 id(필터 적용 — LFS 포인터면 포인터의 id)."""
    if not list_path:
        return {}
    output = run_git_bytes_or_raise(["hash-object", "--stdin-paths"], cwd=project_root, hook_repository=True, input_bytes="".join(f"{path}\n" for path in list_path).encode("utf-8"))
    return dict(zip(list_path, output.decode("ascii").split()))


def _head_blob_ids(project_root: Path, list_path: list[str]) -> dict[str, str]:
    if not list_path:
        return {}
    output = run_git_bytes_or_raise(["cat-file", "--batch-check"], cwd=project_root, hook_repository=True, input_bytes="".join(f"HEAD:{path}\n" for path in list_path).encode("utf-8"))
    map_id: dict[str, str] = {}
    for path, line in zip(list_path, output.decode("utf-8").splitlines()):
        parts = line.split()
        if len(parts) >= 2 and parts[1] == "blob":
            map_id[path] = parts[0]
    return map_id


def _write(path: Path, text: str) -> None:
    path.write_bytes(text.encode("utf-8"))


def fix_worktree(project_root: Path) -> int:
    """`--fix` — 고친 뒤 남은 결함 수를 돌려준다(0 이면 깨끗하다)."""
    rules = load_rules(project_root)
    list_id = list_worktree_ids(project_root)
    map_text = read_worktree_texts(project_root, list_id, rules)
    list_issue, _ = collect_issues(map_text, rules)
    map_issue: dict[str, list[Issue]] = {}
    for issue in list_issue:
        map_issue.setdefault(issue.kind, []).append(issue)

    list_carrier = [asset_id for asset_id in list_id if classify(asset_id, rules) in (HEADER, SIDECAR)]
    map_head = read_head_identities(project_root, list_carrier, rules)
    set_used = {guid for asset_id in list_carrier if (guid := read_identity(asset_id, map_text[asset_id], rules))}
    counts = {"header-new": 0, "header-restored": 0, "meta-new": 0, "meta-reattached": 0, "copy-renewed": 0}

    def set_identity(asset_id: str, guid: str) -> None:
        """머리 글이면 머리를, 원본이면 곁의 .meta 를 쓴다."""
        if classify(asset_id, rules) == HEADER:
            text = write_header(map_text[asset_id] or "", guid)
            _write(project_root / make_source_disk_path(asset_id), text)
            map_text[asset_id] = text
        else:
            copied = parse_meta(map_text.get(asset_id + META_EXTENSION) or "")   # 복사본은 베낀 임포트 예외 · 리맵을 지키고 산출물 표는 비운다(C++ `assignNewIdentity` 와 같다 — 다시 임포트하면 새 GUID 로 찬다)
            _write(project_root / make_source_disk_path(asset_id + META_EXTENSION),
                   make_meta_text(asset_id, guid, copied[2] if copied else (), copied[1] if copied else "", remaps=copied[4] if copied else ()))
        set_used.add(guid)

    # ① 겹친 GUID — HEAD 에서 그 GUID 를 들던 경로가 원본이고 나머지가 복사본이다. 원본을 가를 수 없으면(둘 다 새 파일) 정렬 순서로 먼저인 쪽이 남는다.
    map_duplicate: dict[str, list[str]] = {}
    for issue in map_issue.get("duplicate", []):
        map_duplicate.setdefault(issue.other, []).append(issue.asset_id)
    def carrier_of(asset_id: str) -> str:
        """정체성을 든 파일 — 머리 글은 그 자신, 원본은 곁의 .meta."""
        return asset_id if classify(asset_id, rules) == HEADER else asset_id + META_EXTENSION

    for first, list_copy in map_duplicate.items():
        # 산출물 표 줄의 겹침은 그 표를 든 원본 .meta 가 함께 겹친다(베낀 .meta) — 원본 쪽을 고치면 표가 비워진다. 정체성을 든 파일만 고친다.
        list_holder = [holder for holder in [first] + list_copy if carrier_of(holder) in map_text]
        if len(list_holder) < 2:
            continue
        guid = read_identity(carrier_of(first), map_text.get(carrier_of(first)), rules)
        list_owner = [holder for holder in list_holder if map_head.get(carrier_of(holder)) == guid]
        keep = list_owner[0] if len(list_owner) == 1 else first
        for holder in list_holder:
            if holder != keep:
                set_identity(holder, create_guid())
                counts["copy-renewed"] += 1

    # ② 머리 없는 글 — HEAD 의 같은 경로에 있던 GUID 를 되살린다(편집 도구가 머리를 빼고 다시 썼다). 처음 생긴 글만 새 GUID.
    for issue in map_issue.get("missing-header", []):
        restored = map_head.get(issue.asset_id)
        if restored and restored not in set_used:
            set_identity(issue.asset_id, restored)
            counts["header-restored"] += 1
        else:
            set_identity(issue.asset_id, create_guid())
            counts["header-new"] += 1

    # ③ 짝 잃은 .meta — 원본을 옮긴 것이다. HEAD 의 옛 원본 블롭과 내용이 같은 새 원본, 없으면 이름이 같은 새 원본이 하나뿐일 때 다시 붙인다.
    list_orphan = [issue.asset_id for issue in map_issue.get("orphan-meta", [])]
    list_lonely = [issue.asset_id for issue in map_issue.get("missing-meta", [])]
    map_lonely_blob = _hash_objects(project_root, [make_source_disk_path(asset_id) for asset_id in list_lonely])
    map_old_blob = _head_blob_ids(project_root, [make_source_disk_path(orphan[:-len(META_EXTENSION)]) for orphan in list_orphan])
    list_unattached: list[str] = []
    for orphan in list_orphan:
        old_source = orphan[:-len(META_EXTENSION)]
        meta = parse_meta(map_text.get(orphan) or "")
        old_blob = map_old_blob.get(make_source_disk_path(old_source))
        list_match = [asset_id for asset_id in list_lonely if old_blob and map_lonely_blob.get(make_source_disk_path(asset_id)) == old_blob]
        if len(list_match) != 1:
            list_match = [asset_id for asset_id in list_lonely if asset_id.rsplit("/", 1)[-1] == old_source.rsplit("/", 1)[-1]]
        if meta is None or len(list_match) != 1:
            list_unattached.append(orphan)
            continue
        target = list_match[0]
        _write(project_root / make_source_disk_path(target + META_EXTENSION), make_meta_text(target, meta[0], meta[2], outputs=meta[3], remaps=meta[4]))   # 옮긴 원본 — 산출물 표 · 리맵도 그대로(이름은 원본 기준이다)
        (project_root / make_source_disk_path(orphan)).unlink()
        list_lonely.remove(target)
        counts["meta-reattached"] += 1

    # ④ 남은 .meta 없는 원본 — 처음 들어온 원본이다.
    for asset_id in list_lonely:
        set_identity(asset_id, create_guid())
        counts["meta-new"] += 1

    print(f"[asset-ids] 고침 — 새 머리 {counts['header-new']} · 되살린 머리 {counts['header-restored']} · 새 .meta {counts['meta-new']} · "
          f"다시 붙인 .meta {counts['meta-reattached']} · 복사본 새 GUID {counts['copy-renewed']}")
    for orphan in list_unattached:
        print(f"  - {make_source_disk_path(orphan)}: 다시 붙일 원본을 하나로 정하지 못했다 — 원본을 지웠으면 .meta 도 지우고, 옮겼으면 그 자리 곁으로 손으로 옮긴다")
    get_dirty_files.cache_clear()   # 방금 쓴 파일은 인덱스와 달라졌다. 옛 상태로 읽으면 고치기 전 블롭을 읽는다
    read_checkout_changes.cache_clear()
    list_left, _ = collect_issues(read_worktree_texts(project_root, list_worktree_ids(project_root), rules), rules)
    for issue in list_left:
        print(f"  - {issue}")
    return len(list_left)


def write_keeping_identity(path: Path, text: str) -> None:
    """생성기가 우리 형식 글을 통째로 다시 쓸 때 — 있던 파일의 머리(정체성)를 새 글에 옮겨 쓴다(C++ `XMLDocument::saveToFile` 과 같은 규칙)."""
    if path.is_file() and read_header(text)[0] == MISSING:
        state, guid = read_header(path.read_text(encoding="utf-8"))
        if state == FOUND:
            text = write_header(text, guid)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8", newline="\n")


IDENTITY_REDIRECT_ELEMENT = "IdentityRedirect"   # C++ `AssetRedirect` 의 정체성 대체 줄


def add_identity_redirect(table_text: str, from_guid: str, to_guid: str) -> str:
    """리다이렉트 표 글에 정체성 대체 줄을 더한 글(같은 옛 GUID 의 줄은 바꾼다). 자기 자신으로면 ValueError. 있던 다른 줄은 글 그대로다."""
    if from_guid == to_guid:
        raise ValueError("자기 자신으로 대신할 수 없다")
    list_line = [line for line in table_text.splitlines() if not (f"<{IDENTITY_REDIRECT_ELEMENT} " in line and f'from="{from_guid}"' in line)]
    if not list_line or list_line[-1].strip() != "</Redirects>":
        raise ValueError("리다이렉트 표의 끝이 </Redirects> 줄이 아니다")
    list_line.insert(len(list_line) - 1, f'\t<{IDENTITY_REDIRECT_ELEMENT} from="{from_guid}" to="{to_guid}" />')
    return "\n".join(list_line) + "\n"


def redirect_identity(project_root: Path, from_id: str, to_id: str) -> str:
    """`--redirect` — 지울 에셋의 도메인 표에 줄을 더하고 그 표의 에셋 id 를 돌려준다."""
    rules = load_rules(project_root)
    _, map_guid = collect_issues(read_worktree_texts(project_root, list_worktree_ids(project_root), rules), rules)
    map_path_to_guid = {asset_id.lower(): guid for guid, asset_id in map_guid.items()}
    for asset_id in (from_id, to_id):
        if asset_id.lower() not in map_path_to_guid:
            raise ValueError(f"'{asset_id}' 는 정체성 색인에 없다")
    table_id = make_redirect_table_id(from_id, rules.list_pack_domain)
    table_path = project_root / CONTENT_FOLDER / table_id
    text = table_path.read_text(encoding="utf-8") if table_path.is_file() else write_header("<Redirects>\n</Redirects>\n", create_guid())
    _write(table_path, add_identity_redirect(text, map_path_to_guid[from_id.lower()], map_path_to_guid[to_id.lower()]))
    return table_id
