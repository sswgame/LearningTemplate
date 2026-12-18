#!/usr/bin/env python3
"""
Scripts/verify/cpp_syntax_check.py

TU 마다 구문만 확인한다(clang-cl `-fsyntax-only`) — 빌드하지 않고, 유니티 묶음을 풀어 파일 하나씩 본다. 앞 파일이 끌어온 헤더에 기댄 TU 와, 병합 뒤 어긋난 선언을 빌드 전에 찾는다
(언리얼 UBT 의 `-SingleFile` · `-DisableUnity` 컴파일, 크로미움의 IWYU 검사와 같은 자리).

  py -3 -m Scripts cpp-syntax-check --changed [기준]   # 기준(기본 origin/main)과 갈라진 커밋(merge-base) 뒤로 바뀐 .cpp 와, 다른 헤더를 거쳐서라도 포함하는 TU
  py -3 -m Scripts cpp-syntax-check --all              # 컴파일 DB 의 Source · Test TU 전부
  py -3 -m Scripts cpp-syntax-check --files a.cpp b.h  # 지정한 파일(헤더는 포함하는 TU 로)
  py -3 -m Scripts cpp-syntax-check --changed main --rest   # 위 고르기의 나머지(한 번 다 본 뒤 남은 몫)
  py -3 -m Scripts cpp-syntax-check --files A.cpp --changed --direct --define SW_ENABLE_STL_CONTAINER   # 다른 구성의 매크로를 더해
  py -3 -m Scripts cpp-syntax-check --headers --changed [기준]   # 헤더 단독: 바뀐 헤더마다 `#include` 한 줄짜리 TU 를 그 모듈 명령(PCH 강제 포함 뺌)으로 본다
  py -3 -m Scripts cpp-syntax-check --headers Source/Core      # 폴더 아래 헤더 모두(--all 이면 Source 전부)
  … --jobs 4

강제 포함: TU 는 pch 를 /FI 로 받아 역 포함 표가 pch 에 든 헤더에서 TU 로 건너가지 못한다. 바뀐 헤더가 강제 포함 헤더 자체이거나, `#include` 줄을 뺀 헤더가
강제 포함 헤더에 닿으면 그 헤더를 강제 포함하는 TU 를 모두 고른다(엔진 pch 는 TU 2,461 개, `select_units`). 다른 바뀜(선언만 바꿈)은 `#include` 로 닿는 TU 만 본다.
shortcut: Core 층 pch 진입 헤더(빌드가 CoreMinimal.h 의 include 로 만든 것)는 CoreMinimal.h 를 담지 않아 CoreMinimal.h 가 줄을 빼도 Core 층 TU 는 고르지 않는다. 진입 헤더를 이 트리 표로 다시 만들게 되면 올린다.

헤더 모드는 ezEngine 의 헤더 단독 컴파일 점검 자리다. 유니티 묶음에서는 앞 TU 가 끌어온 형식이 헤더의 빠진 include 를 가려 준다.

컴파일 DB 는 본 트리 `build/<프리셋>/compile_commands.json` 을 읽기만 한다(`Scripts/lint/tidy.py` 와 같은 경로 바꾸기). 낮은 우선순위로 돌아 겹쳐 도는 빌드가 CPU 를 먼저 받는다.
컴파일러 수는 기계 전체 토큰(`MemoryAdmission` · `CpuSlots`)으로 묶어, 작업자 여럿이 함께 돌려도 합이 코어 수를 넘지 않는다.

결과 캐시(ccache depend 모드 꼴, `ResultCache`): 통과한 TU 는 본 트리 `Saved/SyntaxCache/` 에 컴파일러가 낸 읽은 파일 목록(`/showIncludes`, PCH 를 쓴 TU 는
PCH 를 지을 때의 목록과 합친다)과 그 내용 해시를 적는다. 키는 컴파일러 실행 파일 해시 · 명령 · 폴더 · 원본 경로 · 층 · 타깃 규칙 입력 해시(`make_rule_digest`)다.
다음 실행에서 목록의 파일이 모두 같은 내용이면 컴파일하지 않는다. 경로는 자리표시자로 적어(트리 · 워크트리 가드 폴더 · 리플렉션 작업 폴더) 같은 main 바탕의 TU 를
갈래마다 다시 보지 않는다. 진 TU 와 낡은 생성물을 읽은 TU 는 적지 않는다. 역 포함 표도 파일마다 (고친 시각, 크기)로 같은 폴더에 남긴다(`IncludeIndex`).
`--no-cache` 는 둘 다 읽지도 쓰지도 않는다.
ninja 데이터를 쓰지 않는 까닭: 본 트리 `.ninja_deps` · 낡음 판정은 본 트리 내용 기준이라 워크트리가 바꾼 파일 · 새 include 를 모르고, 유니티 묶음 단위라 파일 하나의 닫힘이
아니다. 유니티 .obj 가 지어졌다는 것은 파일 하나짜리 TU 가 통과한다는 뜻이 아니다(이 도구가 잡는 것이 그 차이다).

리플렉션: 고른 파일 가운데 리플렉션 입력(본 트리 대상의 `ReflectionParser.rsp` 에 있거나, REFLECT · ENUM 을 담은 새 파일)은 본 트리가 지은 파서 실행 파일로
그 대상의 인자 그대로 다시 생성한다. 산출물은 임시 폴더에 쓰고 빌드 트리는 건드리지 않는다(언리얼 UBT 가 컴파일 전에 UHT 를 먼저 돌리는 자리).
파서 오류(선언 검증 등)는 TU 오류처럼 실패로 센다. 고른 파일에 리플렉션 입력이 있는데 본 트리 파서가 없거나 파서 소스보다 오래됐어도 실패다. 새 `.gen.cpp` · `.gen.meta.cpp` 를 TU 로 더하고, 모든 TU 가 새 생성 폴더를 먼저 찾아 옛 `.gen.h` · `.cpp.gen.inl` 대신 이 트리의 것을 읽는다.
고른 리플렉션 .cpp 가 바뀌지 않았어도 본 트리 `.cpp.gen.inl` 이 이 트리에서 낡았으면(스탬프의 입력 · 의존 시각이 본 트리 파일과 다르거나 이 트리 글이 본 트리와 다르거나,
파서 · 템플릿이 스탬프보다 새것) 함께 다시 생성한다. 다시 생성하지 못한 것은 워크트리면 대역으로 읽고, 본 트리면 진 TU 를 오류가 아니라 "건너뜀(생성물 낡음)" 으로 센다.
이 트리가 파서 소스(`PARSER_SOURCE_FOLDERS`)를 바꿨어도 본 트리 파서로 돌린다(파서는 Core 까지 링크하는 실행 파일이라 빌드 없이 이 트리 소스로 지을 수 없다).
그때 파서 오류와 다시 생성한 산출물을 읽는 TU 의 오류는 새 규칙을 모르는 결과라 실패로 세지 않고 따로 낸다.

configure 생성 헤더(`sw/config/*.gen.h`, `Scripts/generators` 의 `CodeGenerator`)는 워크트리면 이 트리의 원본(JSON)으로 임시 폴더에 다시 써 include 자리 앞에 둔다.
본 트리 빌드에 없는 새 생성 헤더와 이 트리가 바꾼 표가 그 자리에서 보인다. CMake 가 틀로 채우는 `ConfigConstants.h` 도 이 트리의 틀 · project_constants.py 로 다시 쓴다(`render_config_constants`).

워크트리에서는 층 가드(`generated/sw/<X>Guards`)와 타깃 가드(`guards/`)를 이 트리의 표(`Config/Rules/Layers`)로 다시 만들어 본 트리 것 대신 쓴다(configure 생성기와 같은 함수,
트리마다 임시 폴더 하나). 바뀐 리플렉션 .cpp 는 `<이름>.cpp.gen.inl` include 를 보고, 산출물 자리에 생성 코드 머리의 include 만 담은 대역을 둔다(그 include 가 층 가드에 걸리면 층이 낮다).
파서가 그 입력을 다시 생성했으면 새 산출물 폴더가 대역보다 앞에서 찾힌다. 대역은 파서를 건너뛰었거나 파서가 진 대상의 자리만 채운다.

보지 못하는 것: 바뀌지 않은 리플렉션 헤더 입력의 생성 코드(`.gen.cpp` · `.gen.h`)와 PCH 는 본 트리 것이다. 확장 모듈의 자기 View 가드도 본 트리 것이다.
컴파일 플래그 · 매크로 정의(내보내기 매크로 포함)도 본 트리 configure 것이다. 이 트리가 main 과 cmake 파일이 다르면 경고를 찍는다.
파서 인자에서는 워크트리면 타깃 가드 include 를 뺀다(본 트리 모듈 그래프로 만든 가드가 이 트리가 더한 의존을 거절한다). 링크와 Shipping · 웹 구성은 실제 빌드가 본다.

서버 구성: 기본 프리셋으로 바뀐 파일을 보면(`is_server_pass_wanted`) 그 파일이 닿는 서버 TU 를 `Ninja-Release-Server` 컴파일 DB 로 한 번 더 본다(서버 전용 타깃 가드는 `#error` 헤더라
구문 확인에서 걸린다). 그 DB 가 없으면 실패다. 그 DB 에 없는 새 파일 · 리플렉션 입력은 자기 폴더가 서버 구성에 들 때만 그 폴더의 명령으로 본다.

테스트 TU(`Test/`)도 본다. 빌드가 그것을 모듈 대상에 넣어 컴파일하기 때문이다(`BUILT_CXX_FOLDERS`).

DLL 경계(--changed): 바뀐 헤더에 새로 생긴 줄 가운데 `*_API` 없는 비템플릿 클래스의 정적 비인라인 함수를, 그 정의와 다른 바이너리(본 트리 build.ninja 의 링크 줄)의
TU 가 `클래스::함수(` 로 부르거나 그 헤더의 인라인 · 템플릿 몸이 부르는데 다른 바이너리의 TU 가 헤더를 포함하면 실패다(`find_export_problems`).
링크는 구문 확인이 못 보지만 이 꼴은 링크 전에 가린다.

종료 코드: 오류가 난 TU 가 있으면 FAILURE.
"""

from __future__ import annotations

import argparse
import contextlib
import filecmp
import functools
import hashlib
import io
import os
import re
import shutil
import tempfile
import time
from collections.abc import Callable
from dataclasses import dataclass, replace
from pathlib import Path

from common import project_constants
from common.script_command import Command, ScriptContext
from common.cpp_text import strip_comments_and_strings
from common.compile_database import (expand_entry, BUILT_CXX_FOLDERS, FORCED_INCLUDE_PATTERN, HEADER_EXTENSIONS, INCLUDE_INDEX_FOLDER_NAME, PCH_HEADER_NAME, QUOTED_INCLUDE,
                                     SOURCE_EXTENSIONS, IncludeIndex,
                                     added_files, changed_files, find_change_base, validate_skipped, lower_priority, read_database, read_other_platform_folders,
                                     require_current_build, rewrite_command, unquote_argument)
from common.exit_code import ExitCode
from common.git import list_changed_files, run_git_or_raise
from common.host_platform import is_windows_host
from common.layer_table import MODULE_ROOT_FOLDER, find_core_layer, find_layer, get_editor_layer_name, read_core_layer_map, read_layer_table
from common.project_paths import get_project_root, is_test_path
from common.project_constants import (CMAKE_PRESETS_FILE, DIR_TOOLS_REFLECTION_TEMPLATES, EXT_REFLECTION_GEN_INLINE, EXT_REFLECTION_MANIFEST, EXT_REFLECTION_TEMPLATE, PUSHED_BASE,
                                      RELEASE_PRESET, RELEASE_SERVER_PRESET)
from common.run_process import run_process
from common.parallel import map_in_threads
from common.result_cache import ResultCache
from common.verify_config import MemoryAdmission
from generators.editor_layer_guards import collect_editor_guards, read_editor_layer_rules
from generators.generator_output import GeneratorError, find_generators, write_generated_file
from generators.module_layer_guards import collect_all_module_layer_guards
from generators.target_guards import (CLIENT_GUARD_NAME, DEV_ALLOW_FOLDER_NAME, GUARD_FOLDER_NAME, MODULE_KINDS, RULE_FILE as TARGET_RULE_FILE, SERVER_GUARD_NAME, get_guard_name,
                                      read_guard_units, write_dev_allow_folders, write_guard_set, write_target_guard_folders)
from common.config_file import require_config, require_value
from common.cpp_text import is_reflection_input
from common.module_manifest import read_module_manifests

#: 유니티 빌드 구성이어도 된다 — 묶음 TU 는 담은 파일로 푼다. 개발 중 늘 짓는 구성이라 생성 헤더가 가장 새것이다.
DEFAULT_PRESET = RELEASE_PRESET
#: 전용 서버 구성. 서버 전용 타깃 가드(`guards/serverbuild`, Renderer · Audio · UI · Client/ 를 막는다)가 이 구성의 명령에만 있어 Release 만 보면 놓친다.
SERVER_PRESET = RELEASE_SERVER_PRESET
DEFAULT_JOBS = 8
PROGRESS_STEP = 100
#: 같은 명령을 쓰는 TU 가 이 수 이상이면 강제 포함 헤더를 PCH 로 한 번만 읽는다(`share_pch`). PCH 하나를 짓는 값이 TU 두셋을 그대로 읽는 값과 비슷하다.
PCH_MIN_UNITS = 4
#: 명령 끝의 원본 파일(` -c -- X.cpp` · ` -c X.cpp`) — 떼고 이 트리의 파일을 붙인다.
SOURCE_ARGUMENT_PATTERN = re.compile(r"\s-c(\s+--)?\s+\S+\s*$")
OUTPUT_ARGUMENT_PATTERN = re.compile(r"\s/F[od]\S+")
#: 본 트리 빌드 폴더 안의 가드 자리(`<빌드>/generated/sw/<X>Guards` 층 가드, `<빌드>/guards` 타깃 가드). 워크트리는 자기 표로 다시 만든 폴더로 바꾼다.
LAYER_GUARD_PATH_TAIL = r"build[/\\][^/\\\s\"]+[/\\](?=generated[/\\]sw[/\\]\w*Guards\b)"
TARGET_GUARD_PATH_TAIL = r"build[/\\][^/\\\s\"]+[/\\](?=" + GUARD_FOLDER_NAME + r"[/\\])"
#: `Dev/` 소스의 잇는 파일 폴더(`<빌드>/guards/devallow`). 잇는 파일이 Source 절대 경로를 include 하므로 워크트리는 표가 같아도 늘 자기 것을 쓴다(`write_dev_allow_folders`).
DEV_ALLOW_GUARD_PATH_TAIL = r"build[/\\][^/\\\s\"]+[/\\](?=" + GUARD_FOLDER_NAME + r"[/\\]" + DEV_ALLOW_FOLDER_NAME + r"[/\\])"
#: 타깃 가드(단위 폴더 1 만 3 천여 장)를 처음 쓰는 값을 아끼려고 입력 표가 main 과 같으면 본 트리 것을 읽는다(층 가드 1 만 1 천 장은 47 초, 다음부터 4 초). 잇는 파일만은 예외다.
#: shortcut: 이 트리에만 있는 새 헤더의 타깃 가드는 없다 — 새 헤더를 다른 타깃이 include 하는 위반은 통합 빌드가 본다.
TARGET_RULE_BASE = "main"
TARGET_RULE_PATHS = ("Config/Rules/Layers/TargetLayers.toml", "Config/Rules/Build/TargetFolders.json", ":(glob)Source/**/*.module.json")
#: 컴파일 플래그 · 매크로 정의를 정하는 파일. 워크트리가 main 과 다르면 본 트리 컴파일 DB 의 정의가 이 트리와 어긋난다.
CMAKE_RULE_PATHS = ("cmake", "CMakeLists.txt", ":(glob)**/CMakeLists.txt", CMAKE_PRESETS_FILE)
#: 워크트리 가드 폴더(트리마다 하나, 시스템 임시 폴더). 가드 파일 스탬프가 같으면 다시 쓰지 않아 두 번째 실행부터 바뀐 가드만 쓴다.
#: 이름이 짧은 것은 가드 경로 260 자 한도(`write_guard_files`) 때문이다 — 본 트리 `build/<프리셋>/guards` 보다 길면 깊은 헤더에서 멈춘다.
TREE_GUARD_FOLDER_NAME = "sw-guards"
#: 워크트리 층 가드 묶음의 해시(`write_tree_guards`). 같으면 가드 파일을 대조하지 않는다.
LAYER_GUARD_DIGEST_NAME = "layer-guards.digest"
#: 리플렉션 .cpp 의 산출물 자리를 채우는 대역(`<이름>.cpp.gen.inl`) 폴더 — 생성 코드가 늘 include 하는 헤더만 담아 층 가드가 그 include 를 본다.
REFLECTION_PLACEHOLDER_FOLDER_NAME = "reflection"
#: 생성 코드 머리(`FileHeader.tpl`)의 include 가운데 대역에 넣지 않을 것 — 모듈 pch 와 원본 자리 표시.
REFLECTION_HEADER_SKIP = {"pch.h", "$SourcePath"}
ERROR_PATTERN = re.compile(r"(?::| )(?:fatal )?error: ")
MAX_ERRORS_PER_UNIT = 5
#: 모듈 안 층 가드(`generated/sw/CoreLayerGuards/layer3` 류). 빌린 TU 의 층이 헤더의 층과 다를 수 있어 헤더 모드에서 뺀다. 층 검사는 TU 모드가 한다.
LAYER_GUARD_INCLUDE_PATTERN = re.compile(r"\s-I\S*[/\\]generated[/\\]sw[/\\]\w*Guards\b\S*")
#: 층 표 모듈의 층 가드 include 한 개(`-I…/generated/sw/EngineLayerGuards/layer3`, 층 3 헤더의 가드). DB 명령의 층은 본 트리를 지을 때의 표라
#: 옮긴 파일 · 키를 바꾼 파일은 이 트리의 표와 다르다. TU 를 고를 때 파일마다 이 트리의 표로 다시 고른다(`retarget_layer_guard`).
MODULE_LAYER_GUARD_PATTERN = re.compile(r"\s-I(?P<prefix>\S*?[/\\]generated[/\\]sw[/\\])(?P<module>Core|Engine|GameFramework|Editor)LayerGuards[/\\]layer\d+(?=\s|$)")
#: 타깃 가드 단위 include 한 개(`-I<빌드>/guards/path/Editor` · `…/guards/module/3-1a2b3c4d`). 첫째 묶음은 `guards` 까지의 앞머리, 둘째는 단위 이름이다.
TARGET_GUARD_INCLUDE_PATTERN = re.compile(r"\s-I(\S*?[/\\]" + GUARD_FOLDER_NAME + r"[/\\])(\S+)")
#: 개발 전용 .cpp(CMake `sw_allow_dev_headers` 의 `/Dev/.*\.cpp$` 와 같다).
DEV_SOURCE_PATTERN = re.compile(r"/Dev/.*\.cpp$")
#: 빠진 선언 오류에서 그 이름(`unknown type name 'Foo'` 의 Foo).
MISSING_NAME_PATTERN = re.compile(r"error: (?:unknown type name|use of undeclared identifier|no (?:template|type|member) named|"
                                  r"variable has incomplete type|member access into incomplete type|incomplete type) '(?:const )?([^']+)'")
#: 오류 줄 앞의 파일(`D:\…\Source\Engine/X.h(98,9): error:`). 빠진 include 는 고른 헤더가 아니라 그것이 끌어온 헤더에 있을 수 있다.
ERROR_FILE_PATTERN = re.compile(r"^\s*(.+?)\((\d+),\d+\): (?:fatal )?error: ")
#: 본 트리 빌드가 지은 파서와 대상마다의 응답 파일 두 개(`cmake/Modules/Build/ReflectionCodeGen.cmake` 의 sw_add_reflection_step).
REFLECTION_PARSER_PATH = Path("BuildTools/ReflectionParser.exe")
REFLECTION_RESPONSE_FILES = ("ReflectionParser.rsp", "ReflectionParser.target.rsp")
#: 생성 파일을 짓는 묶음 TU 이름(`sw_plan_reflection_outputs` 의 접두어)과 그 묶음이 담는 생성 파일 확장자.
REFLECTION_UNITY_PATTERN = re.compile(r"(ReflectionBundle|ReflectionMetaBundle)\.\d+\.cpp")
REFLECTION_UNITY_EXTENSIONS = {"ReflectionBundle": ".gen.cpp", "ReflectionMetaBundle": ".gen.meta.cpp"}
#: 응답 파일에 없는 새 파일이 리플렉션 입력인지 본다(구성의 `sw_has_reflection_macro` 자리).
REFLECTION_MACRO_PATTERN = re.compile(r"^\s*(?:REFLECT|ENUM)\s*\(", re.MULTILINE)
#: 파서에 컴파일해 넣는 규칙(파서 소스 · 주석 키 표). 이 트리가 바꿨으면 본 트리 실행 파일의 결과는 거짓 오류다.
PARSER_SOURCE_FOLDERS = ("Source/Programs/ReflectionParser", "Source/Core/Predefined")
PARSER_ERROR_PATTERN = re.compile(r"\[Error\] - (.*)$")
GUARD_FOLDER_PATTERN = re.compile(r"[/\\]guards[/\\]")
COMPILER_TOKEN_PATTERN = re.compile(r'^\s*("[^"]*"|\S+)')
#: 스탬프 시각은 Windows FILETIME(1601 년부터 100 ns, `GeneratedFileUtil::getWriteTime`)이다. 파이썬 `st_mtime_ns`(1970 년부터 ns)를 같은 단위로 바꾼다.
WINDOWS_TIME_EPOCH_OFFSET = 116444736000000000
#: configure 생성 헤더를 다시 쓰는 폴더(워크트리 가드 폴더 아래). 그 아래 `sw/config` 가 본 트리 `<빌드>/generated/sw/config` 자리다.
CONFIG_HEADER_FOLDER_NAME = "config"
#: configure 생성기 가운데 가드를 쓰는 것 — `write_tree_guards` 가 이미 쓴다(타깃 가드는 표가 같으면 건너뛴다).
GUARD_GENERATOR_MODULES = {"generators.module_layer_guards", "generators.editor_layer_guards", "generators.target_guards"}
#: configure 가 `configure_file` 로 채우는 상수 헤더의 틀과 결과 이름(`GenerateConfigConstants.cmake` 4). `@SW_<상수>@` 자리는 project_constants.py 의 같은 이름 상수다.
CONFIG_CONSTANTS_TEMPLATE = "cmake/Templates/ConfigConstants.h.in"
CONFIG_CONSTANTS_HEADER = "ConfigConstants.h"
CMAKE_PLACEHOLDER_PATTERN = re.compile(r"@(SW_\w+)@")
#: DLL 경계 검사(`find_export_problems`). 링크 줄(`build Bin\X.dll: CXX_SHARED_LIBRARY_LINKER__X_Release <입력> | <암묵 입력> || <순서>`)과 클래스 머리 · 선언 꼴.
NINJA_LINK_PATTERN = re.compile(r"^build (\S+?)(?: [^:\n]*)?: (\w*_LINKER__\w+)(.*)$", re.MULTILINE)
EXPORT_MACRO_PATTERN = re.compile(r"\b\w+_API\b")
CLASS_HEAD_PATTERN = re.compile(r"^\s*(?:struct|class)\s+((?:[\w:]+(?:\([^)]*\))?\s+)*?)(\w+)(?:\s+final)?\s*(?::(?!:).*)?$")
STATIC_WORD_PATTERN = re.compile(r"\bstatic\b")
FUNCTION_NAME_PATTERN = re.compile(r"(\w+)\s*\(")
#: 링크할 정의가 따로 없는 선언(인라인 · 상수식 · 지운 함수)과 스스로 내보낸 함수.
NOT_LINKED_PATTERN = re.compile(r"\b(?:inline|constexpr|consteval|\w*FORCEINLINE\w*)\b|\b\w+_API\b|=\s*(?:delete|default)\b")
DIFF_RANGE_PATTERN = re.compile(r"^@@ -\d+(?:,\d+)? \+(\d+)(?:,(\d+))? @@")
#: 머티리얼 그래프 생성물(`App --refresh-material-graphs` 가 쓴다)의 입력 · 출력 자리. 생성 셰이더 이름에 HLSL 해시가 들어가는데 그 해시는 C++ 컴파일러를 돌려야 나와
#: 빌드 없는 단계는 낡았는지 판정하지 못한다. 그래서 "입력이 바뀌었는데 생성물은 그대로" 만 알린다(판정은 `App --check-material-graphs`, ctest ToolCheck.materialGraphs).
MATERIAL_GRAPH_INPUT_FOLDER = "Source/Dev/Tools/Material/"
MATERIAL_GRAPH_INPUT_SUFFIXES = (".matgraph.xml", ".matnodes.xml")
MATERIAL_GRAPH_OUTPUT_FOLDER = "/shaders/matgraph/"
MATERIAL_GRAPH_OUTPUT_SUFFIX = ".gen.material"
#: 결과 캐시(본 트리 기준, `clean-dev-caches` 가 `DevConfig._cacheEviction` 으로 정리한다).
CACHE_DIR = Path("Saved") / "SyntaxCache"
#: 키 재료의 판. 키 재료 · 의존 목록 꼴을 바꾸면 올린다.
CACHE_FORMAT = "1"
#: 컴파일러가 읽은 파일을 한 줄씩 찍게 하는 플래그와 그 줄 머리(clang-cl 은 표준 출력에 찍는다).
SHOW_INCLUDES_FLAG = "/showIncludes"
INCLUDE_NOTE_PREFIX = "Note: including file:"
#: 실행 · 트리마다 이름이 다른 폴더의 자리표시자(`ResultCache.set_root`).
GUARD_ROOT_PLACEHOLDER = "<SW_GUARDS>"
JOB_ROOT_PLACEHOLDER = "<SW_JOB>"
#: 가드를 정하는 규칙 입력. 통과한 TU 는 가드 파일을 읽지 않아 읽은 파일 목록에 없다 — 규칙이 바뀌어 새 `#error` 가드가 읽던 헤더를 가려도 목록은 그대로라 키에 넣는다.
RULE_INPUT_PATHS = ("Config/Rules", ":(glob)Source/**/*.module.json")


def find_material_graph_rebake(list_path: list[str]) -> list[str]:
    """바뀐 파일 @p list_path(저장소 기준 `/` 경로) 가운데 그래프 생성물에 닿는 입력. 생성물도 함께 바뀌었으면 빈 목록이다(이미 다시 구웠다)."""
    if any(path.endswith(MATERIAL_GRAPH_OUTPUT_SUFFIX) or (path.startswith("Content/") and MATERIAL_GRAPH_OUTPUT_FOLDER in path) for path in list_path):
        return []
    return [path for path in list_path
            if (path.startswith(MATERIAL_GRAPH_INPUT_FOLDER) and not is_test_path(path)) or path.endswith(MATERIAL_GRAPH_INPUT_SUFFIXES)]


@dataclass(frozen=True)
class SyntaxUnit:
    """TU 하나 — @p arguments 는 원본 파일을 뺀 컴파일 명령이다."""
    file: Path
    directory: str
    arguments: str


def strip_arguments(command: str) -> str:
    """원본 · 산출물 자리를 뺀 명령."""
    return OUTPUT_ARGUMENT_PATTERN.sub("", SOURCE_ARGUMENT_PATTERN.sub("", command))


def rewrite_guard_paths(command: str, main_root: Path, tree_guard_dir: Path, rebuild_target_guards: bool) -> str:
    """본 트리 빌드의 층 가드 폴더와 `Dev/` 잇는 파일 폴더(@p rebuild_target_guards 면 타깃 가드 폴더 전부)를 @p tree_guard_dir(이 트리의 표로 쓴 같은 꼴의 폴더) 로 바꾼다.
    확장 모듈 자기 View 가드(`<빌드>/Source/…ModelViewGuards`)는 본 트리 것이다."""
    tail = f"(?:{LAYER_GUARD_PATH_TAIL}|{TARGET_GUARD_PATH_TAIL})" if rebuild_target_guards else f"(?:{LAYER_GUARD_PATH_TAIL}|{DEV_ALLOW_GUARD_PATH_TAIL})"
    for separator in ("/", "\\"):
        main_text = str(main_root).replace("\\", "/").replace("/", separator) + separator
        guard_text = str(tree_guard_dir).replace("\\", "/").replace("/", separator) + separator
        command = re.sub(re.escape(main_text) + tail, lambda _: guard_text, command, flags=re.IGNORECASE)
    return command


def find_stale_guard_layout(build_dir: Path) -> str | None:
    """본 트리 빌드(@p build_dir)의 가드가 이 트리의 생성기보다 옛 꼴이면 그 까닭, 아니면 None. 옛 꼴은 타깃 가드가 가드마다 폴더 하나, 층 가드가 층 K 부분마다 위 층 전부다.
    옛 꼴 명령을 이 트리 꼴로 읽으면 넣을 타깃 단위 폴더가 없고, 층 K 부분이 자기 층 헤더에 걸리거나 바로 위 층 헤더를 놓친다."""
    config_dir = build_dir / "generated" / "sw" / "config"
    target_file = config_dir / "TargetLayers.cmake"
    if target_file.is_file() and "SW_TARGET_LAYER_GUARD_UNITS_" not in target_file.read_text(encoding="utf-8"):
        return f"{target_file} 에 타깃 가드 단위 목록(SW_TARGET_LAYER_GUARD_UNITS_)이 없다"
    for module in MODULE_ROOT_FOLDER:
        layer_file = config_dir / f"{module}Layers.cmake"
        match = re.search(rf'^set\(SW_{module.upper()}_LAYER_LIST "([^"]+)"\)', layer_file.read_text(encoding="utf-8"), re.MULTILINE) if layer_file.is_file() else None
        lowest = None if match is None else build_dir / "generated" / "sw" / f"{module}LayerGuards" / f"layer{min(int(value) for value in match.group(1).split(';'))}"
        if lowest is not None and lowest.is_dir():
            return f"맨 아래 층 가드 폴더 {lowest} 가 있다(층마다 그 층 헤더만 담는 꼴은 이 폴더를 쓰지 않는다)"
    return None


def has_target_rule_change(tree_root: Path) -> bool:
    """이 트리가 main 과 타깃 가드 입력(TargetLayers.toml · 모듈 매니페스트)이 다르면 참이다."""
    return bool(list_changed_files(tree_root, TARGET_RULE_BASE, pathspec=TARGET_RULE_PATHS))


def get_tree_guard_dir(tree_root: Path) -> Path:
    """워크트리 전용 가드 폴더(시스템 임시 폴더, 트리 경로마다 하나)."""
    return Path(tempfile.gettempdir()) / TREE_GUARD_FOLDER_NAME / hashlib.sha256(tree_root.resolve().as_posix().lower().encode("utf-8")).hexdigest()[:8]


def write_tree_guards(tree_guard_dir: Path, rebuild_target_guards: bool) -> None:
    """이 트리의 층 표(@p rebuild_target_guards 면 타깃 표도, 아니면 타깃 표의 `Dev/` 잇는 파일만)로 가드를 @p tree_guard_dir 에 쓴다 — configure 생성기와 같은 함수라 판정이 같다.
    표가 틀리면 GeneratorError(configure 와 같은 글)."""
    map_guard = collect_all_module_layer_guards()
    map_guard.update(collect_editor_guards(get_project_root(), read_editor_layer_rules(get_project_root())))
    # 가드 묶음이 지난 실행과 같으면 쓰지 않는다. 쓰기 전 폴더와 대조(가드 파일 1 만여 장 훑기)가 데운 실행 고정비의 가장 큰 몫이었다(8 s 가운데 6 s 쯤).
    digest = hashlib.sha256(repr(sorted((name, sorted(headers), content) for name, (headers, content) in map_guard.items())).encode("utf-8")).hexdigest()
    digest_file = tree_guard_dir / "generated" / LAYER_GUARD_DIGEST_NAME
    if not digest_file.is_file() or digest_file.read_text(encoding="utf-8") != digest:
        digest_file.unlink(missing_ok=True)   # 쓰다 멈추면 다음 실행이 다시 쓴다
        write_guard_set(tree_guard_dir / "generated" / "sw", map_guard)
        digest_file.parent.mkdir(parents=True, exist_ok=True)
        digest_file.write_text(digest, encoding="utf-8")
    if rebuild_target_guards:
        write_target_guard_folders(tree_guard_dir / GUARD_FOLDER_NAME)
    else:
        write_dev_allow_folders(tree_guard_dir / GUARD_FOLDER_NAME)


def render_config_constants(template_text: str, main_header_text: str) -> str:
    """상수 헤더 틀 @p template_text 를 채운다. 자리가 모두 project_constants.py 의 글 상수인 줄은 이 트리 값으로 채운다.
    그 밖의 자리(configure 가 셈하는 `SW_SHIPPING_GAME_NAME` 류)가 든 줄은 본 트리 configure 가 쓴 헤더 @p main_header_text 의 같은 꼴 줄을 그대로 쓴다.
    그런 줄이 없으면 GeneratorError 다(짐작해 채우지 않는다)."""
    list_line: list[str] = []
    for line in template_text.splitlines():
        list_unknown = [name for name in CMAKE_PLACEHOLDER_PATTERN.findall(line) if isinstance(getattr(project_constants, name.removeprefix("SW_"), None), str) is False]
        if list_unknown:
            pattern = CMAKE_PLACEHOLDER_PATTERN.sub(lambda _: "(.*?)", re.escape(line))
            matched = re.search("^" + pattern + r"\r?$", main_header_text, re.MULTILINE)
            if matched is None:
                raise GeneratorError(CONFIG_CONSTANTS_TEMPLATE, f"{', '.join(list_unknown)} 는 configure 가 셈하는 값인데 본 트리 {CONFIG_CONSTANTS_HEADER} 에 같은 꼴 줄이 없다 — 본 트리를 다시 configure 한다")
            list_line.append(matched.group(0).rstrip("\r"))
            continue
        list_line.append(CMAKE_PLACEHOLDER_PATTERN.sub(lambda match: getattr(project_constants, match.group(1).removeprefix("SW_")), line))
    return "\n".join(list_line) + "\n"


def write_tree_config_headers(output_root: Path, main_config_dir: Path) -> list[str]:
    """이 트리의 configure 생성기(가드 생성기 뺌)와 상수 헤더 틀(`render_config_constants`, 본 트리 헤더는 @p main_config_dir)로 `<output_root>/sw/config` 를 쓴다 —
    configure 와 같은 함수 · 틀이다. 진 생성기의 글(`GeneratorError`)을 돌려준다. 같은 내용이면 다시 쓰지 않는다(`write_generated_file`)."""
    list_error: list[str] = []
    for generator in find_generators():
        if type(generator).__module__ in GUARD_GENERATOR_MODULES:
            continue
        try:
            with contextlib.redirect_stdout(io.StringIO()):   # 생성기마다 찍는 "Wrote · Up to date" 줄은 이 명령의 결과가 아니다
                generator.generate(output_root / "sw" / "config")
        except GeneratorError as exception:
            list_error.append(str(exception))
    main_header = main_config_dir / CONFIG_CONSTANTS_HEADER
    try:
        text = render_config_constants((get_project_root() / CONFIG_CONSTANTS_TEMPLATE).read_text(encoding="utf-8"),
                                       main_header.read_text(encoding="utf-8") if main_header.is_file() else "")
        write_generated_file(output_root / "sw" / "config" / CONFIG_CONSTANTS_HEADER, text, tag="syntax", quiet=True)
    except GeneratorError as exception:
        list_error.append(str(exception))
    return list_error


def get_file_time(path: Path) -> int:
    """스탬프와 같은 단위(FILETIME)의 쓰기 시각. 없으면 0 이다."""
    try:
        return os.stat(path).st_mtime_ns // 100 + WINDOWS_TIME_EPOCH_OFFSET
    except OSError:
        return 0


def read_tool_time(parser: Path, main_root: Path) -> int:
    """본 트리 파서 실행 파일과 템플릿 가운데 가장 새 시각 — 스탬프가 이보다 오래면 그 생성물은 옛 파서 것이다(`IncrementalCheck` 의 도구 시각).
    shortcut: 파서 설정 JSON 은 보지 않는다 — 설정만 바꾸고 다시 짓지 않은 본 트리는 놓친다. 설정 낡음이 거짓 오류를 내면 `config._listLoadedFile` 목록을 응답 파일에서 읽는다."""
    list_tool = [parser, *(main_root / DIR_TOOLS_REFLECTION_TEMPLATES).glob(f"*{EXT_REFLECTION_TEMPLATE}")]
    return max(map(get_file_time, list_tool), default=0)


class GeneratedStaleCheck:
    """본 트리 리플렉션 생성물이 이 트리에서 최신인지 스탬프(`GeneratedManifest`)로 본다. 입력 · 의존마다 본 트리 파일의 시각이 적힌 시각과 같고,
    Source 아래면 이 트리의 글이 본 트리 글과 같아야 최신이다(파서 `IncrementalCheck::isUpToDate` 에 "이 트리가 바꿨는가" 를 더한 것). 파일마다 한 번만 잰다."""

    def __init__(self, main_root: Path, tree_root: Path, tool_time: int) -> None:
        self._main_prefix = main_root.as_posix().lower() + "/"
        self._main_root = main_root
        self._tree_root = tree_root
        self._compare_tree = main_root.resolve() != tree_root.resolve()
        self._tool_time = tool_time
        self._map_reason: dict[tuple[str, int], str | None] = {}

    def find_reason(self, stamp: Path) -> str | None:
        """@p stamp 의 생성물이 낡은 까닭. 최신이면 None."""
        if not stamp.is_file():
            return f"{stamp.name} 가 없다(자리 표시자)"
        if get_file_time(stamp) < self._tool_time:
            return "본 트리 파서 · 템플릿이 생성물보다 새것이다"
        lines = stamp.read_text(encoding="utf-8", errors="replace").splitlines()
        for line in lines[1:]:
            words = line.split(" ", 2)
            if words[0] == "input" and len(words) == 2:
                reason = self._find_cached_reason(lines[0], int(words[1]))
            elif words[0] == "dep" and len(words) == 3:
                reason = self._find_cached_reason(words[2], int(words[1]))
            else:
                continue
            if reason is not None:
                return reason
        return None

    def _find_cached_reason(self, path: str, recorded: int) -> str | None:
        key = (path.replace("\\", "/").lower(), recorded)
        if key not in self._map_reason:
            self._map_reason[key] = self._measure(Path(path), key[0], recorded)
        return self._map_reason[key]

    def _measure(self, path: Path, lowered: str, recorded: int) -> str | None:
        inside = lowered.startswith(self._main_prefix)
        shown = path.as_posix()[len(self._main_prefix):] if inside else path.as_posix()
        if recorded == 0 or get_file_time(path) != recorded:
            return f"본 트리 {shown} 가 생성 뒤에 바뀌었다"
        if self._compare_tree and inside and lowered[len(self._main_prefix):].startswith("source/"):
            tree_path = self._tree_root / shown
            if not tree_path.is_file() or not filecmp.cmp(path, tree_path, shallow=False):
                return f"이 트리가 {shown} 를 바꿨다"
        return None


def find_stale_inlines(selected: dict[str, SyntaxUnit], map_folder: dict[str, Path], main_root: Path, tree_root: Path, stale_check: GeneratedStaleCheck) -> dict[str, str]:
    """고른 TU 가운데 본 트리 `<이름>.cpp.gen.inl` 이 이 트리에서 낡은 리플렉션 .cpp: TU 열쇠 → 까닭. 응답 파일에 없는 새 .cpp 는 `find_reflection_problems` 가 본다.
    shortcut: 헤더 입력의 `.gen.h`(FlagOps 우산이 모든 TU 에 강제 포함)는 보지 않는다 — ENUM(Flags) 를 지우거나 옮겨 거짓 오류가 나면 우산의 include 를 따라 더한다."""
    stale: dict[str, str] = {}
    for key, unit in selected.items():
        if unit.file.suffix.lower() != ".cpp" or not unit.file.is_relative_to(tree_root):
            continue
        folder = map_folder.get(f"{main_root.as_posix().lower()}/{unit.file.relative_to(tree_root).as_posix().lower()}")
        if folder is None:
            continue
        reason = stale_check.find_reason(folder / f"{unit.file.name}{EXT_REFLECTION_GEN_INLINE}{EXT_REFLECTION_MANIFEST}")
        if reason is not None:
            stale[key] = reason
    return stale


def read_reflection_inline_includes(tree_root: Path) -> list[str]:
    """생성 코드가 늘 include 하는 헤더(파서 템플릿 `FileHeader.tpl` 의 include, pch · 원본 자리 뺌). .cpp 산출물(`CodeGenerator::generateInline`)도 같은 헤더로 시작한다."""
    text = (tree_root / DIR_TOOLS_REFLECTION_TEMPLATES / "FileHeader.tpl").read_text(encoding="utf-8")
    return [include for include in QUOTED_INCLUDE.findall(text) if include not in REFLECTION_HEADER_SKIP]


def find_reflection_problems(list_file: list[Path], tree_root: Path, placeholder_dir: Path) -> list[str]:
    """바뀐 리플렉션 .cpp(줄 머리 REFLECT · ENUM)가 `<이름>.cpp.gen.inl` 을 include 하는지 본다(파서 오류 `ReflectionPipeline.InlineNotIncluded` 자리).
    빠지지 않은 파일은 @p placeholder_dir 에 대역 inl 을 써 본 트리의 옛(또는 없는) 산출물 대신 읽게 한다 — 대역의 include 가 층 가드에 걸리면 그 파일 층이 생성 코드보다 낮은 것이다.
    shortcut: 대역은 형식에 따라 붙는 include(핸들 인자 · 일괄 틱 · StateIO)와 등록 코드를 빼므로 그 컴파일 오류는 실제 빌드가 본다."""
    list_problem: list[str] = []
    list_include = read_reflection_inline_includes(tree_root)
    for path in list_file:
        if path.suffix.lower() != ".cpp" or not path.is_file():
            continue
        text = path.read_text(encoding="utf-8", errors="replace")
        if not is_reflection_input(path.name, text):
            continue
        inline_name = f"{path.name}{EXT_REFLECTION_GEN_INLINE}"
        if inline_name not in QUOTED_INCLUDE.findall(text):
            list_problem.append(f"{path.resolve().relative_to(tree_root.resolve()).as_posix()}: 리플렉션 형식이 있는데 \"{inline_name}\" 를 include 하지 않는다 — "
                                "파일 끝 전역 범위에 그 include 를 더한다(ReflectionPipeline.InlineNotIncluded)")
            continue
        placeholder_dir.mkdir(parents=True, exist_ok=True)
        (placeholder_dir / inline_name).write_text("".join(f'#include "{include}"\n' for include in list_include), encoding="utf-8")
    return list_problem


def add_first_include(arguments: str, folder: Path) -> str:
    """컴파일러 바로 뒤에 @p folder 를 첫 include 자리로 넣는다(`#include "…"` 는 원본 폴더 다음으로 -I 를 앞에서부터 찾는다)."""
    return re.sub(r'^("[^"]*"|\S+)', lambda match: f'{match.group(1)} "-I{folder.as_posix()}"', arguments, count=1)


def make_units(database: list[dict], main_root: Path, tree_root: Path, tree_guard_dir: Path | None = None, rebuild_target_guards: bool = True) -> dict[str, SyntaxUnit]:
    """컴파일 DB 의 Source · Test TU(`BUILT_CXX_FOLDERS`)를 이 트리의 파일로 푼다(열쇠는 `source/…` · `test/…` 소문자). 따로 짓는 항목이 묶음에 든 것보다 앞선다.
    이 트리에 없는 파일은 뺀다. 워크트리면 가드 폴더를 @p tree_guard_dir(`write_tree_guards`) 로 바꾼다. 본 트리 빌드의 가드는 본 트리 표로 만든 것이다."""
    root_prefix = main_root.as_posix().lower() + "/"
    folder_prefixes = tuple(f"{root_prefix}{folder.lower()}/" for folder in BUILT_CXX_FOLDERS)
    units: dict[str, SyntaxUnit] = {}
    # 한 대상의 항목은 원본 · 산출물만 다르다. 고쳐 쓰기(pch 헤더 읽기 · 경로 정규식)를 대상마다 한 번만 한다.
    map_arguments: dict[str, str] = {}
    for entry in sorted(database, key=lambda item: "/unity/" in item["file"].replace("\\", "/").lower()):
        shared = strip_arguments(entry["command"])
        if shared not in map_arguments:
            map_arguments[shared] = make_unit_arguments(entry, main_root, tree_root, tree_guard_dir, rebuild_target_guards)
        arguments = map_arguments[shared]
        for file_path in expand_entry(entry):
            if not file_path.lower().startswith(folder_prefixes) or Path(file_path).suffix.lower() not in SOURCE_EXTENSIONS:
                continue
            relative = file_path[len(root_prefix):]
            tree_file = tree_root / relative
            if relative.lower() not in units and tree_file.is_file():
                units[relative.lower()] = SyntaxUnit(tree_file, entry["directory"], arguments)
    return units


def make_unit_arguments(entry: dict, main_root: Path, tree_root: Path, tree_guard_dir: Path | None, rebuild_target_guards: bool) -> str:
    """컴파일 DB 항목 하나를 이 트리의 TU 명령으로 바꾼다. 원본 · 산출물 자리를 빼고, 워크트리면 가드 폴더를 바꾼다."""
    arguments = strip_arguments(rewrite_command(entry["command"], main_root, tree_root))
    return arguments if tree_guard_dir is None else rewrite_guard_paths(arguments, main_root, tree_guard_dir, rebuild_target_guards)


def make_unity_units(database: list[dict], main_root: Path, tree_root: Path, tree_guard_dir: Path | None = None, rebuild_target_guards: bool = True) -> dict[str, SyntaxUnit]:
    """본 트리 빌드가 생성 파일을 짓는 묶음 TU(`ReflectionCodeGen.cmake` 의 sw_write_reflection_bundles) 명령: `<생성 폴더 소문자>/<생성 확장자>` → TU.
    묶음은 생성 폴더에 있어 Source 폴더의 층 가드를 받지 않는다. 헤더 폴더 명령을 빌리면 그 층보다 위 헤더를 include 하는 생성 코드가 가드에 걸린다."""
    bundles: dict[str, SyntaxUnit] = {}
    for entry in database:
        file_path = Path(entry["file"])
        match = REFLECTION_UNITY_PATTERN.fullmatch(file_path.name)
        if match is not None:
            key = f"{file_path.parent.as_posix().lower()}/{REFLECTION_UNITY_EXTENSIONS[match.group(1)]}"
            bundles.setdefault(key, SyntaxUnit(file_path, entry["directory"], make_unit_arguments(entry, main_root, tree_root, tree_guard_dir, rebuild_target_guards)))
    return bundles


def borrow_unit(relative: str, units: dict[str, SyntaxUnit], tree_root: Path, same_folder: bool = False) -> SyntaxUnit | None:
    """DB 에 없는 새 파일은 가장 가까운 폴더의 TU 명령을 빌린다(층 가드가 폴더마다 다르다) — 같은 폴더 안에서는 테스트 · 서버 · 클라이언트 갈래가 같은 것이 앞선다. 없으면 None.
    @p same_folder 면 자기 폴더에 DB 의 TU 가 있을 때만 빌린다. 서버처럼 폴더를 빼고 짓는 구성에서 위 폴더 명령을 빌리면 다른 대상의 층 가드로 보게 된다."""
    def make_branch(path: str) -> tuple[bool, ...]:
        return tuple(f"/{name}/" in path.lower() for name in ("tests", "server", "client"))

    wanted = make_branch(relative)
    folder = Path(relative).parent
    while len(folder.parts) > 1:
        prefix = folder.as_posix().lower() + "/"
        list_key = [key for key in units if key.startswith(prefix) and (not same_folder or "/" not in key[len(prefix):])]
        # 자기 폴더의 TU 가 아래 폴더(Model 같은 층 가드가 다른 폴더)보다 앞선다.
        list_key = [key for key in list_key if "/" not in key[len(prefix):]] or list_key
        if list_key:
            key = next((key for key in list_key if make_branch(key) == wanted), list_key[0])
            unit = units[key]
            return SyntaxUnit(tree_root / relative, unit.directory, retarget_target_guard(unit.arguments, relative, key))
        if same_folder:
            return None
        folder = folder.parent
    return None


@functools.cache
def read_tree_module_guards() -> tuple[tuple[str, tuple[str, ...]], ...]:
    """이 트리 매니페스트가 모듈별 가드를 거는 모듈의 (`Source/` 아래 폴더, 타깃 가드 이름들), 긴 폴더부터. 가드 이름은 configure 의 `sw_apply_module_layer_guard` 와 같다(종류 가드 + `module/<이름>`)."""
    list_module = [module for module in read_module_manifests(get_project_root() / "Source") if module.kind in MODULE_KINDS]
    return tuple(sorted(((module.folder, (module.kind.lower(), f"module/{get_guard_name(module)}")) for module in list_module), key=lambda entry: len(entry[0]), reverse=True))


def find_module_guards(relative: str) -> tuple[str, tuple[str, ...]] | None:
    """`Source/…` · 짝 `Test/Unit/…` 파일 @p relative 를 가진 모듈의 (폴더, 타깃 가드 이름들). 모듈별 가드를 받는 모듈 밖이면 None 이다. DB 키가 소문자라 대소문자를 가리지 않는다."""
    lowered = relative.lower()
    inner = next((lowered[len(prefix):] for prefix in ("source/", "test/unit/") if lowered.startswith(prefix)), None)
    if inner is None:
        return None
    return next((entry for entry in read_tree_module_guards() if inner.startswith(entry[0].lower() + "/")), None)


@functools.cache
def read_dev_allow_guards() -> frozenset[str]:
    """이 트리 `[devAllow]` 의 가드 이름 — 그 가드 타깃의 개발 전용 .cpp 가 `devallow/<가드>` 를 앞에 받는다."""
    return frozenset(require_value(require_config(TARGET_RULE_FILE), "devAllow", dict, TARGET_RULE_FILE))


@functools.cache
def read_tree_guard_units() -> dict[str, list[str]]:
    """이 트리 표 · 매니페스트의 가드 → 단위 이름. configure 가 `SW_TARGET_LAYER_GUARD_UNITS_<가드>` 를 쓰는 함수와 같다."""
    return read_guard_units(get_project_root() / "Source")


def retarget_target_guard(arguments: str, relative: str, borrowed: str) -> str:
    """빌린 명령(@p borrowed 의 것)의 타깃 가드를 @p relative 를 가진 모듈의 가드로 바꾼다. 둘이 같은 모듈이거나 @p relative 가 모듈 밖이면 그대로다.
    configure 전의 새 모듈(개발 기능 DLL 등) 파일이 이웃 타깃(DevTools)의 명령을 빌려 그 가드로 보이면 의존 키트 헤더가 거짓 위반이 된다. 구성 가드(서버 · 클라이언트)는 남긴다.
    개발 전용 .cpp · 테스트는 그 모듈 종류가 `[devAllow]` 에 있으면 `devallow/<종류>` 를 앞에 둔다(CMake `sw_allow_dev_headers` 와 같은 판정).
    넣을 단위 폴더가 없으면 RuntimeError 다. 없는 include 자리는 컴파일러가 말없이 건너뛰어 그 가드가 풀린 채 통과한다."""
    owner = find_module_guards(relative)
    if owner is None or owner == find_module_guards(borrowed):
        return arguments
    list_match = list(TARGET_GUARD_INCLUDE_PATTERN.finditer(arguments))
    if not list_match:
        return arguments
    # 워크트리의 잇는 파일 폴더는 단위 가드와 뿌리가 다르다(`rewrite_guard_paths`). 빌린 명령에 잇는 파일이 없으면 단위 가드의 뿌리를 쓴다.
    dev_allow_head = DEV_ALLOW_FOLDER_NAME + "/"
    list_unit_match = [match for match in list_match if not match.group(2).replace("\\", "/").startswith(dev_allow_head)] or list_match
    prefix = list_unit_match[0].group(1)
    dev_allow_prefix = next((match.group(1) for match in list_match if match.group(2).replace("\\", "/").startswith(dev_allow_head)), prefix)
    separator = prefix[-1]
    map_guard_unit = read_tree_guard_units()
    set_present = {match.group(2).replace("\\", "/") for match in list_match}
    # 구성 가드의 단위는 다른 가드와 나눠 쓸 수 있어 이름 하나로 가리지 않고, 그 가드의 단위가 모두 명령에 있는지로 가린다
    list_config = [guard for guard in (SERVER_GUARD_NAME, CLIENT_GUARD_NAME) if map_guard_unit[guard] and set(map_guard_unit[guard]) <= set_present]
    kind_guard = owner[1][0]
    is_dev_source = DEV_SOURCE_PATTERN.search(relative) is not None or is_test_path(relative)
    list_name = [f"{DEV_ALLOW_FOLDER_NAME}/{kind_guard}"] if is_dev_source and kind_guard in read_dev_allow_guards() else []
    for guard in (*owner[1], *list_config):
        list_name += [unit for unit in map_guard_unit[guard] if unit not in list_name]
    list_path = [(dev_allow_prefix if name.startswith(dev_allow_head) else prefix) + name.replace("/", separator) for name in list_name]
    list_missing = [path for path in list_path if not Path(path).is_dir()]
    if list_missing:
        raise RuntimeError(f"타깃 가드 단위 폴더가 없다: {list_missing[0]} 등 {len(list_missing)} 개 — 그 가드 폴더를 쓴 configure 가 이 트리의 가드 꼴보다 낡았다. 본 트리를 다시 configure 한다")
    flags = "".join(f" -I{path}" for path in list_path)
    kept = TARGET_GUARD_INCLUDE_PATTERN.sub("", arguments)
    position = list_match[0].start()
    return kept[:position] + flags + kept[position:]


@functools.cache
def read_tree_layer_maps() -> dict[str, dict[str, int]]:
    """이 트리의 층 표 `[layer]`(Core 는 `[sublayer]` 를 합친 표)."""
    return {"Core": read_core_layer_map(read_layer_table("Core")), **{module: read_layer_table(module)["layer"] for module in ("Engine", "GameFramework", "Editor")}}


def find_tree_layer(module: str, relative: str) -> int | None:
    """이 트리의 표가 .cpp @p relative(`Source/…` · `Test/Unit/…`)에 매긴 층(린트 · 생성기와 같은 판정). 표가 덮지 않으면 None 이다.
    단위 테스트 짝은 Engine · GameFramework 만 표를 따른다(Core 테스트는 Core CMake 가 맨 위 부분으로 짓고, Editor 테스트는 폴더 층 부분에 들지 않는다)."""
    map_layer = read_tree_layer_maps()[module]
    root = MODULE_ROOT_FOLDER[module]
    prefixes = (f"Source/{root}/", f"Test/Unit/{root}/") if module in ("Engine", "GameFramework") else (f"Source/{root}/",)
    prefix = next((prefix for prefix in prefixes if relative.startswith(prefix)), None)
    if prefix is None:
        return None
    inner = relative[len(prefix):]
    if module == "Core":
        return find_core_layer(map_layer, inner, is_source=True)
    if module == "Editor":
        return map_layer.get(get_editor_layer_name(inner))
    return find_layer(map_layer, inner)


def retarget_layer_guard(arguments: str, relative: str) -> str:
    """@p arguments 의 층 가드 자리를 이 트리의 표가 @p relative 에 매긴 층의 것(그보다 위 층마다 폴더 하나, CMake `sw_add_layer_guards`)으로 바꾼다(`find_tree_layer`).
    표가 그 파일을 덮지 않으면 그대로다. 빌린 명령(새 폴더로 옮긴 .cpp)과 표에서 키만 바꾼 .cpp 가 본 트리 층의 가드로 보여 거짓 위반이 나지 않게 한다."""
    list_match = list(MODULE_LAYER_GUARD_PATTERN.finditer(arguments))
    # 파일을 덮는 표의 모듈 것만 바꾸고 다른 모듈의 층 가드는 그대로 둔다
    covered = next(((module, layer) for module in dict.fromkeys(match.group("module") for match in list_match)
                    if (layer := find_tree_layer(module, relative)) is not None), None)
    if covered is None:
        return arguments
    module, layer = covered
    list_own = [match for match in list_match if match.group("module") == module]
    prefix = list_own[0].group("prefix")
    separator = prefix[-1]
    list_upper = sorted(upper for upper in set(read_tree_layer_maps()[module].values()) if upper > layer)
    flags = "".join(f" -I{prefix}{module}LayerGuards{separator}layer{upper}" for upper in list_upper)
    kept = MODULE_LAYER_GUARD_PATTERN.sub(lambda match: "" if match.group("module") == module else match.group(0), arguments)
    position = list_own[0].start()   # 그 앞의 글은 지우지 않아 자리가 그대로다
    return kept[:position] + flags + kept[position:]


def select_units(list_file: list[Path], units: dict[str, SyntaxUnit], main_root: Path, tree_root: Path, same_folder: bool = False,
                 include_dropping: frozenset[str] = frozenset(), index: IncludeIndex | None = None) -> tuple[dict[str, SyntaxUnit], list[str]]:
    """@p list_file 의 .cpp 와, 헤더를 (다른 헤더를 거쳐서라도) 포함하는 TU 모두. 둘째는 TU 에 닿지 못한 파일 — 이 구성이 짓지 않는 .cpp(본 트리에도 있는데 DB 에 없다)와
    포함하는 TU 가 하나도 없는 헤더. @p same_folder 는 새 .cpp 의 명령 빌리기를 자기 폴더로 묶는다(`borrow_unit`).
    강제 포함(pch · /FI 헤더)으로 받는 TU 는 둘일 때 함께 고른다: 바뀐 헤더가 강제 포함 헤더 자체거나, `#include` 줄을 뺀 헤더(@p include_dropping,
    `read_include_dropping_headers`)가 강제 포함 헤더에 닿을 때다. pch 에 기대던 TU 가 그 줄과 함께 선언을 잃는다(w-perf 가 엔진 pch 에서 다섯 헤더를 뺀 갈래).
    @p index 는 역 포함 표다(없으면 지은다). 트리 전체를 읽어 짓는 표라 서버 구성 패스와 나눠 쓴다."""
    selected: dict[str, SyntaxUnit] = {}
    list_unbuilt: list[str] = []
    list_header: list[str] = []
    for path in list_file:
        relative = path.resolve().relative_to(tree_root.resolve()).as_posix()
        if path.suffix.lower() in HEADER_EXTENSIONS | {".inl"}:
            list_header.append(relative)
            continue
        unit = units.get(relative.lower())
        if unit is None and not (main_root / relative).is_file():
            unit = borrow_unit(relative, units, tree_root, same_folder)
        if unit is None:
            list_unbuilt.append(relative)
        else:
            selected[relative.lower()] = replace(unit, arguments=retarget_layer_guard(unit.arguments, relative))
    index = index or make_include_index(tree_root)
    map_forced: dict[str, frozenset[str]] | None = None
    for root in list_header:
        # 헤더마다 따로 훑는다 — 함께 훑으면 앞 헤더가 지난 길을 건너뛰어 뒤 헤더가 TU 에 닿았는지 모른다.
        reached = False
        set_visited: set[str] = set()
        list_relative = find_including_sources(root, index, tree_root, set_visited)
        if map_forced is None:
            cache: dict[str, frozenset[str]] = {}
            map_by_arguments: dict[str, frozenset[str]] = {}   # 한 대상의 TU 는 명령이 같다
            map_forced = {}
            for key, unit in units.items():
                if unit.arguments not in map_by_arguments:
                    map_by_arguments[unit.arguments] = read_forced_headers(unit.arguments, main_root, tree_root, cache)
                map_forced[key] = map_by_arguments[unit.arguments]
        set_forced = set_visited if root.lower() in include_dropping else {root.lower()}
        list_relative += [units[key].file.relative_to(tree_root).as_posix() for key, forced in map_forced.items() if forced & set_forced]
        for relative in list_relative:
            if relative.lower() in units:
                unit = units[relative.lower()]
                selected[relative.lower()] = replace(unit, arguments=retarget_layer_guard(unit.arguments, relative))
                reached = True
            elif relative.lower() in selected:   # DB 에 없어 명령을 빌린 새 .cpp
                reached = True
        if not reached:
            list_unbuilt.append(root)
    return selected, list_unbuilt


def make_include_index(tree_root: Path, cache_folder: Path | None = None) -> IncludeIndex:
    """빌드가 컴파일하는 폴더(`BUILT_CXX_FOLDERS`) 전부의 역 포함 표. 테스트 TU 도 Source 헤더를 include 한다. @p cache_folder 는 `IncludeIndex` 와 같다."""
    return IncludeIndex(*(tree_root / folder for folder in BUILT_CXX_FOLDERS), cache_folder=cache_folder)


def find_including_sources(header: str, index: IncludeIndex, tree_root: Path, set_visited: set[str] | None = None) -> list[str]:
    """@p header(`Source/…` · `Test/…`)를 다른 헤더를 거쳐서라도 포함하는 .cpp(이 트리 기준 경로, 가까운 차례). include 글은 맨 앞 폴더 아래 경로다.
    @p set_visited 는 `IncludeIndex.find_including_units` 와 같다."""
    return list(index.find_including_units({header: (0, header)}, tree_root, set_visited))


#: 바뀐 줄의 `#include` 글(`-#include "Core/X.h"` · `+#include <vector>`).
DIFF_INCLUDE_PATTERN = re.compile(r'^([-+])[ \t]*#[ \t]*include[ \t]*[<"]([^>"]+)[>"]')


def read_include_dropping_headers(tree_root: Path, base: str) -> set[str]:
    """@p base 에서 작업 트리까지 `#include` 줄을 뺀 헤더(`source/…` · `test/…` 소문자). 같은 글을 다른 줄로 옮긴 것은 빼지 않은 것으로 본다."""
    map_change: dict[str, tuple[set[str], set[str]]] = {}
    current = ""
    pathspec = [f"{folder}/*{extension}" for folder in BUILT_CXX_FOLDERS for extension in sorted(HEADER_EXTENSIONS)]
    for line in run_git_or_raise(["diff", "-U0", "--no-color", "--no-renames", base, "--", *pathspec], cwd=tree_root).splitlines():
        if line.startswith("+++ "):
            current = line[len("+++ b/"):].lower() if line.startswith("+++ b/") else ""
        elif current and not line.startswith("--- ") and (match := DIFF_INCLUDE_PATTERN.match(line)):
            removed, added = map_change.setdefault(current, (set(), set()))
            (removed if match.group(1) == "-" else added).add(match.group(2))
    return {path for path, (removed, added) in map_change.items() if removed - added}


def read_forced_headers(arguments: str, main_root: Path, tree_root: Path, cache: dict[str, frozenset[str]]) -> frozenset[str]:
    """TU 명령이 강제 포함(/FI)하는 저장소 헤더(`source/…` 소문자). 빌드가 만든 강제 포함(`cmake_pch.hxx` · pch 진입 헤더)은 그 안의 include 로 푼다.
    역 포함 표는 `#include` 글만 읽는데 TU 는 pch 를 `#include "pch.h"`(폴더 없는 글)와 /FI 로 받아, pch 에 든 헤더에서 TU 로 건너가지 못한다."""
    roots = [(root.resolve().as_posix().lower() + "/") for root in (tree_root, main_root)]

    def resolve(path_text: str, depth: int) -> frozenset[str]:
        if path_text in cache:
            return cache[path_text]
        normalized = path_text.replace("\\", "/")
        lowered = normalized.lower()
        found: set[str] = set()
        prefix = next((root for root in roots if lowered.startswith(root)), None)
        if prefix is not None and not lowered[len(prefix):].startswith("build/"):
            found.add(lowered[len(prefix):])
        elif depth < 3 and Path(normalized).is_file():
            for include in QUOTED_INCLUDE.findall(Path(normalized).read_text(encoding="utf-8", errors="replace")):
                target = Path(include) if Path(include).is_absolute() else tree_root / "Source" / include
                if target.is_file():   # 빌드 폴더 옆 생성 헤더(`X.gen.h`)는 Source 에 없다
                    found |= resolve(target.as_posix(), depth + 1)
        cache[path_text] = frozenset(found)
        return cache[path_text]

    return frozenset().union(*(resolve(unquote_argument(path), 0) for path in FORCED_INCLUDE_PATTERN.findall(arguments)))


def strip_header_arguments(arguments: str, tree_root: Path) -> str:
    """
    PCH 강제 포함과 층 가드를 뺀 명령. PCH 가 헤더의 빠진 include 를 가리기 때문이다. PCH 강제 포함은 본 트리의 `cmake_pch.hxx`, 워크트리면 그것을 푼
    Source 헤더다(`rewrite_command`). 모듈 전체 강제 포함(build 의 `FlagOps.gen.h`)은 남긴다.
    """
    source_prefix = (tree_root / "Source").as_posix().lower() + "/"

    def keep(match: re.Match[str]) -> str:
        path = unquote_argument(match.group(1)).replace("\\", "/").lower()
        return "" if path.endswith(PCH_HEADER_NAME) or path.startswith(source_prefix) else match.group(0)

    return LAYER_GUARD_INCLUDE_PATTERN.sub("", FORCED_INCLUDE_PATTERN.sub(keep, arguments))


def make_header_units(list_header: list[Path], units: dict[str, SyntaxUnit], tree_root: Path, work_folder: Path,
                      other_platform_folders: set[str]) -> tuple[dict[str, SyntaxUnit], list[str], list[str]]:
    """헤더마다 `#include` 한 줄짜리 TU(@p work_folder 에 쓴다)와, 가장 가까운 폴더 TU 의 명령에서 PCH 강제 포함을 뺀 것.
    둘째는 빌릴 명령이 없는 헤더, 셋째는 @p other_platform_folders 아래라 건너뛴 헤더."""
    selected: dict[str, SyntaxUnit] = {}
    list_unbuilt: list[str] = []
    list_other_platform: list[str] = []
    for index, header in enumerate(list_header):
        relative = header.resolve().relative_to(tree_root.resolve()).as_posix()
        if other_platform_folders.intersection(Path(relative).parent.parts):
            list_other_platform.append(relative)
            continue
        unit = borrow_unit(relative, units, tree_root)
        if unit is None:
            list_unbuilt.append(relative)
            continue
        source = work_folder / f"{index}_{header.stem}.cpp"
        source.write_text(f'#include "{header.resolve().as_posix()}"\n', encoding="utf-8")
        selected[relative] = SyntaxUnit(source, unit.directory, strip_header_arguments(unit.arguments, tree_root))
    return selected, list_unbuilt, list_other_platform


def is_configuration_guard(header: Path, list_error: list[str]) -> bool:
    """첫 오류가 @p header 자신의 `#error` 줄이면 참이다. 구성 전용 헤더(`Std/` 저장 등)가 다른 구성에서 스스로 멈춘 것이라 빠진 include 가 아니다."""
    file_match = ERROR_FILE_PATTERN.match(list_error[0])
    if file_match is None or Path(file_match.group(1)).resolve() != header.resolve():
        return False
    lines = header.read_text(encoding="utf-8", errors="replace").splitlines()
    line_index = int(file_match.group(2)) - 1
    return line_index < len(lines) and lines[line_index].lstrip().startswith("#error")


def describe_header_problem(header: str, list_error: list[str]) -> list[str]:
    """헤더 단독 TU 의 오류를 "헤더 X 가 Y 를 스스로 include 하지 않는다" 꼴 첫 줄과 오류 줄로 바꾼다. 빠진 선언이 아닌 오류(재정의 등)는 단독 컴파일 실패로 낸다."""
    line = next((line for line in list_error if MISSING_NAME_PATTERN.search(line)), None)
    if line is None:
        return [f"헤더 {header} 가 단독으로 컴파일되지 않는다", *(f"  {line}" for line in list_error)]
    culprit = header
    file_match = ERROR_FILE_PATTERN.match(line)
    path = file_match.group(1).replace("\\", "/") if file_match else ""
    if "/Source/" in path:
        culprit = path[path.rfind("/Source/") + 1:]
    via = "" if culprit.lower() == header.lower() else f" ({header} 를 거쳐)"
    return [f"헤더 {culprit} 가 '{MISSING_NAME_PATTERN.search(line).group(1)}' 의 선언을 스스로 include 하지 않는다{via}", *(f"  {line}" for line in list_error)]


def split_include_notes(output: str) -> tuple[str, list[str]]:
    """컴파일러 출력을 (포함 줄을 뺀 글, `/showIncludes` 가 찍은 파일) 로 가른다."""
    list_kept: list[str] = []
    list_included: list[str] = []
    for line in output.splitlines():
        if line.startswith(INCLUDE_NOTE_PREFIX):
            list_included.append(line[len(INCLUDE_NOTE_PREFIX):].strip())
        else:
            list_kept.append(line)
    return "\n".join(list_kept), list_included


def compile_unit(unit: SyntaxUnit) -> tuple[list[str], list[str]]:
    """TU 하나의 (오류 줄(앞 몇 줄), 읽은 파일). 통과면 오류가 빈 목록이다. 읽은 파일은 원본과 컴파일러가 찍은 포함 파일이다(결과 캐시의 의존 목록)."""
    # 경고는 보지 않되 DB 가 오류로 올린 것(-Werror=…)은 그대로 오류다.
    result = run_process([*split_command(unit.arguments), "-fsyntax-only", SHOW_INCLUDES_FLAG, "--", str(unit.file)], cwd=Path(unit.directory))
    output, list_included = split_include_notes(result.stdout + "\n" + result.stderr)
    if result.return_code == 0:
        return [], [str(unit.file), *list_included]
    list_line = [line for line in output.splitlines() if ERROR_PATTERN.search(line)]
    return list_line[:MAX_ERRORS_PER_UNIT] or [output.strip()[-400:]], []


def find_unit_problems(unit: SyntaxUnit) -> list[str]:
    """TU 하나의 오류 줄(앞 몇 줄). 통과면 빈 목록이다."""
    return compile_unit(unit)[0]


def split_command(command: str) -> list[str]:
    """컴파일 DB 의 Windows 명령 글을 인자로 가른다 — 따옴표로 묶은 낱말은 하나이고, `\\"` 는 글자 그대로의 따옴표다."""
    list_argument: list[str] = []
    for match in re.finditer(r'(?:[^\s"\\]|\\+"|\\|"(?:[^"\\]|\\.)*")+', command):
        word = re.sub(r'(?<!\\)"', "", match.group(0))
        list_argument.append(word.replace('\\"', '"'))
    return list_argument


def read_reflection_folders(generated_root: Path) -> dict[str, Path]:
    """리플렉션 입력(본 트리 절대 경로 소문자) → 그 대상의 생성 폴더. 같은 입력이 두 폴더에 있으면(지운 대상이 남긴 폴더) 응답 파일이 새것인 쪽을 쓴다."""
    map_folder: dict[str, Path] = {}
    for response in sorted(generated_root.glob(f"*/{REFLECTION_RESPONSE_FILES[0]}"), key=lambda path: path.stat().st_mtime):
        lines = response.read_text(encoding="utf-8", errors="replace").splitlines()
        for flag, value in zip(lines, lines[1:]):
            if flag == "--input":
                map_folder[value.replace("\\", "/").lower()] = response.parent
    return map_folder


def find_reflection_folder(relative: str, map_folder: dict[str, Path], main_root: Path, same_folder: bool = False) -> Path | None:
    """@p relative(`Source/…`)의 생성 폴더. 응답 파일에 없는 새 파일은 가장 가까운 폴더의 입력이 속한 대상을 빌린다. `Source/<층>` 위로는 올라가지 않는다.
    @p same_folder 면 자기 폴더의 입력만 빌린다(`borrow_unit` 과 같은 까닭)."""
    key = f"{main_root.as_posix().lower()}/{relative.lower()}"
    if key in map_folder:
        return map_folder[key]
    folder = Path(relative.lower()).parent
    while len(folder.parts) > 1:
        prefix = f"{main_root.as_posix().lower()}/{folder.as_posix()}/"
        found = next((target for path, target in map_folder.items() if path.startswith(prefix) and (not same_folder or "/" not in path[len(prefix):])), None)
        if found is not None or same_folder:
            return found
        folder = folder.parent
    return None


def select_reflection_inputs(list_file: list[Path], map_folder: dict[str, Path], main_root: Path, tree_root: Path, same_folder: bool = False) -> dict[Path, list[str]]:
    """@p list_file 가운데 리플렉션 입력을 생성 폴더별로 묶는다(값은 `Source/…`). @p same_folder 는 `find_reflection_folder` 로 넘긴다."""
    grouped: dict[Path, list[str]] = {}
    for path in list_file:
        if path.suffix.lower() not in SOURCE_EXTENSIONS | HEADER_EXTENSIONS or not path.is_file():
            continue
        relative = path.resolve().relative_to(tree_root.resolve()).as_posix()
        known = f"{main_root.as_posix().lower()}/{relative.lower()}" in map_folder
        if not known and not REFLECTION_MACRO_PATTERN.search(path.read_text(encoding="utf-8", errors="replace")):
            continue
        folder = find_reflection_folder(relative, map_folder, main_root, same_folder)
        if folder is not None:
            grouped.setdefault(folder, []).append(relative)
    return grouped


def make_parser_arguments(folder: Path, list_input: list[str], output: Path, main_root: Path, tree_root: Path) -> list[str]:
    """대상 @p folder 의 응답 파일 두 개를 이 트리 입력 @p list_input 만, 산출 자리는 @p output 으로 바꾼 인자 줄. 워크트리면 타깃 가드 include 를 뺀다(본 트리 모듈 그래프로 만든 가드라 이 트리가 더한 의존을 거절한다)."""
    keep_module_guards = main_root.resolve() == tree_root.resolve()
    list_argument: list[str] = []
    for relative in list_input:
        list_argument += ["--input", (tree_root / relative).as_posix()]
    for name in REFLECTION_RESPONSE_FILES:
        lines = (folder / name).read_text(encoding="utf-8", errors="replace").splitlines()
        index = 0
        while index < len(lines):
            line = lines[index]
            value = lines[index + 1] if index + 1 < len(lines) else ""
            if line == "--input" or (line == "--include" and not keep_module_guards and GUARD_FOLDER_PATTERN.search(value)):
                index += 2
                continue
            if line in ("--output", "--depfile"):
                list_argument += [line, output.as_posix() if line == "--output" else (output / "ReflectionParser.d").as_posix()]
                index += 2
                continue
            list_argument.append(rewrite_command(line, main_root, tree_root))
            index += 1
    return list_argument


def run_reflection_parser(parser: Path, list_argument: list[str], output: Path) -> list[str]:
    """파서를 한 번 돌린 오류 줄(앞 몇 줄). 통과면 빈 목록이다."""
    output.mkdir(parents=True, exist_ok=True)
    response = output / "syntax.rsp"
    response.write_text("\n".join(list_argument) + "\n", encoding="utf-8")
    result = run_process([parser, f"@{response}"], cwd=output)
    if result.return_code == 0:
        return []
    text = result.stdout + result.stderr
    list_line = [match.group(1) for match in map(PARSER_ERROR_PATTERN.search, text.splitlines()) if match]
    return list_line[:MAX_ERRORS_PER_UNIT] or [text.strip()[-400:]]


def is_parser_source_changed(main_root: Path, tree_root: Path) -> bool:
    """이 트리의 파서 소스(@c PARSER_SOURCE_FOLDERS)가 본 트리와 다른가. 본 트리 실행 파일이 본 트리 소스보다 오래됐는지는 `find_parser_problem` 이 본다."""
    if main_root.resolve() == tree_root.resolve():
        return False
    for folder in PARSER_SOURCE_FOLDERS:
        def collect(root: Path) -> dict[str, Path]:
            return {path.relative_to(root / folder).as_posix(): path for path in (root / folder).rglob("*") if path.is_file()}

        main_files, tree_files = collect(main_root), collect(tree_root)
        if main_files.keys() != tree_files.keys() or any(main_files[key].read_bytes() != tree_files[key].read_bytes() for key in main_files):
            return True
    return False


def find_parser_problem(parser: Path, main_root: Path) -> str | None:
    """본 트리 파서 @p parser 를 믿을 수 없는 까닭. 실행 파일이 없거나, 본 트리 파서 소스(@c PARSER_SOURCE_FOLDERS)가 실행 파일보다 새것이면(소스를 받고 다시 짓지 않았다) 그 글이다.
    낡은 파서는 새로 더한 선언 검증을 모르고 통과시킨다."""
    if not parser.is_file():
        return f"{parser} 가 없다"
    parser_time = get_file_time(parser)
    newer = next((path for folder in PARSER_SOURCE_FOLDERS for path in (main_root / folder).rglob("*") if path.is_file() and get_file_time(path) > parser_time), None)
    return None if newer is None else f"본 트리 {newer.relative_to(main_root).as_posix()} 가 {parser.name} 보다 새것이다"


def is_server_pass_wanted(args: argparse.Namespace) -> bool:
    """서버 구성 컴파일 DB 로도 볼 실행인가. 기본 프리셋으로 바뀐 파일(--changed · --files)을 볼 때만이다. --all · --rest 는 전수라 서버 빌드가 보고,
    --define 은 다른 구성을 흉내 내는 실행이라 서버를 겹쳐 보지 않는다."""
    return args.preset == DEFAULT_PRESET and not args.all and not args.rest and not args.define and args.headers is None


def read_link_binaries(database: list[dict], ninja_text: str, main_root: Path, build_root: Path) -> dict[str, set[str]]:
    """TU(`source/…` 소문자) → 그 .obj 를 담아 링크하는 실행 파일 · DLL(빌드 폴더 기준 경로). 정적 라이브러리는 그것을 링크하는 쪽으로 넓힌다(Core.lib → ReflectionParser.exe).
    링크 줄은 본 트리 `build.ninja` 의 `*_LINKER__*` 규칙에서 읽는다(컴파일 DB 에는 어느 바이너리에 드는지가 없다)."""
    def normalize(name: str) -> str:
        return name.replace("$:", ":").replace("\\", "/").lower()

    map_input: dict[str, set[str]] = {}
    set_static: set[str] = set()
    for match in NINJA_LINK_PATTERN.finditer(ninja_text.replace("$\n", " ")):
        output = normalize(match.group(1))
        if "STATIC_LIBRARY" in match.group(2):
            set_static.add(output)
        for name in match.group(3).split("||")[0].split():
            if name.endswith((".obj", ".lib")):
                map_input.setdefault(normalize(name), set()).add(output)

    def expand(name: str, visited: set[str]) -> set[str]:
        found: set[str] = set()
        for output in map_input.get(name, set()):
            if output in set_static and output not in visited:
                visited.add(output)
                found |= expand(output, visited)
            elif output not in set_static:
                found.add(output)
        return found

    build_prefix = build_root.as_posix().lower() + "/"
    root_prefix = main_root.as_posix().lower() + "/"
    folder_prefixes = tuple(f"{root_prefix}{folder.lower()}/" for folder in BUILT_CXX_FOLDERS)
    map_binary: dict[str, set[str]] = {}
    for entry in database:
        output = normalize(entry.get("output", ""))
        binaries = expand(output[len(build_prefix):] if output.startswith(build_prefix) else output, set())
        for file_path in expand_entry(entry):
            if binaries and file_path.lower().startswith(folder_prefixes):
                map_binary.setdefault(file_path[len(root_prefix):].lower(), set()).update(binaries)
    return map_binary


def find_owner_binaries(relative: str, map_binary: dict[str, set[str]]) -> set[str]:
    """@p relative(.cpp) 를 링크하는 바이너리. 본 트리 빌드에 없는 새 .cpp 는 가장 가까운 폴더의 TU 와 같은 바이너리에 든다고 본다
    (모듈 대상은 폴더째 소스를 모은다 — `borrow_unit` 과 같은 까닭). 찾지 못하면 빈 집합이다."""
    if relative.lower() in map_binary:
        return map_binary[relative.lower()]
    folder = Path(relative.lower()).parent
    while len(folder.parts) > 1:
        prefix = folder.as_posix() + "/"
        list_key = sorted(key for key in map_binary if key.startswith(prefix))
        if list_key:
            return map_binary[next((key for key in list_key if "/" not in key[len(prefix):]), list_key[0])]
        folder = folder.parent
    return set()


def find_class_scopes(lines: list[str]) -> list[tuple[str, bool] | None]:
    """줄마다 그 줄을 바로 담은 클래스(이름, 내보냄 또는 템플릿). 클래스 몸 바로 안이 아니면(이름공간 · 함수 몸 · 파일 범위) None 이다."""
    list_scope: list[tuple[str, bool] | None] = []
    stack: list[tuple[str, bool] | None] = []
    pending: tuple[str, bool] | None = None
    previous = ""
    for line in lines:
        list_scope.append(stack[-1] if stack else None)
        if line.lstrip().startswith("#"):
            continue
        head = CLASS_HEAD_PATTERN.match(line)
        if head and ";" not in line:
            pending = (head.group(2), bool(EXPORT_MACRO_PATTERN.search(head.group(1))) or previous.lstrip().startswith("template"))
        for char in line:
            if char == "{":
                stack.append(pending)
                pending = None
            elif char == "}" and stack:
                stack.pop()
        if line.strip():
            previous = line
    return list_scope


def find_new_static_declarations(text: str, set_line: set[int]) -> list[tuple[str, str]]:
    """@p set_line(1 부터) 에 새로 생긴 줄 가운데, 내보내지 않은(`*_API` 없는 비템플릿) 클래스의 정적 비인라인 함수 선언: (클래스, 함수) 목록.
    클래스 머리 줄이 새것이면(`SW_API` 를 뗐거나 새 클래스) 그 클래스의 선언 줄은 모두 새것으로 본다.
    몸이 있거나 inline · constexpr · `= delete` 이거나 함수에 `*_API` 가 붙었거나 같은 헤더에 `클래스::함수(` 정의가 있으면 뺀다."""
    lines = strip_comments_and_strings(text).split("\n")
    code = "\n".join(lines)
    list_scope = find_class_scopes(lines)
    set_new_class = {head.group(2) for number in set_line if number <= len(lines) and (head := CLASS_HEAD_PATTERN.match(lines[number - 1])) and ";" not in lines[number - 1]}
    set_wanted = set_line | {index + 1 for index, scope in enumerate(list_scope) if scope is not None and scope[0] in set_new_class}
    list_found: list[tuple[str, str]] = []
    for number in sorted(set_wanted):
        index = number - 1
        if index >= len(lines) or list_scope[index] is None or list_scope[index][1] or not STATIC_WORD_PATTERN.search(lines[index]):
            continue
        declaration = ""
        for line in lines[index:index + 12]:
            declaration += " " + line
            if ";" in line or "{" in line:
                break
        head = declaration.split(";")[0]
        name = FUNCTION_NAME_PATTERN.search(head)
        if "{" in head or name is None or "operator" in head or NOT_LINKED_PATTERN.search(head):
            continue
        class_name = list_scope[index][0]
        if re.search(rf"\b{class_name}::{name.group(1)}\s*\(", code) is None:
            list_found.append((class_name, name.group(1)))
    return list_found


def read_added_lines(tree_root: Path, base: str, list_header: list[str]) -> dict[str, set[int]]:
    """@p base 에서 작업 트리까지 @p list_header(`Source/…`)에 새로 생긴 줄 번호(1 부터)."""
    set_wanted = {path.lower() for path in list_header}
    map_line: dict[str, set[int]] = {}
    current = ""
    # 파일을 인자로 늘어놓으면 헤더 수백 개에서 Windows 명령줄 한도를 넘는다 — 헤더 꼴로 받고 고른다.
    pathspec = [f"Source/*{extension}" for extension in sorted(HEADER_EXTENSIONS)]
    for line in run_git_or_raise(["diff", "-U0", "--no-color", "--no-renames", base, "--", *pathspec], cwd=tree_root).splitlines():
        if line.startswith("+++ "):
            current = line[len("+++ b/"):] if line.startswith("+++ b/") and line[len("+++ b/"):].lower() in set_wanted else ""
        elif current and (changed_range := DIFF_RANGE_PATTERN.match(line)):
            start, count = int(changed_range.group(1)), int(changed_range.group(2) or "1")
            map_line.setdefault(current, set()).update(range(start, start + count))
    return map_line


def find_export_problems(list_header: list[Path], base: str, map_binary: dict[str, set[str]], tree_root: Path, index: IncludeIndex | None = None) -> list[str]:
    """바뀐 헤더에 새로 생긴, 내보내지 않은 클래스의 정적 비인라인 함수를 다른 바이너리(DLL · 실행 파일)가 부르면 그 줄들. 부르는 곳은 둘이다.
    그 바이너리의 TU 가 `클래스::함수(` 로 부르거나, 그 헤더의 인라인 · 템플릿 몸이 부르고 다른 바이너리의 TU 가 헤더를 포함한다(몸이 그 TU 에서 인스턴스화된다).
    헤더 몸에서 부르는 꼴은 포함만으로 센다. 그 TU 가 아직 템플릿을 쓰지 않아도 처음 쓰는 날 링크가 진다(언리얼도 모듈 밖에서 쓰는 형식에 `*_API` 를 붙인다).
    정의 .cpp 는 헤더 폴더 아래에서 찾고, 못 찾으면 보지 않는다. 바이너리 구성은 본 트리 build.ninja 에서 읽고 거기 없는 새 .cpp 는 이웃 TU 의 것을 빌린다(`find_owner_binaries`).
    컴파일러는 이 꼴을 못 막는다. `SW_API` 없는 선언도 C++ 로는 맞고, 어느 바이너리에 정의가 있는지는 링크 때만 안다.
    @p index 는 역 포함 표다(없고 필요하면 지은다).
    shortcut: 비정적 멤버 함수는 보지 않는다 — 가상 함수 호출은 심볼 없이 vtable 로 가서 거짓 오류가 나기 쉽다. 그 꼴의 링크 실패가 통합에서 나오면 넓힌다."""
    list_relative = [path.resolve().relative_to(tree_root.resolve()).as_posix() for path in list_header]
    map_line = read_added_lines(tree_root, base, list_relative) if list_relative else {}
    list_problem: list[str] = []
    for relative, set_line in map_line.items():
        header = tree_root / relative
        text = header.read_text(encoding="utf-8", errors="replace")
        list_declaration = find_new_static_declarations(text, set_line)
        if not list_declaration:
            continue
        code = strip_comments_and_strings(text)
        index = index or make_include_index(tree_root)
        list_includer = find_including_sources(relative, index, tree_root)
        for class_name, function_name in list_declaration:
            call = re.compile(rf"\b{class_name}::{function_name}\s*\(")
            list_definition = [path for path in header.parent.rglob("*.cpp") if call.search(path.read_text(encoding="utf-8", errors="replace"))]
            if not list_definition:
                continue
            definition = list_definition[0].resolve().relative_to(tree_root.resolve()).as_posix()
            set_owner = find_owner_binaries(definition, map_binary)
            # 선언 한 번보다 많이 나오면 헤더 몸이 부른다.
            called_in_header = len(re.findall(rf"\b{function_name}\s*\(", code)) > 1
            set_reported: set[str] = set()
            for includer in list_includer:
                set_missing = map_binary.get(includer.lower(), set()) - set_owner - set_reported
                if not set_owner or not set_missing or includer == definition:
                    continue
                if call.search((tree_root / includer).read_text(encoding="utf-8", errors="replace")):
                    where = f"{class_name}::{function_name} 을 부르는데"
                elif called_in_header:
                    where = f"{relative} 를 포함하고 그 헤더의 인라인 · 템플릿 몸이 {class_name}::{function_name} 을 부르는데"
                    set_reported |= set_missing   # 헤더 몸이 부르는 꼴은 바이너리마다 한 줄이면 된다
                else:
                    continue
                list_problem.append(f"{includer}: {where} {relative} 의 {class_name} 에 *_API 가 없다 — "
                                    f"{', '.join(sorted(set_missing))} 에서 링크하지 못한다(정의 {definition}). 형식이나 함수에 모듈의 *_API 를 붙인다")
    return list_problem


def prepend_include(arguments: str, list_folder: list[Path]) -> str:
    """컴파일러 바로 뒤에 @p list_folder 를 include 자리로 넣는다. 앞선 `-I` 가 먼저 찾히므로 빌드 트리의 옛 생성 파일을 가린다."""
    includes = "".join(f' "-I{folder.as_posix()}"' for folder in list_folder)
    return COMPILER_TOKEN_PATTERN.sub(lambda match: match.group(0) + includes, arguments, count=1)


def make_generated_units(grouped: dict[Path, list[str]], work_folder: Path, bundles: dict[str, SyntaxUnit]) -> dict[str, SyntaxUnit]:
    """헤더 입력마다 새로 만든 `.gen.cpp` · `.gen.meta.cpp` 를, 본 트리 빌드가 그 생성 파일을 짓는 묶음 TU(@p bundles, `make_unity_units`)의 명령을 빌린 TU 로.
    .cpp 입력의 inl 은 그 .cpp 가 include 하므로 따로 보지 않는다."""
    selected: dict[str, SyntaxUnit] = {}
    for folder, list_input in grouped.items():
        for relative in list_input:
            if Path(relative).suffix.lower() not in HEADER_EXTENSIONS:
                continue
            for extension in (".gen.cpp", ".gen.meta.cpp"):
                unit = bundles.get(f"{folder.as_posix().lower()}/{extension}")
                generated = work_folder / folder.name / f"{Path(relative).stem}{extension}"
                if unit is not None and generated.is_file():
                    selected[f"{relative}{extension}"] = replace(unit, file=generated)
    return selected


class SyntaxCommand(Command):
    name = "cpp-syntax-check"
    help = "유니티를 푼 구문 확인(clang-cl -fsyntax-only, 본 트리 컴파일 DB 를 읽기만 한다) — --changed [기준]: 바뀐 파일이 닿는 TU, --all: 전부, --files: 지정 파일, --direct: 헤더를 넓히지 않음, --define: 더할 매크로, --jobs: 동시 수, --headers [폴더]: 헤더 단독 TU(PCH 뺌)"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        mode = parser.add_argument_group("고르기(하나 이상)")
        mode.add_argument("--changed", nargs="?", const=PUSHED_BASE, metavar="기준", help=f"기준(기본 {PUSHED_BASE})과 갈라진 커밋 뒤로 바뀐 파일이 닿는 TU")
        mode.add_argument("--all", action="store_true", help="컴파일 DB 의 Source · Test TU 전부")
        mode.add_argument("--files", nargs="+", type=Path, help="지정한 파일(헤더는 포함하는 TU 로)")
        mode.add_argument("--headers", nargs="*", type=Path, metavar="폴더", help="헤더 단독 모드: 폴더 아래 헤더(--changed · --files 면 그 가운데 헤더, --all 이면 Source 전부)마다 한 줄짜리 TU")
        parser.add_argument("--direct", action="store_true", help="고른 .cpp 만 — 고른 헤더를 포함하는 TU 로 넓히지 않는다")
        parser.add_argument("--define", action="append", default=[], metavar="이름", help="모든 TU 에 더할 매크로(되풀이해 준다)")
        parser.add_argument("--rest", action="store_true", help="고른 것의 나머지 TU")
        parser.add_argument("--jobs", type=int, default=DEFAULT_JOBS, help=f"동시 수 상한(기본 {DEFAULT_JOBS}, 남은 커밋 메모리가 모자라면 줄인다)")
        parser.add_argument("--preset", default=DEFAULT_PRESET, help=f"읽을 컴파일 DB 의 프리셋(기본 {DEFAULT_PRESET})")
        parser.add_argument("--no-cache", action="store_true", help=f"결과 · 역 포함 표 캐시({CACHE_DIR.as_posix()})를 읽지도 쓰지도 않는다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        if args.all == (args.changed is not None or args.files is not None or bool(args.headers)):
            self.parser.error("--all 하나 또는 --changed · --files · --headers <폴더> 를 준다")
        if args.rest and args.all:
            self.parser.error("--rest 는 --changed · --files 와 쓴다")
        if args.headers is not None and (args.rest or args.direct):
            self.parser.error("--headers 는 --rest · --direct 와 쓰지 않는다")
        if not is_windows_host():
            print("[syntax] Windows 의 clang-cl 컴파일 DB 만 읽는다")
            return ExitCode.USAGE_ERROR

        tree_root = context.root
        main_root = context.main_root
        admission = MemoryAdmission("syntax", args.jobs, tree_root)   # --jobs 는 상한 — 다른 작업자 · 묶음 검증과 겹쳐도 커밋 한도 안에서 돈다
        tree_guard_dir = None if main_root.resolve() == tree_root.resolve() else get_tree_guard_dir(tree_root)
        rebuild_target_guards = tree_guard_dir is not None and has_target_rule_change(tree_root)
        config_dir = None if tree_guard_dir is None else tree_guard_dir / CONFIG_HEADER_FOLDER_NAME
        if tree_guard_dir is not None and (list_cmake := list_changed_files(tree_root, TARGET_RULE_BASE, pathspec=CMAKE_RULE_PATHS)):
            # 갈래가 내보내기 매크로 이름을 바꾸면(0d29ffd4fe) 그 헤더를 읽는 TU 가 모두 본 트리 정의로 진다 — 고칠 것은 갈래 코드가 아니라 본 트리 configure 다.
            print(f"[syntax] 경고: 이 트리가 main 과 cmake 파일 {len(list_cmake)}개가 다르다(예: {list_cmake[0]}). 컴파일 플래그 · 매크로 정의는 본 트리 configure 것이라 "
                  "그 정의를 읽는 헤더에서 거짓 오류가 날 수 있다", flush=True)

        def load_units(preset: str) -> tuple[dict[str, SyntaxUnit], dict[str, SyntaxUnit]]:
            """Source TU(`make_units`)와 리플렉션 묶음 TU(`make_unity_units`)."""
            if (stale := find_stale_guard_layout(main_root / "build" / preset)) is not None:
                raise RuntimeError(f"본 트리 빌드({preset})의 가드가 이 트리보다 옛 꼴이다: {stale} — 본 트리를 다시 configure 한다")
            database = read_database(main_root, preset)
            units = make_units(database, main_root, tree_root, tree_guard_dir, rebuild_target_guards)
            require_current_build([unit.arguments for unit in units.values()], main_root, tree_root, preset)
            bundles = make_unity_units(database, main_root, tree_root, tree_guard_dir, rebuild_target_guards)
            if config_dir is None:
                return units, bundles
            return tuple({key: replace(unit, arguments=add_first_include(unit.arguments, config_dir)) for key, unit in table.items()} for table in (units, bundles))

        try:
            units, bundles = load_units(args.preset)
        except RuntimeError as error:
            print(f"[syntax] {error}")
            return ExitCode.USAGE_ERROR
        if tree_guard_dir is not None:
            started = time.monotonic()
            write_tree_guards(tree_guard_dir, rebuild_target_guards)
            what = "층 · 타깃 표" if rebuild_target_guards else "층 표(타깃 표는 main 과 같아 본 트리 가드)"
            print(f"[syntax] 이 트리의 {what}로 가드를 다시 만들었다: {tree_guard_dir} ({time.monotonic() - started:.0f} s)", flush=True)
            list_config_error = write_tree_config_headers(config_dir, main_root / "build" / args.preset / "generated" / "sw" / "config")
            for line in list_config_error:
                print(f"  configure 생성기: {line}")
            if list_config_error:
                return ExitCode.FAILURE
        unit_cache = None
        if not args.no_cache:
            unit_cache = UnitCache(ResultCache(main_root / CACHE_DIR, tree_root, main_root), f"{CACHE_FORMAT} {make_rule_digest(tree_root)}")
            if tree_guard_dir is not None:
                unit_cache.cache.set_root(GUARD_ROOT_PLACEHOLDER, tree_guard_dir)
        if args.headers is not None:
            with tempfile.TemporaryDirectory(prefix="sw-headers-") as work_folder:
                if unit_cache is not None:
                    unit_cache.cache.set_root(JOB_ROOT_PLACEHOLDER, Path(work_folder))
                return self._run_headers(args, units, tree_root, Path(work_folder), admission, unit_cache)
        list_changed: list[Path] = []
        if not args.all:
            list_changed = [path if path.is_absolute() else tree_root / path for path in args.files or []]
            if args.changed is not None:
                list_changed += changed_files(tree_root, args.changed, BUILT_CXX_FOLDERS)
        # 처음 물을 때 트리를 훑는다. 서버 구성 패스 · DLL 경계 검사와 나눠 쓴다
        index = make_include_index(tree_root, None if args.no_cache else main_root / CACHE_DIR / INCLUDE_INDEX_FOLDER_NAME)
        result = self._run_preset(args, args.preset, units, bundles, list_changed, main_root, tree_root, tree_guard_dir, admission, False, index, unit_cache)
        if args.changed is not None:
            list_export_problem = self._find_export_problems(args, list_changed, main_root, tree_root, index)
            for line in list_export_problem:
                print(f"  {line}")
            if list_export_problem:
                print(f"[syntax] FAIL — DLL 경계(링크) 문제 {len(list_export_problem)}개")
                result = ExitCode.FAILURE
            list_rebake = find_material_graph_rebake(list_changed_files(tree_root, find_change_base(tree_root, args.changed)))
            if list_rebake:
                # 작업자는 빌드하지 않으므로 실패로 세지 않는다 — 통합이 빌드 뒤 다시 굽고 생성물을 커밋한다.
                print(f"[syntax] 알림 — 머티리얼 그래프 생성물 다시 굽기 필요: 입력 {len(list_rebake)}개({', '.join(list_rebake[:3])}{' …' if len(list_rebake) > 3 else ''})가 바뀌었는데 생성물은 그대로다. "
                      "빌드 뒤 `build/Ninja-Release/Bin/App.exe --refresh-material-graphs -unattended` 로 Content/**/shaders/matgraph · *.gen.material 을 다시 써 커밋한다"
                      "(`--check-material-graphs` 는 쓰지 않고 낡았는지만 본다)")
        if not is_server_pass_wanted(args):
            return result
        print(f"[syntax] 서버 구성({SERVER_PRESET}) — 바뀐 파일이 닿는 서버 TU 를 그 컴파일 DB 로 다시 본다(서버 전용 층 · 타깃 가드)", flush=True)
        try:
            server_units, server_bundles = load_units(SERVER_PRESET)
        except RuntimeError as error:
            print(f"[syntax] FAIL — 서버 구성을 볼 수 없다: {error}")
            return ExitCode.FAILURE
        server_result = self._run_preset(args, SERVER_PRESET, server_units, server_bundles, list_changed, main_root, tree_root, tree_guard_dir, admission, True, index, unit_cache)
        return ExitCode.FAILURE if ExitCode.FAILURE in (result, server_result) else result

    def _run_preset(self, args: argparse.Namespace, preset: str, units: dict[str, SyntaxUnit], bundles: dict[str, SyntaxUnit], list_changed: list[Path], main_root: Path, tree_root: Path,
                    tree_guard_dir: Path | None, admission: MemoryAdmission, is_extra_pass: bool, index: IncludeIndex, unit_cache: UnitCache | None) -> int:
        """@p preset 의 컴파일 DB(@p units)로 고르기 · 리플렉션 · 구문 확인을 한 번 한다. @p is_extra_pass(서버 구성)면 그 구성에 없는 파일은 건너뜀으로 세지 않는다
        (대부분의 클라이언트 · 에디터 파일이 서버 구성에 없다). 그 DB 에 없는 새 파일은 자기 폴더가 그 구성에 들 때만 본다. 서버 구성은 폴더(Renderer · Client/ 등)를 빼고 지으므로
        위 폴더의 명령 · 리플렉션 대상을 빌리면 다른 대상의 층 가드로 보게 된다."""
        selected, list_unbuilt, list_file = units, [], []
        if not args.all:
            list_file = [path for path in list_changed if path.suffix.lower() in SOURCE_EXTENSIONS] if args.direct else list_changed
            include_dropping = frozenset(read_include_dropping_headers(tree_root, find_change_base(tree_root, args.changed))) if args.changed is not None else frozenset()
            selected, list_unbuilt = select_units(list_file, units, main_root, tree_root, same_folder=is_extra_pass, include_dropping=include_dropping, index=index)
        if is_extra_pass:
            if not selected:
                print(f"[syntax] {preset}: 바뀐 파일이 닿는 TU 가 없다")
                return ExitCode.PASSED
            list_unbuilt = []
        for relative in list_unbuilt:
            print(f"[syntax] 건너뜀({preset} 의 TU 에 닿지 않는 파일): {relative}")
        list_skip_line: list[str] = []
        skip_failed = False
        if args.rest:
            selected = {key: unit for key, unit in units.items() if key not in selected}
            list_changed = []
        elif not args.all and not is_extra_pass:
            list_skip_line, skip_failed = self._validate_skipped(args, list_file, list_unbuilt, len(selected), tree_root)

        build_root = main_root / "build" / preset
        map_folder = read_reflection_folders(build_root / "generated")
        stale_check = GeneratedStaleCheck(main_root, tree_root, read_tool_time(build_root / REFLECTION_PARSER_PATH, main_root))
        stale = find_stale_inlines(selected, map_folder, main_root, tree_root, stale_check)
        list_stale_file = [selected[key].file for key in stale]
        if stale:
            print(f"[syntax] 본 트리 .cpp.gen.inl 이 낡은 리플렉션 .cpp {len(stale)}개 — 이 트리 입력으로 다시 생성한다", flush=True)
        list_reflection_problem: list[str] = []
        if tree_guard_dir is not None:
            placeholder_dir = tree_guard_dir / REFLECTION_PLACEHOLDER_FOLDER_NAME
            shutil.rmtree(placeholder_dir, ignore_errors=True)   # 지난 실행의 대역이 이번에 고르지 않은 파일의 산출물을 가리지 않게
            # 낡은 inl 도 대역을 둔다 — 파서가 다시 생성하면 새 산출물 폴더가 앞에서 찾혀 대역은 파서를 건너뛰었거나 진 자리만 채운다.
            list_reflection_problem = find_reflection_problems(list(dict.fromkeys([*list_file, *list_stale_file])), tree_root, placeholder_dir)
            if placeholder_dir.is_dir():
                selected = {key: replace(unit, arguments=add_first_include(unit.arguments, placeholder_dir)) for key, unit in selected.items()}
        for line in list_reflection_problem:
            print(f"  {line}")

        with tempfile.TemporaryDirectory(prefix="sw-reflect-") as work_folder:
            if unit_cache is not None:
                unit_cache.cache.set_root(JOB_ROOT_PLACEHOLDER, Path(work_folder))
            list_input = list(dict.fromkeys([*list_changed, *list_stale_file]))
            selected, reflection_failed_count, regenerated, uncertain = self._run_reflection(args, build_root / REFLECTION_PARSER_PATH, list_input, selected, bundles, main_root,
                                                                                             tree_root, Path(work_folder), map_folder, admission, same_folder=is_extra_pass)
            # 대역이 없는 본 트리에서 다시 생성하지 못한 낡은 inl 은 옛 생성 코드라 그 TU 의 오류를 판정하지 않는다.
            unresolved = {} if tree_guard_dir is not None else {key: reason for key, reason in stale.items() if key not in regenerated}
            result = run_units(selected, args, admission, lambda key, list_error: [key, *(f"  {line}" for line in list_error)], {**unresolved, **uncertain}, unit_cache)
        for line in list_skip_line:
            print(line)
        return ExitCode.FAILURE if reflection_failed_count or list_reflection_problem or skip_failed else result

    @staticmethod
    def _find_export_problems(args: argparse.Namespace, list_changed: list[Path], main_root: Path, tree_root: Path, index: IncludeIndex) -> list[str]:
        """바뀐 헤더의 DLL 경계 문제(`find_export_problems`). 바이너리 구성은 @c args.preset 의 본 트리 빌드에서 읽고, 새 줄은 --changed 기준과 갈라진 커밋에서 센다."""
        list_header = [path for path in list_changed if path.suffix.lower() in HEADER_EXTENSIONS and path.is_file()]
        if not list_header:
            return []
        build_root = main_root / "build" / args.preset
        ninja = build_root / "build.ninja"
        if not ninja.is_file():
            return [f"{ninja} 가 없다 — DLL 경계를 볼 수 없다(본 트리를 `cmake --preset {args.preset}` 로 구성한 뒤 돌린다)"]
        map_binary = read_link_binaries(read_database(main_root, args.preset), ninja.read_text(encoding="utf-8", errors="replace"), main_root, build_root)
        return find_export_problems(list_header, find_change_base(tree_root, args.changed), map_binary, tree_root, index)

    @staticmethod
    def _validate_skipped(args: argparse.Namespace, list_file: list[Path], list_skipped: list[str], unit_count: int, tree_root: Path) -> tuple[list[str], bool]:
        """`validate_skipped` 를 이 명령의 고른 파일로 부른다. 새로 더한 파일은 --changed 의 기준으로만 안다."""
        list_wanted = [path.resolve().relative_to(tree_root.resolve()).as_posix() for path in list_file]
        set_added = added_files(tree_root, args.changed, BUILT_CXX_FOLDERS) if args.changed is not None else set()
        return validate_skipped("syntax", list_wanted, list_skipped, unit_count, set_added, read_other_platform_folders(tree_root))

    def _run_reflection(self, args: argparse.Namespace, parser: Path, list_input: list[Path], selected: dict[str, SyntaxUnit], bundles: dict[str, SyntaxUnit],
                        main_root: Path, tree_root: Path, work_folder: Path, map_folder: dict[str, Path], admission: MemoryAdmission,
                        same_folder: bool = False) -> tuple[dict[str, SyntaxUnit], int, set[str], dict[str, str]]:
        """바뀐(또는 본 트리 생성물이 낡은) 리플렉션 입력을 대상마다 본 트리 파서 @p parser 로 다시 생성한다. 돌려주는 것은 새 생성 폴더를 먼저 찾는 TU(새 .gen.cpp 포함),
        진 대상 수(파서가 없거나 낡았으면 그것도 진 것으로 센다), 다시 생성한 입력(`Source/…` 소문자), 이 트리가 파서 소스를 바꿔 판정을 믿을 수 없는 TU(열쇠 → 까닭)다."""
        grouped = select_reflection_inputs(list_input, map_folder, main_root, tree_root, same_folder) if list_input else {}
        if not grouped:
            return selected, 0, set(), {}
        parser_problem = find_parser_problem(parser, main_root)
        if not parser.is_file():
            # 건너뛰고 통과하면 PROPERTY 인자 · 선언 검증 오류가 통합 빌드에서야 드러난다.
            print(f"[syntax] FAIL — 리플렉션 대상 {len(grouped)}개를 볼 파서가 없다: {parser_problem} (본 트리를 지은 뒤 돌린다)")
            return selected, len(grouped), set(), {}
        if parser_problem is not None:
            print(f"[syntax] 본 트리 파서가 낡았다: {parser_problem} — 돌리되 새 검증을 모를 수 있어 끝에 실패로 센다(본 트리를 다시 지은 뒤 돌린다)", flush=True)
        parser_changed = is_parser_source_changed(main_root, tree_root)
        if parser_changed:
            print(f"[syntax] 이 트리가 파서 소스({' · '.join(PARSER_SOURCE_FOLDERS)})를 바꿨다 — 본 트리 파서로 돌리되 그 파서 오류와 다시 생성한 산출물을 읽는 TU 의 오류는 따로 낸다")
        print(f"[syntax] 리플렉션 대상 {len(grouped)}개 · 입력 {sum(map(len, grouped.values()))}개", flush=True)

        def parse(folder: Path) -> list[str]:
            return run_reflection_parser(parser, make_parser_arguments(folder, grouped[folder], work_folder / folder.name, main_root, tree_root), work_folder / folder.name)

        passed: dict[Path, list[str]] = {}
        failed_count = 0
        for folder, list_error in zip(grouped, map_in_threads(lambda folder: admission.run(parse, folder), grouped, admission.cpu_limit)):
            if not list_error:
                passed[folder] = grouped[folder]
                continue
            failed_count += 0 if parser_changed else 1
            heading = "건너뜀(파서 소스 바뀜) " if parser_changed else ""
            print(f"  {heading}리플렉션 {folder.name}: {', '.join(grouped[folder])}", *(f"    {line}" for line in list_error), sep="\n", flush=True)
        if failed_count:
            print(f"[syntax] FAIL — 리플렉션 대상 {len(grouped)}개 가운데 파서 오류 {failed_count}개")
        if parser_problem is not None:
            print(f"[syntax] FAIL — 낡은 파서의 판정은 믿을 수 없다: {parser_problem}")
            failed_count += 1
        # 진 대상의 산출물은 반쪽이라 TU 에 잇지 않는다(그 TU 는 본 트리의 생성 파일로 본다).
        list_output = [work_folder / folder.name for folder in passed]
        generated_units = make_generated_units(passed, work_folder, bundles)
        regenerated = {relative.lower() for list_relative in passed.values() for relative in list_relative}
        uncertain: dict[str, str] = {}
        if parser_changed:
            reason = "이 트리가 바꾼 파서 소스가 아닌 본 트리 파서로 다시 생성했다"
            uncertain = {key: reason for key in [*generated_units, *(key for key in selected if key in regenerated)]}
        selected = {**selected, **generated_units}
        return {key: replace(unit, arguments=prepend_include(unit.arguments, list_output)) for key, unit in selected.items()}, failed_count, regenerated, uncertain

    def _run_headers(self, args: argparse.Namespace, units: dict[str, SyntaxUnit], tree_root: Path, work_folder: Path, admission: MemoryAdmission,
                     unit_cache: UnitCache | None) -> int:
        list_path = [tree_root / "Source"] if args.all else [path if path.is_absolute() else tree_root / path for path in [*args.headers, *(args.files or [])]]
        if args.changed is not None:
            list_path += changed_files(tree_root, args.changed, BUILT_CXX_FOLDERS)
        list_header =sorted({header for path in list_path for header in (path.rglob("*") if path.is_dir() else [path])
                              if header.suffix.lower() in HEADER_EXTENSIONS and header.is_file()})
        selected, list_unbuilt, list_other_platform = make_header_units(list_header, units, tree_root, work_folder, read_other_platform_folders(tree_root))
        for relative in list_unbuilt:
            print(f"[syntax] 건너뜀(빌릴 {args.preset} 명령이 없는 헤더): {relative}")
        if list_other_platform:
            print(f"[syntax] 건너뜀(다른 플랫폼 폴더의 헤더) {len(list_other_platform)}개")

        def describe(key: str, list_error: list[str]) -> list[str] | None:
            return None if is_configuration_guard(tree_root / key, list_error) else describe_header_problem(key, list_error)

        result = run_units(selected, args, admission, describe, unit_cache=unit_cache)
        list_skip_line, skip_failed = self._validate_skipped(args, list_header, [*list_unbuilt, *list_other_platform], len(selected), tree_root)
        for line in list_skip_line:
            print(line)
        return ExitCode.FAILURE if skip_failed else result


def make_shared_pch(arguments: str, directory: str, work_folder: Path) -> tuple[str, list[str]] | None:
    """@p arguments 의 강제 포함 헤더들을 PCH 하나로 짓고 (그 PCH 를 쓰는 명령, PCH 가 읽은 파일) 을 돌려준다. 강제 포함이 없거나 짓지 못하면 None(그 TU 들은 헤더를 그대로 읽어
    오류를 제 줄로 낸다). 빌드가 PCH 로 한 번 읽는 헤더를 TU 마다 다시 읽던 것이 구문 확인 시간의 대부분이었다(엔진 TU 13 개 18 s). 워크트리가 그 헤더를 바꿨어도 이 트리의 글로
    다시 지으므로 판정은 같다. PCH 를 쓰는 TU 의 `/showIncludes` 에는 PCH 안 헤더가 없어, 읽은 파일은 여기서 받아 TU 의 의존 목록에 합친다(@p work_folder 의 파일은 뺀다)."""
    list_forced = [unquote_argument(path) for path in FORCED_INCLUDE_PATTERN.findall(arguments)]
    if not list_forced:
        return None
    name = hashlib.sha256(f"{directory}\n{arguments}".encode("utf-8")).hexdigest()[:16]
    header, stub, binary = (work_folder / f"{name}{suffix}" for suffix in (".hxx", ".cpp", ".pch"))
    header.write_text("".join(f'#include "{Path(path).as_posix()}"\n' for path in list_forced), encoding="utf-8")
    stub.write_text("", encoding="utf-8")
    shared = f'{FORCED_INCLUDE_PATTERN.sub("", arguments)} "/Fp{binary}" "/FI{header}"'
    result = run_process([*split_command(f'{shared} "/Yc{header}" "/Fo{work_folder / name}.obj"'), SHOW_INCLUDES_FLAG, "-c", "--", str(stub)], cwd=Path(directory))
    if result.return_code != 0 or not binary.is_file():
        return None
    work_prefix = os.path.normcase(os.path.normpath(work_folder)) + os.sep
    list_read = [path for path in split_include_notes(result.stdout + "\n" + result.stderr)[1] if not os.path.normcase(os.path.normpath(path)).startswith(work_prefix)]
    return f'{shared} "/Yu{header}"', list_read


def share_pch(selected: dict[str, SyntaxUnit], admission: MemoryAdmission, work_folder: Path) -> tuple[dict[str, SyntaxUnit], dict[str, list[str]]]:
    """같은 명령을 쓰는 TU 가 `PCH_MIN_UNITS` 개 이상이면 그 묶음의 강제 포함을 PCH 로 한 번 짓고 TU 명령을 그것을 쓰게 바꾼다. 둘째는 TU → PCH 가 읽은 파일이다."""
    map_count: dict[tuple[str, str], int] = {}
    for unit in selected.values():
        map_count[(unit.arguments, unit.directory)] = map_count.get((unit.arguments, unit.directory), 0) + 1
    list_group = [group for group, count in map_count.items() if count >= PCH_MIN_UNITS]
    list_shared = map_in_threads(lambda group: admission.run(lambda _: make_shared_pch(group[0], group[1], work_folder), group), list_group, admission.cpu_limit)
    map_shared = {group: shared for group, shared in zip(list_group, list_shared) if shared is not None}
    if list_group:
        print(f"[syntax] PCH {len(map_shared)}개(같은 명령 묶음 {len(list_group)}개 가운데)", flush=True)
    map_unit: dict[str, SyntaxUnit] = {}
    map_read: dict[str, list[str]] = {}
    for key, unit in selected.items():
        shared = map_shared.get((unit.arguments, unit.directory))
        map_unit[key] = unit if shared is None else replace(unit, arguments=shared[0])
        if shared is not None:
            map_read[key] = shared[1]
    return map_unit, map_read


def make_rule_digest(tree_root: Path) -> str:
    """가드를 정하는 규칙 입력(`RULE_INPUT_PATHS`, 추적하지 않는 새 파일 포함)의 경로와 내용 해시."""
    digest = hashlib.sha256()
    for relative in sorted(run_git_or_raise(["ls-files", "-co", "--exclude-standard", "--", *RULE_INPUT_PATHS], cwd=tree_root).splitlines()):
        path = tree_root / relative
        if path.is_file():
            digest.update(relative.encode("utf-8") + b"\0" + path.read_bytes() + b"\0")
    return digest.hexdigest()


@dataclass
class UnitCache:
    """결과 캐시와 모든 TU 가 나누는 키 재료(`CACHE_FORMAT` · 규칙 입력 해시).
    shortcut: 리플렉션을 다시 생성한 산출 폴더 목록이 모든 TU 명령의 앞 `-I` 로 들어가 키에 든다. 다시 생성할 대상이 하나 늘면(본 트리 생성물이 새로 낡음) 모든 TU 가
    다시 돈다(2026-12-13 대상 4 → 5 에 적중 0). 새 폴더가 다른 대상의 생성 헤더(`X.gen.h`)를 가릴 수 있어 키에서 빼지 않았다. 갈래 첫 실행의 적중률이 문제가 되면
    TU 가 실제로 찾은 생성 파일 이름을 목록에 더하는 식으로 올린다."""
    cache: ResultCache
    base_digest: str

    def make_key(self, unit: SyntaxUnit) -> str:
        """TU 의 키: 컴파일러 실행 파일 해시 · 명령 · 폴더 · 원본 경로. 내용은 의존 목록이 본다."""
        compiler = unquote_argument(COMPILER_TOKEN_PATTERN.match(unit.arguments).group(1))
        return self.cache.make_key("cpp-syntax-check", self.base_digest, self.cache.digest(compiler) or "-", unit.directory, unit.arguments, unit.file.as_posix())


def run_units(selected: dict[str, SyntaxUnit], args: argparse.Namespace, admission: MemoryAdmission, describe: Callable[[str, list[str]], list[str] | None],
              stale: dict[str, str] | None = None, unit_cache: UnitCache | None = None) -> int:
    """@p selected 를 동시에 본다(@p admission 이 TU 마다 남은 메모리를 다시 잰다). 진 TU 는 @p describe 가 만든 줄로 내고, @p describe 가 None 이면 구성 전용으로 건너뛴 것으로 센다.
    @p stale(열쇠 → 까닭)에 든 TU 가 지면 옛 생성물을 읽은 결과라 오류로 세지 않고 "건너뜀(생성물 낡음)" 으로 따로 낸다.
    @p unit_cache 가 있으면 앞서 통과한 TU 는 돌지 않고, 이번에 통과한 TU 를 적는다(@p stale 에 든 TU 는 둘 다 하지 않는다)."""
    stale = stale or {}
    defines = "".join(f" /D{name}" for name in args.define)
    selected = {key: replace(unit, arguments=unit.arguments + defines) for key, unit in selected.items()}

    lower_priority()
    started = time.monotonic()
    map_key = {key: unit_cache.make_key(unit) for key, unit in selected.items() if key not in stale} if unit_cache else {}
    set_hit = {key for key, unit_key in map_key.items() if unit_cache.cache.is_passed(unit_key)}
    pending = {key: unit for key, unit in selected.items() if key not in set_hit}
    hit_text = f" · 캐시 적중 {len(set_hit)}개({time.monotonic() - started:.0f} s)" if unit_cache else ""
    print(f"[syntax] TU {len(selected)}개{hit_text} · 동시 상한 {admission.cpu_limit}", flush=True)
    with tempfile.TemporaryDirectory(prefix="sw-syntax-pch-") as pch_folder:
        shared, map_pch_read = share_pch(pending, admission, Path(pch_folder))

        def record(key: str, list_read: list[str]) -> None:
            if key in map_key:
                unit_cache.cache.record_passed(map_key[key], list_read, map_pch_read.get(key, ()))

        return report_units(shared, admission, describe, stale, started, record, len(set_hit))


def report_units(selected: dict[str, SyntaxUnit], admission: MemoryAdmission, describe: Callable[[str, list[str]], list[str] | None], stale: dict[str, str],
                 started: float, record: Callable[[str, list[str]], None] = lambda key, list_read: None, hit_count: int = 0) -> int:
    """`run_units` 의 몸 — TU 를 돌리고 결과 줄을 낸다(PCH 임시 폴더가 살아 있는 동안). 통과한 TU 는 @p record 로 읽은 파일을 넘긴다. @p hit_count 는 돌지 않고 통과한 TU 수다."""
    failed_count = 0
    guarded_count = 0
    stale_count = 0
    list_done = map_in_threads(lambda unit: admission.run(compile_unit, unit), selected.values(), admission.cpu_limit)
    for done_count, (key, (list_error, list_read)) in enumerate(zip(selected, list_done), start=1):
        if not list_error:
            record(key, list_read)
        list_line = describe(key, list_error) if list_error else []
        if list_line is None:
            guarded_count += 1
        elif list_line and key in stale:
            stale_count += 1
            print(f"  건너뜀(생성물 낡음) {key}: {stale[key]}", *(f"    {line}" for line in list_error), sep="\n", flush=True)
        elif list_line:
            failed_count += 1
            print(*(f"  {line}" for line in list_line), sep="\n", flush=True)
        if done_count % PROGRESS_STEP == 0:
            print(f"[syntax] {done_count}/{len(selected)} ({time.monotonic() - started:.0f} s)", flush=True)
    guarded = f" · 구성 전용(스스로 #error) {guarded_count}개" if guarded_count else ""
    guarded += f" · 건너뜀(생성물 낡음) {stale_count}개" if stale_count else ""
    guarded += f" · 캐시 적중 {hit_count}개" if hit_count else ""
    print(f"[syntax] {'FAIL' if failed_count else 'OK'} — TU {len(selected) + hit_count}개 가운데 오류 {failed_count}개{guarded} ({time.monotonic() - started:.0f} s · 동시 최대 {admission.peak})")
    return ExitCode.FAILURE if failed_count else ExitCode.PASSED
