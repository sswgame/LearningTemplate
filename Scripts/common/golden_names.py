"""
시나리오 · 골든 파일 이름 규칙을 두는 한 곳. 엔진이 짓는 이름(`AutomationGoldenUtil::makeGoldenID`)을 스크립트가 읽을 때는 모두 여기를 쓴다.

  골든 그림   `<폴더>/golden/<Scenario name>.<골든 이름>.<백엔드 꼬리><플랫폼 꼬리>.ppm`(Windows 는 플랫폼 꼬리가 빈 글)
  기록 메타   같은 이름의 `.golden.json`(`AutomationGoldenUtil::makeMetaID`)
  시나리오    `<폴더>/<줄기>.scenario.xml`, 이름은 파일 속 `<Scenario name="…">`(파일 줄기와 다를 수 있다)
"""

from __future__ import annotations

import re
from dataclasses import dataclass
from typing import Mapping, Sequence

SCENARIO_SUFFIX = ".scenario.xml"
GOLDEN_FOLDER = "golden"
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
    key: str           # 플랫폼 · 백엔드 꼬리를 뺀 앞(`<폴더>/golden/<시나리오>.<골든>`)
    backend_tag: str   # `dx12` · `vk` …
    platform: str      # PLATFORM_SUFFIX 의 열쇠


def is_golden_path(path: str) -> bool:
    return f"/{GOLDEN_FOLDER}/" in path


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


def has_scenario_prefix(file_name: str, scenario_name: str) -> bool:
    """골든 파일 이름이 그 시나리오의 것인가(`<이름>.` 로 시작). 더 긴 이름(`game.x.ab`)은 `game.x.a` 의 것이 아니다."""
    return file_name.startswith(scenario_name + ".")


def find_golden_scenario(golden_path: str, list_scenario_file: Sequence[str], map_scenario_name: Mapping[str, str]) -> str | None:
    """
    `<폴더>/golden/<앞머리>.<이름>.<백엔드>.ppm`(· 메타 `.golden.json`)의 시나리오(`<폴더>/<줄기>.scenario.xml`). 앞머리는 엔진이 골든을 쓸 때 쓰는 시나리오의
    `<Scenario name>`(@p map_scenario_name 은 저장소 경로 → 이름, `game.playground.clothshowcase`)이다. 파일 줄기는 이름과 달라(`editor.flowterrain`) 견주지 않는다.
    이름이 없는 시나리오는 고르지 않는다(시나리오 읽기 검사가 잡는다). 앞머리가 가장 긴 것이 맞다.
    """
    folder, _, file_name = golden_path.rpartition(f"/{GOLDEN_FOLDER}/")
    best: tuple[int, str] | None = None
    for scenario in list_scenario_file:
        prefix = map_scenario_name.get(scenario)
        if prefix is None or scenario.rpartition("/")[0] != folder:
            continue
        if has_scenario_prefix(file_name, prefix) and (best is None or len(prefix) > best[0]):
            best = (len(prefix), scenario)
    return best[1] if best is not None else None


def parse_mismatched_goldens(text: str) -> set[str]:
    """실행 출력 · 로그에서 허용치를 넘어 진 골든 id(Content 기준)."""
    return {golden for _, golden in MISMATCH_LINE.findall(text)}


def parse_mismatched_shots(text: str) -> dict[str, str]:
    """실행 출력 · 로그에서 진 골든 id → 그때 찍은 그림 파일(시나리오의 `file`, 실행 폴더 기준)."""
    return {golden: shot for shot, golden in MISMATCH_LINE.findall(text)}


def parse_recorded_goldens(text: str) -> set[str]:
    """실행 출력 · 로그에서 `-scenario-record-missing-golden` 이 새로 쓴 골든 id(Content 기준)."""
    return set(RECORDED_LINE.findall(text))
