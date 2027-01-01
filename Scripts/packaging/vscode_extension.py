"""
저장소의 VS Code 확장(`Tools/vscode-extension`)의 컴파일 · 테스트 · 패키징 · 설치. Node.js 와 npm 이 있어야 한다(TypeScript 컴파일).

  py -3 -m Scripts vscode-extension test                 # 단위 테스트(node:test, Tests/ 아래 *Test.ts)
  py -3 -m Scripts vscode-extension test --clangd        # + 실제 clangd 를 띄우는 테스트(Clangd/ 폴더. clangd 가 없으면 진다)
  py -3 -m Scripts vscode-extension test --integration   # + 격리된 VS Code 확장 호스트 통합 테스트
  py -3 -m Scripts vscode-extension package              # 테스트 뒤 dist/<이름>-<판>.vsix
  py -3 -m Scripts vscode-extension install              # 테스트 · 패키징 뒤 지금 VS Code 에 설치

VSIX 는 파이썬이 직접 쓴다(vsce 를 쓰지 않는다). 담을 것은 package.json 의 `files`(폴더 · 파일 이름)와 package.json 이고 README.md 는 있으면 담는다.

통합 테스트는 `Tests/Integration/<기능>Cases.ts` 마다 창을 하나 띄운다. 작업 폴더는 `Tests/Integration/Fixture/` 사본이고,
함께 띄울 사용자 확장은 `Tests/Integration/RequiredExtensions.json`(기능 이름 → 확장 폴더 이름 접두사 배열, 없는 기능은 없음)이 정한다.

VS Code 위치는 `--code <Code.exe>` · 환경 변수 `VSCODE_EXECUTABLE` · 흔한 설치 경로 · PATH 의 `code` 순으로 찾는다. 통합 테스트와 설치만 쓴다.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import tempfile
import time
import zipfile
from pathlib import Path
from xml.sax.saxutils import escape

from common.command_output import Problem, format_duration, output
from common.script_command import Command, CommandError, ScriptContext
from common.run_process import ExitCode, run_process
from common.host_platform import is_windows_host

EXTENSION_FOLDER = Path("Tools/vscode-extension")
#: 하나로 합치기 전의 확장 id. 남아 있으면 같은 명령을 두 확장이 등록해 새 확장이 켜지지 못하므로 설치가 먼저 지운다.
LIST_REPLACED_EXTENSION_ID = ("sw-engine.asset-guid", "sw.clangd-assist", "sw-engine.comment-fold", "sw-engine.launch-args", "sw-engine.shader-assist")
#: 통합 테스트 창 하나의 시한.
HOST_TEST_TIMEOUT_SECONDS = 180
MAP_CONTENT_TYPE = {
    ".css": "text/css",
    ".html": "text/html",
    ".js": "application/javascript",
    ".json": "application/json",
    ".md": "text/markdown",
    ".svg": "image/svg+xml",
    ".png": "image/png",
    ".vsixmanifest": "text/xml",
}


def find_code_executable(explicit_path: str | None) -> Path:
    """VS Code 실행 파일(Electron). 없으면 멈춘다."""
    list_candidate: list[Path] = []
    if explicit_path:
        list_candidate.append(Path(explicit_path))
    if os.environ.get("VSCODE_EXECUTABLE"):
        list_candidate.append(Path(os.environ["VSCODE_EXECUTABLE"]))
    if is_windows_host():
        local_app_data = os.environ.get("LOCALAPPDATA")
        for base in (Path(local_app_data) / "Programs" if local_app_data else None, os.environ.get("ProgramFiles"), os.environ.get("ProgramFiles(x86)")):
            if base:
                list_candidate.append(Path(base) / "Microsoft VS Code" / "Code.exe")
    else:
        list_candidate += [Path("/usr/share/code/code"), Path("/usr/lib/code/code"), Path("/opt/visual-studio-code/code"), Path("/snap/code/current/usr/share/code/code")]
    launcher = shutil.which("code")
    if launcher:
        launcher_path = Path(launcher).resolve()
        list_candidate += [launcher_path.parent.parent / "Code.exe", launcher_path.parent.parent / "code"]
    for candidate in list_candidate:
        if candidate.is_file():
            return candidate
    raise CommandError("VS Code 실행 파일을 찾지 못했다 — --code <Code.exe 경로> 를 주거나 VSCODE_EXECUTABLE 을 둔다")


def _make_clean_environment() -> dict[str, str]:
    """부모 VS Code 가 물려준 변수(`ELECTRON_RUN_AS_NODE` · `VSCODE_*`)를 뺀 환경.

    VS Code 터미널 · 확장에서 이 명령을 돌리면 이 변수들이 남아, 띄운 VS Code 가 창 대신 Node 로 돌거나(종료 코드 9) 부모 창의 IPC 에 붙는다.
    """
    return {key: value for key, value in os.environ.items() if key != "ELECTRON_RUN_AS_NODE" and not key.startswith("VSCODE_")}


def _read_package_json(extension_root: Path) -> dict:
    package_path = extension_root / "package.json"
    if not package_path.is_file():
        raise CommandError(f"확장 폴더가 아니다(package.json 없음): {extension_root}")
    return json.loads(package_path.read_text(encoding="utf-8"))


def compile_extension(extension_root: Path) -> None:
    """npm 의존을 맞추고 TypeScript 를 `out/` 에 짓는다. 지면 멈춘다. `out/` 은 늘 비우고 짓는다 — 지운 소스의 옛 결과가 남으면 그 테스트가 계속 돈다."""
    npm = shutil.which("npm")
    if npm is None:
        raise CommandError("npm 을 찾지 못했다 — Node.js 를 설치한다(https://nodejs.org)")
    installed_lock = extension_root / "node_modules" / ".package-lock.json"   # npm 이 설치를 끝낼 때 쓴다
    if not installed_lock.is_file() or installed_lock.stat().st_mtime < (extension_root / "package-lock.json").stat().st_mtime:
        if not output.run_child([npm, "ci", "--no-audit", "--no-fund"], cwd=extension_root).succeeded:
            raise CommandError("npm ci 가 졌다")
    if (extension_root / "out").exists():
        shutil.rmtree(extension_root / "out")
    if not output.run_child([npm, "run", "--silent", "compile"], cwd=extension_root).succeeded:
        raise CommandError("확장 컴파일이 졌다")


def run_unit_tests(extension_root: Path, *, with_clangd: bool = False) -> bool:
    """지은 `out/Tests` 의 `*Test.js` 를 돌린다. 실제 clangd 를 띄우는 것(`Clangd/` 폴더)은 @p with_clangd 일 때만. 테스트가 하나도 없으면 진다."""
    list_test = [path for path in sorted((extension_root / "out" / "Tests").rglob("*Test.js")) if with_clangd or "Clangd" not in path.relative_to(extension_root).parts]
    if not list_test:
        output.problem(Problem(f"{extension_root} 에 out/Tests/**/*Test.js 가 없다"))
        return False
    output.detail(f"[unit] {extension_root.name}: {len(list_test)} 파일")
    return output.run_child(["node", "--test", *list_test], cwd=extension_root).succeeded


def find_required_extensions(integration_root: Path, case_name: str) -> list[Path] | None:
    """`RequiredExtensions.json` 에 적힌 그 기능의 접두사마다 사용자 확장 폴더에서 가장 높은 판. 하나라도 없으면 None.

    LaunchArgs 는 CMake Tools 의 설정(`cmake.debugConfig`)이 등록돼야, CommentFold 는 접기 범위를 내는 다른 확장이 없어야 통합 테스트가 돈다.
    """
    extensions_root = Path.home() / ".vscode" / "extensions"
    list_found: list[Path] = []
    for prefix in json.loads((integration_root / "RequiredExtensions.json").read_text(encoding="utf-8")).get(case_name, []):
        list_match = [path for path in extensions_root.iterdir() if path.is_dir() and path.name.startswith(prefix)] if extensions_root.is_dir() else []
        if not list_match:
            output.problem(Problem(f"{prefix}* 가 ~/.vscode/extensions 에 없어 돌 수 없다"))
            return None
        list_found.append(max(list_match, key=lambda path: _make_version_key(path.name[len(prefix):])))
    return list_found


def _make_version_key(version_text: str) -> tuple[int, ...]:
    """폴더 이름의 판 글(`1.10.0` · `1.9.2-win32-x64`)을 숫자 튜플로 — 글자 순이면 1.9 가 1.10 보다 높다."""
    return tuple(int(number) for number in re.findall(r"\d+", version_text))


def run_host_tests(code_path: Path, extension_root: Path) -> bool:
    """지은 `out/Tests/Integration/<기능>Cases.js` 마다 창을 하나 띄운다. 하나도 없으면 진다."""
    list_case = sorted((extension_root / "out" / "Tests" / "Integration").glob("*Cases.js"))
    if not list_case:
        output.problem(Problem(f"{extension_root} 에 out/Tests/Integration/*Cases.js 가 없다"))
        return False
    return all([_run_host_case(code_path, extension_root, case_path) for case_path in list_case])


def _run_host_case(code_path: Path, extension_root: Path, case_path: Path) -> bool:
    """임시 작업 폴더 · 사용자 폴더 · 확장 폴더(필요한 확장만)로 VS Code 를 띄워 @p case_path 의 `run()` 을 돌린다."""
    integration_root = extension_root / "Tests" / "Integration"
    case_name = case_path.stem.removesuffix("Cases")
    list_required = find_required_extensions(integration_root, case_name)
    if list_required is None:
        return False
    # VS Code 가 끝난 뒤에도 자식 프로세스가 user-data 의 파일을 잠시 더 쥔다 — 정리 실패가 정해진 결과를 덮지 않게 한다(못 지운 폴더는 임시 폴더에 남는다).
    with tempfile.TemporaryDirectory(prefix=f"sw-vscode-it-{case_name}-", ignore_cleanup_errors=True) as temporary:
        temporary_root = Path(temporary)
        workspace = temporary_root / "workspace"
        shutil.copytree(integration_root / "Fixture", workspace)
        # 픽스처의 C++ · CMake 파일은 `.in` 으로 둔다 — 저장소 게이트(C++ 규칙 · clang-format)가 남의 프로젝트 글을 엔진 코드로 보지 않게.
        for template in sorted(workspace.rglob("*.in")):
            template.rename(template.with_suffix(""))
        extensions = temporary_root / "extensions"
        extensions.mkdir()
        for required in list_required:
            shutil.copytree(required, extensions / required.name)
        command = [code_path, f"--extensionDevelopmentPath={extension_root}", f"--extensionTestsPath={case_path}",
                   f"--user-data-dir={temporary_root / 'user-data'}", f"--extensions-dir={extensions}",
                   "--disable-workspace-trust", "--skip-welcome", "--skip-release-notes", "--new-window", workspace]
        output.detail(f"[integration] {case_name}: {code_path.name} 와 {', '.join(path.name for path in list_required) or '다른 확장 없이'} — {workspace}")
        started = time.monotonic()
        result = output.run_child(command, environment=_make_clean_environment(), timeout_seconds=HOST_TEST_TIMEOUT_SECONDS)
        if result.timed_out:
            output.problem(Problem(f"{case_name}: {HOST_TEST_TIMEOUT_SECONDS} 초를 넘겼다"))
            return False
        result_path = workspace / "integration-result.txt"
        result_text = result_path.read_text(encoding="utf-8") if result_path.is_file() else ""
        passed = result_text.startswith("PASS")
        output.step(f"[integration] {case_name}: {format_duration(time.monotonic() - started)}, 종료 코드 {result.return_code}, 결과 {'PASS' if passed else ('없음' if result_text == '' else 'FAIL')}")
        detail = result_text.partition("\n")[2].rstrip()   # 오류 글, 통과했으면 건너뛴 확인
        if detail:
            if passed:
                output.step(detail)
            else:
                output.problem(Problem(detail))
        return result.succeeded and passed


def _make_manifest(package_json: dict, has_readme: bool) -> str:
    """`extension.vsixmanifest` 글(vsce 가 쓰는 것과 같은 모양)."""
    keywords = escape(",".join(package_json.get("keywords", [])))
    categories = escape(",".join(package_json.get("categories", [])))
    readme_asset = '\n    <Asset Type="Microsoft.VisualStudio.Services.Content.Details" Path="extension/README.md" Addressable="true" />' if has_readme else ""
    return f"""<?xml version="1.0" encoding="utf-8"?>
<PackageManifest Version="2.0.0" xmlns="http://schemas.microsoft.com/developer/vsx-schema/2011" xmlns:d="http://schemas.microsoft.com/developer/vsx-schema-design/2011">
  <Metadata>
    <Identity Language="en-US" ID="{escape(package_json['name'])}" Version="{escape(package_json['version'])}" Publisher="{escape(package_json['publisher'])}" />
    <DisplayName>{escape(package_json.get('displayName', package_json['name']))}</DisplayName>
    <Description xml:space="preserve">{escape(package_json.get('description', ''))}</Description>
    <Tags>{keywords}</Tags>
    <Categories>{categories}</Categories>
    <GalleryFlags>Public</GalleryFlags>
    <Properties>
      <Property ID="Microsoft.VisualStudio.Code.Engine" Value="{escape(package_json['engines']['vscode'])}" />
      <Property ID="Microsoft.VisualStudio.Code.ExtensionDependencies" Value="" />
      <Property ID="Microsoft.VisualStudio.Code.ExtensionPack" Value="" />
      <Property ID="Microsoft.VisualStudio.Code.ExtensionKind" Value="workspace" />
      <Property ID="Microsoft.VisualStudio.Code.LocalizedLanguages" Value="" />
      <Property ID="Microsoft.VisualStudio.Code.ExecutesCode" Value="true" />
      <Property ID="Microsoft.VisualStudio.Services.GitHubFlavoredMarkdown" Value="true" />
      <Property ID="Microsoft.VisualStudio.Services.Content.Pricing" Value="Free" />
    </Properties>
  </Metadata>
  <Installation>
    <InstallationTarget ID="Microsoft.VisualStudio.Code" />
  </Installation>
  <Dependencies />
  <Assets>
    <Asset Type="Microsoft.VisualStudio.Code.Manifest" Path="extension/package.json" Addressable="true" />{readme_asset}
  </Assets>
</PackageManifest>
"""


def _collect_package_files(extension_root: Path, package_json: dict) -> list[Path]:
    """VSIX 에 담을 파일 — package.json · README.md(있으면) · `files` 의 폴더와 파일. 테스트 · 스크립트 · 산출물은 담지 않는다."""
    if "files" not in package_json:
        raise CommandError(f"package.json 에 'files'(담을 폴더 · 파일)가 없다: {extension_root}")
    list_file = [extension_root / "package.json"]
    if (extension_root / "README.md").is_file():
        list_file.append(extension_root / "README.md")
    for entry in package_json["files"]:
        entry_path = extension_root / entry
        if entry_path.is_dir():
            list_file += sorted(path for path in entry_path.rglob("*") if path.is_file())
        elif entry_path.is_file():
            list_file.append(entry_path)
        else:
            raise CommandError(f"package.json 'files' 의 항목이 없다: {entry_path}")
    return list_file


def make_content_types(extension_root: Path, list_file: list[Path]) -> str:
    """`[Content_Types].xml` 의 항목들. 확장자로 정하는 `Default` 는 빈 확장자를 받지 않아(OPC) 확장자 없는 파일(`LICENSE`)은 파일마다 `Override` 를 둔다."""
    set_suffix = {".vsixmanifest", ".json"} | {path.suffix.lower() for path in list_file if path.suffix}
    content_types = "".join(f'<Default Extension="{suffix}" ContentType="{MAP_CONTENT_TYPE.get(suffix, "application/octet-stream")}"/>' for suffix in sorted(set_suffix))
    return content_types + "".join(f'<Override PartName="/extension/{escape(path.relative_to(extension_root).as_posix())}" ContentType="application/octet-stream"/>'
                                   for path in list_file if not path.suffix)


def _write_package(extension_root: Path) -> Path:
    """`dist/<name>-<version>.vsix` 를 쓴다."""
    package_json = _read_package_json(extension_root)
    list_file = _collect_package_files(extension_root, package_json)
    content_types = make_content_types(extension_root, list_file)
    package_path = extension_root / "dist" / f"{package_json['name']}-{package_json['version']}.vsix"
    package_path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(package_path, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        archive.writestr("extension.vsixmanifest", _make_manifest(package_json, extension_root / "README.md" in list_file))
        archive.writestr("[Content_Types].xml", f'<?xml version="1.0" encoding="utf-8"?>\n<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">{content_types}</Types>')
        for path in list_file:
            archive.write(path, "extension/" + path.relative_to(extension_root).as_posix())
    output.add_summary(f"{package_path.as_posix()} ({len(list_file)} 파일)")
    return package_path


def install_package(code_path: Path, package_path: Path) -> bool:
    """`code --install-extension` 으로 설치한다(CLI 는 Code.exe 옆 bin/code). 합치기 전 확장이 깔려 있으면 먼저 지운다."""
    launcher = code_path.parent / "bin" / ("code.cmd" if is_windows_host() else "code")
    if not launcher.is_file():
        launcher = Path(shutil.which("code") or "")
    if not launcher.is_file():
        raise CommandError("VS Code 명령줄 실행기(bin/code)를 찾지 못했다")
    environment = _make_clean_environment()
    listed = run_process([launcher, "--list-extensions"], environment=environment)
    if not listed.succeeded:
        raise CommandError("깔린 확장 목록을 읽지 못했다(code --list-extensions)")
    for extension_id in LIST_REPLACED_EXTENSION_ID:
        if extension_id in listed.stdout.split() and not output.run_child([launcher, "--uninstall-extension", extension_id], environment=environment).succeeded:
            return False
    return output.run_child([launcher, "--install-extension", package_path, "--force"], environment=environment).succeeded


class VscodeExtensionCommand(Command):
    name = "vscode-extension"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("mode", choices=("test", "package", "install"))
        parser.add_argument("--code", help="VS Code 실행 파일(Code.exe) 경로")
        parser.add_argument("--clangd", action="store_true", help="test: 실제 clangd 를 띄우는 테스트도 돈다")
        parser.add_argument("--integration", action="store_true", help="test: 확장 호스트 통합 테스트도 돈다")
        parser.add_argument("--skip-tests", action="store_true", help="package · install: 단위 테스트를 먼저 돌지 않는다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        extension_root = context.root / EXTENSION_FOLDER
        compile_extension(extension_root)
        if args.mode == "test":
            passed = run_unit_tests(extension_root, with_clangd=args.clangd) and (not args.integration or run_host_tests(find_code_executable(args.code), extension_root))
            return ExitCode.PASSED if passed else ExitCode.FAILURE
        if not args.skip_tests and not run_unit_tests(extension_root):
            output.problem(Problem("단위 테스트가 져서 패키징하지 않는다(--skip-tests 로 건너뛴다)"))
            return ExitCode.FAILURE
        # 설치도 늘 새로 패키징한다 — dist 의 같은 판 VSIX 는 그 뒤에 고친 소스를 담지 않는다.
        package_path = _write_package(extension_root)
        passed = args.mode == "package" or install_package(find_code_executable(args.code), package_path)
        return ExitCode.PASSED if passed else ExitCode.FAILURE
