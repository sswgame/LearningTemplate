"""
저장소 안 VS Code 확장(`Tools/launch-args` · `Tools/comment-fold` · `Tools/asset-guid` · `Tools/shader-assist`)의 테스트 · 패키징 · 설치. Node.js · npm · vsce 없이 돈다.

VS Code 안에 든 Node 런타임(`ELECTRON_RUN_AS_NODE=1 Code.exe`)으로 테스트를 돌리고, VSIX(zip + 매니페스트)는 파이썬이 직접 쓴다.
확장 폴더를 여럿 주면 차례로 하고, 하나라도 지면 실패로 끝난다.

  py -3 -m Scripts vscode-extension test Tools/launch-args Tools/comment-fold Tools/asset-guid Tools/shader-assist   # 단위 테스트(node:test, Tests/*Test.js)
  py -3 -m Scripts vscode-extension test --integration Tools/comment-fold       # + 격리된 VS Code 확장 호스트 통합 테스트
  py -3 -m Scripts vscode-extension package Tools/comment-fold                  # 테스트 뒤 dist/<이름>-<판>.vsix
  py -3 -m Scripts vscode-extension install Tools/comment-fold                  # 테스트 · 패키징 뒤 지금 VS Code 에 설치

확장마다 다른 것은 확장 폴더의 데이터가 정한다(vsce 와 같은 자리):
- VSIX 에 담을 것: package.json `files`(폴더 · 파일 이름)와 package.json. README.md 는 있으면 담는다.
- 확장끼리 함께 쓰는 코드: package.json `dependencies` 의 `"<이름>": "file:<상대 폴더>"`. 테스트 · 패키징 앞마다 확장의 `node_modules/<이름>` 에 새로 베끼고(생성물, git 이 무시한다)
  VSIX 에도 그 자리로 담아, 개발할 때와 설치한 뒤에 같은 `require('<이름>/…')` 가 풀린다. npm 의 `file:` 의존과 같은 꼴이다.
- 단위 테스트: `Tests/*Test.js` 전부.
- 통합 테스트: `Tests/Integration/Runner.js`. 작업 폴더는 `Tests/Integration/Fixture/` 사본(없으면 빈 폴더),
  함께 띄울 사용자 확장은 `Tests/Integration/RequiredExtensions.json`(확장 폴더 이름 접두사 배열, 파일이 없으면 없음).

VS Code 위치는 `--code <Code.exe>` · 환경 변수 `VSCODE_EXECUTABLE` · 흔한 설치 경로 · PATH 의 `code` 순으로 찾는다.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import sys
import tempfile
import zipfile
from pathlib import Path
from xml.sax.saxutils import escape

from common.script_command import Command, CommandError, ScriptContext
from common.run_process import ExitCode, run_process
from common.host_platform import is_windows_host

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


def copy_local_dependencies(extension_root: Path) -> list[Path]:
    """`dependencies` 의 `file:` 폴더를 확장의 `node_modules/<이름>` 에 새로 베끼고, 베낀 파일을 돌려준다. 앞 사본은 지워 원본에서 없어진 파일이 남지 않는다."""
    list_copied: list[Path] = []
    for name, spec in _read_package_json(extension_root).get("dependencies", {}).items():
        if not spec.startswith("file:"):
            raise CommandError(f"'file:' 의존만 묶는다(npm 을 쓰지 않는다): {extension_root.name} 의 {name} = {spec}")
        source_root = (extension_root / spec.removeprefix("file:")).resolve()
        target_root = extension_root / "node_modules" / name
        if target_root.exists():
            shutil.rmtree(target_root)
        for source in _collect_package_files(source_root, _read_package_json(source_root)):
            target = target_root / source.relative_to(source_root)
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, target)
            list_copied.append(target)
    return list_copied


def run_unit_tests(code_path: Path, extension_root: Path) -> bool:
    """`Tests/*Test.js` 를 VS Code 의 Node 로 돌린다. 테스트가 하나도 없으면 진다."""
    list_test = [str(path) for path in sorted((extension_root / "Tests").glob("*Test.js"))]
    if not list_test:
        print(f"[unit] {extension_root} 에 Tests/*Test.js 가 없다", file=sys.stderr)
        return False
    copy_local_dependencies(extension_root)
    print(f"[unit] {extension_root.name}: {code_path} --test ({len(list_test)} 파일)", flush=True)
    # Code.exe 는 GUI 실행 파일이라 콘솔을 물려주면 출력이 사라질 수 있다 — 받아서 직접 찍는다.
    result = run_process([code_path, "--test", *list_test], cwd=extension_root, environment=dict(_make_clean_environment(), ELECTRON_RUN_AS_NODE="1"))
    print(result.stdout, end="")
    print(result.stderr, end="", file=sys.stderr)
    return result.succeeded


def find_required_extensions(integration_root: Path) -> list[Path] | None:
    """`RequiredExtensions.json` 의 접두사마다 사용자 확장 폴더에서 가장 높은 판. 하나라도 없으면 None.

    launch-args 는 CMake Tools 의 설정(`cmake.debugConfig`)이 등록돼야 통합 테스트가 돈다.
    """
    list_file = integration_root / "RequiredExtensions.json"
    if not list_file.is_file():
        return []
    extensions_root = Path.home() / ".vscode" / "extensions"
    list_found: list[Path] = []
    for prefix in json.loads(list_file.read_text(encoding="utf-8")):
        list_match = [path for path in extensions_root.iterdir() if path.is_dir() and path.name.startswith(prefix)] if extensions_root.is_dir() else []
        if not list_match:
            print(f"[integration] {prefix}* 가 ~/.vscode/extensions 에 없어 돌 수 없다", file=sys.stderr)
            return None
        list_found.append(max(list_match, key=lambda path: _make_version_key(path.name[len(prefix):])))
    return list_found


def _make_version_key(version_text: str) -> tuple[int, ...]:
    """폴더 이름의 판 글(`1.10.0` · `1.9.2-win32-x64`)을 숫자 튜플로 — 글자 순이면 1.9 가 1.10 보다 높다."""
    return tuple(int(number) for number in re.findall(r"\d+", version_text))


def run_host_test(code_path: Path, extension_root: Path) -> bool:
    """임시 작업 폴더 · 사용자 폴더 · 확장 폴더(필요한 확장만)로 VS Code 를 띄워 `Tests/Integration/Runner.js` 를 돌린다."""
    integration_root = extension_root / "Tests" / "Integration"
    if not (integration_root / "Runner.js").is_file():
        print(f"[integration] {extension_root} 에 Tests/Integration/Runner.js 가 없다", file=sys.stderr)
        return False
    list_required = find_required_extensions(integration_root)
    if list_required is None:
        return False
    # VS Code 가 끝난 뒤에도 자식 프로세스가 user-data 의 파일을 잠시 더 쥔다 — 정리 실패가 정해진 결과를 덮지 않게 한다(못 지운 폴더는 임시 폴더에 남는다).
    with tempfile.TemporaryDirectory(prefix=f"{extension_root.name}-it-", ignore_cleanup_errors=True) as temporary:
        temporary_root = Path(temporary)
        workspace = temporary_root / "workspace"
        if (integration_root / "Fixture").is_dir():
            shutil.copytree(integration_root / "Fixture", workspace)
        else:
            workspace.mkdir()
        # 픽스처의 C++ · CMake 파일은 `.in` 으로 둔다 — 저장소 게이트(C++ 규칙 · clang-format)가 남의 프로젝트 글을 엔진 코드로 보지 않게.
        for template in sorted(workspace.rglob("*.in")):
            template.rename(template.with_suffix(""))
        extensions = temporary_root / "extensions"
        extensions.mkdir()
        for required in list_required:
            shutil.copytree(required, extensions / required.name)
        command = [code_path, f"--extensionDevelopmentPath={extension_root}", f"--extensionTestsPath={integration_root / 'Runner.js'}",
                   f"--user-data-dir={temporary_root / 'user-data'}", f"--extensions-dir={extensions}",
                   "--disable-workspace-trust", "--skip-welcome", "--skip-release-notes", "--new-window", workspace]
        print(f"[integration] {extension_root.name}: {code_path.name} 와 {', '.join(path.name for path in list_required) or '다른 확장 없이'} — {workspace}", flush=True)
        result = run_process(command, environment=_make_clean_environment(), timeout_seconds=HOST_TEST_TIMEOUT_SECONDS, capture=False)
        if result.timed_out:
            print(f"[integration] {HOST_TEST_TIMEOUT_SECONDS} 초를 넘겼다", file=sys.stderr)
            return False
        result_path = workspace / "integration-result.txt"
        result_text = result_path.read_text(encoding="utf-8") if result_path.is_file() else ""
        passed = result_text.startswith("PASS")
        print(f"[integration] 종료 코드 {result.return_code}, 결과 {'PASS' if passed else ('없음' if result_text == '' else 'FAIL')}", flush=True)
        if not passed and result_text:
            print(result_text, file=sys.stderr, flush=True)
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


def write_package(extension_root: Path) -> Path:
    """`dist/<name>-<version>.vsix` 를 쓴다."""
    package_json = _read_package_json(extension_root)
    list_file = _collect_package_files(extension_root, package_json) + copy_local_dependencies(extension_root)
    content_types = make_content_types(extension_root, list_file)
    output = extension_root / "dist" / f"{package_json['name']}-{package_json['version']}.vsix"
    output.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(output, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        archive.writestr("extension.vsixmanifest", _make_manifest(package_json, extension_root / "README.md" in list_file))
        archive.writestr("[Content_Types].xml", f'<?xml version="1.0" encoding="utf-8"?>\n<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">{content_types}</Types>')
        for path in list_file:
            archive.write(path, "extension/" + path.relative_to(extension_root).as_posix())
    print(f"[package] {output} ({len(list_file)} 파일)")
    return output


def install_package(code_path: Path, package_path: Path) -> bool:
    """`code --install-extension` 으로 설치한다(CLI 는 Code.exe 옆 bin/code)."""
    launcher = code_path.parent / "bin" / ("code.cmd" if is_windows_host() else "code")
    if not launcher.is_file():
        launcher = Path(shutil.which("code") or "")
    if not launcher.is_file():
        raise CommandError("VS Code 명령줄 실행기(bin/code)를 찾지 못했다")
    return run_process([launcher, "--install-extension", package_path, "--force"], environment=_make_clean_environment(), capture=False).succeeded


class VscodeExtensionCommand(Command):
    name = "vscode-extension"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("mode", choices=("test", "package", "install"))
        parser.add_argument("extension", nargs="+", help="확장 폴더(절대 경로 또는 저장소 기준, 예: Tools/comment-fold)")
        parser.add_argument("--code", help="VS Code 실행 파일(Code.exe) 경로")
        parser.add_argument("--integration", action="store_true", help="test: 확장 호스트 통합 테스트도 돈다")
        parser.add_argument("--skip-tests", action="store_true", help="package · install: 단위 테스트를 먼저 돌지 않는다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        # 테스트를 건너뛴 패키징은 VS Code 를 띄우지 않으므로 찾지 않는다(VS Code 가 없는 기계에서도 VSIX 를 쓴다).
        if args.mode == "package" and args.skip_tests:
            for extension in args.extension:
                write_package((context.root / extension).resolve())
            return ExitCode.PASSED
        code_path = find_code_executable(args.code)
        list_passed = [self.run_one(args, code_path, (context.root / extension).resolve()) for extension in args.extension]
        return ExitCode.PASSED if all(list_passed) else ExitCode.FAILURE

    def run_one(self, args: argparse.Namespace, code_path: Path, extension_root: Path) -> bool:
        if args.mode == "test":
            return run_unit_tests(code_path, extension_root) and (not args.integration or run_host_test(code_path, extension_root))
        if not args.skip_tests and not run_unit_tests(code_path, extension_root):
            print(f"[package] {extension_root.name}: 단위 테스트가 져서 패키징하지 않는다(--skip-tests 로 건너뛴다)", file=sys.stderr)
            return False
        # 설치도 늘 새로 패키징한다 — dist 의 같은 판 VSIX 는 그 뒤에 고친 소스를 담지 않는다.
        package_path = write_package(extension_root)
        return args.mode == "package" or install_package(code_path, package_path)
