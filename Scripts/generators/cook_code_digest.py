"""쿠커 코드의 지문과 셰이더 도구(DXC · Tint) 버전을 C++ 헤더로 씁니다 — 쿠킹 재사용 판단의 입력을 사람이 올리지 않고 산출합니다.

쿠킹은 입력이 그대로면 옛 결과를 재사용합니다. 손으로 올리는 쿠커 번호를 키에 넣으면 형식이나 규칙을 고치고 번호를
잊었을 때 옛 쿠킹본이 배포본에 실립니다(프리팹 형식 2 → 3 에서 실제로 났다). 쿠커 코드의 내용을 키에 넣으면 잊을 번호가 없습니다.

쿠커마다 볼 폴더 · 파일은 `Config/Build/CookCodeInputs.json` 이 정합니다. 없는 경로는 오류입니다(조용히 빠지면 지문이 그 코드를 못 본다).
컴파일 플래그(`cmake/Toolchain`)와 의존 판(`vcpkg.json`)은 소스가 그대로여도 쿠킹 바이트를 바꾸므로 모든 쿠커의 지문에 섞습니다.
리플렉션 · 직렬화 폴더는 넣지 않습니다. 커밋 대부분이 그 폴더를 건드려 씬 · 프리팹 재사용이 0 이었습니다(7 일 310 커밋 중 73 개).
그쪽이 쿠킹본에 닿는 길은 설정 해시인 직렬화 형식 스냅숏(`CookReflectionDigest`: 타입 표 · 기본값 · 형식 판)이 맡습니다. 언리얼의 쿠커별 DDC 판 GUID · 커스텀 버전 자리입니다.
지문은 내용 전부(주석 포함)입니다 — 주석만 고쳐도 그 쿠커는 다시 굽는데, 쿠커가 어떤 변경이 출력에 닿는지 판단하지 않는 쪽이 안전합니다.
테스트(`is_test_path`)는 쿠커 출력에 닿지 않으므로 뺍니다. 줄 끝은 LF 로 맞춰 어느 체크아웃 · OS 에서나 같은 값입니다.
파일마다의 내용 지문은 빌드 트리의 캐시(`--cache`)에서 (mtime, 크기)가 같으면 다시 읽지 않습니다(`file_store.py` — 쿠커끼리 겹치는 파일도 한 번).

임포터(`TextureImport` · `ModelImport` · `HeightfieldImport`)의 지문은 DDC 키에만 들어갑니다 — 어긋남 판정(`import.stamp`)은 그대로 사람이 올리는
`kImporterVersion` 입니다. 텍스처 BC7 은 장당 수 분이라 소스를 고칠 때마다 모두 다시 임포트할 수 없고, DDC 는 어긋난 원본을 임포트하기 전에만 찾으므로
지문이 바뀌어도 임포트가 늘지 않습니다(다른 코드가 쓴 항목을 받지 않을 뿐입니다).

사용법: py -3 -m Scripts cook-code-digest --root <repo> --inputs <json> --vcpkg-status <status> --vcpkg-triplet <트리플릿> --out <path/CookCodeDigest.gen.h> --cache <빌드 트리 안 json>
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
from typing import Sequence

from common.config_file import read_json
from common.project_paths import is_test_path
from common.script_command import Command, ScriptContext  # noqa: E402
from common.file_store import FileDigestCache  # noqa: E402
from generators.generator_output import GeneratorError, make_generated_header, write_generated_file  # noqa: E402
from generators.vcpkg_manifest import read_manifest_ports  # noqa: E402
from generators.vcpkg_status import read_installed_status  # noqa: E402
from common.run_process import ExitCode  # noqa: E402

SOURCE_EXTENSIONS = (".h", ".hpp", ".cpp", ".inl", ".xxx")
# 셰이더 바이트를 내는 도구 꾸러미 — DXC(DXIL · SPIR-V · GL)와 Tint(SPIR-V → WGSL, dawn[tint-tools]). 판이 바뀌면 셰이더 DDC · 쿠킹본이 낡는다.
# 언리얼은 셰이더 형식마다 컴파일러 판(IShaderFormat::GetVersion)을 셰이더 맵 키에 넣는다. FXC(d3dcompiler_47)는 OS 의 것이라 vcpkg 기록에 없다 —
# DXBC 캐시 키가 실린 d3dcompiler 의 내용 해시를 따로 넣는다(ShaderCompilerBackend.cpp getFxcLibraryHash).
LIST_SHADER_TOOL_PACKAGE = ("directx-dxc", "dawn")
#: 출력 바이트를 외부 컴파일러가 내는 쿠커 — 우리 빌드 설정(툴체인 CMake · vcpkg.json)은 키에 넣지 않는다. 도구 판은 `kShaderCompilerVersion`, 인자는 입력 목록의 소스가 든다.
#: (2026-12-27: Vcpkg.cmake 잠금 한 줄을 고쳐 셰이더 캐시가 통째로 낡았다)
SET_EXTERNAL_TOOL_COOKER = frozenset({"ShaderCompiler"})


def _collect_files(repository_root: Path, list_input: Sequence[str]) -> list[str]:
    """입력 경로(폴더 · 파일)의 소스를 저장소 기준 경로 순으로 모읍니다. 없는 경로는 오류입니다."""
    list_path: list[str] = []
    for input_path in list_input:
        absolute_path = repository_root / input_path
        if absolute_path.is_file():
            list_path.append(input_path)
            continue
        if not absolute_path.is_dir():
            raise ValueError(f"cook code input does not exist: {input_path}")
        for dir_path, list_dir_name, list_file_name in os.walk(absolute_path):
            for file_name in list_file_name:
                relative = (Path(dir_path) / file_name).relative_to(repository_root).as_posix()
                if file_name.endswith(SOURCE_EXTENSIONS) and not is_test_path(relative):
                    list_path.append(relative)
    return sorted(set(list_path))


def _collect_build_files(repository_root: Path) -> list[str]:
    """모든 쿠커가 함께 보는 파일 — 툴체인 CMake(컴파일 플래그)와 `vcpkg.json`(의존 판). 없으면 오류입니다."""
    # `Toolchain/Vcpkg` 는 의존을 푸는 방법(잠금 · 캐시)이지 출력 바이트가 아니다 — 의존 판은 `vcpkg.json` 이 든다.
    list_path = [path.relative_to(repository_root).as_posix() for path in (repository_root / "cmake" / "Toolchain").rglob("*.cmake")
                 if "Vcpkg" not in path.relative_to(repository_root / "cmake" / "Toolchain").parts]
    if not list_path or not (repository_root / "vcpkg.json").is_file():
        raise ValueError(f"cook code build inputs do not exist under {repository_root}")
    return sorted(list_path) + ["vcpkg.json"]


def compute_digest(repository_root: Path, name: str, list_input: Sequence[str], cache: FileDigestCache) -> int:
    """경로와 내용 지문(줄 끝은 LF)을 차례로 넣은 SHA-1 의 앞 64 비트입니다. 0 은 "없음" 이라 쓰지 않습니다."""
    list_path = _collect_files(repository_root, list_input) + ([] if name in SET_EXTERNAL_TOOL_COOKER else _collect_build_files(repository_root))
    return int.from_bytes(cache.tree_digest(repository_root, list_path)[:8], "big") or 1


def _read_installed_version(list_paragraph: list[dict[str, str]], package_name: str, status_path: Path) -> str:
    """
    설치 기록의 그 트리플릿 단락(@p list_paragraph)에서 패키지 핵심 단락의 판. 포트 판(`Port-Version`)이 0 이 아니면 `<판>#<포트 판>` 이다(vcpkg 표기) —
    같은 업스트림 판에 패치만 더한 포트도 셰이더 바이트를 바꾼다. 없거나 둘 이상이면 오류입니다.
    """
    list_version = [paragraph["Version"] + (f"#{paragraph['Port-Version']}" if paragraph.get("Port-Version", "0") != "0" else "")
                    for paragraph in list_paragraph if paragraph.get("Package") == package_name and "Feature" not in paragraph]
    if len(list_version) != 1:
        raise ValueError(f"{package_name} 의 설치 기록 단락이 {len(list_version)} 개다(하나여야 한다): {status_path}")
    return list_version[0]


def make_tool_version_text(status_path: Path, triplet: str, manifest_path: Path) -> str:
    """
    셰이더 도구 꾸러미마다 `<이름> <판>` 을 `; ` 로 이은 글입니다. @p triplet 에 깔린 단락만 봅니다. 매니페스트(@p manifest_path)가 그 트리플릿에
    까는 꾸러미가 설치 기록에 없으면 오류이고, 깔지 않는 꾸러미(arm64 리눅스 서버 — 셰이더를 굽지 않는다)는 `<이름> none` 입니다.
    """
    list_paragraph = read_installed_status(status_path, triplet)
    set_port = read_manifest_ports(manifest_path, triplet)
    return "; ".join(f"{name} {_read_installed_version(list_paragraph, name, status_path) if name in set_port else 'none'}"
                     for name in LIST_SHADER_TOOL_PACKAGE)


def make_header_text(map_digest: dict[str, int], compiler_version: str) -> str:
    list_row = [f'        {{ "{name}", 0x{value:016x}ull }},\n' for name, value in sorted(map_digest.items())]
    return make_generated_header(
        "cook_code_digest", "쿠커별 입력 목록(--inputs) · vcpkg 설치 기록",
        "\nnamespace sw::cookcode\n{\n"
        f'    inline constexpr const utf8* kShaderCompilerVersion = "{compiler_version}";\n\n'
        "    inline constexpr CookCodeDigestRow kArrRow[] = {\n"
        + "".join(list_row)
        + "    };\n"
        "} // namespace sw::cookcode\n")


class CookCodeDigestCommand(Command):
    name = "cook-code-digest"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("--root", required=True, help="저장소 루트")
        parser.add_argument("--inputs", required=True, help="쿠커별 입력 경로 JSON")
        parser.add_argument("--vcpkg-status", required=True, help="vcpkg 설치 기록(<installed>/vcpkg/status)")
        parser.add_argument("--vcpkg-triplet", required=True, help="쿠킹하는 쪽의 vcpkg 트리플릿 — 설치 기록에서 이 트리플릿 단락만 읽는다")
        parser.add_argument("--out", required=True, help="쓸 헤더 경로")
        parser.add_argument("--cache", required=True, help="파일 지문 캐시(빌드 트리 안 JSON)")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        repository_root = Path(os.path.normpath(Path(args.root).absolute()))
        try:
            map_input: dict[str, list[str]] = read_json(Path(args.inputs))
            cache = FileDigestCache(Path(args.cache))
            map_digest = {name: compute_digest(repository_root, name, list_input, cache) for name, list_input in map_input.items()}
            cache.save()
            compiler_version = make_tool_version_text(Path(args.vcpkg_status), args.vcpkg_triplet, repository_root / "vcpkg.json")
        except (OSError, ValueError, TypeError, AttributeError) as error:
            raise GeneratorError(Path(args.inputs), f"쿡 코드 입력을 읽지 못했다({error})") from error
        # 빌드마다 도는 단계라 바뀐 때만 한 줄 찍는다. 내용이 같으면 파일을 다시 쓰지 않아 Ninja 의 restat 이 그 뒤를 멈춘다.
        write_generated_file(Path(args.out), make_header_text(map_digest, compiler_version), tag="CookCodeDigest", newline="\n", report_unchanged=False)
        return ExitCode.PASSED

