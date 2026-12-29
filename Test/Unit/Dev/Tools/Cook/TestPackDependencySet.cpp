#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Engine/Data/Asset/AssetReferenceFields.h"
#include "Dev/Tools/Cook/PackCooker.h"
#include "Dev/Tools/Cook/PackDependencySet.h"
#include "Dev/Tools/Cook/ShippedRenderLayer.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/Cook/AssetCompanionRule.h"
#include "Engine/Data/Content/AssetGUID.h"
#include "Engine/Data/Content/Pack/PackPatchManifest.h"
#include "Engine/Data/Serialization/Inherit/AssetRedirect.h"
#include "Engine/Data/Serialization/Inherit/DataCatalogReferenceRules.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCooker.h"
#include "Engine/System/Config/ConfigSubsystem.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/System/Config/Pack/PackConfig.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/Pack/AssetCookRootTestAccess.h"
#include "Unit/Engine/Data/Serialization/Inherit/DataCatalogReferenceRulesTestAccess.h"

SW_TEST_FILE_BEGIN( TestPackDependencySet )

using namespace sw;

// PackReachabilityTest — 쓰는 것만 담는 쿠킹의 고르기: 뿌리(항상 담기 · 필수 데이터)에서 참조 칸 · 부모(`_base`) · 곁 파일을 따라가고, 빠진 참조는 오류다.
// 칸 목록은 저장소의 표(Config/Dev/AssetReferenceFields*.json)를 그대로 읽고, 파일은 메모리에 둔다(nogpu).

namespace
{
    struct PackDependencyTestUtil
    {
        /** @brief 메모리의 글 에셋입니다. 글이 없는 파일(텍스처 · 메시)은 목록에만 있다. */
        class MemorySource final : public PackDependencySet::Graph::ISource
        {
        public:
            unordered_map<string, string>         _mapText;
            unordered_map<string, string>         _mapGUID;      ///< GUID 글 → 에셋 id(팩 매니페스트의 줄)
            mutable unordered_map<string, uint32> _mapReadCount; ///< 글마다 읽은 횟수

            bool readText( const string& assetID, string& outText ) const override
            {
                ++_mapReadCount[assetID];
                const auto itText = _mapText.find( assetID );
                if ( itText == _mapText.end() )
                    return false;
                outText = itText->second;
                return true;
            }

            bool tryGetAssetID( const AssetGUID& guid, string& outAssetID ) const override
            {
                const auto itID = _mapGUID.find( guid.toString() );
                if ( itID == _mapGUID.end() )
                    return false;
                outAssetID = itID->second;
                return true;
            }
        };

        static bool loadRepositoryProperties( AssetReferenceFields& outParams ) { return outParams.load( ProcessRoots::get()._project ); }

        /** @brief 그래프를 세워 전체를 고릅니다(미루는 뿌리 없음). @p catalogKeys 를 주지 않으면 키 칸 표가 비어 손 형식 칸만 본다. */
        static bool collect( const AssetReferenceFields& params, const PackCookRules& rules, const PackDependencySet::Graph::Files& files, const MemorySource& source, PackDependencySet& outResult,
                             const DataCatalogReferenceRules& catalogKeys = DataCatalogReferenceRules{} )
        {
            PackDependencySet::Graph graph( params, catalogKeys, rules, files, source );
            return PackDependencySet::collect( graph, {}, outResult );
        }

        /** @brief 맵 폴더를 항상 담는 규칙입니다. 필수 데이터의 자리는 팩 매니페스트(`addGame`)가 안다. */
        static PackCookRules makeRules()
        {
            PackCookRules       rules;
            PackAlwaysCookRule& maps = rules._listAlwaysCook.emplace_back();
            maps._name               = "Maps";
            maps._listPattern.push_back( "game/*/maps/**" );
            rules._listUnfollowedProperty.push_back( "assetRoots" );
            return rules;
        }

        /** @brief 글 에셋 하나를 담을 수 있는 파일로 더합니다. */
        static void addText( PackDependencySet::Graph::Files& inoutFiles, MemorySource& inoutSource, const string& assetID, string text )
        {
            inoutFiles._uniquePackable.insert( assetID );
            inoutFiles._uniqueExisting.insert( assetID );
            inoutSource._mapText.try_emplace( assetID, std::move( text ) );
        }

        /** @brief 글이 없는 파일 하나를 담을 수 있는 파일로 더합니다. */
        static void addBinary( PackDependencySet::Graph::Files& inoutFiles, const string& assetID )
        {
            inoutFiles._uniquePackable.insert( assetID );
            inoutFiles._uniqueExisting.insert( assetID );
        }

        static constexpr const utf8* kSettingsGUID = "000000000000000000000000000000a1";
        static constexpr const utf8* kItemsGUID    = "000000000000000000000000000000b1";

        /**
         * @brief 게임 `game/x` 하나와 그 설정(필수 데이터 @p requiredData 줄), 두 팩 매니페스트를 둡니다.
         * @details 게임 매니페스트는 설정 하나와 의존 `common` 을, 공용 매니페스트는 아이템(`common/definitions/catalogs/common.items.xml`)과 외형 폴더(`definitions/appearance`)를 적는다. 아이템 파일은 테스트가 둔다.
         */
        static void addGame( PackDependencySet::Graph::Files& inoutFiles, MemorySource& inoutSource, string_view requiredData )
        {
            inoutFiles._listGameDomain.push_back( "game/x" );
            StringBuilder<constant::buffer::kMax512> text;
            text.appendFormat( "<GameSettings startMap=\"game/x/maps/a.scene.xml\">%#</GameSettings>", requiredData );
            addText( inoutFiles, inoutSource, "game/x/data/gamesettings.xml", text.toString() );
            StringBuilder<constant::buffer::kMax512> gameManifest;
            gameManifest.appendFormat( R"(<ContentPack><Depends pack="common"/><Data asset="%#"/></ContentPack>)", kSettingsGUID );
            addText( inoutFiles, inoutSource, "game/x/x.pack.xml", gameManifest.toString() );
            StringBuilder<constant::buffer::kMax512> commonManifest;
            commonManifest.appendFormat( R"(<ContentPack><Data asset="%#"/><Data type="appearance" folder="definitions/appearance"/></ContentPack>)", kItemsGUID );
            addText( inoutFiles, inoutSource, "common/common.pack.xml", commonManifest.toString() );
            inoutSource._mapGUID.try_emplace( kSettingsGUID, "game/x/data/gamesettings.xml" );
            inoutSource._mapGUID.try_emplace( kItemsGUID, "common/definitions/catalogs/common.items.xml" );
        }

        static constexpr const utf8* kOtherSettingsGUID = "000000000000000000000000000000a2";

        /** @brief 둘째 게임 `game/y` 와 그 설정(시작 맵 `game/y/maps/b.scene.xml`), 게임 매니페스트를 둡니다. 게임 팩에 매니페스트가 없으면 고르기가 오류로 멈춘다. */
        static void addOtherGame( PackDependencySet::Graph::Files& inoutFiles, MemorySource& inoutSource )
        {
            inoutFiles._listGameDomain.push_back( "game/y" );
            addText( inoutFiles, inoutSource, "game/y/data/gamesettings.xml", "<GameSettings startMap=\"game/y/maps/b.scene.xml\" />" );
            StringBuilder<constant::buffer::kMax512> manifest;
            manifest.appendFormat( R"(<ContentPack><Data asset="%#"/></ContentPack>)", kOtherSettingsGUID );
            addText( inoutFiles, inoutSource, "game/y/y.pack.xml", manifest.toString() );
            inoutSource._mapGUID.try_emplace( kOtherSettingsGUID, "game/y/data/gamesettings.xml" );
        }
    };
    using Util = PackDependencyTestUtil;

    struct PackEntryCatalogTestUtil
    {
        /** @brief 외형 카탈로그 둘(프리셋 · 외형)과 그 칸을 아는 규칙입니다. */
        static PackCookRules makeRules()
        {
            PackCookRules     rules   = Util::makeRules();
            PackEntryCatalog& presets = rules._listEntryCatalog.emplace_back();
            presets._type             = "preset";
            presets._suffix           = ".characterpresets.xml";
            presets._entryElement     = "CharacterAppearance";
            presets._idAttribute      = "id";
            PackEntryCatalog& visuals = rules._listEntryCatalog.emplace_back();
            visuals._type             = "visual";
            visuals._suffix           = ".itemvisuals.xml";
            visuals._entryElement     = "ItemVisual";
            visuals._idAttribute      = "id";
            addField( rules, "_presetID", "preset" );
            addField( rules, "body", "visual" );
            return rules;
        }

        static void addField( PackCookRules& inoutRules, const utf8* pField, const utf8* pType )
        {
            PackEntryIDField& field = inoutRules._listEntryIDProperty.emplace_back();
            field._field            = pField;
            field._type             = pType;
        }

        /** @brief 쓰는 프리셋 Farmer(외형 body_farmer → 부모 body_base) · 안 쓰는 Knight 를 둡니다. @p requiredData 는 게임 설정의 줄입니다. */
        static void addCatalogs( PackDependencySet::Graph::Files& inoutFiles, Util::MemorySource& inoutSource, string_view requiredData, const utf8* pExtraMapText )
        {
            Util::addGame( inoutFiles, inoutSource, requiredData );
            Util::addText( inoutFiles, inoutSource, "game/x/maps/a.scene.xml", pExtraMapText );
            Util::addText( inoutFiles, inoutSource, "common/definitions/appearance/appearance.characterpresets.xml",
                           R"(<CharacterAppearanceCatalog><CharacterAppearance id="Farmer" body="body_farmer"/><CharacterAppearance id="Knight" body="body_knight"/></CharacterAppearanceCatalog>)" );
            Util::addText( inoutFiles, inoutSource, "common/definitions/appearance/appearance.itemvisuals.xml", R"(<ItemVisualCatalog>
  <ItemVisual id="body_base"><Part mesh="common/models/base.mesh"/></ItemVisual>
  <ItemVisual id="body_farmer" _base="body_base"><Part mesh="common/models/farmer.mesh"/></ItemVisual>
  <ItemVisual id="body_knight"><Part mesh="common/models/knight.mesh"/></ItemVisual>
</ItemVisualCatalog>)" );
            for ( const utf8* pMesh : { "common/models/base.mesh", "common/models/farmer.mesh", "common/models/knight.mesh" } )
            {
                Util::addBinary( inoutFiles, pMesh );
            }
        }
    };
    using EntryUtil = PackEntryCatalogTestUtil;
} // namespace

/** @brief [PackReachabilityTest] 뿌리(맵)에서 메시 · 머티리얼 · 부모(`_base`) · 텍스처까지 따라가고, 아무도 가리키지 않는 파일은 담지 않는다. 메시 곁의 파쇄도 담긴다 */
SW_TEST_CASE( PackReachabilityTest, FollowsReferencesFromTheRoots )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    PackDependencySet::Graph::Files files;
    Util::MemorySource              source;
    Util::addGame( files, source, "" );
    Util::addText( files, source, "game/x/maps/a.scene.xml", R"(<Scene><Entity mesh="common/models/a.mesh" material="common/materials/a.material"/></Scene>)" );
    Util::addText( files, source, "common/materials/a.material",
                   R"(<MaterialDef _base="engine/materials/base.material"><_properties><item assetPath="common/textures/a.dds" name="_albedoMap"/></_properties></MaterialDef>)" );
    Util::addText( files, source, "engine/materials/base.material", R"(<MaterialDef><_properties><item assetPath="engine/textures/white.dds" name="_albedoMap"/></_properties></MaterialDef>)" );
    Util::addBinary( files, "common/models/a.mesh" );
    Util::addBinary( files, "common/models/a.fracture" );
    Util::addBinary( files, "common/textures/a.dds" );
    Util::addBinary( files, "engine/textures/white.dds" );
    Util::addBinary( files, "common/textures/unused.dds" );
    Util::addBinary( files, "common/models/unused.mesh" );

    PackDependencySet result;
    SW_REQUIRE_TRUE( Util::collect( params, Util::makeRules(), files, source, result ) );
    for ( const utf8* pIncluded : { "game/x/data/gamesettings.xml", "game/x/maps/a.scene.xml", "common/models/a.mesh", "common/materials/a.material", "engine/materials/base.material",
                                    "common/textures/a.dds", "engine/textures/white.dds" } )
    {
        SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( pIncluded ) ) );
    }
    SW_EXPECT_TRUE( NamedEntryRegistry<AssetCompanionRule>::find( "MeshFracture" ) != nullptr );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "common/models/a.fracture" ) ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( result._uniqueIncluded, string( "common/textures/unused.dds" ) ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( result._uniqueIncluded, string( "common/models/unused.mesh" ) ) );
    SW_EXPECT_EQUAL( 2u, result._rootCount ); // 맵 하나 + 게임 매니페스트의 줄 하나(게임 설정)
}

/** @brief [PackReachabilityTest] 그래프 하나로 고르기를 여러 번(전체 · 씬마다) 해도 글은 한 번만 읽히고, 씬마다의 닿음은 서로 섞이지 않는다 — 공용 카탈로그의 불린 항목도 씬마다 다르다 */
SW_TEST_CASE( PackReachabilityTest, OneGraphServesManySelectionsWithOneRead )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    const PackCookRules             rules = EntryUtil::makeRules();
    PackDependencySet::Graph::Files files;
    Util::MemorySource              source;
    EntryUtil::addCatalogs( files, source, "", R"(<Scene><Item _base="common/definitions/appearance/appearance.itemvisuals.xml#body_farmer"/></Scene>)" );
    Util::addText( files, source, "game/x/maps/b.scene.xml",
                   R"(<Scene><Item _base="common/definitions/appearance/appearance.itemvisuals.xml#body_knight"/></Scene>)" );
    const DataCatalogReferenceRules catalogKeys;
    PackDependencySet::Graph        graph( params, catalogKeys, rules, files, source );
    PackDependencySet               all;
    PackDependencySet               sceneA;
    PackDependencySet               sceneB;
    PackDependencySet               sceneAAgain;
    SW_REQUIRE_TRUE( PackDependencySet::collect( graph, {}, all ) );
    SW_REQUIRE_TRUE( PackDependencySet::collectFromRoots( graph, { "game/x/maps/a.scene.xml" }, sceneA ) );
    SW_REQUIRE_TRUE( PackDependencySet::collectFromRoots( graph, { "game/x/maps/b.scene.xml" }, sceneB ) );
    SW_REQUIRE_TRUE( PackDependencySet::collectFromRoots( graph, { "game/x/maps/a.scene.xml" }, sceneAAgain ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( sceneA._uniqueIncluded, string( "game/x/maps/a.scene.xml" ) ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( sceneA._uniqueIncluded, string( "game/x/maps/b.scene.xml" ) ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( sceneB._uniqueIncluded, string( "game/x/maps/a.scene.xml" ) ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( sceneA._uniqueIncluded, string( "common/models/farmer.mesh" ) ) && ContainerUtil::contains( sceneA._uniqueIncluded, string( "common/models/base.mesh" ) ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( sceneA._uniqueIncluded, string( "common/models/knight.mesh" ) ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( sceneB._uniqueIncluded, string( "common/models/knight.mesh" ) ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( sceneB._uniqueIncluded, string( "common/models/farmer.mesh" ) ) );
    for ( const string& assetID : sceneA._uniqueIncluded )
    {
        SW_EXPECT_TRUE( ContainerUtil::contains( sceneAAgain._uniqueIncluded, assetID ) && ContainerUtil::contains( all._uniqueIncluded, assetID ) );
    }
    SW_EXPECT_EQUAL( sceneA._uniqueIncluded.size(), sceneAAgain._uniqueIncluded.size() );
    for ( const auto& [assetID, readCount] : source._mapReadCount )
    {
        // 게임 설정(필수 데이터 줄)과 게임 매니페스트(뿌리 줄)는 고르기가 줄을 풀려고 한 번 더 읽는다. 전체 고르기에서 한 번뿐이다.
        const bool bReadForLines = assetID == "game/x/data/gamesettings.xml" || assetID == "game/x/x.pack.xml";
        SW_EXPECT_TRUE( readCount <= ( bReadForLines ? 2u : 1u ) );
    }
}

/**
 * @brief [PackReachabilityTest] `CatalogKey<Tag>` 칸(구운 칸 줄)은 손 칸 표에 없어도 그 종류의 카탈로그 항목을 부른다.
 *        다른 형식의 같은 이름 칸, 항목 단위 카탈로그가 아닌 종류(무기 표)의 키는 값이 아이템 id 와 같아도 부르지 않는다.
 */
SW_TEST_CASE( PackReachabilityTest, CatalogKeysNameEntriesByType )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    static constexpr DataCatalogKeyTarget kArrTarget[] = {
        {  "ItemDef",   "ItemCatalog",   "Item", "id"},
        {"WeaponDef", "WeaponCatalog", "Weapon", "id"}
    };
    static constexpr DataCatalogKeyField kArrField[] = {
        {   "DeedComponent",         "_food",   "ItemDef"},
        {"ShooterComponent", "_listWeaponID", "WeaponDef"}
    };
    DataCatalogReferenceRules catalogKeys;
    DataCatalogReferenceRulesTestAccess::setKeyRows( catalogKeys, DataCatalogKeyRows{ kArrTarget, kArrField, {}, {}, {} } );
    PackCookRules     rules = Util::makeRules();
    PackEntryCatalog& items = rules._listEntryCatalog.emplace_back();
    items._type             = "item";
    items._suffix           = ".items.xml";
    items._entryElement     = "Item";
    items._idAttribute      = "id";
    items._catalogKeyTag    = "ItemDef";
    PackDependencySet::Graph::Files files;
    Util::MemorySource              source;
    Util::addGame( files, source, "" ); // 필수 데이터는 카탈로그를 통째로 담으므로, 항목 하나만 부르는 `#id` 참조로 연다(없는 id 라 아무 항목도 부르지 않는다)
    Util::addText( files, source, "game/x/maps/a.scene.xml",
                   R"(<Scene><Item _base="common/definitions/catalogs/common.items.xml#unused"/><DeedComponent _food="bread"/><OtherComponent _food="cheese"/><ShooterComponent><_listWeaponID><item>rifle</item></_listWeaponID></ShooterComponent></Scene>)" );
    Util::addText( files, source, "common/definitions/catalogs/common.items.xml", R"(<ItemCatalog>
  <Item id="bread"><Part mesh="common/models/bread.mesh"/></Item>
  <Item id="cheese"><Part mesh="common/models/cheese.mesh"/></Item>
  <Item id="rifle"><Part mesh="common/models/rifle.mesh"/></Item>
</ItemCatalog>)" );
    for ( const utf8* pMesh : { "common/models/bread.mesh", "common/models/cheese.mesh", "common/models/rifle.mesh" } )
    {
        Util::addBinary( files, pMesh );
    }

    PackDependencySet result;
    SW_REQUIRE_TRUE( Util::collect( params, rules, files, source, result, catalogKeys ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "common/models/bread.mesh" ) ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( result._uniqueIncluded, string( "common/models/cheese.mesh" ) ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( result._uniqueIncluded, string( "common/models/rifle.mesh" ) ) );
}

/** @brief [PackReachabilityTest] 닿는 참조가 어디에도 없는 파일을 가리키면 조용히 빼지 않고 쿠킹 오류다 */
SW_TEST_CASE( PackReachabilityTest, MissingReferenceStopsTheCook )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    PackDependencySet::Graph::Files files;
    Util::MemorySource              source;
    Util::addGame( files, source, "" );
    Util::addText( files, source, "game/x/maps/a.scene.xml", R"(<Scene><Entity mesh="common/models/gone.mesh"/></Scene>)" );

    SW_EXPECT_LOG( "PackReachability.MissingReference" );
    PackDependencySet result;
    SW_EXPECT_FALSE( Util::collect( params, Util::makeRules(), files, source, result ) );
}

/**
 * @brief [PackReachabilityTest] 도메인 뿌리의 리다이렉트 표(`redirects.xml`)는 아무도 가리키지 않아도 담고, 훑지 않는다 — `from` 의 지운 GUID 는 빠진 참조가 아니다.
 *        도메인 뿌리가 아닌 자리의 같은 이름 파일은 색인이 읽지 않으므로 뿌리가 아니다.
 */
SW_TEST_CASE( PackReachabilityTest, RedirectTablesAreRootsAndNotFollowed )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    PackDependencySet::Graph::Files files;
    Util::MemorySource              source;
    Util::addGame( files, source, "" );
    Util::addText( files, source, "game/x/maps/a.scene.xml", "<Scene/>" );
    Util::addText( files, source, "game/redirects.xml", R"(<Redirects><IdentityRedirect from="0000000000000000000000000000000a" to="0000000000000000000000000000000b" /></Redirects>)" );
    Util::addText( files, source, "common/redirects.xml", R"(<Redirects><IdentityRedirect from="0000000000000000000000000000000c" to="0000000000000000000000000000000d" /></Redirects>)" );
    Util::addText( files, source, "common/data/redirects.xml", "<Redirects/>" );

    PackDependencySet result;
    SW_REQUIRE_TRUE( Util::collect( params, Util::makeRules(), files, source, result ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "game/redirects.xml" ) ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "common/redirects.xml" ) ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( result._uniqueIncluded, string( "common/data/redirects.xml" ) ) );
    SW_EXPECT_EQUAL( 4u, result._rootCount ); // 맵 하나 + 표 둘 + 게임 매니페스트의 줄 하나
}

/** @brief [PackReachabilityTest] 제외 규칙이 뺀 원본(셰이더 원본 — 쿠킹본은 스테이징)을 가리키는 참조는 빠진 것이 아니고, 담지도 않는다 */
SW_TEST_CASE( PackReachabilityTest, ExcludedSourceIsNotMissing )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    PackDependencySet::Graph::Files files;
    Util::MemorySource              source;
    Util::addGame( files, source, "" );
    Util::addText( files, source, "game/x/maps/a.scene.xml", R"(<Scene><Entity material="game/x/materials/a.material"/></Scene>)" );
    Util::addText( files, source, "game/x/materials/a.material", R"(<MaterialDef shaderPath="engine/shaders/lit.hlsl"/>)" );
    files._uniqueExisting.insert( "engine/shaders/lit.hlsl" );

    PackDependencySet result;
    SW_REQUIRE_TRUE( Util::collect( params, Util::makeRules(), files, source, result ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "game/x/materials/a.material" ) ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( result._uniqueIncluded, string( "engine/shaders/lit.hlsl" ) ) );
}

/** @brief [PackReachabilityTest] 항상 담기 묶음은 참조가 없어도 담고 그 참조도 따라간다. 묶음 밖에서 아무도 가리키지 않는 같은 폴더의 파일은 담지 않는다 */
SW_TEST_CASE( PackReachabilityTest, AlwaysCookRulesAreRoots )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    PackDependencySet::Graph::Files files;
    Util::MemorySource              source;
    Util::addText( files, source, "engine/data/defaults.xml", R"(<Defaults><Item material="common/materials/default.material"/></Defaults>)" );
    Util::addText( files, source, "common/materials/default.material", R"(<MaterialDef/>)" );
    Util::addText( files, source, "common/materials/other.material", R"(<MaterialDef/>)" );

    PackCookRules       rules  = Util::makeRules();
    PackAlwaysCookRule& engine = rules._listAlwaysCook.emplace_back();
    engine._name               = "EngineContent";
    engine._listPattern.push_back( "engine/**" );

    PackDependencySet result;
    SW_REQUIRE_TRUE( Util::collect( params, rules, files, source, result ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "engine/data/defaults.xml" ) ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "common/materials/default.material" ) ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( result._uniqueIncluded, string( "common/materials/other.material" ) ) );
    SW_EXPECT_EQUAL( 1u, result._rootCount );
}

/** @brief [PackReachabilityTest] 게임 설정의 `<RequiredData type pack>` 이 그 팩의 자리(폴더면 그 아래 전부)를 뿌리로 더하고, 적지 않은 종류는 담지 않는다 */
SW_TEST_CASE( PackReachabilityTest, RequiredDataAddsTheNamedTypeOnly )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    PackDependencySet::Graph::Files files;
    Util::MemorySource              source;
    Util::addGame( files, source, R"(<RequiredData type="appearance" pack="common"/>)" );
    Util::addText( files, source, "game/x/maps/a.scene.xml", "<Scene/>" );
    Util::addText( files, source, "common/definitions/appearance/appearance.itemvisuals.xml", R"(<Visuals><Part mesh="common/models/knight.mesh"/></Visuals>)" );
    Util::addText( files, source, "common/definitions/appearance/appearance.slots.xml", "<Slots/>" );
    Util::addText( files, source, "common/definitions/catalogs/common.items.xml", "<Items/>" );
    Util::addBinary( files, "common/models/knight.mesh" );

    PackDependencySet result;
    SW_REQUIRE_TRUE( Util::collect( params, Util::makeRules(), files, source, result ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "common/definitions/appearance/appearance.itemvisuals.xml" ) ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "common/definitions/appearance/appearance.slots.xml" ) ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "common/models/knight.mesh" ) ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( result._uniqueIncluded, string( "common/definitions/catalogs/common.items.xml" ) ) );
}

/** @brief [PackReachabilityTest] 게임이 싣는 팩(의존을 따라 닿는 팩)의 매니페스트 줄도 뿌리이고, 자동화 전용 팩(`automationOnly`)의 줄은 자동화를 담는 쿠킹만 담는다 */
SW_TEST_CASE( PackReachabilityTest, ListedPacksAddTheirLinesAndAutomationOnlyPacksNeedAutomation )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    for ( const bool bIncludeAutomation : { false, true } )
    {
        PackDependencySet::Graph::Files files;
        Util::MemorySource              source;
        files._listGameDomain.push_back( "game/x" );
        files._bIncludeAutomation = bIncludeAutomation;
        Util::addText( files, source, "game/x/data/gamesettings.xml", "<GameSettings startMap=\"game/x/maps/a.scene.xml\" />" );
        Util::addText( files, source, "game/x/maps/a.scene.xml", "<Scene/>" );
        Util::addText( files, source, "game/x/x.pack.xml", R"(<ContentPack><Depends pack="game/m"/><Depends pack="game/t" automationOnly="true"/><Data asset="000000000000000000000000000000a1"/></ContentPack>)" );
        Util::addText( files, source, "game/m/m.pack.xml", R"(<ContentPack><Data owner="m" asset="000000000000000000000000000000c1"/></ContentPack>)" );
        Util::addText( files, source, "game/m/data/crops.xml", "<Crops/>" );
        const string automationPackManifest = R"(<ContentPack automationOnly="true"><Data asset="000000000000000000000000000000d1"/></ContentPack>)";
        if ( bIncludeAutomation )
        {
            Util::addText( files, source, "game/t/t.pack.xml", automationPackManifest );
            Util::addText( files, source, "game/t/data/bench.xml", "<Bench/>" );
        }
        else
        {
            source._mapText.try_emplace( "game/t/t.pack.xml", automationPackManifest ); // 자동화를 담지 않는 쿠킹은 그 도메인을 굽지 않는다 — 읽을 수만 있고 담을 수 없다
        }
        source._mapGUID.try_emplace( "000000000000000000000000000000a1", "game/x/data/gamesettings.xml" );
        source._mapGUID.try_emplace( "000000000000000000000000000000c1", "game/m/data/crops.xml" );
        source._mapGUID.try_emplace( "000000000000000000000000000000d1", "game/t/data/bench.xml" );

        PackDependencySet result;
        SW_REQUIRE_TRUE( Util::collect( params, Util::makeRules(), files, source, result ) );
        SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "game/m/data/crops.xml" ) ) );
        SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "game/m/m.pack.xml" ) ) );
        SW_EXPECT_EQUAL( bIncludeAutomation, ContainerUtil::contains( result._uniqueIncluded, string( "game/t/data/bench.xml" ) ) );
    }
}

/**
 * @brief [PackReachabilityTest] DLC 의 매니페스트 줄은 전체 고르기에만 들고 본편만의 고르기에는 없다. DLC 가 본편이 이미 싣는 에셋을 쓰는 것은 되고, 본편 도메인에 에셋을 더하거나 본편이 DLC 를 가리키면 오류다
 * @details 이미 내보낸 본편 팩은 DLC 를 따로 구워도 바뀌지 않아야 한다.
 */
SW_TEST_CASE( PackReachabilityTest, DLCDoesNotChangeTheBaseGame )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    const auto validate = [&params]( const utf8* pSceneText, const utf8* pDLCText, PackDependencySet& outReach, PackDependencySet& outBase )
    {
        PackDependencySet::Graph::Files files;
        Util::MemorySource              source;
        Util::addGame( files, source, "" );
        files._listDomain = { "common", "game/x", "dlc/winter" };
        Util::addText( files, source, "game/x/maps/a.scene.xml", pSceneText );
        Util::addText( files, source, "dlc/winter/winter.pack.xml", R"(<ContentPack dlcAppID="10"><Data owner="winter" asset="000000000000000000000000000000c1"/></ContentPack>)" );
        Util::addText( files, source, "dlc/winter/data/crops.xml", pDLCText );
        source._mapGUID.try_emplace( "000000000000000000000000000000c1", "dlc/winter/data/crops.xml" );
        Util::addBinary( files, "common/models/shared.mesh" );
        Util::addBinary( files, "common/models/extra.mesh" );
        const PackCookRules             rules = Util::makeRules();
        const DataCatalogReferenceRules catalogKeys;
        PackDependencySet::Graph        graph( params, catalogKeys, rules, files, source );
        return graph.hasDLC() && PackDependencySet::collect( graph, {}, outReach ) && PackDependencySet::validateBaseGame( graph, outReach, outBase );
    };
    const utf8* const pBaseScene = R"(<Scene><Entity mesh="common/models/shared.mesh"/></Scene>)";
    const utf8* const pDLCShared = R"(<Crops><Part mesh="common/models/shared.mesh"/></Crops>)";
    PackDependencySet reach;
    PackDependencySet base;
    SW_EXPECT_TRUE( validate( pBaseScene, pDLCShared, reach, base ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( reach._uniqueIncluded, string( "dlc/winter/data/crops.xml" ) ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( base._uniqueIncluded, string( "dlc/winter/data/crops.xml" ) ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( base._uniqueIncluded, string( "dlc/winter/winter.pack.xml" ) ) );
    {
        SW_EXPECT_LOG( "PackReachability.DLCAddsToBaseGame" );
        SW_EXPECT_FALSE( validate( pBaseScene, R"(<Crops><Part mesh="common/models/extra.mesh"/></Crops>)", reach, base ) );
    }
    {
        SW_EXPECT_LOG( "PackReachability.BaseGameUsesDLC" );
        SW_EXPECT_FALSE( validate( R"(<Scene><Entity mesh="common/models/shared.mesh" material="dlc/winter/data/crops.xml"/></Scene>)", pDLCShared, reach, base ) );
    }
}

/**
 * @brief [PackReachabilityTest] DLC 의 파일은 같은 상대 경로의 게임 규칙을 따른다 — 아무도 가리키지 않는 DLC 의 맵이 게임 맵 규칙으로 담기고 그 참조도 따라가며, 본편만의 고르기에는 들지 않는다
 * @details 음성 대조: 규칙 패턴을 DLC 의 원래 id(`dlc/winter/maps/…`)에 맞추면 맵이 뿌리가 되지 않아 첫 포함 단언이 진다.
 */
SW_TEST_CASE( PackReachabilityTest, DLCFilesFollowTheGameRulesOfTheSameRelativePath )
{
    SW_EXPECT_EQUAL( string( "game/maps/ice/cave.scene.xml" ), PackDependencySet::Graph::makeRuleMatchID( "dlc/winter/maps/ice/cave.scene.xml" ) );
    SW_EXPECT_EQUAL( string( "game/maps/hub/a.scene.xml" ), PackDependencySet::Graph::makeRuleMatchID( "game/maps/hub/a.scene.xml" ) );
    SW_EXPECT_EQUAL( string( "dev/dlc/winter/maps/a.scene.xml" ), PackDependencySet::Graph::makeRuleMatchID( "dev/dlc/winter/maps/a.scene.xml" ) ); // 개발 전용 팩은 파는 팩이 아니다

    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    PackDependencySet::Graph::Files files;
    Util::MemorySource              source;
    Util::addGame( files, source, "" );
    files._listDomain = { "common", "game/x", "dlc/winter" };
    Util::addText( files, source, "game/x/maps/a.scene.xml", "<Scene/>" );
    Util::addText( files, source, "dlc/winter/winter.pack.xml", R"(<ContentPack dlcAppID="10"><Data owner="winter" asset="000000000000000000000000000000c1"/></ContentPack>)" );
    Util::addText( files, source, "dlc/winter/data/crops.xml", "<Crops/>" );
    source._mapGUID.try_emplace( "000000000000000000000000000000c1", "dlc/winter/data/crops.xml" );
    Util::addText( files, source, "dlc/winter/maps/ice/cave.scene.xml", R"(<Scene><Entity mesh="dlc/winter/models/icicle.mesh"/></Scene>)" );
    Util::addBinary( files, "dlc/winter/models/icicle.mesh" );
    Util::addBinary( files, "dlc/winter/models/unused.mesh" );
    PackCookRules       rules    = Util::makeRules();
    PackAlwaysCookRule& gameMaps = rules._listAlwaysCook.emplace_back();
    gameMaps._name               = "GameMaps";
    gameMaps._listPattern.push_back( "game/maps/**" );
    const DataCatalogReferenceRules catalogKeys;
    PackDependencySet::Graph        graph( params, catalogKeys, rules, files, source );
    PackDependencySet               reach;
    PackDependencySet               base;
    SW_REQUIRE_TRUE( PackDependencySet::collect( graph, {}, reach ) );
    SW_REQUIRE_TRUE( PackDependencySet::validateBaseGame( graph, reach, base ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( reach._uniqueIncluded, string( "dlc/winter/maps/ice/cave.scene.xml" ) ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( reach._uniqueIncluded, string( "dlc/winter/models/icicle.mesh" ) ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( reach._uniqueIncluded, string( "dlc/winter/models/unused.mesh" ) ) ); // 규칙에 맞지 않고 아무도 가리키지 않는다
    SW_EXPECT_FALSE( ContainerUtil::contains( base._uniqueIncluded, string( "dlc/winter/maps/ice/cave.scene.xml" ) ) );
}

/**
 * @brief [PackReachabilityTest] DLC 가 쓰는 본편 에셋이 출시한 본편 빌드의 내용 목록에 없으면 오류다 — 지금 소스의 본편이 싣더라도 그 본편을 받지 않은 플레이어에게는 없다. DLC 가 쓰지 않는 새 본편 에셋은 상관없다
 * @details 목록의 경로는 대소문자를 접어 견준다. 음성 대조: 목록과 견주지 않으면 둘째 단언이, DLC 가 쓰는 것만 가리지 않고 본편 전부를 견주면 첫 단언이 진다(`extra.mesh` 는 목록에 없다).
 */
SW_TEST_CASE( PackReachabilityTest, DLCUsesOnlyReleasedBaseAssets )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    PackDependencySet::Graph::Files files;
    Util::MemorySource              source;
    Util::addGame( files, source, "" );
    files._listDomain = { "common", "game/x", "dlc/winter" };
    Util::addText( files, source, "game/x/maps/a.scene.xml", R"(<Scene><Entity mesh="common/models/shared.mesh"/><Entity mesh="common/models/extra.mesh"/></Scene>)" );
    Util::addText( files, source, "dlc/winter/winter.pack.xml", R"(<ContentPack dlcAppID="10"><Data owner="winter" asset="000000000000000000000000000000c1"/></ContentPack>)" );
    Util::addText( files, source, "dlc/winter/data/crops.xml", R"(<Crops><Part mesh="common/models/shared.mesh"/></Crops>)" );
    source._mapGUID.try_emplace( "000000000000000000000000000000c1", "dlc/winter/data/crops.xml" );
    Util::addBinary( files, "common/models/shared.mesh" );
    Util::addBinary( files, "common/models/extra.mesh" ); // 출시 뒤에 본편이 더했고 DLC 는 쓰지 않는다
    const PackCookRules             rules = Util::makeRules();
    const DataCatalogReferenceRules catalogKeys;
    PackDependencySet::Graph        graph( params, catalogKeys, rules, files, source );
    PackDependencySet               reach;
    SW_REQUIRE_TRUE( PackDependencySet::collect( graph, {}, reach ) );

    const vector<PackContentEntry> listReleased = {
        PackContentEntry{ "Common/Models/Shared.mesh", 1 }
    };
    SW_EXPECT_TRUE( PackDependencySet::validateReleasedBaseGame( graph, reach, "dlc/winter", listReleased ) );
    {
        SW_EXPECT_LOG( "PackReachability.DLCUsesUnreleasedBaseAsset" );
        const vector<PackContentEntry> listOlderRelease = {
            PackContentEntry{ "common/models/extra.mesh", 1 }
        };
        SW_EXPECT_FALSE( PackDependencySet::validateReleasedBaseGame( graph, reach, "dlc/winter", listOlderRelease ) );
    }
}

/** @brief [PackReachabilityTest] 의존 팩의 매니페스트가 적지 않은 필수 데이터 종류는 자리를 모르므로 쿠킹 오류다 */
SW_TEST_CASE( PackReachabilityTest, UnknownRequiredDataTypeIsAnError )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    PackDependencySet::Graph::Files files;
    Util::MemorySource              source;
    Util::addGame( files, source, R"(<RequiredData type="quests" pack="common"/>)" );
    Util::addText( files, source, "game/x/maps/a.scene.xml", "<Scene/>" );

    SW_EXPECT_LOG( "PackReachability.RequiredDataTypeUnknown" );
    PackDependencySet result;
    SW_EXPECT_FALSE( Util::collect( params, Util::makeRules(), files, source, result ) );
}

/** @brief [PackReachabilityTest] 따라가지 않는 칸(현지화 수집 뿌리 `assetRoots`)이 가리키는 폴더는 담지 않는다 — 런타임이 읽지 않는 도구 입력이다 */
SW_TEST_CASE( PackReachabilityTest, UnfollowedPropertiesAreNotFollowed )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    PackDependencySet::Graph::Files files;
    Util::MemorySource              source;
    Util::addGame( files, source, "" );
    Util::addText( files, source, "game/x/maps/a.scene.xml", "<Scene/>" );
    Util::addText( files, source, "game/x/data/x.locproject.xml", "<LocalizationProject><assetRoots><item>common/props</item></assetRoots></LocalizationProject>" );
    Util::addBinary( files, "common/props/crate.mesh" );

    PackCookRules       rules = Util::makeRules();
    PackAlwaysCookRule& data  = rules._listAlwaysCook.emplace_back();
    data._name                = "GameData";
    data._listPattern.push_back( "game/*/data/**" );

    PackDependencySet result;
    SW_REQUIRE_TRUE( Util::collect( params, rules, files, source, result ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "game/x/data/x.locproject.xml" ) ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( result._uniqueIncluded, string( "common/props/crate.mesh" ) ) );
}

/** @brief [PackReachabilityTest] 코드가 상수로 읽는 에셋(`SW_ASSET_COOK_ROOT`)은 뿌리이고 그 참조도 따라간다. 어디에도 없으면 빠진 참조와 같은 오류다. 엔진 기본 에셋 표가 등록돼 있고, 엔진 설정은 상수 뿌리가 아니라 그 표의 칸으로 닿는다 */
SW_TEST_CASE( PackReachabilityTest, CodeRootsAreRoots )
{
    SW_EXPECT_TRUE( AssetCookRootTestAccess::hasRoot( constant::path::kEngineDefaultAssets ) );
    const EngineDefaultAssets& defaultAssets = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>();
    for ( const DataPath* const pSettings : { &defaultAssets._audioMixer, &defaultAssets._physicsSettings, &defaultAssets._render2DSettings, &defaultAssets._blendPresets } )
    {
        SW_REQUIRE_TRUE( pSettings->isSet() );
        SW_EXPECT_FALSE_MSG( AssetCookRootTestAccess::hasRoot( pSettings->get() ), pSettings->c_str() );
    }

    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    PackDependencySet::Graph::Files files;
    Util::MemorySource              source;
    Util::addText( files, source, "engine/data/defaults.xml", R"(<Defaults _defaultMaterial="engine/materials/default.material"/>)" );
    Util::addText( files, source, "engine/materials/default.material", "<MaterialDef/>" );
    Util::addText( files, source, "engine/materials/unused.material", "<MaterialDef/>" );
    files._listCodeRoot.push_back( "engine/data/defaults.xml" );

    PackDependencySet result;
    SW_REQUIRE_TRUE( Util::collect( params, Util::makeRules(), files, source, result ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "engine/materials/default.material" ) ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( result._uniqueIncluded, string( "engine/materials/unused.material" ) ) );

    files._listCodeRoot.push_back( "engine/data/gone.xml" );
    SW_EXPECT_LOG( "PackReachability.MissingReference" );
    SW_EXPECT_FALSE( Util::collect( params, Util::makeRules(), files, source, result ) );
}

/**
 * @brief [PackReachabilityTest] 굽는 도메인마다 팩 매니페스트가 적은 태그 · 플래그 선언 표가 팩에 든다. 아무 참조도 표를 가리키지 않아, 빠지면 배포본이 게임 태그를 몰라 로드가 멈췄다.
 *        엔진 팩 매니페스트가 태그 표를 적지 않았거나 적은 표를 제외 규칙이 빼면 쿠킹 오류다. 매니페스트가 없는 도메인은 선언한 표가 없다.
 */
SW_TEST_CASE( PackReachabilityTest, DeclarationTablesOfEveryDomainAreRoots )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    PackDependencySet::Graph::Files files;
    Util::MemorySource              source;
    files._listDomain = { "engine", "common", "game/x" };
    Util::addText( files, source, "engine/engine.pack.xml", R"(<ContentPack><Data asset="000000000000000000000000000000e1"/></ContentPack>)" );
    Util::addText( files, source, "game/x/x.pack.xml",
                   R"(<ContentPack><Data asset="000000000000000000000000000000e2"/><Data asset="000000000000000000000000000000e3"/></ContentPack>)" );
    Util::addText( files, source, "engine/definitions/catalogs/engine.tags.xml", "<TagTable/>" );
    Util::addText( files, source, "game/x/data/tags.xml", "<TagTable/>" );
    Util::addText( files, source, "game/x/data/flags.xml", "<FlagTable/>" );
    Util::addText( files, source, "game/y/data/tags.xml", "<TagTable/>" ); // 굽지 않는 게임
    source._mapGUID.try_emplace( "000000000000000000000000000000e1", "engine/definitions/catalogs/engine.tags.xml" );
    source._mapGUID.try_emplace( "000000000000000000000000000000e2", "game/x/data/tags.xml" );
    source._mapGUID.try_emplace( "000000000000000000000000000000e3", "game/x/data/flags.xml" );

    PackDependencySet result;
    SW_REQUIRE_TRUE( Util::collect( params, Util::makeRules(), files, source, result ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "engine/definitions/catalogs/engine.tags.xml" ) ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "game/x/data/tags.xml" ) ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "game/x/data/flags.xml" ) ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "game/x/x.pack.xml" ) ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( result._uniqueIncluded, string( "game/y/data/tags.xml" ) ) );

    // 공용 매니페스트가 적은 표가 있지만 제외 규칙이 뺐다
    Util::addText( files, source, "common/common.pack.xml", R"(<ContentPack><Data asset="000000000000000000000000000000e4"/></ContentPack>)" );
    files._uniqueExisting.insert( "common/definitions/catalogs/common.flags.xml" );
    source._mapGUID.try_emplace( "000000000000000000000000000000e4", "common/definitions/catalogs/common.flags.xml" );
    SW_EXPECT_LOG( "PackReachability.DeclarationTableExcluded" );
    SW_EXPECT_FALSE( Util::collect( params, Util::makeRules(), files, source, result ) );
    files._uniqueExisting.erase( "common/common.pack.xml" );
    files._uniquePackable.erase( "common/common.pack.xml" );

    source._mapText["engine/engine.pack.xml"] = "<ContentPack/>"; // 엔진 팩이 태그 표를 적지 않았다
    SW_EXPECT_LOG( "PackReachability.DeclarationTableMissing" );
    SW_EXPECT_FALSE( Util::collect( params, Util::makeRules(), files, source, result ) );
}

/**
 * @brief [PackReachabilityTest] 저장소의 배포 엔진 설정 층(바탕 · 플랫폼 × 품질 단계)이 고르는 렌더 파이프라인 계열은 아무 에셋도 가리키지 않아도 팩에 담긴다.
 *        기본 에셋 표에 없는 계열(프리패스 · 모바일)이 빠지면 배포 실행이 파이프라인을 못 읽고 기동에서 멈춘다(shipping-check). 없는 파일이면 빠진 참조와 같은 오류다.
 */
SW_TEST_CASE( PackReachabilityTest, EngineConfigRenderPipelinesAreRoots )
{
    PackDependencySet::Graph::Files configFiles;
    SW_REQUIRE_TRUE( configFiles.collectConfigRoots() );
    vector<ShippedRenderLayer> listLayer;
    SW_REQUIRE_TRUE( ShippedRenderLayer::collect( listLayer ) );
    for ( const ShippedRenderLayer& layer : listLayer )
    {
        SW_EXPECT_FALSE( layer._render._listRenderPipeline.empty() );
        for ( const DataPath& pipeline : layer._render._listRenderPipeline )
        {
            SW_EXPECT_TRUE( VectorUtil::contains( configFiles._listConfigRoot, pipeline.get() ) );
        }
    }

    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    PackDependencySet::Graph::Files files;
    Util::MemorySource              source;
    files._listConfigRoot = configFiles._listConfigRoot;
    for ( const string& pipeline : files._listConfigRoot )
    {
        Util::addText( files, source, pipeline, "<RenderPipelineDesc/>" );
    }
    PackDependencySet result;
    SW_REQUIRE_TRUE( Util::collect( params, Util::makeRules(), files, source, result ) );
    for ( const string& pipeline : files._listConfigRoot )
    {
        SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, pipeline ) );
    }

    files._listConfigRoot.push_back( "engine/pipelines/gonepipeline.xml" );
    SW_EXPECT_LOG( "PackReachability.MissingReference" );
    SW_EXPECT_FALSE( Util::collect( params, Util::makeRules(), files, source, result ) );
}

/** @brief [PackReachabilityTest] 자동화 전용 묶음(시나리오)은 실행기가 있는 구성에서만 뿌리다 — 자동화 없는 배포는 시나리오와 그것만 쓰는 에셋을 담지 않는다 */
SW_TEST_CASE( PackReachabilityTest, AutomationRulesNeedTheAutomationRuntime )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    PackDependencySet::Graph::Files files;
    Util::MemorySource              source;
    Util::addText( files, source, "game/x/automation/a.scenario.xml", R"(<Scenario><Load path="game/x/maps/test.scene.xml"/></Scenario>)" );
    Util::addText( files, source, "game/x/maps/test.scene.xml", "<Scene/>" );

    PackCookRules rules = Util::makeRules();
    rules._listAlwaysCook.clear(); // 맵 묶음을 빼 시나리오만 그 맵에 닿게 한다
    PackAlwaysCookRule& scenarios = rules._listAlwaysCook.emplace_back();
    scenarios._name               = "Scenarios";
    scenarios._listPattern.push_back( "game/*/automation/**" );
    scenarios._bAutomationOnly = SW_TRUE;

    PackDependencySet result;
    files._bIncludeAutomation = false;
    SW_REQUIRE_TRUE( Util::collect( params, rules, files, source, result ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( result._uniqueIncluded, string( "game/x/automation/a.scenario.xml" ) ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( result._uniqueIncluded, string( "game/x/maps/test.scene.xml" ) ) );

    files._bIncludeAutomation = true;
    SW_REQUIRE_TRUE( Util::collect( params, rules, files, source, result ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "game/x/automation/a.scenario.xml" ) ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "game/x/maps/test.scene.xml" ) ) );
}

/** @brief [PackReachabilityTest] 항상 담기 묶음의 제외 패턴에 맞는 파일은 뿌리가 아니다 — 에디터 시나리오가 쿠킹 도메인 밖 에디터 원본을 가리켜도 쿠킹이 멈추지 않는다 */
SW_TEST_CASE( PackReachabilityTest, AlwaysCookExcludePatternSkipsEditorScenarios )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    PackDependencySet::Graph::Files files;
    Util::MemorySource              source;
    Util::addText( files, source, "game/x/automation/a.scenario.xml", "<Scenario/>" );
    Util::addText( files, source, "game/x/automation/editor/b.scenario.xml", R"(<Scenario><Scratch from="raw/editor/textures" as="scratch/b"/></Scenario>)" );

    PackCookRules rules = Util::makeRules();
    rules._listAlwaysCook.clear();
    PackAlwaysCookRule& scenarios = rules._listAlwaysCook.emplace_back();
    scenarios._name               = "Scenarios";
    scenarios._listPattern.push_back( "game/*/automation/**" );
    scenarios._listExcludePattern.push_back( "game/*/automation/editor/**" );
    scenarios._bAutomationOnly = SW_TRUE;

    PackDependencySet result;
    files._bIncludeAutomation = true;
    SW_REQUIRE_TRUE( Util::collect( params, rules, files, source, result ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "game/x/automation/a.scenario.xml" ) ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( result._uniqueIncluded, string( "game/x/automation/editor/b.scenario.xml" ) ) );
}

/**
 * @brief [PackReachabilityTest] 필수 데이터로 닿은 카탈로그는 안 불린 항목(Knight)의 에셋까지 모두 담는다
 * @details 런타임은 필수 데이터를 통째로 읽고 모든 항목의 GUID 를 푼다. 안 불린 항목의 에셋을 빼면 배포본에서 그 데이터가 거절되고 게임이 뜨지 않는다.
 */
SW_TEST_CASE( PackReachabilityTest, RequiredDataCatalogIsWhole )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    PackDependencySet::Graph::Files files;
    Util::MemorySource              source;
    EntryUtil::addCatalogs( files, source, R"(<RequiredData type="appearance" pack="common"/>)", R"(<Scene><Component _presetID="Farmer"/></Scene>)" );

    PackDependencySet result;
    SW_REQUIRE_TRUE( Util::collect( params, EntryUtil::makeRules(), files, source, result ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "common/definitions/appearance/appearance.itemvisuals.xml" ) ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "common/models/farmer.mesh" ) ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "common/models/base.mesh" ) ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "common/models/knight.mesh" ) ) );
}

/** @brief [PackReachabilityTest] 폴더 참조로 닿은 카탈로그(표 전체를 보여 주는 화면)는 모든 항목의 에셋을 담는다 */
SW_TEST_CASE( PackReachabilityTest, EntryCatalogReachedByFolderIsWhole )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    PackDependencySet::Graph::Files files;
    Util::MemorySource              source;
    EntryUtil::addCatalogs( files, source, "", R"(<Scene><Editor appearance="common/definitions/appearance"/></Scene>)" );

    PackDependencySet result;
    SW_REQUIRE_TRUE( Util::collect( params, EntryUtil::makeRules(), files, source, result ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "common/models/knight.mesh" ) ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "common/models/farmer.mesh" ) ) );
}

/** @brief [PackReachabilityTest] `파일#id` 참조는 그 항목만 부른다 */
SW_TEST_CASE( PackReachabilityTest, EntryCatalogFileHashIDNamesOneEntry )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    PackDependencySet::Graph::Files files;
    Util::MemorySource              source;
    EntryUtil::addCatalogs( files, source, "", R"(<Scene><Item _base="common/definitions/appearance/appearance.itemvisuals.xml#body_knight"/></Scene>)" );

    PackDependencySet result;
    SW_REQUIRE_TRUE( Util::collect( params, EntryUtil::makeRules(), files, source, result ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "common/models/knight.mesh" ) ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( result._uniqueIncluded, string( "common/models/farmer.mesh" ) ) );
}

/**
 * @brief [PackReachabilityTest] 스테이징 산출물은 원본이 쓰일 때만 담는다 — 같은 줄기의 원본, 셰이더 바이너리는 요청 표가 적은 원본. 원본을 가릴 수 없는 것(스탬프 · 원본 없는 산출물)은 담는다
 * @details 변이: 바이너리 이름을 `_` 로 잘라 가장 긴 줄기를 원본으로 보면, 쓰는 `post.hlsl` 의 `bloom_downsample` 진입점 바이너리가 쓰지 않는 `post_bloom.hlsl` 의 것으로 잡혀 빠진다.
 */
SW_TEST_CASE( PackReachabilityTest, StagedOutputsFollowTheirSource )
{
    PackDependencySet reach;
    reach._uniqueIncluded.insert( "game/x/maps/used.scene.xml" );
    reach._uniqueReferencedExcluded.insert( "engine/shaders/post.hlsl" );

    vector<PackStagedSelection::DomainSources> listSource;
    PackStagedSelection::DomainSources&        gameSources = listSource.emplace_back();
    gameSources._domain                                    = "game/x";
    gameSources._listExistingID.push_back( "game/x/maps/used.scene.xml" );
    gameSources._listExistingID.push_back( "game/x/maps/unused.scene.xml" );
    PackStagedSelection::DomainSources& engineSources = listSource.emplace_back();
    engineSources._domain                             = "engine";
    engineSources._listExistingID.push_back( "engine/shaders/post.hlsl" );
    engineSources._listExistingID.push_back( "engine/shaders/post/post_bloom.hlsl" );

    // 앞이 같은 두 바이너리: `post.hlsl` 의 `bloom_downsample` 진입점(`post_bloom_downsample`)과 `post_bloom.hlsl` 의 기본 진입점.
    const string        usedBinary   = ShaderCooker::computeBinaryFileName( "post", ShaderStage::Pixel, "bloom_downsample", 0, ".dxil" );
    const string        unusedBinary = ShaderCooker::computeBinaryFileName( "post_bloom", ShaderStage::Pixel, "", 0, ".dxil" );
    const string        usedPath     = PathUtil::joinPath( "shaders/bin/dx12", usedBinary );
    const string        unusedPath   = PathUtil::joinPath( "shaders/bin/dx12", unusedBinary );
    PackShaderBinaryMap mapBinary;
    mapBinary[PathUtil::joinPath( "engine", usedPath )]._sourceID   = "engine/shaders/post.hlsl";
    mapBinary[PathUtil::joinPath( "engine", unusedPath )]._sourceID = "engine/shaders/post/post_bloom.hlsl";

    PackStagedSelection staged;
    staged.rebuild( listSource, reach, mapBinary );
    SW_EXPECT_TRUE( staged.isSelected( "game/x", "maps/used.scene.bin" ) );
    SW_EXPECT_TRUE( staged.isSelected( "game/x", "maps/used.preload.json" ) );
    SW_EXPECT_FALSE( staged.isSelected( "game/x", "maps/unused.scene.bin" ) );
    SW_EXPECT_TRUE( staged.isSelected( "game/x", "registry/generated.bin" ) ); // 원본이 없다
    SW_EXPECT_TRUE( staged.isSelected( "engine", usedPath ) );
    SW_EXPECT_FALSE( staged.isSelected( "engine", unusedPath ) );
    SW_EXPECT_TRUE( staged.isSelected( "engine", "shaders/bin/dx12/reflection.manifest" ) ); // 요청 밖
}

/**
 * @brief [PackReachabilityTest] 게임 쿠킹 규칙은 엔진 규칙 뒤에 팩 단위로 합쳐진다 — 게임 규칙은 그 게임 팩에만 닿고, 같은 이름으로 덮은 엔진 규칙은 그 게임 팩에서만 물러난다
 */
SW_TEST_CASE( PackReachabilityTest, GameCookRulesMergeAfterTheEngineRules )
{
    PackCookRules       rules = PackEntryCatalogTestUtil::makeRules();
    GameCookRules       game;
    PackAlwaysCookRule& models = game._listAlwaysCook.emplace_back();
    models._name               = "UnitModels";
    models._listPattern.push_back( "game/x/models/**" );
    PackAlwaysCookRule& maps = game._listAlwaysCook.emplace_back();
    maps._name               = "Maps"; // 엔진 규칙과 같은 이름 — 이 게임 팩에서는 게임 쪽이 이긴다
    maps._listPattern.push_back( "game/x/levels/**" );
    PackEntryIDField& villagers = game._listEntryIDProperty.emplace_back();
    villagers._field            = "_listVillagerPreset";
    villagers._type             = "preset";
    PackEntryIDField& body      = game._listEntryIDProperty.emplace_back();
    body._field                 = "body"; // 엔진 칸과 같은 이름
    body._type                  = "preset";

    SW_REQUIRE_TRUE( rules.mergeGameRules( vector<string>{ "game/x/" }, game ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), rules._listAlwaysCook.size() );
    const PackAlwaysCookRule& engineMaps = rules._listAlwaysCook[0];
    SW_EXPECT_TRUE( engineMaps._scope.isApplicableTo( "game/y/maps/a.scene.xml" ) );
    SW_EXPECT_FALSE( engineMaps._scope.isApplicableTo( "game/x/maps/a.scene.xml" ) ); // 덮은 게임 팩에서만 물러난다
    SW_EXPECT_EQUAL( string( "game/x/models/**" ), rules._listAlwaysCook[1]._listPattern[0] );
    SW_EXPECT_EQUAL( string( "game/x/levels/**" ), rules._listAlwaysCook[2]._listPattern[0] );
    SW_EXPECT_TRUE( rules._listAlwaysCook[2]._scope.isApplicableTo( "game/x/levels/a.scene.xml" ) );
    SW_EXPECT_FALSE( rules._listAlwaysCook[2]._scope.isApplicableTo( "game/xy/levels/a.scene.xml" ) ); // 이름이 앞부분만 같은 팩은 아니다
    SW_REQUIRE_EQUAL( size_t( 4 ), rules._listEntryIDProperty.size() );
    SW_EXPECT_FALSE( rules._listEntryIDProperty[1]._scope.isApplicableTo( "game/x/data/a.xml" ) ); // 엔진 body 칸은 이 게임 팩에서 물러난다
    SW_EXPECT_EQUAL( string( "_listVillagerPreset" ), rules._listEntryIDProperty[2]._field );
    SW_EXPECT_EQUAL( string( "preset" ), rules._listEntryIDProperty[3]._type );

    SW_REQUIRE_TRUE( rules.mergeGameRules( vector<string>{ "game/x" }, game ) ); // 같은 게임을 다시 합쳐도 늘지 않는다
    SW_EXPECT_EQUAL( size_t( 3 ), rules._listAlwaysCook.size() );
    SW_EXPECT_EQUAL( size_t( 4 ), rules._listEntryIDProperty.size() );
    SW_EXPECT_EQUAL( size_t( 1 ), rules._listAlwaysCook[0]._scope._listExcludedPackRoot.size() ); // 엔진 규칙이 물러날 팩도 한 번만 든다
    SW_EXPECT_EQUAL( size_t( 1 ), rules._listEntryIDProperty[1]._scope._listExcludedPackRoot.size() );

    // 빈 팩 목록 · 빈 루트는 엔진 규칙을 모든 팩에서 물릴 수 있다 — 합치지 않고 거절한다.
    SW_EXPECT_LOG( "PackCookRules.EmptyGamePackRoot" );
    SW_EXPECT_FALSE( rules.mergeGameRules( vector<string>{}, game ) );
    SW_EXPECT_EQUAL( size_t( 3 ), rules._listAlwaysCook.size() );
}

/**
 * @brief [PackReachabilityTest] 게임 규칙은 그 게임 몫의 팩 모두(게임 팩 + 의존 팩)에 닿고, 패턴이 그 팩들 밖이면 합치지 않는다
 * @details 규칙을 게임 팩 하나에 묶으면 의존 팩의 파일에 닿지 않는다.
 */
SW_TEST_CASE( PackReachabilityTest, GameCookRulesReachEveryPackOfTheGame )
{
    PackCookRules       rules = PackEntryCatalogTestUtil::makeRules();
    GameCookRules       game;
    PackAlwaysCookRule& models = game._listAlwaysCook.emplace_back();
    models._name               = "UnitModels";
    models._listPattern.push_back( "game/m/models/**" );
    PackAlwaysCookRule& maps = game._listAlwaysCook.emplace_back();
    maps._name               = "Maps";
    maps._listPattern.push_back( "game/x/levels/**" );

    SW_REQUIRE_TRUE( rules.mergeGameRules( vector<string>{ "game/x", "game/m" }, game ) );
    const PackAlwaysCookRule& unitModels = rules._listAlwaysCook[1];
    SW_EXPECT_TRUE( unitModels._scope.isApplicableTo( "game/m/models/unit.mesh" ) );
    SW_EXPECT_FALSE( unitModels._scope.isApplicableTo( "game/y/models/unit.mesh" ) );
    SW_EXPECT_FALSE( rules._listAlwaysCook[0]._scope.isApplicableTo( "game/m/maps/a.scene.xml" ) ); // 덮은 엔진 규칙은 그 게임의 모든 팩에서 물러난다
    SW_EXPECT_TRUE( rules._listAlwaysCook[0]._scope.isApplicableTo( "game/y/maps/a.scene.xml" ) );

    GameCookRules       outside;
    PackAlwaysCookRule& leak = outside._listAlwaysCook.emplace_back();
    leak._name               = "Leak";
    leak._listPattern.push_back( "game/y/models/**" );
    SW_EXPECT_LOG( "PackCookRules.PatternOutsideGamePacks" );
    SW_EXPECT_FALSE( rules.mergeGameRules( vector<string>{ "game/x", "game/m" }, outside ) );
}

/**
 * @brief [PackReachabilityTest] 한 게임이 같은 이름으로 덮은 엔진 규칙은 다른 게임 팩에 그대로 닿는다 — 모든 게임을 한 번에 구워도 덮기가 새지 않는다
 * @details 예전에는 덮기가 합친 목록에서 엔진 규칙을 지워, 한 번에 굽는 쿠킹에서 다른 게임 팩의 맵이 빠졌다.
 */
SW_TEST_CASE( PackReachabilityTest, OverriddenEngineRuleStillAppliesToOtherPacks )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    PackDependencySet::Graph::Files files;
    Util::MemorySource              source;
    Util::addGame( files, source, "" );
    Util::addText( files, source, "game/x/maps/a.scene.xml", "<Scene/>" );
    Util::addText( files, source, "game/x/maps/unused.scene.xml", "<Scene/>" );
    Util::addText( files, source, "game/x/levels/l.scene.xml", "<Scene/>" );
    Util::addOtherGame( files, source );
    Util::addText( files, source, "game/y/maps/b.scene.xml", "<Scene/>" );
    Util::addText( files, source, "game/y/maps/unused.scene.xml", "<Scene/>" );

    PackCookRules       rules = Util::makeRules(); // 엔진 규칙 "Maps" = game/*/maps/**
    GameCookRules       gameX;
    PackAlwaysCookRule& levels = gameX._listAlwaysCook.emplace_back();
    levels._name               = "Maps";
    levels._listPattern.push_back( "game/x/levels/**" );
    SW_REQUIRE_TRUE( rules.mergeGameRules( vector<string>{ "game/x" }, gameX ) );

    PackDependencySet result;
    SW_REQUIRE_TRUE( Util::collect( params, rules, files, source, result ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "game/x/levels/l.scene.xml" ) ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( result._uniqueIncluded, string( "game/x/maps/unused.scene.xml" ) ) ); // 이 게임 팩에서는 게임의 "Maps" 가 이긴다
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "game/y/maps/unused.scene.xml" ) ) );  // 다른 게임 팩에는 엔진 "Maps" 가 그대로다
}

/**
 * @brief [PackReachabilityTest] 한 게임의 항상 담기 규칙은 다른 게임 팩의 같은 자리 파일을 담지 않는다(모든 게임을 한 번에 구워도 새지 않는다)
 * @details 임포트 산출물(`game/x/models/…`)도 손 에셋과 같은 자리라 그 팩의 루트 규칙이 닿는다.
 */
SW_TEST_CASE( PackReachabilityTest, GameCookRulesDoNotLeakIntoOtherGames )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    PackDependencySet::Graph::Files files;
    Util::MemorySource              source;
    Util::addGame( files, source, "" );
    Util::addText( files, source, "game/x/maps/a.scene.xml", "<Scene/>" );
    Util::addOtherGame( files, source );
    Util::addText( files, source, "game/y/maps/b.scene.xml", "<Scene/>" );
    Util::addBinary( files, "game/x/models/unit.mesh" );
    Util::addBinary( files, "game/y/models/unit.mesh" );

    PackCookRules       rules = Util::makeRules();
    GameCookRules       gameX;
    PackAlwaysCookRule& models = gameX._listAlwaysCook.emplace_back();
    models._name               = "UnitModels_JoinedFromName";
    models._listPattern.push_back( "game/x/models/**" );
    SW_REQUIRE_TRUE( rules.mergeGameRules( vector<string>{ "game/x" }, gameX ) );

    PackDependencySet result;
    SW_REQUIRE_TRUE( Util::collect( params, rules, files, source, result ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "game/x/models/unit.mesh" ) ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( result._uniqueIncluded, string( "game/y/models/unit.mesh" ) ) );
}

/**
 * @brief [PackReachabilityTest] 담기 패턴 밖의 머티리얼은 아무도 가리키지 않으면 없는 텍스처를 가리켜도 쿠킹을 깨지 않고, 담은 머티리얼의 부모면 참조로 담긴다(2026-11-30 남은 머티리얼이 쿠킹을 깼다).
 *        게임 규칙의 뺄 패턴도 에셋 id 이고 담기 패턴 안에서 뺀다(참조 검사 `_withinKey` — 담기 밖만 가리키는 뺄 패턴은 걸린다).
 */
SW_TEST_CASE( PackReachabilityTest, GameRulesKeepUnreachedMaterialsOut )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    PackDependencySet::Graph::Files files;
    Util::MemorySource              source;
    Util::addGame( files, source, "" );
    Util::addText( files, source, "game/x/maps/a.scene.xml", "<Scene/>" );
    Util::addBinary( files, "game/x/unit/models/unit.mesh" );
    Util::addBinary( files, "game/x/unit/models/wip/draft.mesh" );
    Util::addText( files, source, "game/x/unit/materials/unit/body.material", R"(<MaterialDef name="body" _base="game/x/unit/materials/shared/skin.material"/>)" );
    Util::addText( files, source, "game/x/unit/materials/shared/skin.material",
                   R"(<MaterialDef><_properties><item assetPath="game/x/unit/textures/shared/1111.dds" name="_baseColorMap"/></_properties></MaterialDef>)" );
    Util::addBinary( files, "game/x/unit/textures/shared/1111.dds" );
    Util::addText( files, source, "game/x/unit/materials/shared/unused.material",
                   R"(<MaterialDef><_properties><item assetPath="game/x/unit/textures/shared/gone.dds" name="_baseColorMap"/></_properties></MaterialDef>)" );

    PackCookRules       rules = Util::makeRules();
    GameCookRules       gameX;
    PackAlwaysCookRule& models = gameX._listAlwaysCook.emplace_back();
    models._name               = "UnitModels_JoinedFromName";
    models._listPattern.push_back( "game/x/unit/models/**" );
    models._listPattern.push_back( "game/x/unit/materials/unit/**" );    // 슬롯 머티리얼은 형식 폴더의 같은 상대 경로다
    models._listExcludePattern.push_back( "game/x/unit/models/wip/**" ); // 담기 패턴 안에서 뺀다
    SW_REQUIRE_TRUE( rules.mergeGameRules( vector<string>{ "game/x" }, gameX ) );

    PackDependencySet result;
    SW_REQUIRE_TRUE( Util::collect( params, rules, files, source, result ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "game/x/unit/models/unit.mesh" ) ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( result._uniqueIncluded, string( "game/x/unit/models/wip/draft.mesh" ) ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "game/x/unit/materials/shared/skin.material" ) ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "game/x/unit/textures/shared/1111.dds" ) ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( result._uniqueIncluded, string( "game/x/unit/materials/shared/unused.material" ) ) );
}

/**
 * @brief [PackReachabilityTest] 디스크에 있는 도메인 리다이렉트 표를 제외 규칙이 빼면 쿠킹 오류다 — 조용히 빠지면 런타임이 "표 없는 도메인" 으로 보고 옛 경로를 찾지 못한다
 */
SW_TEST_CASE( PackReachabilityTest, ExcludedRedirectTableIsACookError )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    PackDependencySet::Graph::Files files;
    Util::MemorySource              source;
    Util::addGame( files, source, "" );
    Util::addText( files, source, "game/x/maps/a.scene.xml", "<Scene/>" );
    files._uniqueExisting.insert( "common/redirects.xml" ); // 디스크에는 있는데 담을 수 있는 집합에 없다(제외 규칙이 뺐다)

    SW_EXPECT_LOG( "PackCooker.RedirectTableExcluded" );
    PackDependencySet result;
    SW_EXPECT_FALSE( Util::collect( params, Util::makeRules(), files, source, result ) );
}

/**
 * @brief [PackReachabilityTest] 게임 설정의 덮어쓰기 층 뿌리 아래 파일은 아무도 가리키지 않아도 담고, 그 참조도 따라간다. 적은 층 폴더가 없으면 빠진 참조와 같은 오류다.
 * @details 층 파일은 런타임이 원본을 읽을 때 찾을 뿐이라 참조로 닿지 않는다. 뿌리가 아니면 개발 실행(원본 Content)에서만 얹히고 배포 팩에서는 빠진다.
 */
SW_TEST_CASE( PackReachabilityTest, AssetLayerFilesAreRoots )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    PackDependencySet::Graph::Files files;
    Util::MemorySource              source;
    Util::addGame( files, source, "" );
    Util::addText( files, source, "game/x/maps/a.scene.xml", "<Scene/>" );
    Util::addText( files, source, "game/x/layers/zones/engine/environment/default.surfacetypes.xml", R"(<SurfaceTypeCatalog><Kind name="Ice" _zoneProfile="game/x/zones/ice.zone.xml"/></SurfaceTypeCatalog>)" );
    Util::addText( files, source, "game/x/zones/ice.zone.xml", "<Zone/>" );
    Util::addText( files, source, "game/x/zones/unused.zone.xml", "<Zone/>" );
    files._listGameLayerRoot.emplace_back().push_back( "game/x/layers/zones" );

    PackDependencySet result;
    SW_REQUIRE_TRUE( Util::collect( params, Util::makeRules(), files, source, result ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "game/x/layers/zones/engine/environment/default.surfacetypes.xml" ) ) );
    SW_EXPECT_TRUE( ContainerUtil::contains( result._uniqueIncluded, string( "game/x/zones/ice.zone.xml" ) ) );
    SW_EXPECT_FALSE( ContainerUtil::contains( result._uniqueIncluded, string( "game/x/zones/unused.zone.xml" ) ) );
    SW_EXPECT_EQUAL( 3u, result._rootCount ); // 맵 하나 + 층 뿌리 하나 + 게임 매니페스트의 줄 하나

    files._listGameLayerRoot.back().push_back( "game/x/layers/gone" );
    SW_EXPECT_LOG( "PackReachability.MissingReference" );
    SW_EXPECT_FALSE( Util::collect( params, Util::makeRules(), files, source, result ) );
}

/** @brief [PackReachabilityTest] 저장소의 실제 팩 규칙(`Config/Engine/PackConfig.json`)은 도메인 리다이렉트 표를 빼지 않는다 — 어느 빌드 타깃이든 */
SW_TEST_CASE( PackReachabilityTest, RealPackRulesKeepRedirectTables )
{
    const expected<PackConfig> loadedConfig = ConfigSubsystem::readConfig( PackConfig::kConfigFile );
    SW_REQUIRE_TRUE( loadedConfig.has_value() );
    const PackConfig& config = *loadedConfig;
    for ( const BuildTarget buildTarget : { BuildTarget::Game, BuildTarget::Client, BuildTarget::Server } )
    {
        fixed_string<constant::buffer::kMax64> label;
        formatstring( label, "build target %#", BuildTargetInfo::getName( buildTarget ) );
        SW_EXPECT_TRUE_MSG( PackCooker::shouldIncludeFile( AssetRedirect::kFileName, PackItemSource::Source, config, "dx12", buildTarget ), label );
    }
}

/**
 * @brief [CookBenchTest] 맵 100 · 1 천 · 1 만 개(맵마다 메시 하나를 가리킨다)에서 담을 것을 고르는 비용입니다. 시간 문턱은 두지 않고 값을 로그(`CookBenchTest.DependencySelectionCost`)로 남긴다.
 * @details 재는 법은 TestCookBench.cpp 머리말과 같다. 이 파일의 메모리 입구(`Util::MemorySource`)를 써서 디스크 읽기를 빼고 그래프 걷기 · 글 풀기만 잰다.
 */
SW_TEST_CASE( CookBenchTest, DependencySelectionCost, ._pTags = "bench", ._pDisabledReason = "bench - Release 에서 --test-run-disabled 로 돌린다", ._timeout = Duration::fromSeconds( 600 ) )
{
    AssetReferenceFields params;
    SW_REQUIRE_TRUE( Util::loadRepositoryProperties( params ) );
    for ( const uint32 mapCount : { 100u, 1000u, 10000u } )
    {
        PackDependencySet::Graph::Files files;
        Util::MemorySource              source;
        Util::addGame( files, source, "" );
        Util::addText( files, source, "game/x/maps/a.scene.xml", "<Scene/>" ); // 게임 설정의 시작 맵
        for ( uint32 index = 0; index < mapCount; ++index )
        {
            StringBuilder<constant::buffer::kMax128> mapID;
            StringBuilder<constant::buffer::kMax128> meshID;
            StringBuilder<constant::buffer::kMax256> text;
            mapID.appendFormat( "game/x/maps/bench_%#.scene.xml", index );
            meshID.appendFormat( "common/models/bench_%#.mesh", index );
            text.appendFormat( R"(<Scene><Entity mesh="%#"/></Scene>)", meshID.view() );
            Util::addText( files, source, mapID.toString(), text.toString() );
            Util::addBinary( files, meshID.toString() );
        }
        PackDependencySet result;
        const Stopwatch   watch;
        const bool        bCollected = Util::collect( params, Util::makeRules(), files, source, result );
        SW_LOG_INFO_ID( "CookBenchTest.DependencySelectionCost", "%# maps: select %# us (%# roots, %# included)", mapCount, watch.getElapsed().toMicroseconds(), result._rootCount,
                        result._uniqueIncluded.size() );
        SW_EXPECT_TRUE( bCollected );
        SW_EXPECT_TRUE( result._uniqueIncluded.size() >= size_t{ 2 } * mapCount ); // 맵과 그 메시가 모두 담겼다
    }
}

SW_TEST_FILE_END()
