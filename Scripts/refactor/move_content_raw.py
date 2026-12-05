"""
임포트 원본을 Content 의 `<종류>_raw/` 폴더에서 최상위 `Content_Raw/` 의 같은 상대 경로로 한 번에 옮긴다. 일회용 이전이고 통합 담당이 main 에서 한 번 돌린다.

  py -3 -m Scripts move-content-raw --dry-run   # 대응표 수 · 고칠 glTF URI 수만 찍는다(아무것도 바꾸지 않는다)
  py -3 -m Scripts move-content-raw             # 옮긴다. 커밋은 하지 않는다

`Content/<도메인>/[<소유자>/]<종류>_raw/<경로>` → `Content_Raw/<도메인>/[<소유자>/]<종류>/<경로>`(에셋 id `raw/…`). 차례에 뜻이 있다:
  1. 규칙 전환 패치(곁의 `content_raw_switch.patch`)를 적용한다. 규칙 데이터(AssetIdentity.json `_sourceFolder` → `_packedSourceFolder`) · 파이썬 배치(`ImportedFolder`) ·
     배치 린트 표 · `.gitattributes`(LFS · `-text`) · `.gitignore`(스탬프)가 함께 바뀐다. LFS 패턴이 새 자리를 먼저 덮어야 옮긴 파일이 수정됨으로 보이지 않는다.
  2. 짝 없는 `rigs_raw/`(임포터 · 소비처 · 생성기 없음)를 지운다. git 이력에는 남는다.
  3. `<종류>_raw` 폴더마다 move-asset 한 쌍(`<…>/<종류>_raw` → `raw/<…>/<종류>`)으로 옮긴다. 참조 칸 · 코드 리터럴도 함께 고치고, 폴더째 옮기므로 무시된 스탬프도 새 자리로 간다.
  4. 옮긴 glTF 본문의 상대 URI(`../../textures_raw/…`)에서 `<종류>_raw` 마디를 `<종류>` 로 바꾼다. 바이트는 그 마디 밖을 건드리지 않는다.
     URI 마다 옛 자리에서 푼 대상이 대응표로 옮긴 자리와 같은지 본다(다르면 실패).
끝나면 `py -3 -m Scripts asset-ids` · `py -3 -m Scripts lint` 로 보고 한 커밋으로 남긴다. 산출물은 `App --import-*` 로 다시 짓는다(모델은 glTF 해시가 바뀌어 한 번 다시 임포트된다).
`voice/`(팩에 담는 음성 원본)는 `_raw` 가 아니라 그대로 둔다.
"""

from __future__ import annotations

import argparse
import posixpath
import re
from pathlib import Path
from urllib.parse import unquote

from common.command import Command, ScriptContext
from common.exit_code import ExitCode
from common.git import list_tracked_files, run_git
from assets.asset_guid import CONTENT_FOLDER, CONTENT_RAW_FOLDER, find_asset_id, make_import_source_id, make_source_disk_path
from assets.asset_reference_scan import load_config, find_working_tree_reference_problems
from refactor.move_asset import move_one

SWITCH_PATCH = Path(__file__).with_name("content_raw_switch.patch")
RAW_SUFFIX = "_raw"
DROPPED_KINDS = ("rigs",)   # 임포터도 소비처도 없는 원본 종류 — 옮기지 않고 지운다
GLTF_URI = re.compile(r'("uri"\s*:\s*")([^"]*)(")')
RAW_SEGMENT = re.compile(r"(?:(?<=/)|^)([a-z0-9]+)_raw(?=/)")


def find_raw_folder(relative_path: str) -> tuple[str, str] | None:
    """`Content/<…>/<종류>_raw/<경로>` 의 (`<…>/<종류>_raw` 에셋 id, 종류). 첫 `_raw` 마디만 본다. 아니면 None."""
    asset_id = find_asset_id(relative_path)
    if asset_id is None or not relative_path.startswith(CONTENT_FOLDER + "/"):
        return None
    parts = asset_id.split("/")
    for index, part in enumerate(parts[:-1]):
        if part.endswith(RAW_SUFFIX) and len(part) > len(RAW_SUFFIX) and index > 0:
            return "/".join(parts[:index + 1]), part[:-len(RAW_SUFFIX)]
    return None


def make_target_id(raw_folder_id: str, kind: str) -> str:
    """`<…>/<종류>_raw` → `raw/<…>/<종류>` — 같은 상대 경로의 원본 도메인 자리."""
    return make_import_source_id(f"{raw_folder_id.rsplit('/', 1)[0]}/{kind}")


def map_moves(list_tracked: list[str]) -> tuple[dict[str, str], dict[str, list[str]], list[str]]:
    """(옛 폴더 id → 새 폴더 id, 옛 폴더 id → 그 아래 추적 파일, 지울 파일). 저장소 기준 경로를 받는다."""
    map_folder: dict[str, str] = {}
    map_file: dict[str, list[str]] = {}
    list_drop: list[str] = []
    for path in list_tracked:
        found = find_raw_folder(path)
        if found is None:
            continue
        folder_id, kind = found
        if kind in DROPPED_KINDS:
            list_drop.append(path)
            continue
        map_folder[folder_id] = make_target_id(folder_id, kind)
        map_file.setdefault(folder_id, []).append(path)
    return map_folder, map_file, list_drop


def move_path(relative_path: str, map_folder: dict[str, str]) -> str:
    """옛 저장소 경로가 옮긴 뒤 놓일 저장소 경로(옮기지 않는 파일은 그대로)."""
    found = find_raw_folder(relative_path)
    if found is None or found[0] not in map_folder:
        return relative_path
    asset_id = find_asset_id(relative_path) or ""
    return make_source_disk_path(map_folder[found[0]] + asset_id[len(found[0]):])


def rewrite_gltf_uri_list(text: str, old_path: str, new_path: str, map_folder: dict[str, str]) -> tuple[str, int, list[str]]:
    """glTF 본문의 상대 URI 가운데 `<종류>_raw` 마디를 `<종류>` 로. (새 글, 바꾼 URI 수, 대상이 어긋난 URI 들)."""
    count = 0
    list_wrong: list[str] = []

    def replace(match: re.Match[str]) -> str:
        nonlocal count
        uri = match.group(2)
        if ":" in uri or not RAW_SEGMENT.search(uri):
            return match.group(0)   # data: URI · 같은 폴더 안 파일
        rewritten = RAW_SEGMENT.sub(r"\1", uri)
        expected = move_path(posixpath.normpath(posixpath.join(posixpath.dirname(old_path), unquote(uri))), map_folder)
        if posixpath.normpath(posixpath.join(posixpath.dirname(new_path), unquote(rewritten))) != expected:
            list_wrong.append(f"{old_path}: '{uri}' → '{rewritten}' 가 {expected} 를 가리키지 않는다")
        count += 1
        return match.group(1) + rewritten + match.group(3)

    return GLTF_URI.sub(replace, text), count, list_wrong


def self_check() -> None:
    assert find_raw_folder("Content/game/p/arena/textures_raw/a/b.png") == ("game/p/arena/textures_raw", "textures")
    assert find_raw_folder("Content/engine/sounds/a.ogg") is None and find_raw_folder("Content/models_raw/a.glb") is None
    assert make_target_id("game/p/arena/textures_raw", "textures") == "raw/game/p/arena/textures"
    map_folder = {"raw/common/models": "raw/common/models", "raw/common/textures": "raw/common/textures"}
    assert move_path("Content_Raw/common/textures/q/a.png", map_folder) == "Content_Raw/common/textures/q/a.png"
    text = '{"images":[{"uri":"../../textures_raw/q/a.png"},{"uri":"a.bin"},{"uri":"data:x/y;base64,AA"}]}'
    rewritten, count, list_wrong = rewrite_gltf_uri_list(text, "Content_Raw/common/models/q/a.gltf", "Content_Raw/common/models/q/a.gltf", map_folder)
    assert (rewritten, count, list_wrong) == (text.replace("textures_raw", "textures"), 1, []), (rewritten, count, list_wrong)


class MoveContentRawCommand(Command):
    name = "move-content-raw"
    help = "Content 의 <종류>_raw 원본을 Content_Raw 의 같은 상대 경로로 옮긴다(일회용 이전 — 규칙 전환 패치 · rigs_raw 지우기 · glTF URI 까지)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--dry-run", action="store_true", help="대응표 수와 고칠 glTF URI 수만 찍는다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        self_check()
        root = context.root
        if (root / CONTENT_RAW_FOLDER).exists():
            print(f"[move-content-raw] {CONTENT_RAW_FOLDER}/ 가 이미 있다 — 이전은 한 번만 돈다")
            return ExitCode.USAGE_ERROR
        list_tracked = list_tracked_files(root, CONTENT_FOLDER)
        map_folder, map_file, list_drop = map_moves(list_tracked)
        moved_count = sum(len(list_path) for list_path in map_file.values())
        list_gltf = [path for list_path in map_file.values() for path in list_path if path.endswith(".gltf")]
        uri_count, list_wrong = 0, []
        for path in list_gltf:
            _, count, wrong = rewrite_gltf_uri_list((root / path).read_bytes().decode("utf-8", "surrogateescape"), path, move_path(path, map_folder), map_folder)
            uri_count += count
            list_wrong += wrong
        for old_id, new_id in sorted(map_folder.items()):
            print(f"  {CONTENT_FOLDER}/{old_id} -> {make_source_disk_path(new_id)}: {len(map_file[old_id])}")
        print(f"[move-content-raw] 폴더 {len(map_folder)} 개 · 옮길 파일 {moved_count} 개 · 지울 파일 {len(list_drop)} 개(합 {moved_count + len(list_drop)}) · "
              f"glTF {len(list_gltf)} 개의 URI {uri_count} 곳")
        for wrong in list_wrong:
            print(f"  - {wrong}")
        if list_wrong:
            return ExitCode.FAILURE
        if args.dry_run:
            print("[move-content-raw] dry run — 아무것도 바꾸지 않았다")
            return ExitCode.PASSED

        result = run_git(["apply", "--index", str(SWITCH_PATCH)], cwd=root)
        if not result.succeeded:
            print(f"[move-content-raw] 규칙 전환 패치를 적용하지 못했다 — 아무것도 옮기지 않았다: {result.stderr.strip()}")
            return ExitCode.FAILURE
        if list_drop:
            removed = run_git(["rm", "-q", "--", *list_drop], cwd=root)
            if not removed.succeeded:
                raise RuntimeError(f"git rm 실패: {removed.stderr.strip()}")
        # 패치가 배치 모듈(asset_guid 의 규칙 읽기)을 바꿨다. 이 프로세스가 이미 읽은 옛 판으로는 새 규칙 데이터를 읽지 못하므로 다시 읽는다.
        import importlib
        import assets.asset_guid
        import assets.asset_reference_scan
        import refactor.move_asset
        for module in (assets.asset_guid, assets.asset_reference_scan, refactor.move_asset):
            importlib.reload(module)
        config = assets.asset_reference_scan.load_config(root)
        for old_id, new_id in sorted(map_folder.items()):
            exit_code = refactor.move_asset.move_one(root, config, old_id, new_id, dry_run=False, resume=False)
            if exit_code != ExitCode.PASSED:
                return exit_code
        for path in list_gltf:
            new_path = move_path(path, map_folder)
            data = (root / new_path).read_bytes()
            rewritten, _, _ = rewrite_gltf_uri_list(data.decode("utf-8", "surrogateescape"), path, new_path, map_folder)
            (root / new_path).write_bytes(rewritten.encode("utf-8", "surrogateescape"))
        added = run_git(["add", "--", *[move_path(path, map_folder) for path in list_gltf]], cwd=root) if list_gltf else None
        if added is not None and not added.succeeded:
            raise RuntimeError(f"git add 실패: {added.stderr.strip()}")
        for path in sorted({posixpath.dirname(path) for path in list_drop}, key=len, reverse=True):
            folder = root / path
            if folder.is_dir() and not any(file.name not in ("import.stamp",) for file in folder.iterdir()):
                for file in folder.iterdir():
                    file.unlink()
                folder.rmdir()
        list_problem = find_working_tree_reference_problems(root)
        for problem in list_problem:
            print(f"  - {problem}")
        print(f"[move-content-raw] 옮겼다 — 끊어진 참조 {len(list_problem)} 건. 다음: py -3 -m Scripts asset-ids · lint 뒤 한 커밋, App --import-textures · --import-models · --import-heightfields")
        return ExitCode.FAILURE if list_problem else ExitCode.PASSED
