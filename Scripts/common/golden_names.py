"""
시나리오 · 골든 파일 이름 규칙을 두는 한 곳. 엔진이 짓는 이름(`AutomationGoldenUtil::makeGoldenID`)을 스크립트가 읽을 때는 모두 여기를 쓴다.

  골든 그림   저장소 `Test/Integration/Scenario/Fixtures/golden/<시나리오 폴더>/<Scenario name>.<골든 이름>.<백엔드 꼬리><플랫폼 꼬리>.ppm`
              (Windows 는 플랫폼 꼬리가 빈 글). 엔진 id 는 픽스처 도메인(`ContentFolders.json` 의 ScenarioFixture 역할) 아래 `golden/<시나리오 폴더>/…` 다
  기록 메타   같은 이름의 `.golden.json`(`AutomationGoldenUtil::makeMetaID`). `scenario` 칸이 그 골든을 쓴 시나리오의 에셋 id 다
  시나리오    에셋 id `<시나리오 폴더>/<줄기>.scenario.xml`(`dev/<도메인>/automation/…` = 디스크 `Content/<도메인>/dev/automation/…`), 이름은 파일 속 `<Scenario name="…">`(파일 줄기와 다를 수 있다)

골든의 시나리오는 메타의 `scenario` 칸으로 고른다. 파일 이름 앞머리로 짐작하면 시나리오 이름을 바꿀 때 조용히 어긋난다. 칸이 없으면 오류다.

골든은 게임 콘텐츠가 아니라 테스트 기준이라 `Content/` 밖에 두고 팩에 굽지 않는다(언리얼 스크린샷 비교의 기준 그림도 프로젝트 `Test/` 아래다).
"""

from __future__ import annotations

import functools
import json
import re
from dataclasses import dataclass
from pathlib import Path
from .content_roots import DEVELOPMENT, SCENARIO_FIXTURE, get_content_layout, load_domain_roles
from .project_paths import get_project_root
from .script_read_keys import GoldenMetaKey

SCENARIO_SUFFIX = ".scenario.xml"
#: 시나리오 XML 이 감시 값을 쓰는 자리(`<Expect watch="…">` · `<WaitUntil watch="…">`). 린트 feature-refs 와 바뀐 시나리오 고르기가 함께 읽는다
SCENARIO_WATCH_USE = re.compile(r'\bwatch="([^"]+)"')
LAYOUT = get_content_layout(get_project_root())
#: 픽스처 도메인을 붙이는 소스 트리 폴더(C++ `kAutomationFixtureFolder` 와 같은 글)
FIXTURE_FOLDER = "Test/Integration/Scenario/Fixtures"
GOLDEN_FOLDER = "golden"
#: 골든의 저장소 뿌리. 그 아래는 시나리오의 에셋 id 폴더를 그대로 비춘다
GOLDEN_ROOT = f"{FIXTURE_FOLDER}/{GOLDEN_FOLDER}"
IMAGE_SUFFIX = ".ppm"
META_SUFFIX = ".golden.json"
#: 플랫폼 꼬리(`AutomationGoldenUtil::getPlatformTag`). 골든을 뜨는 플랫폼은 이 둘이다(Android · 웹은 아직 체인이 없다).
PLATFORM_SUFFIX = {"Windows": "", "Linux": ".linux"}
SCENARIO_NAME = re.compile(r"<Scenario\b[^>]*?\bname\s*=\s*[\"']([^\"']+)[\"']")
# 판정기 실패 줄(`AutomationEvaluator::evaluateImage`)은 `differs from its golden: <찍은 파일> vs <골든 id>: …` 꼴이다. 골든 id 는 소문자에 공백이 없고
# 찍은 파일 경로는 공백을 품을 수 있어 `vs` 앞은 짧게 잡는다. 이름 안의 `.ppm`(`ppmat_…`)에서 끊지 않게 `.ppm:` 까지 본다.
MISMATCH_LINE = re.compile(r"differs from its golden: (.+?) vs (\S+\.ppm):")
RECORDED_LINE = re.compile(r"no golden (\S+\.ppm) yet - recorded it now")


@dataclass(frozen=True)
class GoldenImageName:
    key: str           # 플랫폼 · 백엔드 꼬리를 뺀 앞(`<골든 폴더>/<시나리오>.<골든>`)
    backend_tag: str   # `dx12` · `vk` …
    platform: str      # PLATFORM_SUFFIX 의 열쇠


@functools.lru_cache(maxsize=None)
def _get_fixture_domain(root: Path) -> str:
    """픽스처 도메인 이름(표 `ContentFolders.json` 의 ScenarioFixture 줄). 표가 틀리면 ConfigError."""
    return load_domain_roles(root)[SCENARIO_FIXTURE]


def is_golden_path(path: str) -> bool:
    """저장소 경로가 골든 뿌리 아래인가."""
    return path.startswith(GOLDEN_ROOT + "/")


def make_golden_path(root: Path, golden_id: str) -> str | None:
    """엔진 골든 id(`<픽스처 도메인>/golden/…`)의 저장소 경로. 픽스처 도메인의 골든 폴더 밖이면 없음."""
    prefix = f"{_get_fixture_domain(root)}/{GOLDEN_FOLDER}/"
    return f"{GOLDEN_ROOT}/{golden_id[len(prefix):]}" if golden_id.startswith(prefix) else None


def make_golden_id(root: Path, golden_path: str) -> str | None:
    """골든 저장소 경로의 엔진 id. 골든 뿌리 밖이면 없음."""
    return f"{_get_fixture_domain(root)}/{golden_path[len(FIXTURE_FOLDER) + 1:]}" if is_golden_path(golden_path) else None


def make_golden_folder(scenario_path: str) -> str:
    """시나리오 저장소 경로의 골든 폴더 저장소 경로(`<GOLDEN_ROOT>/<에셋 id 의 폴더>`)."""
    return f"{GOLDEN_ROOT}/{_make_scenario_id(scenario_path).rpartition('/')[0]}"


def _make_scenario_id(scenario_path: str) -> str:
    """시나리오 저장소 경로의 에셋 id. 배포 · 개발 전용 콘텐츠 밖이면 ValueError."""
    if (asset_id := LAYOUT.find_asset_id(scenario_path)) is None or not LAYOUT.is_asset_path(scenario_path):
        raise ValueError(f"콘텐츠 뿌리 밖 시나리오다: {scenario_path}")
    return asset_id


def make_scenario_path(scenario_id: str) -> str:
    """시나리오 에셋 id 의 저장소 경로 — `_make_scenario_id` 의 짝이다."""
    return LAYOUT.make_content_path(scenario_id)


def find_editor_stage_id(root: Path, stage: str) -> str:
    """편집기 단계 이름의 시나리오 에셋 id. 편집기 묶음은 닿는 에셋에 따라 여러 도메인에 나뉘어 있어 디스크에서 찾는다. 하나로 정해지지 않으면 ValueError."""
    list_path = [f"{folder}/automation/engine/editor/{stage}{SCENARIO_SUFFIX}" for folder in LAYOUT.list_kind_folders(root, DEVELOPMENT)]
    list_found = [path for path in list_path if (root / path).is_file()]
    if len(list_found) != 1:
        raise ValueError(f"편집기 단계 '{stage}' 의 시나리오가 하나가 아니다: {list_found or list_path}")
    return _make_scenario_id(list_found[0])


def parse_golden_image(path: str) -> GoldenImageName | None:
    """골든 그림 경로를 나눈다. `.ppm` 이 아니거나 백엔드 꼬리가 없으면 없음."""
    if not path.endswith(IMAGE_SUFFIX):
        return None
    stem = path[:-len(IMAGE_SUFFIX)]
    platform = next((name for name, suffix in PLATFORM_SUFFIX.items() if suffix and stem.endswith(suffix)), "Windows")
    stem = stem[:len(stem) - len(PLATFORM_SUFFIX[platform])]
    key, _, tag = stem.rpartition(".")
    return GoldenImageName(key, tag, platform) if key and tag else None


def make_meta_path(image_path: str) -> str:
    if not image_path.endswith(IMAGE_SUFFIX):
        raise ValueError(f"골든 그림이 아니다: {image_path}")
    return image_path[:-len(IMAGE_SUFFIX)] + META_SUFFIX


def read_scenario_name_text(text: str) -> str | None:
    """시나리오 글의 `<Scenario name>`. 없으면 없음(시나리오 읽기 검사가 잡는다)."""
    match = SCENARIO_NAME.search(text)
    return match.group(1) if match is not None else None


class GoldenMetaError(ValueError):
    """골든 메타가 없거나 시나리오를 선언하지 않았다(폴백 없이 멈춘다)."""


def read_meta_scenario(meta_text: str, meta_path: str) -> str:
    """메타 글의 `scenario` 칸(시나리오 에셋 id). 글이 JSON 이 아니거나 칸이 비면 GoldenMetaError."""
    try:
        value = json.loads(meta_text).get(GoldenMetaKey.scenario)
    except (ValueError, AttributeError) as problem:
        raise GoldenMetaError(f"{meta_path}: 골든 메타를 읽지 못했다 - {problem}") from problem
    if not isinstance(value, str) or not value:
        raise GoldenMetaError(f"{meta_path}: 골든 메타에 시나리오 칸 '{GoldenMetaKey.scenario}' 가 없다 - 기록 실행으로 다시 뜨거나 그 칸을 적는다")
    return value


def read_golden_scenario_id(root: Path, golden_path: str) -> str:
    """골든(그림 · 메타) 저장소 경로의 시나리오 에셋 id — 그 메타의 `scenario` 칸이다. 메타가 없거나 칸이 없으면 GoldenMetaError."""
    meta_path = golden_path if golden_path.endswith(META_SUFFIX) else make_meta_path(golden_path)
    if not (root / meta_path).is_file():
        raise GoldenMetaError(f"{meta_path}: 골든 메타가 없다 - 메타의 '{GoldenMetaKey.scenario}' 칸이 골든의 시나리오를 정한다")
    return read_meta_scenario((root / meta_path).read_text(encoding="utf-8"), meta_path)


def find_golden_scenario(root: Path, golden_path: str) -> str:
    """골든 저장소 경로의 시나리오 저장소 경로(`make_scenario_path`). 메타가 시나리오를 선언하지 않거나 그 시나리오 파일이 없으면 GoldenMetaError."""
    scenario = make_scenario_path(read_golden_scenario_id(root, golden_path))
    if not (root / scenario).is_file():
        raise GoldenMetaError(f"{golden_path}: 메타가 가리키는 시나리오 {scenario} 가 없다 - 시나리오를 옮겼으면 move-asset 으로 옮긴다")
    return scenario


def parse_mismatched_goldens(text: str) -> set[str]:
    """실행 출력 · 로그에서 허용치를 넘어 진 골든 id(엔진 id — 저장소 경로는 `make_golden_path`)."""
    return {golden for _, golden in MISMATCH_LINE.findall(text)}


def parse_mismatched_shots(text: str) -> dict[str, str]:
    """실행 출력 · 로그에서 진 골든 id → 그때 찍은 그림 파일(시나리오의 `file`, 실행 폴더 기준)."""
    return {golden: shot for shot, golden in MISMATCH_LINE.findall(text)}


def parse_recorded_goldens(text: str) -> set[str]:
    """실행 출력 · 로그에서 `-scenario-record-missing-golden` 이 새로 쓴 골든 id(엔진 id)."""
    return set(RECORDED_LINE.findall(text))
