"""
Scripts/source_edit/create_kit.py

키트 뼈대 만들기(`create-kit`) — 일반 키트와 Runtime · Server 로 나뉜 온라인 키트의 글.
"""

from __future__ import annotations

import argparse
import re
import sys
from dataclasses import dataclass
from pathlib import Path

from common.key_tables import ScriptMember
from common.project_paths import UNIT_TEST_ROOT, find_module_path
from common.run_process import ExitCode
from common.script_command import Command, ScriptContext


# ------------------------------------------------------------------------------
# 온라인 키트 뼈대의 글 — 새 키트 하나를 붙이는 자리(매니페스트 둘 · 프로토콜 서술자 · 클라이언트 · 서버 서비스 · 서버 조립 · 테스트).
# 명령은 `create-kit` 하나다(`create_kit.py`, `--group Feature/Online` 이면 이 뼈대를 쓴다).
#
#   py -3 -m Scripts create-kit Inventory --group Feature/Online [--dry-run]
#
# 폴더 틀(서버 온라인 조사 P11): `Source/Game/Framework/Kits/Feature/Online/<이름>/`
#   Runtime/  공유 모듈 `Game_<이름>`(대상 Client · Server) — 메서드 · 요청/응답 형식(`<이름>Protocol`) · 클라이언트(`<이름>Client`)
#   Server/   서버 모듈 `Game_Server_<이름>`(대상 Server, `Game_Server_OnlineCore` 위) — 서비스(`<이름>Service`) · 서버 조립 · 테스트
# 중앙 표 두 곳에 한 줄씩 더한다: 메서드 영역(`OnlineMethodRange::k<이름>`, 다음 빈 0x100 칸)과 서버 키트 이름(`OnlineServerKitName::k<이름>`).
# 뼈대의 메서드는 `Echo` 하나다(요청 글을 그대로 돌려준다) — 실제 메서드로 바꾸고 결과 열거형에 도메인 값을 더한다(공통 범주는 `OnlineError` 다).
# ------------------------------------------------------------------------------
KITS_ROOT = "Source/Game/Framework/Kits"
GROUP = "Feature/Online"   # `create-kit --group` 값
ONLINE_KIT_ROOT = f"{KITS_ROOT}/{GROUP}"
RANGE_HEADER = "Source/Game/Framework/Runtime/Online/Service/OnlineMethodTable.h"
KIT_NAME_HEADER = "Source/Game/Framework/Runtime/Online/Service/OnlineServerKitName.h"


def _make_snake(name: str) -> str:
    return re.sub(r"(?<!^)(?=[A-Z])", "_", name).lower()


def _make_lower_camel(name: str) -> str:
    return name[0].lower() + name[1:]


def make_online_files(name: str) -> dict[str, str]:
    lower = _make_lower_camel(name)
    files: dict[str, str] = {}
    files[f"Runtime/Game_{name}.module.json"] = f'''{{
    "_name": "Game_{name}",
    "_type": "Kit",
    "_description": "{name} 키트(공유) — 메서드 · 요청/응답 형식 · 클라이언트 (온라인 게임)",
    "_listDependency": [
        {{
            "_name": "GameFramework"
        }}
    ],
    "_listConfiguration": [
        "Dev",
        "Shipping"
    ],
    "_listTarget": [
        "Client",
        "Server"
    ]
}}
'''
    files[f"Runtime/{name}Protocol.h"] = f'''/**
 * @file {name}Protocol.h
 * @brief {name} 키트의 메서드 표 · 요청/응답 형식 · 등록 항목입니다.
 * @details 결과는 두 층이다. 업무 결과(`{name}Result`)는 응답의 `_result` 이고, 로그인 없음 · 깨진 요청 · 일시 장애는 공통 범주(`OnlineError`)로 `OnlineResult::_errorCode` 에 온다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionMacros.h"

#include "Game/Framework/Runtime/Online/Service/OnlineLimit.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodTable.h"
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolRegistry.h"

namespace sw
{{
    /** @brief {name} 메서드 이름입니다. 열거자 순서가 와이어 번호이고, 이름의 snake_case 가 지표 라벨입니다. 새 메서드는 `Count` 앞에만 더합니다. */
    ENUM( Count = Count )
    enum class {name}MethodID : uint8
    {{
        Echo,
        Count,
    }};

    /** @brief {name} 알림 이름입니다. 새 알림은 `Count` 앞에만 더합니다. */
    ENUM( Count = Count )
    enum class {name}PushID : uint8
    {{
        Count,
    }};

    /** @brief {name} 키트의 업무 결과입니다. 공통 범주는 두지 않는다(`OnlineError`). */
    ENUM()
    enum class {name}Result : uint8
    {{
        Ok = 0,
    }};

    using {name}ServiceResult = OnlineServiceResult<{name}Result>;

    /** @brief `Echo` 의 요청입니다. */
    REFLECT()
    struct SW_KIT_API {name}EchoRequest
    {{
        REFLECT_BODY();
        PROPERTY( MaxCount = OnlineLimit::kMaxKeySize )
        string _text{{}};
    }};

    /** @brief `Echo` 의 응답입니다. */
    REFLECT()
    struct SW_KIT_API {name}EchoReply
    {{
        REFLECT_BODY();
        PROPERTY( MaxCount = OnlineLimit::kMaxKeySize )
        string _text{{}};
        PROPERTY()
        {name}Result _result{{ {name}Result::Ok }};
    }};

    /** @brief {name} 메서드 표입니다. 번호는 열거자 순서에서 나오고, 요청 · 응답의 짝은 서술자가 정합니다. */
    struct {name}Method : OnlineMethodTable<{name}MethodID, OnlineMethodRange::k{name}, {name}PushID>
    {{
        using Echo = Method<MethodID::Echo, {name}EchoRequest, {name}EchoReply, OnlineMethodFlag::ReadOnly>; // 호출 종류를 꼭 하나 적는다(읽기 · 키 필수 · 본래 멱등)
    }};

    /** @brief {name} 키트의 프로토콜 표, 메시지 목록, 등록 항목입니다. */
    struct SW_KIT_API {name}Protocol
    {{
        using Table        = OnlineProtocolTable<{name}Method, OnlineMethodList<{name}Method::Echo>, OnlinePushList<>>;
        using MessageTypes = Table::MessageTypes;
        using ResultName   = {name}Result;

        static const OnlineProtocolEntry kOnlineEntry; ///< 온라인 스키마 해시에 섞이는 등록 항목. 정의가 `.cpp` 에 있어 모듈이 오를 때 등록된다
    }};
}} // namespace sw
'''
    files[f"Runtime/{name}Protocol.cpp"] = f'''#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/{name}/Runtime/{name}Protocol.h"

namespace sw
{{
    const OnlineProtocolEntry {name}Protocol::kOnlineEntry{{ "{name}", {name}Protocol::Table{{}} }};
}} // namespace sw
'''
    files[f"Runtime/{name}Client.h"] = f'''/**
 * @file {name}Client.h
 * @brief {name} 키트의 클라이언트입니다. 요청 · 응답 규칙은 `OnlineProtocolClient` 에 있다(`call<{name}Method::Echo>`).
 */
#pragma once
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolClient.h"

namespace sw
{{
    /**
     * @class {name}Client
     * @brief {name} 클라이언트입니다. 캐시를 고치는 메서드만 `onCallSucceeded` 오버로드를 둔다.
     */
    class SW_KIT_API {name}Client final : public OnlineProtocolClient<{name}Client, {name}Protocol>
    {{
    public:
        using OnlineProtocolClient::onCallSucceeded;
    }};
}} // namespace sw
'''
    files[f"Server/Game_Server_{name}.module.json"] = f'''{{
    "_name": "Game_Server_{name}",
    "_type": "Kit",
    "_description": "{name} 키트(서버) — 서비스 · 서버 조립 (온라인 게임)",
    "_listDependency": [
        {{
            "_name": "GameFramework"
        }},
        {{
            "_name": "Game_Server_OnlineCore"
        }},
        {{
            "_name": "Game_{name}"
        }}
    ],
    "_listConfiguration": [
        "Dev",
        "Shipping"
    ],
    "_listTarget": [
        "Server"
    ]
}}
'''
    files[f"Server/{name}Service.h"] = f'''/**
 * @file {name}Service.h
 * @brief {name} 요청 처리기입니다. 서비스 스레드에서 씁니다.
 * @details 저장소 왕복은 `_store.submit( 일 람다, 완료 람다 )` 로 맡기고, 완료에서 `finish( call, outcome, reply )` 로 끝낸다. 맡긴 일 수는 기반이 센다(`isIdle` · `getOpenJobCount`).
 */
#pragma once
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/OnlineProtocolService.h"

namespace sw
{{
    class ServiceStore;
    class MetricRegistry;

    /** @class {name}Service @brief {name} 요청 처리기입니다. */
    class SW_KIT_SERVER_API {name}Service final : public OnlineProtocolService<{name}Service, {name}Protocol>
    {{
    public:
        /** @brief 저장소를 잇고 지표를 등록합니다. 저장소가 없으면 false 입니다. */
        [[nodiscard]] bool initialize( ServiceStore* pStore, MetricRegistry* pMetricRegistry );
        /** @brief 맡긴 일이 끝날 때까지 기다린 뒤 남은 호출을 버립니다. 저장소를 종료하기 전에 부릅니다. */
        void shutdown();

        // 프로토콜 표의 메서드 — 로그인 · 본문 · 멱등 키는 기반이 먼저 걸렀다
        void handleCall( OnlineServerCall<{name}Method::Echo> call, const OnlineCallContext& context, const {name}EchoRequest& request );
    }};
}} // namespace sw
'''
    files[f"Server/{name}Service.cpp"] = f'''#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/{name}/Server/{name}Service.h"

namespace sw
{{
    bool {name}Service::initialize( ServiceStore* pStore, MetricRegistry* pMetricRegistry )
    {{
        if ( pStore == nullptr )
        {{
            SW_LOG_ERROR_ID( "{name}Service.NeedsStore", "{name}Service 는 저장소가 있어야 합니다" );
            return false;
        }}
        _store.linkStore( pStore );
        initializeCalls( pMetricRegistry, "{_make_snake(name)}" );
        return true;
    }}

    void {name}Service::shutdown()
    {{
        _store.flushUntilIdle( [this]()
        {{ return isIdle(); }} );
        _calls.abandonAll();
        _store.linkStore( nullptr );
    }}

    void {name}Service::handleCall( OnlineServerCall<{name}Method::Echo> call, const OnlineCallContext& context, const {name}EchoRequest& request )
    {{
        (void)context;
        {name}EchoReply reply;
        reply._text = request._text;
        (void)finish( call, {name}ServiceResult{{ {name}Result::Ok }}, reply );
    }}
}} // namespace sw
'''
    files[f"Server/{name}OnlineServerKit.cpp"] = f'''#include "pch.h"

#include "Game/Framework/Runtime/Online/Server/OnlineServerKit.h"
#include "Game/Framework/Runtime/Online/Service/Server/OnlineServiceHost.h"

// {name} 키트의 서버 조립 — 서비스를 호스트에 걸고 시작 때 저장소를 잇는다.

namespace sw
{{
    namespace
    {{
        /** @class {name}OnlineServerKit @brief {name} 키트의 서버 조립입니다. 다른 키트의 인터페이스를 받으면 형식 목록(`OnlineServerKit<OnlineKitRequired<…>, OnlineKitOptional<…>>`)에 적는다. */
        class {name}OnlineServerKit final : public OnlineServerKit<>
        {{
        public:
            [[nodiscard]] expected<void> initialize( OnlineServerKitContext& context, const OnlineServerKitEntry& entry, const Dependencies& ) override
            {{
                return registerServerService( context, entry, &_service );
            }}

            expected<void> start( OnlineServerKitContext& context, const Dependencies&, const UnorderedDependencies& ) override
            {{
                if ( _service.initialize( context._pStore, context._pMetricRegistry ) == false )
                    return unexpected( Error{{ ErrorType::InvalidArgument, "{lower} 서비스는 저장소가 있어야 합니다" }} );
                return {{}};
            }}

            /** @brief 계정 id 를 두는 표가 없으면 nullptr 다. 표가 생기면 탈퇴 정리를 정한다. */
            const IAccountDeletionHook* getAccountDeletionHook() const override {{ return nullptr; }}

            int32 getOpenJobCount() const override {{ return _service.getOpenJobCount(); }}

            void stop() override
            {{
                if ( isStarted() )
                    _service.shutdown();
            }}

        private:
            {name}Service _service;
        }};
    }} // namespace

    SW_GAME_REGISTER_ONLINE_SERVER_KIT( {name}OnlineServerKit, OnlineServerKitName::k{name} );
}} // namespace sw
'''
    files[f"Server/Tests/Test{name}Service.cpp"] = f'''#include "pch.h"

#include "Framework/TestCaseRegistration.h"

#include "Game/Framework/Kits/Feature/Online/{name}/Runtime/{name}Protocol.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodTable.h"

SW_TEST_FILE_BEGIN( Test{name}Service )

/**
 * @brief [{name}ProtocolTest] 메서드 번호가 키트 영역 안에 있다
 */
SW_TEST_CASE( {name}ProtocolTest, EchoIsInsideTheKitRange )
{{
    SW_EXPECT_TRUE( sw::OnlineMethodRange::isInRange( sw::{name}Method::Echo::kID, sw::OnlineMethodRange::k{name} ) );
}}

SW_TEST_FILE_END()
'''
    return files


def add_method_range(text: str, name: str) -> str:
    """메서드 영역 표 글에 다음 빈 칸을 더한다. 이미 있으면 그대로 돌려준다."""
    if re.search(rf"\bk{name}\s*=", text):
        return text
    anchor = re.search(r"\n(\s*)static constexpr uint16 kGame\s*=", text)
    if anchor is None:
        raise RuntimeError("kGame anchor not found in " + RANGE_HEADER)
    list_base = [int(value, 16) for value in re.findall(r"static constexpr uint16 k\w+\s*=\s*0x([0-9A-Fa-f]{4});", text)]
    next_base = max(value for value in list_base if value < 0x8000) + 0x0100
    if next_base >= 0x8000:
        raise RuntimeError("no free online method range below kGame")
    return text[: anchor.start()] + f"\n{anchor.group(1)}static constexpr uint16 k{name} = 0x{next_base:04X};" + text[anchor.start():]


def add_kit_name(text: str, name: str) -> str:
    """서버 키트 이름 표 글에 한 줄을 더한다. 이미 있으면 그대로 돌려준다."""
    if re.search(rf"\bk{name}\s*=", text):
        return text
    anchor = re.search(r"\n(\s*)static constexpr const utf8\* kAdmin\s*=[^\n]*", text)
    if anchor is None:
        raise RuntimeError("kAdmin anchor not found in " + KIT_NAME_HEADER)
    return text[: anchor.end()] + f'\n{anchor.group(1)}static constexpr const utf8* k{name} = "{_make_lower_camel(name)}";' + text[anchor.end():]


#: 키트를 놓은 뒤 사람이 할 일(`create-kit` 이 찍는다).
NEXT_STEP = f"add the kit to the online config `{ScriptMember.OnlineServerConfig._mapKit}` (and Programs/OnlineLoadBot to run its tests)"
#: 키트마다 한 줄씩 더하는 중앙 표 — (저장소 기준 경로, 줄을 더하는 함수).
LIST_TABLE = ((RANGE_HEADER, add_method_range), (KIT_NAME_HEADER, add_kit_name))


# ------------------------------------------------------------------------------
# 키트 뼈대를 만든다(`NewKitCommand`)
# ------------------------------------------------------------------------------
KIT_ROOT = KITS_ROOT
REFERENCE_TABLE = "Content/engine/resource/settings/data_catalog_references.xml"
REFERENCE_TABLE_END = "</DataCatalogReferenceTable>"
ONLINE_GROUP = GROUP


def _make_manifest(name: str, kind: str, description: str, dependencies: list[str], configurations: list[str], targets: list[str]) -> str:
    def make_list(key: str, values: list[str]) -> str:
        rows = ",\n".join(f'        "{value}"' for value in values)
        return f'    "{key}": [\n{rows}\n    ]'

    dependency_rows = ",\n".join(f'        {{\n            "_name": "{value}"\n        }}' for value in dependencies)
    return (f'{{\n    "_name": "{name}",\n    "_type": "{kind}",\n    "_description": "{description}",\n'
            f'    "_listDependency": [\n{dependency_rows}\n    ],\n' + make_list("_listConfiguration", configurations) + ",\n" + make_list("_listTarget", targets) + "\n}\n")


def _make_game_mode_files(name: str, include: str) -> dict[str, str]:
    """
    판을 돌리는 디렉터 틀. 이웃 키트를 베껴 시작하면 팀 · 결과 · 체력을 저마다 다시 짜게 되므로, 틀이 정본을 이미 쓴다:
    결과는 베이스의 `MatchResult`(`finishMatch` · `getMatchResult`), 팀은 번호 + `TeamAttitudeInfo::isHostileTeam`, 체력은 칸 + `DepletionUtil`(실드 · 기절이 필요하면 `HealthStateMachine`).
    """
    format_tag = (name.upper() + "GMGM")[:4]
    files: dict[str, str] = {}
    files[f"Component/{name}GameModeComponent.h"] = f'''/**
 * @file {name}GameModeComponent.h
 * @brief {name} 키트의 디렉터 — 판 한 번을 돌리고 결과로 미니게임을 끝냅니다.
 * @details 팀 · 결과 · 체력은 런타임 정본을 쓴다(언리얼 Lyra 의 `ULyraHealthComponent` · 팀 서브시스템 · `AGameModeBase::HasMatchEnded` 자리):
 *          결과는 베이스의 `MatchResult` 하나(키트 Phase 에 승패를 섞지 않는다), 팀은 판이 매긴 번호와 `TeamAttitudeInfo::isHostileTeam`, 체력은 칸 + `DepletionUtil::take`.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Time/TimeSeconds.h"

#include "Foundation/Reflection/ReflectionMacros.h"

#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"

namespace sw
{{
    /**
     * @class {name}GameModeComponent
     * @brief 파일 머리말 참고.
     */
    REFLECT( Category = "{name}", DisplayName = "{name} Game Mode", Tooltip = "Runs one {name} match and finishes the minigame with its result" )
    class SW_KIT_API {name}GameModeComponent : public MatchGameModeComponent
    {{
    public:
        REFLECT_BODY();

        explicit {name}GameModeComponent( GameObject& owner );
        ~{name}GameModeComponent() override;

        bool isAcceptingInput() const override {{ return isStarted() && isMatchEnded() == false; }}
        /** @brief 팀 @p attackerTeam 의 공격이 플레이어를 @p amount 만큼 깎습니다. 같은 편이면 깎지 않습니다. 체력이 다하면 진다. */
        void    applyPlayerDamage( int32 attackerTeam, float32 amount );
        float32 getPlayerHealthRatio() const;

    protected:
        [[nodiscard]] bool startGame() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        PROPERTY( Category = "Player", DisplayName = "Max Health", Min = 1.0 )
        float32 _maxHealth;
        PROPERTY( Category = "Player", DisplayName = "Team", Min = 0 )
        int32 _playerTeam;

        PROPERTY( RuntimeState, Min = 0.0 )
        float32 _playerHealth;
    }};
}} // namespace sw
'''
    files[f"Component/{name}GameModeComponent.cpp"] = f'''#include "pch.h"

#include "{include}/Component/{name}GameModeComponent.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"
#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

namespace sw
{{
    namespace
    {{
        struct {name}GameModeComponentInternal
        {{
            static constexpr StateFormatDesc kStateFormat{{ "{format_tag}" }};
        }};
    }} // namespace

    {name}GameModeComponent::{name}GameModeComponent( GameObject& owner )
        : MatchGameModeComponent{{ owner }}
        , _maxHealth{{ 100.0f }}
        , _playerTeam{{ 0 }}
        , _playerHealth{{ 0.0f }}
    {{
    }}

    {name}GameModeComponent::~{name}GameModeComponent() = default;

    bool {name}GameModeComponent::startGame()
    {{
        _playerHealth = _maxHealth;
        return true;
    }}

    void {name}GameModeComponent::updateMatch( GameSeconds frameTime )
    {{
        (void)frameTime; // 키트 규칙의 걸음 — 이기는 조건이 서면 `finishMatch( MatchResult::Win )`
    }}

    void {name}GameModeComponent::applyPlayerDamage( int32 attackerTeam, float32 amount )
    {{
        if ( isAcceptingInput() == false || TeamAttitudeInfo::isHostileTeam( attackerTeam, _playerTeam ) == false )
            return;
        if ( DepletionUtil::take( _playerHealth, amount )._bDepleted == SW_TRUE )
            finishMatch( MatchResult::Lose );
    }}

    float32 {name}GameModeComponent::getPlayerHealthRatio() const
    {{
        return DepletionUtil::ratio( _playerHealth, _maxHealth );
    }}

    void {name}GameModeComponent::serializeGameState( StateIO& io )
    {{
        io.header( {name}GameModeComponentInternal::kStateFormat ); // 체력 · 결과는 상태 칸(`PROPERTY( RuntimeState )`)이 싣는다
    }}
}} // namespace sw
'''
    return files


def find_genre_base_module(root: Path, name: str, group: str) -> str | None:
    """
    장르 키트 @p name 이 의존할 제 장르 바탕 키트 모듈(`Game_<장르>Base`, FolderLayout 4 절). 장르 키트의 `Game_*` 의존은 이것 하나다.
    바탕 키트 자신 · 바탕 키트 폴더가 없는 장르 · 기능 키트는 None.
    """
    kind, _, genre = group.partition("/")
    base = f"{genre}Base"
    if kind != "Genre" or name == base or not (root / KIT_ROOT / group / base).is_dir():
        return None
    return f"Game_{base}"


def make_files(name: str, group: str, base_module: str | None = None) -> dict[str, str]:
    """키트 폴더 기준 상대 경로 → 글. @p base_module 은 제 장르 바탕 키트(`find_genre_base_module`)다. C++ 은 놓은 뒤 `py -3 -m Scripts format` 이 맞춘다."""
    include = f"Game/Framework/Kits/{group}/{name}"
    lower_camel = name[0].lower() + name[1:]
    kind = name.lower()
    files: dict[str, str] = {}
    list_dependency = ["GameFramework"] + ([base_module] if base_module else [])
    files[f"Game_{name}.module.json"] = _make_manifest(f"Game_{name}", "Kit", f"{name} 키트 — 카탈로그 · 컴포넌트", list_dependency, ["Dev", "Shipping"], ["Client", "Server"])
    files[f"{name}Catalog.h"] = f'''/**
 * @file {name}Catalog.h
 * @brief {name} 항목 정의를 담습니다. `{kind}.xml` 에서 읽습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"
#include "Foundation/Reflection/ReflectionMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

namespace sw
{{
    /** @brief {name} 항목 하나입니다. */
    REFLECT()
    struct {name}Def
    {{
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{{}};
        PROPERTY( Required )
        string _name{{}};
    }};

    /**
     * @class {name}Catalog
     * @brief `<{name}Catalog><Entry id="first" name="First"/></{name}Catalog>` 를 읽습니다.
     */
    class SW_KIT_API {name}Catalog : public XMLCatalog<{name}Catalog>
    {{
        friend class XMLCatalog<{name}Catalog>;

    public:
        static constexpr const utf8* kDataType = "{kind}"; ///< 데이터 종류 이름(팩 데이터 경로 · 게임 기능 `registerCatalog`)
        /** @brief 이 데이터 종류입니다(등록은 .cpp 의 공유 캐시 줄이 로더를 더한다). 파일은 게임 팩 매니페스트의 `<Data type="{kind}" asset="<guid>"/>` 줄이 선언한다. */
        static constexpr AssetTypeDesc kAssetType = AssetTypeDesc::makePackData( kDataType, {{}} );

        {name}Catalog();

        const {name}Def*         findEntry( const CatalogKey<{name}Def>& key ) const {{ return _catalog.find( key ); }}
        const vector<{name}Def>& getEntries() const {{ return _catalog.getAll(); }}

    private:
        static constexpr const utf8* kXMLRootName = "{name}Catalog"; ///< 루트 요소(`XMLCatalog`)
        XMLElementReadResult            loadRoot( const XMLCatalogRoot& root, ValidationContext& context );

    private:
        GameCatalog<{name}Def> _catalog;
    }};

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 `SharedAssetCache<{name}Catalog>::acquire` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_KIT_API_EXTERN_TEMPLATE, {name}Catalog );
}} // namespace sw
'''
    files[f"{name}Catalog.cpp"] = f'''#include "pch.h"

#include "{include}/{name}Catalog.h"

#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{{
    {name}Catalog::{name}Catalog()
        : _catalog{{}}
    {{
    }}

    XMLElementReadResult {name}Catalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {{
        using Element                          = XMLCatalogElement<{name}Catalog>;
        static constexpr Element kArrElement[] = {{
            Element::of<&{name}Catalog::_catalog>( "Entry" ),
        }};
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement ); // 틀린 항목이 하나라도 있으면 로드 실패다
    }}

    /** @brief `{name}Catalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( {name}, {name}Catalog, SW_KIT_API, {name}Catalog::kAssetType.withLoader( AssetTypeLoader::of<{name}Catalog>( MemoryTag::Game ) ) );
}} // namespace sw
'''
    files[f"Component/{name}Component.h"] = f'''/**
 * @file {name}Component.h
 * @brief {name} 카탈로그의 항목 하나를 씬에 둡니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Object/Component/Component.h"
#include "Foundation/Reflection/ReflectionMacros.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"

namespace sw
{{
    struct {name}Def;

    /**
     * @class {name}Component
     * @brief 파일 머리말 참고.
     */
    REFLECT( Category = "{name}", DisplayName = "{name}", Tooltip = "Places one {name} catalog entry in the scene" )
    class SW_KIT_API {name}Component : public Component
    {{
    public:
        REFLECT_BODY();

        explicit {name}Component( GameObject& owner );
        ~{name}Component() override = default;

        const CatalogKey<{name}Def>& getEntry() const {{ return _entry; }}

    protected:
        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;

    private:
        PROPERTY( Category = "{name}", DisplayName = "Entry", Tooltip = "Entry of the pack's {name} catalog", Required )
        CatalogKey<{name}Def> _entry;
    }};
}} // namespace sw
'''
    files[f"Component/{name}Component.cpp"] = f'''#include "pch.h"

#include "{include}/Component/{name}Component.h"

#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "{include}/{name}Catalog.h"

namespace sw
{{
    {name}Component::{name}Component( GameObject& owner )
        : Component{{ owner }}
        , _entry{{}}
    {{
    }}

    void {name}Component::onRegister( GameObjectManager& manager )
    {{
        Component::onRegister( manager );
        manager.getComponentRegistry().add<{name}Component>( this );
    }}

    void {name}Component::onUnregister( GameObjectManager& manager )
    {{
        manager.getComponentRegistry().remove<{name}Component>( this );
        Component::onUnregister( manager );
    }}
}} // namespace sw
'''
    files.update(_make_game_mode_files(name, include))
    files[f"{name}GameFeature.cpp"] = f'''#include "pch.h"

#include "{include}/Component/{name}Component.h"
#include "{include}/{name}Catalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/ScopedGameFeature.h"

namespace sw
{{
    namespace
    {{
        /** @brief 카탈로그(팩 매니페스트의 `{kind}` 줄)를 걸고 받는 이름 `{name}` 의 오브젝트(`GameFeatureReceiverComponent`)에 컴포넌트를 붙입니다. */
        [[nodiscard]] bool activate{name}( ScopedGameFeature& scope )
        {{
            return scope.registerCatalog<{name}Catalog>() && scope.addComponent<{name}Component>( "{name}" );
        }}
    }} // namespace

    SW_GAME_FEATURE( {name}, &activate{name} );
}} // namespace sw
'''
    files[f"Tests/Test{name}Catalog.cpp"] = f'''#include "pch.h"

#include "Framework/TestCaseRegistration.h"

#include "{include}/{name}Catalog.h"

SW_TEST_FILE_BEGIN( Test{name}Catalog )

/**
 * @brief [{name}CatalogTest] 항목을 읽어 키로 찾고, 겹친 id 가 있는 파일은 거절한다
 */
SW_TEST_CASE( {name}CatalogTest, ReadsEntriesAndRejectsDuplicates )
{{
    sw::{name}Catalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<{name}Catalog><Entry id="first" name="First"/></{name}Catalog>)", "{name}CatalogTest" ) );
    const sw::{name}Def* pEntry = catalog.findEntry( sw::CatalogKey<sw::{name}Def>( sw::hashed_string( "first" ) ) );
    SW_REQUIRE_TRUE( pEntry != nullptr );
    SW_EXPECT_TRUE( pEntry->_name == "First" );

    SW_EXPECT_LOG( "GameDataXML.DuplicateID" );
    sw::{name}Catalog duplicated;
    SW_EXPECT_FALSE( duplicated.loadFromDetachedText( R"(<{name}Catalog><Entry id="first" name="A"/><Entry id="first" name="B"/></{name}Catalog>)", "{name}CatalogTest" ) );
}}

SW_TEST_FILE_END()
'''
    files[f"Editor/Game_EditorPlugin_{name}.module.json"] = _make_manifest(f"Game_EditorPlugin_{name}", "EditorExtension", f"{name} 키트의 에디터 확장 — 맵 검사",
                                                                        ["EditorModule", f"Game_{name}"], ["Dev"], ["Client"])
    files[f"Editor/{name}MapCheck.cpp"] = f'''/**
 * @file {name}MapCheck.cpp
 * @brief 맵 검사 "{name} 항목" — 씬의 `{name}Component` 가 가리키는 항목이 활성 팩의 {name} 카탈로그에 있는지 봅니다(쿠커의 키 검사를 저작 중에 앞당긴다).
 */
#include "pch.h"

#include "Core/String/StringBuilder.h"

#include "Editor/Base/Commands/Scene/EditorMapCheck.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "{include}/Component/{name}Component.h"
#include "{include}/{name}Catalog.h"

namespace sw::editor
{{
    namespace
    {{
        struct {name}MapCheckInternal
        {{
            static constexpr int32 kOrder = 900;

            static bool hasEntry( const vector<shared_ptr<const {name}Catalog>>& listCatalog, const CatalogKey<{name}Def>& key )
            {{
                for ( const shared_ptr<const {name}Catalog>& pCatalog : listCatalog )
                {{
                    if ( pCatalog->findEntry( key ) != nullptr )
                        return true;
                }}
                return false;
            }}

            static void validateEntries( const GameObjectManager& manager, EditorMapCheckReport& outReport )
            {{
                vector<shared_ptr<const {name}Catalog>> listCatalog;
                vector<const AssetTypeDesc*>             listType;
                for ( const string& assetID : outReport.getPackAssets() )
                {{
                    AssetTypeRegistry::collectPathMatches( assetID, listType );
                    if ( listType.size() != 1 || string_view{{ listType[0]->_name }} != string_view{{ {name}Catalog::kAssetType._name }} )
                        continue;
                    const shared_ptr<const {name}Catalog> pCatalog = SharedAssetCache<{name}Catalog>::acquire( assetID ).snapshot();
                    if ( pCatalog != nullptr )
                        listCatalog.push_back( pCatalog ); // 읽지 못하는 카탈로그는 카탈로그 검사가 알린다
                }}
                for ( const {name}Component* pComponent : manager.getComponentRegistry().getAll<{name}Component>() )
                {{
                    const CatalogKey<{name}Def>& key = pComponent->getEntry();
                    if ( key.empty() || hasEntry( listCatalog, key ) )
                        continue; // 빈 필수 칸은 오브젝트 검증이 알린다
                    const hashed_string                      label = pComponent->getOwner().getName();
                    StringBuilder<constant::buffer::kMax256> message;
                    message.appendFormat( "'%#' is not an entry of the active pack's {name} catalog", key.c_str() );
                    outReport.add( LogLevel::Error, label.view(), message.view() );
                }}
            }}
        }};
    }} // namespace

    SW_EDITOR_MAP_CHECK( {name}Entries, "{lower_camel}.entries", {name}MapCheckInternal::kOrder, &{name}MapCheckInternal::validateEntries );
}} // namespace sw::editor
'''
    return files


def add_reference_rows(text: str, name: str) -> str:
    """카탈로그 키 표 글에 이 키트의 두 줄을 더한다. 이미 있으면 그대로 돌려준다."""
    if f'tag="{name}Def"' in text:
        return text
    if text.count(REFERENCE_TABLE_END) != 1:
        raise RuntimeError(f"{REFERENCE_TABLE_END} anchor not found in {REFERENCE_TABLE}")
    newline = "\r\n" if "\r\n" in text else "\n"
    rows = (f'\t<CatalogKey tag="{name}Def" catalog="{name}Catalog" entry="Entry"/>{newline}'
            f'\t<Field owner="{name}Component" field="_entry" tag="{name}Def"/>{newline}')
    return text.replace(REFERENCE_TABLE_END, rows + REFERENCE_TABLE_END)


def describe_invalid_request(root: Path, name: str, group: str) -> str | None:
    """만들 수 없는 까닭을 돌려준다(만들 수 있으면 None)."""
    if re.fullmatch(r"[A-Z][A-Za-z0-9]+", name) is None:
        return f"'{name}' is not PascalCase"
    if re.fullmatch(r"(Feature|Genre)/[A-Z][A-Za-z0-9]+", group) is None or not (root / KIT_ROOT / group).is_dir():
        return f"'{group}' is not a kit group folder under {KIT_ROOT} (for example Feature/World or Genre/Simulation)"
    # 온라인 키트는 서버 모듈(`Game_Server_<이름>`)도 함께 만든다
    list_stem = (f"Game_{name}", f"Game_Server_{name}") if group == ONLINE_GROUP else (f"Game_{name}",)
    list_manifest = [path for stem in list_stem for path in sorted((root / KIT_ROOT).rglob(f"{stem}.module.json"))]
    if list_manifest:
        return f"module name already exists: {list_manifest[0].relative_to(root).as_posix()}"
    if (root / KIT_ROOT / group / name).exists():
        return f"{KIT_ROOT}/{group}/{name} already exists"
    return None


@dataclass(frozen=True)
class KitPlan:
    """만들 키트 하나 — 쓸 파일(저장소 기준 경로 → 글), 줄을 더할 중앙 표(저장소 기준 경로, 지금 글, 새 글), 놓은 뒤 사람이 할 일."""

    map_file: dict[str, str]
    list_table: list[tuple[str, str, str]]
    next_step: str


def make_plan(root: Path, name: str, group: str) -> KitPlan:
    """키트 @p name 의 계획입니다. 온라인 묶음(`Feature/Online`)은 Runtime · Server 로 나뉜 온라인 뼈대다. 중앙 표의 자리가 없으면 RuntimeError(파일을 쓰기 전)."""
    if group == ONLINE_GROUP:
        kit_path, map_relative, list_table = f"{ONLINE_KIT_ROOT}/{name}", make_online_files(name), LIST_TABLE
        next_step = NEXT_STEP
    else:
        kit_path, map_relative, list_table = f"{KIT_ROOT}/{group}/{name}", make_files(name, group, find_genre_base_module(root, name, group)), ((REFERENCE_TABLE, add_reference_rows),)
        next_step = f"add '{name}' to gamesettings gameFeatures or a minigame's features"
    list_changed: list[tuple[str, str, str]] = []
    for relative, add_row in list_table:
        text = (root / relative).read_bytes().decode("utf-8")
        list_changed.append((relative, text, add_row(text, name)))
    return KitPlan({_place_kit_file(kit_path, relative): content for relative, content in map_relative.items()}, list_changed, next_step)


SKELETON_TEST_FOLDER = "Tests"   # 뼈대 파일 표에서 테스트 자리 표시. 놓을 때는 키트 경로를 비춘 `Test/Unit/<키트 경로>/` 로 간다(FolderLayout "3 CMake · 테스트 경로")


def _place_kit_file(kit_path: str, relative: str) -> str:
    """뼈대 파일 @p relative(키트 기준)의 저장소 경로. 테스트 자리(`…/Tests/X.cpp`)는 `Test/Unit/<Source 뒤 키트 경로>/…/X.cpp` 다."""
    parts = relative.split("/")
    if SKELETON_TEST_FOLDER not in parts[:-1]:
        return f"{kit_path}/{relative}"
    parts.remove(SKELETON_TEST_FOLDER)
    module_path = find_module_path(kit_path)
    if module_path is None:
        raise RuntimeError(f"키트 경로 '{kit_path}' 가 Source/ 아래가 아니다")
    return f"{UNIT_TEST_ROOT}{module_path}/{'/'.join(parts)}"


class NewKitCommand(Command):
    """
    키트 뼈대를 만든다 — 새 키트 하나를 붙이는 자리(매니페스트 · 카탈로그 · 컴포넌트 · 에디터 확장의 맵 검사 · 테스트)를 한 번에 놓는다.

      py -3 -m Scripts create-kit Fishing --group Feature/World [--dry-run]
      py -3 -m Scripts create-kit Inventory --group Feature/Online [--dry-run]   # 온라인 키트(Runtime · Server, `create_kit.py`)

    폴더 틀(`docs/agents/FolderLayout.md` 의 키트 줄): `Source/Game/Framework/Kits/<묶음>/<이름>/`
      `<이름>Catalog`              데이터 카탈로그(`<팩>/definitions/<묶음>/<파일>.<이름 소문자>.xml`) — 카탈로그 창이 등록 줄만으로 열고 검증한다
      Component/`<이름>Component`  카탈로그 항목 하나를 가리키는 컴포넌트(`CatalogKey` 칸)
      Component/`<이름>GameModeComponent`  판 디렉터(`MatchGameModeComponent`) — 결과 `MatchResult` · 팀 번호 + `TeamAttitudeInfo::isHostileTeam` · 체력 칸 + `DepletionUtil` 를 이미 쓴다
      `<이름>GameFeature`          게임 기능 — 켜면 카탈로그가 걸리고 받는 이름 `<이름>` 의 오브젝트에 컴포넌트가 붙는다
      Editor/                      에디터 확장 `Game_EditorPlugin_<이름>`(Dev) — 씬이 쓰는 항목이 팩에 있는지 보는 맵 검사
      Tests/                       카탈로그 읽기 테스트(놓을 때 `Test/Unit/Game/Framework/Kits/<묶음>/<이름>/` 으로 간다)
    중앙 표 한 곳에 두 줄을 더한다: 카탈로그 키(`engine/settings/data_catalog_references.xml` 의 `<CatalogKey>` · `<Field>`) — 쿠커와 인스펙터 콤보가 같은 줄을 본다.
    게임 의존 · 이진 쿠킹 루트 · 데이터 파일 자리는 적지 않는다(매니페스트는 그대로 게임 의존이고, 쿠킹 루트는 `kXMLRootName` 선언에서, 자리는 `definitions/` 기본에서 온다).
    장르 키트(`--group Genre/<장르>`)는 제 장르 바탕 키트 폴더(`<장르>Base`)가 있으면 매니페스트 의존에 `Game_<장르>Base` 를 넣는다.
    온라인 키트(`--group Feature/Online`)는 Runtime · Server 로 나뉘고 중앙 표 두 곳(메서드 영역 · 서버 키트 이름)에 한 줄씩 더한다.
    """

    name = "create-kit"

    def add_arguments(self, parser: argparse.ArgumentParser) -> None:
        parser.add_argument("name", help="키트 이름(PascalCase, 예: Fishing)")
        parser.add_argument("--group", required=True, help="키트 묶음 폴더(예: Feature/World · Genre/Simulation · Feature/Online)")
        parser.add_argument("--dry-run", action="store_true", help="만들 파일만 보인다")

    def run(self, context: ScriptContext, args: argparse.Namespace) -> int:
        root = context.root
        reason = describe_invalid_request(root, args.name, args.group)
        if reason is not None:
            print(f"[create-kit] {reason}", file=sys.stderr)
            return ExitCode.USAGE_ERROR
        plan = make_plan(root, args.name, args.group)   # 표가 옮겨졌으면 여기서 멈춘다. 반쯤 만든 키트를 남기지 않는다
        for relative, content in plan.map_file.items():
            print(f"[create-kit] {'would write' if args.dry_run else 'write'} {relative}")
            if args.dry_run is False:
                path = root / relative
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(content, encoding="utf-8", newline="")
        for relative, text, new_text in plan.list_table:
            if new_text == text:
                continue
            print(f"[create-kit] {'would add rows to' if args.dry_run else 'added rows to'} {relative}")
            if args.dry_run is False:
                (root / relative).write_bytes(new_text.encode("utf-8"))
        if args.dry_run is False:
            print(f"[create-kit] next: py -3 -m Scripts format, then {plan.next_step}")
        return ExitCode.PASSED
