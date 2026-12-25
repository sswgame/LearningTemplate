r"""
Scripts/generators/shipping_host_defaults.py

커밋된 엔진 설정과 게임(`GAME_NAME`)의 프리셋(Config/Game/<게임>.json)을 읽어 Shipping 빌드용 C++ 헤더 둘로 생성합니다.
엔진 설정은 ShippingHostDefaults.h, 게임 프리셋(팩 루트 하나)은 ShippingGameDefaults.h. 엔진 설정 헤더는 플랫폼 덮어쓰기
(Config/Platform/<플랫폼>/EngineConfig.json)도 함께 굽고, 빌드 플랫폼(SW_PLATFORM_NAME)의 것을 컴파일 때 고른다 — configure 는 project() 전이라 플랫폼을 모른다.
렌더 품질 단계 표(Config/Engine/RenderQuality.json)는 통째로 굽는다 — 단계는 실행할 때 고른다(`gv_renderQuality`, `RenderQualityOverride`).
합치기는 런타임 한 곳(`PlatformConfigOverride::apply`)이 한다 — 게임 헤더는 Shipping 만 include 하므로 Dev 에서 활성 게임을 바꿔도
엔진 TU 가 다시 컴파일되지 않습니다(Dev 는 실행할 때 게임을 고른다, `GameSelection`).
"""
from __future__ import annotations

import json
from pathlib import Path

from common.config_file import require_config, require_value
from common.host_platform import list_platform_names
from common.project_constants import DIR_RUNTIME_GAME_PRESET, DIR_RUNTIME_PLATFORM_CONFIG, GAME_NAME, FILE_RUNTIME_ENGINE_CONFIG, FILE_RUNTIME_RENDER_QUALITY
from generators.generator_output import CodeGenerator, GeneratorError, write_generated_file
from common.project_paths import get_project_root
from common.script_read_keys import ScriptMember

TAG = "ShippingHostDefaults"


def _escape_raw_string(text: str) -> str:
    """JSON 문자열을 C++ raw string literal로 이스케이프합니다."""
    delimiter = "swcfg"
    while f"){delimiter}\"" in text:
        delimiter += "x"
    return f'R"{delimiter}({text}){delimiter}"'


def collect_platform_overrides(project_root: Path) -> dict[str, str]:
    """플랫폼 이름 → 그 플랫폼의 엔진 설정 덮어쓰기 JSON 글. 폴더 이름이 플랫폼이 아니거나 글이 JSON 객체가 아니면 오류입니다."""
    override_root = project_root / DIR_RUNTIME_PLATFORM_CONFIG
    if not override_root.is_dir():
        return {}
    file_name = Path(FILE_RUNTIME_ENGINE_CONFIG).name
    overrides: dict[str, str] = {}
    for folder in sorted(override_root.iterdir()):
        if not folder.is_dir():
            raise GeneratorError(folder, f"플랫폼 폴더가 아니다 — {DIR_RUNTIME_PLATFORM_CONFIG}/ 에는 <플랫폼>/{file_name} 만 둔다")
        if folder.name not in list_platform_names(get_project_root()):   # 철자 틀린 폴더가 조용히 무시되지 않게
            raise GeneratorError(folder, f"플랫폼 이름({sorted(list_platform_names(get_project_root()))} 중 하나)이 아니다 — 어느 빌드도 읽지 않는다")
        override_path = folder / file_name
        if not override_path.is_file():
            raise GeneratorError(folder, f"{file_name} 가 없다 — 빈 플랫폼 폴더를 지운다")
        require_config(override_path)   # 글을 그대로 싣는다 — 읽기는 꼴 확인이다
        overrides[folder.name] = override_path.read_text(encoding="utf-8").strip()
    return overrides


def load_render_quality(project_root: Path) -> str:
    """렌더 품질 단계 표 글. 없거나, 단계 이름 → 객체의 JSON 객체가 아니면 오류입니다(필수 — 기동이 고른 단계를 이 표에서 찾는다)."""
    path = project_root / FILE_RUNTIME_RENDER_QUALITY
    data = require_config(path)
    if not data or not all(isinstance(tier, dict) for tier in data.values()):
        raise GeneratorError(path, f"단계 이름 → `{ScriptMember.EngineConfig._render}` 덮어쓰기 객체의 JSON 객체여야 한다")
    return path.read_text(encoding="utf-8").strip()


def _platform_override_lines(overrides: dict[str, str]) -> str:
    """빌드 플랫폼의 덮어쓰기 글(없으면 nullptr)을 컴파일 때 고르는 C++ 줄."""
    choice = "nullptr"
    for platform in sorted(overrides, reverse=True):
        choice = f"detail::isSamePlatformName( SW_PLATFORM_NAME, \"{platform}\" ) ? {_escape_raw_string(overrides[platform])}\n\t\t: {choice}"
    return f"""	namespace detail
	{{
		constexpr bool isSamePlatformName( const char* pLeft, const char* pRight )
		{{
			while ( *pLeft != '\\0' && *pLeft == *pRight )
			{{
				++pLeft;
				++pRight;
			}}
			return *pLeft == *pRight;
		}}
	}} // namespace detail

	/** 빌드 플랫폼의 엔진 설정 덮어쓰기(Config/Platform/<플랫폼>/EngineConfig.json)입니다. 없으면 nullptr 입니다. */
	inline constexpr const char* kEngineConfigPlatformOverrideJSON = {choice};
"""


def _generate_shipping_host_defaults(output_path: Path, game_output_path: Path, game_preset_path: str) -> None:
    """
    엔진 설정과 게임 프리셋을 읽어 C++ 헤더 둘(ShippingHostDefaults.h · ShippingGameDefaults.h)을 생성합니다.
    """
    project_root = get_project_root()
    engine_path = project_root / FILE_RUNTIME_ENGINE_CONFIG
    game_path = project_root / game_preset_path

    if not engine_path.is_file():
        raise GeneratorError(engine_path, "엔진 설정 파일이 없다")
    if not game_path.is_file():
        raise GeneratorError(game_path, "게임 프리셋이 없다")

    require_config(engine_path)   # 글을 그대로 싣는다 — 읽기는 꼴 확인이다
    engine_json = engine_path.read_text(encoding="utf-8").strip()
    # 프리셋의 꼴은 C++ `GameConfig` 의 엄격 읽기 하나가 정한다(`TestConfigFileSchema` 가 `Config/Game/` 을 `loadStrict`). 여기서는 굽는 칸 둘만 읽는다(`_cookRules` 는 쿠킹만 읽는다).
    game_config = require_config(game_path)
    baked_config = {key: require_value(game_config, key, str, game_path) for key in (ScriptMember.GameConfig._packRoot, ScriptMember.GameConfig._gameName)}

    platform_lines = _platform_override_lines(collect_platform_overrides(project_root))
    render_quality_json = load_render_quality(project_root)
    content = f"""#pragma once
// AUTO-GENERATED by shipping_host_defaults.py — do not edit.
// SSOT: committed {FILE_RUNTIME_ENGINE_CONFIG} · {DIR_RUNTIME_PLATFORM_CONFIG}/<platform>/ · {FILE_RUNTIME_RENDER_QUALITY}

namespace sw::shipping_host
{{
	inline constexpr const char* kEngineConfigJSON = {_escape_raw_string(engine_json)};

	/** 렌더 품질 단계 표({FILE_RUNTIME_RENDER_QUALITY})입니다. 단계는 실행할 때 고른다. */
	inline constexpr const char* kRenderQualityJSON = {_escape_raw_string(render_quality_json)};

{platform_lines}}}
"""
    game_content = f"""#pragma once
// AUTO-GENERATED by shipping_host_defaults.py — do not edit.
// SSOT: committed {game_preset_path}

namespace sw::shipping_host
{{
	inline constexpr const char* kGameConfigJSON = {_escape_raw_string(json.dumps(baked_config))};
}}
"""

    write_generated_file(output_path, content, tag=TAG, report_unchanged=False)
    write_generated_file(game_output_path, game_content, tag=TAG, report_unchanged=False)


class ShippingHostDefaultsGenerator(CodeGenerator):
    def generate(self, header_dir: Path, table_dir: Path) -> None:
        game_preset = f"{DIR_RUNTIME_GAME_PRESET}/{GAME_NAME}.json"
        if (get_project_root() / game_preset).is_file():   # 없으면 CMake 가 그 자리에서 멈춘다
            _generate_shipping_host_defaults(header_dir / "ShippingHostDefaults.h", header_dir / "ShippingGameDefaults.h", game_preset)
