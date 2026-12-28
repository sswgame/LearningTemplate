"""
Scripts/generators/third_party_notices.py

vcpkg 설치 기록 · 매니페스트 읽기와, 그것으로 모으는 서드파티 라이선스 고지(`third-party-notices`). 쿠커 도구 판(`build_steps.py` 의 `cook-code-digest`)도 같은 읽기를 쓴다.
"""

from __future__ import annotations

import argparse
import json
import re
from pathlib import Path
from typing import Sequence

from common.run_process import ExitCode
from common.script_command import Command, ScriptContext
from generators.generator_output import GeneratorError, write_generated_file


# ------------------------------------------------------------------------------
# vcpkg 설치 기록(`<installed>/vcpkg/status`)을 읽는 한 곳 — 쿠커 도구 판(`cook_code_digest`)과 서드파티 고지(`third_party_notices`)가 같은 단락 규칙으로 읽는다(`read_installed_status`).
#
# 기록은 데비안 dpkg status 꼴이다. 빈 줄로 나뉜 단락 하나가 포트의 핵심이나 기능 하나(`Feature:` 칸)이고, 한 파일에 트리플릿 여럿(`Architecture:`)과
# 지운 판(`Status: … not-installed`)이 함께 남는다. 트리플릿과 설치 상태로 거르지 않으면 다른 트리플릿 · 지운 판의 줄을 읽는다.
# ------------------------------------------------------------------------------
def read_installed_status(status_path: Path, triplet: str) -> list[dict[str, str]]:
    """@p triplet 에 깔린 단락(핵심 · 기능)마다 칸 이름 → 값. 다른 트리플릿 · 지운 판(`not-installed`)의 단락은 뺀다. 이어지는 줄(앞이 공백)은 읽지 않는다."""
    paragraphs: list[dict[str, str]] = []
    for paragraph in status_path.read_text(encoding="utf-8").replace("\r\n", "\n").split("\n\n"):
        field_map: dict[str, str] = {}
        for line in paragraph.split("\n"):
            if ": " in line and line[0] != " ":
                key, value = line.split(": ", 1)
                field_map[key] = value
        # 깔린 상태는 `install ok installed` 다. `purge ok not-installed` 는 `-installed` 로 끝나 공백 붙은 끝말과 갈린다.
        if field_map.get("Architecture") == triplet and field_map.get("Status", "").endswith(" installed"):
            paragraphs.append(field_map)
    return paragraphs


# ------------------------------------------------------------------------------
# vcpkg 매니페스트(`vcpkg.json`)의 의존을 트리플릿으로 거르는 한 곳 — 서드파티 고지(`third_party_notices`)와 쿠커 도구 판(`cook_code_digest`)이 함께 읽는다.
# ------------------------------------------------------------------------------
#: 플랫폼 식의 낱말 → 트리플릿에서 참인지. vcpkg 의 플랫폼 식(`windows & !uwp`, `!linux`, `linux & x64`)에 쓰이는 것만.
MAP_TRIPLET_WORD_TEST = {
    "windows": lambda triplet: "windows" in triplet,
    "linux": lambda triplet: "linux" in triplet,
    "osx": lambda triplet: "osx" in triplet,
    "uwp": lambda triplet: "uwp" in triplet,
    "android": lambda triplet: "android" in triplet,
    "emscripten": lambda triplet: "emscripten" in triplet,
    "x64": lambda triplet: triplet.startswith("x64"),
    "x86": lambda triplet: triplet.startswith("x86"),
    "arm64": lambda triplet: triplet.startswith("arm64"),
    "static": lambda triplet: "static" in triplet,
    "native": lambda triplet: False,
}


def _evaluate_platform(expression: str, triplet: str) -> bool:
    """vcpkg 플랫폼 식(`!` · `&` · `|` · `,` · 괄호)을 @p triplet 으로 풉니다. 모르는 낱말은 거짓입니다."""
    token_list = re.findall(r"[A-Za-z0-9_-]+|[!&|,()]", expression)
    position = [0]

    def _peek() -> str:
        return token_list[position[0]] if position[0] < len(token_list) else ""

    def _take() -> str:
        token = _peek()
        position[0] += 1
        return token

    def _parse_primary() -> bool:
        token = _take()
        if token == "!":
            return not _parse_primary()
        if token == "(":
            value = _parse_or()
            _take()   # ")"
            return value
        test = MAP_TRIPLET_WORD_TEST.get(token)
        return test(triplet) if test is not None else False

    def _parse_and() -> bool:
        value = _parse_primary()
        while _peek() == "&":
            _take()
            value = _parse_primary() and value
        return value

    def _parse_or() -> bool:
        value = _parse_and()
        while _peek() in ("|", ","):
            _take()
            value = _parse_and() or value
        return value

    return _parse_or() if token_list else True


def read_manifest_ports(manifest_path: str | Path, triplet: str, feature_list: Sequence[str] = ()) -> set[str]:
    """매니페스트의 직접 의존과 켠 선택 기능(@p feature_list — `VCPKG_MANIFEST_FEATURES`)의 의존 가운데 이 트리플릿에 해당하는 포트 이름입니다.

    켠 기능의 포트도 배포물에 들어간다(복합 문자) — 직접 의존만 보면 고지에서 빠진다. 매니페스트에 없는 기능 이름은 오류다.
    """
    with open(manifest_path, "r", encoding="utf-8") as handle:
        manifest = json.load(handle)
    feature_map = manifest.get("features", {})   # features 는 vcpkg 형식의 선택 칸(선택 기능이 없는 매니페스트에는 없다)
    dependency_list = list(manifest["dependencies"])
    for feature in feature_list:
        if feature not in feature_map:
            raise KeyError(f"vcpkg manifest has no feature '{feature}': {manifest_path}")
        dependency_list += feature_map[feature]["dependencies"]
    port_set: set[str] = set()
    for dependency in dependency_list:
        if isinstance(dependency, str):
            port_set.add(dependency)
        elif _evaluate_platform(dependency.get("platform") or "", triplet):   # platform 은 vcpkg 형식의 선택 칸(없으면 모든 플랫폼)
            port_set.add(dependency["name"])
    return port_set


# ------------------------------------------------------------------------------
# 서드파티 라이선스 고지(`ThirdPartyNoticesCommand`)
# ------------------------------------------------------------------------------
#: 포트를 짓는 데만 쓰는 vcpkg 도우미 포트의 이름 접두입니다 — 산출물에 들어가지 않는다.
BUILD_HELPER_PREFIX = "vcpkg-"
#: 고지 머리에 넣는 개발 빌드 안내입니다. Tracy 는 Shipping 에 들어가지 않지만 개발 빌드(TracyClient.dll)를 줄 때 고지가 필요하다.
LIST_PREFACE_LINE = (
    "Third-party software notices",
    "",
    "This program uses the third-party libraries listed below. Each section is the license text that the library ships with",
    "(collected from the vcpkg installed tree). Libraries used only by development builds (editor, profiler, shader compiler)",
    "are listed as well. The credits of the shipped content (fonts, textures, models, audio) follow the libraries.",
    "",
    "Tracy Profiler (https://github.com/wolfpld/tracy) is linked only into development builds (TracyClient). It is licensed",
    "under the 3-clause BSD license - see the 'tracy' section below.",
)
SECTION_RULE = "=" * 100
#: 저장소에 원문 그대로 둔 코드의 라이선스 파일 이름입니다(`ThirdParty/<이름>/LICENSE.md`).
VENDORED_LICENSE_FILE_NAME = "LICENSE.md"
#: 배포 콘텐츠의 출처 문서 자리입니다(도메인은 `Content/<도메인>` 이나 `Content/<묶음>/<도메인>` 이다). `dev/` 는 배포물에 들어가지 않아 뺀다.
LIST_CONTENT_CREDITS_PATTERN = ("*/resource/credits.md", "*/*/resource/credits.md")

def _read_status_depends(status_path: Path, triplet: str) -> dict[str, list[str]]:
    """`vcpkg/status` 에서 이 트리플릿에 깔린 포트마다 의존 이름(핵심 + 깔린 기능 전부)을 모읍니다."""
    depends_map: dict[str, list[str]] = {}
    for field_map in read_installed_status(status_path, triplet):
        depends = depends_map.setdefault(field_map["Package"], [])
        # 의존이 없는 포트에는 Depends 줄이 없다.
        for item in (field_map["Depends"].split(",") if "Depends" in field_map else []):
            name = re.split(r"[\[:\s(]", item.strip(), maxsplit=1)[0]
            if name:
                depends.append(name)
    return depends_map


def _collect_ports(set_root: set[str], depends_map: dict[str, list[str]]) -> list[str]:
    """직접 의존에서 시작해 깔린 의존을 따라 닫은 포트 이름을 정렬해 돌려줍니다."""
    visited_set: set[str] = set()
    pending_list = sorted(set_root)
    while pending_list:
        name = pending_list.pop()
        if name in visited_set or name not in depends_map:
            continue
        visited_set.add(name)
        pending_list.extend(depends_map[name])
    return sorted(name for name in visited_set if name.startswith(BUILD_HELPER_PREFIX) is False)


def _collect_vendored_licenses(vendored_root: str | None) -> list[tuple[str, Path]]:
    """`<vendored_root>/<이름>/LICENSE.md` 가 있는 폴더마다 (이름, 라이선스 경로)입니다. 이름 순서입니다."""
    if vendored_root is None or Path(vendored_root).is_dir() is False:
        return []
    vendored_list: list[tuple[str, Path]] = []
    for name in sorted(path.name for path in Path(vendored_root).iterdir()):
        license_path = Path(vendored_root) / name / VENDORED_LICENSE_FILE_NAME
        if license_path.is_file():
            vendored_list.append((name, license_path))
    return vendored_list


def collect_content_credits(content_root: Path) -> list[tuple[str, Path]]:
    """배포 콘텐츠 도메인마다 (도메인 id, 출처 문서 경로)입니다. 이름 순서입니다. 하나도 없으면 경로가 틀린 것이라 멈춥니다."""
    credits_list = sorted((path.parent.parent.relative_to(content_root).as_posix(), path) for pattern in LIST_CONTENT_CREDITS_PATTERN for path in content_root.glob(pattern))
    if not credits_list:
        raise GeneratorError(content_root, "콘텐츠 출처 문서(resource/credits.md)가 없다")
    return credits_list


def make_notice_text(ports: list[str], share_root: Path, vendored_list: Sequence[tuple[str, Path]] = (), content_credits: Sequence[tuple[str, Path]] = ()) -> str:
    """포트마다 절 하나(이름 + copyright 전문)를 이어 붙이고, 저장소에 둔 코드의 라이선스와 콘텐츠 출처 문서를 뒤에 붙입니다. copyright 가 없는 포트는 그 사실을 적습니다."""
    line_list = list(LIST_PREFACE_LINE)
    line_list += ["", "Included: " + ", ".join(list(ports) + [name for name, _ in vendored_list]), ""]
    for port in ports:
        line_list += [SECTION_RULE, port, SECTION_RULE, ""]
        copyright_path = share_root / port / "copyright"
        if copyright_path.is_file():
            with open(copyright_path, "r", encoding="utf-8", errors="replace") as handle:
                line_list.append(handle.read().replace("\r\n", "\n").rstrip("\n"))
        else:
            line_list.append("(no license file was installed for this port)")
        line_list.append("")
    repositories = [(f"{name} (source kept in ThirdParty/{name})", path) for name, path in vendored_list]
    repositories += [(f"Content credits: {domain}", path) for domain, path in content_credits]
    for title, license_path in repositories:
        line_list += [SECTION_RULE, title, SECTION_RULE, ""]
        with open(license_path, "r", encoding="utf-8", errors="replace") as handle:
            line_list.append(handle.read().replace("\r\n", "\n").rstrip("\n"))
        line_list.append("")
    return "\n".join(line_list) + "\n"


class ThirdPartyNoticesCommand(Command):
    """
    서드파티 라이선스 고지(`THIRD_PARTY_NOTICES.txt`)를 vcpkg 설치 트리의 `share/<포트>/copyright` 에서 모아 씁니다.

    배포물(Bin · Shipping 패키지)에 함께 놓는 고지 파일입니다. 대상은 이 매니페스트(`vcpkg.json`)가 끌어오는 포트 전부입니다 —
    설치 트리는 워크트리끼리 나눠 쓰므로 트리에 깔린 모든 포트가 아니라, 매니페스트 의존(플랫폼 식을 이 트리플릿으로 푼 것)에서
    `vcpkg/status` 의 `Depends` 를 따라 닫은 집합만 넣습니다. 포트를 짓는 데만 쓰는 도우미(`vcpkg-*`)는 배포물에 들어가지 않아 뺍니다.
    개발 빌드에만 들어가는 라이브러리(ImGui · DXC · Tracy 등)도 넣습니다 — 개발 빌드를 남에게 줄 때도 같은 고지가 필요하다.
    저장소에 원문 그대로 둔 코드(`ThirdParty/<이름>/LICENSE.md` 가 있는 폴더 — RenderDoc in-app API 헤더)는 `--vendored-root` 로 받아 뒤에 붙입니다.
    배포 콘텐츠의 출처 문서(`Content/<도메인>/resource/credits.md` — OFL 글꼴 · MIT 에셋의 라이선스 전문이 든 곳)는 `--content-root` 로 받아 그 뒤에 붙입니다.
    팩에는 참조가 닿는 에셋만 들어가 출처 문서가 배포물에 실리는 길이 이 파일뿐이다.

    내용이 같으면 파일을 다시 쓰지 않습니다(빌드가 다시 돌지 않게).

    사용법: py -3 -m Scripts third-party-notices --manifest vcpkg.json --installed build/vcpkg_installed
            --triplet x64-windows --out build/Ninja-Debug/Bin/THIRD_PARTY_NOTICES.txt [--vendored-root ThirdParty] [--content-root Content] [--features complex-text]
    """

    name = "third-party-notices"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--manifest", required=True, help="vcpkg.json 경로")
        parser.add_argument("--installed", required=True, help="vcpkg 설치 루트(VCPKG_INSTALLED_DIR)")
        parser.add_argument("--triplet", required=True, help="대상 트리플릿(VCPKG_TARGET_TRIPLET)")
        parser.add_argument("--out", required=True, help="쓸 고지 파일 경로")
        parser.add_argument("--vendored-root", default=None, help="저장소에 둔 서드파티 코드 폴더(하위 폴더의 LICENSE.md 를 붙인다)")
        parser.add_argument("--content-root", default=None, help="콘텐츠 폴더(도메인마다 resource/credits.md 를 붙인다)")
        parser.add_argument("--features", default="", help="켠 매니페스트 기능(VCPKG_MANIFEST_FEATURES, 쉼표로 가름) — 그 기능의 포트도 넣는다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        status_path = Path(args.installed) / "vcpkg" / "status"
        if status_path.is_file() is False:
            raise GeneratorError(status_path, "vcpkg 상태 파일이 없다")
        depends_map = _read_status_depends(status_path, args.triplet)
        feature_list = [feature for feature in args.features.split(",") if feature]
        ports = _collect_ports(read_manifest_ports(args.manifest, args.triplet, feature_list), depends_map)
        vendored_list = _collect_vendored_licenses(args.vendored_root)
        content_credits = collect_content_credits(Path(args.content_root)) if args.content_root is not None else []
        text = make_notice_text(ports, Path(args.installed) / args.triplet / "share", vendored_list, content_credits)
        write_generated_file(Path(args.out), text, tag="ThirdPartyNotices", summary=f"{len(ports) + len(vendored_list)} libraries, {len(content_credits)} content credits", newline="\n", report_unchanged=False)
        return ExitCode.PASSED
