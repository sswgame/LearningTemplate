"""
키트 뼈대를 만든다 — 새 키트 하나를 붙이는 자리(매니페스트 · CMake · 카탈로그 · 컴포넌트 · 에디터 확장의 맵 검사 · 테스트)를 한 번에 놓는다.

  py -3 -m Scripts create-kit Fishing --group Feature/World [--dry-run]
  py -3 -m Scripts create-kit Inventory --group Feature/Online [--dry-run]   # 온라인 키트(Runtime · Server, `create_online_kit.py`)

폴더 틀(`docs/agents/FolderLayout.md` 의 키트 줄): `Source/Game/Framework/Kits/<묶음>/<이름>/`
  `<이름>Catalog`              데이터 카탈로그(`<팩>/data/<이름 소문자>.xml`) — 카탈로그 창이 등록 줄만으로 열고 검증한다
  Component/`<이름>Component`  카탈로그 항목 하나를 가리키는 컴포넌트(`CatalogKey` 칸)
  Component/`<이름>GameModeComponent`  판 디렉터(`MatchGameModeComponent`) — 결과 `MatchResult` · 팀 번호 + `isHostileTeam` · 체력 칸 + `DepletingValue` 를 이미 쓴다
  `<이름>GameFeature`          게임 기능 — 켜면 카탈로그가 걸리고 받는 이름 `<이름>` 의 오브젝트에 컴포넌트가 붙는다
  Editor/                      에디터 확장 `Game_EditorPlugin_<이름>`(Dev) — 씬이 쓰는 항목이 팩에 있는지 보는 맵 검사
  Tests/                       카탈로그 읽기 테스트(놓을 때 `Test/Unit/Game/Framework/Kits/<묶음>/<이름>/` 으로 간다)
중앙 표 한 곳에 세 줄을 더한다: 카탈로그 키(`engine/settings/datacatalogreferences.xml` 의 `<CatalogKey>` · `<Field>`)와 이진 쿠킹 줄(`<Cooked>`) — 쿠커와 인스펙터 콤보가 같은 줄을 본다.
온라인 키트(`--group Feature/Online`)는 Runtime · Server 로 나뉘고 중앙 표 두 곳(메서드 영역 · 서버 키트 이름)에 한 줄씩 더한다.
"""

from __future__ import annotations

import argparse
import re
import sys
from dataclasses import dataclass
from pathlib import Path

from common.script_command import Command, ScriptContext
from common.exit_code import ExitCode
from common.project_paths import UNIT_TEST_ROOT, find_module_path
from common.project_constants import GAME_NAME
from create_kit import create_online_kit as online_kit

KIT_ROOT = online_kit.KITS_ROOT
REFERENCE_TABLE = "Content/engine/settings/datacatalogreferences.xml"
REFERENCE_TABLE_END = "</DataCatalogReferenceTable>"
ONLINE_GROUP = online_kit.GROUP


def make_manifest(name: str, kind: str, description: str, dependencies: list[str], configurations: list[str], targets: list[str]) -> str:
    def make_list(key: str, values: list[str]) -> str:
        rows = ",\n".join(f'        "{value}"' for value in values)
        return f'    "{key}": [\n{rows}\n    ],\n'

    dependency_rows = ",\n".join(f'        {{\n            "_name": "{value}"\n        }}' for value in dependencies)
    return (f'{{\n    "_name": "{name}",\n    "_version": "1.0.0",\n    "_kind": "{kind}",\n    "_description": "{description}",\n'
            f'    "_listDependency": [\n{dependency_rows}\n    ],\n' + make_list("_listConfiguration", configurations) + make_list("_listTarget", targets)
            + '    "_bEnabledByDefault": true\n}\n')


def make_cmake(path: str, brief: str, call: str) -> str:
    line = "# " + "=" * 78
    return f"{line}\n# @file {path}/CMakeLists.txt\n# @brief {brief}\n{line}\n\n{call}\n"


def make_game_mode_files(name: str, include: str) -> dict[str, str]:
    """
    판을 돌리는 디렉터 틀. 이웃 키트를 베껴 시작하면 팀 · 결과 · 체력을 저마다 다시 짜게 되므로, 틀이 정본을 이미 쓴다:
    결과는 베이스의 `MatchResult`(`finishMatch` · `getMatchResult`), 팀은 번호 + `isHostileTeam`, 체력은 칸 + `DepletingValue`(실드 · 기절이 필요하면 `HealthStateMachine`).
    """
    format_tag = (name.upper() + "GMGM")[:4]
    files: dict[str, str] = {}
    files[f"Component/{name}GameModeComponent.h"] = f'''/**
 * @file {name}GameModeComponent.h
 * @brief {name} 키트의 디렉터 — 판 한 번을 돌리고 결과로 미니게임을 끝냅니다.
 * @details 팀 · 결과 · 체력은 런타임 정본을 쓴다(언리얼 Lyra 의 `ULyraHealthComponent` · 팀 서브시스템 · `AGameModeBase::HasMatchEnded` 자리):
 *          결과는 베이스의 `MatchResult` 하나(키트 Phase 에 승패를 섞지 않는다), 팀은 판이 매긴 번호와 `isHostileTeam`, 체력은 칸 + `DepletingValue::take`.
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

        {name}GameModeComponent();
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
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameData/DepletingValue.h"
#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

namespace sw
{{
    namespace
    {{
        struct {name}GameModeComponentInternal
        {{
            static constexpr FormatDesc kStateFormat{{ "{format_tag}" }};
        }};
    }} // namespace

    {name}GameModeComponent::{name}GameModeComponent()
        : _maxHealth{{ 100.0f }}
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
        if ( isAcceptingInput() == false || isHostileTeam( attackerTeam, _playerTeam ) == false )
            return;
        if ( DepletingValue::take( _playerHealth, amount )._bDepleted == SW_TRUE )
            finishMatch( MatchResult::Lose );
    }}

    float32 {name}GameModeComponent::getPlayerHealthRatio() const
    {{
        return DepletingValue::ratio( _playerHealth, _maxHealth );
    }}

    void {name}GameModeComponent::serializeGameState( StateIO& io )
    {{
        io.header( {name}GameModeComponentInternal::kStateFormat ); // 체력 · 결과는 상태 칸(`PROPERTY( RuntimeState )`)이 싣는다
    }}
}} // namespace sw
'''
    return files


def make_files(name: str, group: str) -> dict[str, str]:
    """키트 폴더 기준 상대 경로 → 글. C++ 은 놓은 뒤 `py -3 -m Scripts format` 이 맞춘다."""
    include = f"Game/Framework/Kits/{group}/{name}"
    kit_path = f"{KIT_ROOT}/{group}/{name}"
    lower_camel = name[0].lower() + name[1:]
    kind = name.lower()
    files: dict[str, str] = {}
    files[f"Game_{name}.module.json"] = make_manifest(f"Game_{name}", "Kit", f"{name} 키트 — 카탈로그 · 컴포넌트", ["GameFramework"], ["Dev", "Shipping"], ["Client", "Server"])
    files["CMakeLists.txt"] = make_cmake(kit_path, f"{name} 키트 — 카탈로그 · 컴포넌트", f"sw_add_game_framework_kit(Game_{name})")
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

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Serialization/XML/XMLElementReadResult.h"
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
}} // namespace sw

namespace sw
{{
    /**
     * @class {name}Catalog
     * @brief `<{name}Catalog><Entry id="first" name="First"/></{name}Catalog>` 를 읽습니다.
     */
    class SW_KIT_API {name}Catalog : public XMLCatalog<{name}Catalog>
    {{
        friend class XMLCatalog<{name}Catalog>;

    public:
        static constexpr const utf8* kDataKind = "{kind}"; ///< 데이터 종류 이름(팩 데이터 경로 · 게임 기능 `registerCatalog`)
        /** @brief 이 데이터 종류입니다(등록은 .cpp 의 공유 캐시 줄이 로더를 더한다). 파일은 게임 팩 매니페스트의 `<Data kind="{kind}" asset="<guid>"/>` 줄이 선언한다. */
        static constexpr AssetTypeDef kAssetType = AssetTypeDef::makePackData( kDataKind, {{}} );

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

#include "Engine/Module/ModuleSharedAssetCache.h"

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
}} // namespace sw

namespace sw
{{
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

#include "Engine/Object/Component/Component.h"
#include "Foundation/Reflection/ReflectionMacros.h"
#include "Engine/Serialization/Reference/CatalogKey.h"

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

        {name}Component();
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

#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"

#include "{include}/{name}Catalog.h"

namespace sw
{{
    {name}Component::{name}Component()
        : _entry{{}}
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
    files.update(make_game_mode_files(name, include))
    files[f"{name}GameFeature.cpp"] = f'''#include "pch.h"

#include "{include}/Component/{name}Component.h"
#include "{include}/{name}Catalog.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureScope.h"

namespace sw
{{
    namespace
    {{
        /** @brief 카탈로그(팩 매니페스트의 `{kind}` 줄)를 걸고 받는 이름 `{name}` 의 오브젝트(`GameFeatureReceiverComponent`)에 컴포넌트를 붙입니다. */
        [[nodiscard]] bool activate{name}( GameFeatureScope& scope )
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
    files[f"Editor/Game_EditorPlugin_{name}.module.json"] = make_manifest(f"Game_EditorPlugin_{name}", "EditorExtension", f"{name} 키트의 에디터 확장 — 맵 검사",
                                                                        ["EditorModule", f"Game_{name}"], ["Dev"], ["Client"])
    files["Editor/CMakeLists.txt"] = make_cmake(f"{kit_path}/Editor", f"{name} 키트의 에디터 확장 — 맵 검사 (Dev 전용, 매니페스트 Game_EditorPlugin_{name}.module.json)",
                                                f"sw_add_editor_extension(Game_EditorPlugin_{name})")
    files[f"Editor/{name}MapCheck.cpp"] = f'''/**
 * @file {name}MapCheck.cpp
 * @brief 맵 검사 "{name} 항목" — 씬의 `{name}Component` 가 가리키는 항목이 활성 팩의 {name} 카탈로그에 있는지 봅니다(쿠커의 키 검사를 저작 중에 앞당긴다).
 */
#include "pch.h"

#include "Core/String/StringBuilder.h"

#include "Editor/Common/Commands/Scene/EditorMapCheck.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Asset/Cache/SharedAssetRef.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"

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
                vector<const AssetTypeDef*>             listKind;
                for ( const string& assetID : outReport.getPackAssets() )
                {{
                    AssetTypeRegistry::collectPathMatches( assetID, listKind );
                    if ( listKind.size() != 1 || string_view{{ listKind[0]->_name }} != string_view{{ {name}Catalog::kAssetType._name }} )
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
                    const GameObject*                        pOwner = pComponent->getOwner();
                    const hashed_string                      label  = pOwner != nullptr ? pOwner->getName() : hashed_string{{}};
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
    """카탈로그 키 표 글에 이 키트의 세 줄을 더한다. 이미 있으면 그대로 돌려준다."""
    if f'tag="{name}Def"' in text:
        return text
    if text.count(REFERENCE_TABLE_END) != 1:
        raise RuntimeError(f"{REFERENCE_TABLE_END} anchor not found in {REFERENCE_TABLE}")
    newline = "\r\n" if "\r\n" in text else "\n"
    rows = (f'\t<CatalogKey tag="{name}Def" catalog="{name}Catalog" entry="Entry"/>{newline}'
            f'\t<Field owner="{name}Component" field="_entry" tag="{name}Def"/>{newline}'
            f'\t<Cooked root="{name}Catalog"/>{newline}')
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
        kit_path, map_relative, list_table = f"{online_kit.KIT_ROOT}/{name}", online_kit.make_files(name), online_kit.LIST_TABLE
        next_step = online_kit.NEXT_STEP
    else:
        kit_path, map_relative, list_table = f"{KIT_ROOT}/{group}/{name}", make_files(name, group), ((REFERENCE_TABLE, add_reference_rows),)
        next_step = (f"add Game_{name} to `_listDependency` of Source/Game/Samples/{GAME_NAME}/SWGame.module.json "
                     f"and '{name}' to gamesettings gameFeatures or a minigame's features")
    list_changed: list[tuple[str, str, str]] = []
    for relative, add_row in list_table:
        text = (root / relative).read_bytes().decode("utf-8")
        list_changed.append((relative, text, add_row(text, name)))
    return KitPlan({place_kit_file(kit_path, relative): content for relative, content in map_relative.items()}, list_changed, next_step)


SKELETON_TEST_FOLDER = "Tests"   # 뼈대 파일 표에서 테스트 자리 표시. 놓을 때는 키트 경로를 비춘 `Test/Unit/<키트 경로>/` 로 간다(FolderLayout "3 CMake · 테스트 경로")


def place_kit_file(kit_path: str, relative: str) -> str:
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
    name = "create-kit"
    help = "키트 뼈대를 만들고 중앙 표에 줄을 더한다(--group <묶음 폴더>). Feature/Online 은 Runtime · Server 로 나뉜 온라인 키트다"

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
