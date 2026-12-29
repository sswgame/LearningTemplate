#include "pch.h"

#include "Engine/Data/Content/Pack/PackHeader.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"

#include "Game/Framework/Kits/Feature/Content/ModSupport/ModAllowList.h"
#include "Game/Framework/Kits/Feature/Content/ModSupport/ModManifest.h"
#include "Game/Framework/Kits/Feature/Content/ModSupport/ModResolver.h"
#include "Game/Framework/Kits/Feature/Content/ModSupport/ModSetDigest.h"
#include "Game/Framework/Kits/Feature/Content/ModSupport/ModSupportSettings.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetSessionSubsystemTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestModManifest )

// 모드 매니페스트 · 순서 · 구성 해시 · 허용 목록 — 바깥 입력의 거절과 결정성. 파일을 읽지 않는 순수 판단이다(마운트는 TestModSession).

using namespace sw;

namespace
{
    /** @struct ModAllowListTestAccess @brief `ModAllowList` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ModAllowListTestAccess
    {
        static constexpr const utf8* kParseXMLText = "parseXMLText";

        static bool parseXMLText( string_view text, string_view sourceName, ModAllowList& outList ) { return test::ReflectedMethod<bool( string_view, string_view, ModAllowList& )>::callStatic<ModAllowList>( kParseXMLText, text, sourceName, outList ); }
    };

    struct ModManifestTestInternal
    {
        /** @brief 끝 두 바이트가 @p value 인 내용 요약입니다(`0xABCD` 의 글은 `000…000abcd`, 64 자리). */
        static PackDigest makeDigest( uint16 value )
        {
            PackDigest digest;
            digest._arrByte[kPackDigestSize - 2] = static_cast<uint8>( value >> 8 );
            digest._arrByte[kPackDigestSize - 1] = static_cast<uint8>( value & 0xFFu );
            return digest;
        }

        static ModSupportSettings makeSettings()
        {
            ModSupportSettings settings;
            settings._contentVersion        = 2;
            settings._maxModCount           = 4;
            settings._maxManifestBytes      = 4096;
            settings._maxPackBytes          = 1u << 20;
            settings._maxEntryCount         = 16;
            settings._maxEntryBytes         = 4096;
            settings._maxUnpackedBytes      = 16 * 4096;
            settings._packBlockSize         = kPackMinBlockSize;
            settings._listOverridablePrefix = { "game/data/test/" };
            return settings;
        }

        static ModManifest makeManifest( string_view id, int32 priority )
        {
            ModManifest manifest;
            manifest._id                = string{ id };
            manifest._version           = ModuleVersion{ 1, 0, 0 };
            manifest._minContentVersion = 1;
            manifest._maxContentVersion = 3;
            manifest._priority          = priority;
            return manifest;
        }

        static void addDependency( ModManifest& manifest, string_view id, bool bOptional )
        {
            ModManifest::Dependency dependency;
            dependency._id         = string{ id };
            dependency._minVersion = ModuleVersion{ 1, 0, 0 };
            dependency._bOptional  = bOptional;
            manifest._listDependency.push_back( dependency );
        }

        /** @brief 순서를 id 글(`a,b,c`)로 돌려줍니다. 거절이면 `<rejected>` 입니다. */
        static string resolveIDs( const vector<ModManifest>& listManifest )
        {
            vector<size_t> listOrder;
            if ( ModResolver::tryResolveOrder( listManifest, makeSettings(), listOrder ) == false )
                return "<rejected>";
            StringBuilder<constant::buffer::kMax256> text;
            for ( const size_t index : listOrder )
            {
                text.appendFormat( "%#%#", text.size() == 0 ? "" : ",", listManifest[index]._id );
            }
            return text.toString();
        }

        static bool parseOverride( string_view path )
        {
            ModManifest                              manifest;
            StringBuilder<constant::buffer::kMax512> text;
            text.appendFormat( R"(<Mod id="a" version="1.0.0" minContentVersion="1" maxContentVersion="1" priority="0"><Override path="%#"/></Mod>)", path );
            return ModManifest::parseXMLText( text.view(), "test", manifest );
        }
    };
} // namespace

SW_TEST_CASE( ModManifestTest, ReadsEveryField )
{
    ModManifest manifest;
    SW_REQUIRE_TRUE( ModManifest::parseXMLText( R"(<Mod id="lantern_2" version="1.2.3" minContentVersion="1" maxContentVersion="4" priority="-5">
        <Dependency id="base_pack" minVersion="0.9.0" optional="false"/>
        <Dependency id="extras" minVersion="1.0.0" optional="true"/>
        <Conflict id="dark_mode"/>
        <Override path="game/data/test/welcome.xml"/>
    </Mod>)",
                                                "test", manifest ) );
    SW_EXPECT_EQUAL( string( "lantern_2" ), manifest._id );
    SW_EXPECT_EQUAL( string( "1.2.3" ), manifest._version.toString() );
    SW_EXPECT_EQUAL( 4u, manifest._maxContentVersion );
    SW_EXPECT_EQUAL( -5, manifest._priority );
    SW_REQUIRE_EQUAL( size_t{ 2 }, manifest._listDependency.size() );
    SW_EXPECT_TRUE( manifest._listDependency[1]._bOptional );
    SW_EXPECT_EQUAL( string( "dark_mode" ), manifest._listConflict[0] );
    SW_EXPECT_EQUAL( string( "game/data/test/welcome.xml" ), manifest._listOverride[0] );
    SW_EXPECT_EQUAL( string( "mods/lantern_2" ), ModManifest::makePackRoot( manifest._id ) );
}

// 층은 덮어쓰기와 같은 경로 규칙이고 같은 정책을 받는다 — 한 에셋을 덮어쓰면서 층을 얹지 않고, 층 뿌리는 모드 도메인 안이다.
SW_TEST_CASE( ModManifestTest, ReadsLayersUnderTheOverrideRules )
{
    ModManifest manifest;
    SW_REQUIRE_TRUE( ModManifest::parseXMLText( R"(<Mod id="tide" version="1.0.0" minContentVersion="1" maxContentVersion="1" priority="0">
        <Layer path="game/data/test/quests.xml"/>
        <Layer path="game/data/test/monsters.xml"/>
    </Mod>)",
                                                "test", manifest ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, manifest._listLayer.size() );
    SW_EXPECT_EQUAL( string( "game/data/test/monsters.xml" ), manifest._listLayer[1] );
    SW_EXPECT_TRUE( manifest._listOverride.empty() );
    SW_EXPECT_EQUAL( string( "mods/tide/layer" ), ModManifest::makeLayerRoot( manifest._id ) );

    SW_EXPECT_LOG( "ModManifest.DuplicateOverride" ); // 같은 에셋을 덮어쓰면서 층을 얹는다
    SW_EXPECT_FALSE( ModManifest::parseXMLText(
        R"(<Mod id="a" version="1.0.0" minContentVersion="1" maxContentVersion="1" priority="0"><Override path="game/data/test/q.xml"/><Layer path="game/data/test/q.xml"/></Mod>)", "test",
        manifest ) );
    SW_EXPECT_LOG( "ModManifest.OverridesModContent" ); // 다른 모드의 콘텐츠에는 얹지 않는다
    SW_EXPECT_FALSE(
        ModManifest::parseXMLText( R"(<Mod id="a" version="1.0.0" minContentVersion="1" maxContentVersion="1" priority="0"><Layer path="mods/b/data/q.xml"/></Mod>)", "test", manifest ) );

    // 정책 밖의 층은 거절, 두 모드가 같은 표에 얹는 것은 충돌이 아니다.
    vector<ModManifest> listManifest{ ModManifestTestInternal::makeManifest( "outside", 0 ) };
    listManifest[0]._listLayer.push_back( "game/test/database.xml" );
    SW_EXPECT_LOG( "ModResolver.LayerNotAllowed" );
    SW_EXPECT_EQUAL( string( "<rejected>" ), ModManifestTestInternal::resolveIDs( listManifest ) );
    listManifest = { ModManifestTestInternal::makeManifest( "first", 0 ), ModManifestTestInternal::makeManifest( "second", 1 ) };
    listManifest[0]._listLayer.push_back( "game/data/test/quests.xml" );
    listManifest[1]._listLayer.push_back( "game/data/test/quests.xml" );
    SW_EXPECT_EQUAL( string( "first,second" ), ModManifestTestInternal::resolveIDs( listManifest ) );
}

// id 는 폴더 이름과 에셋 경로가 된다 — 구분자 · `..` · 대문자 · 드라이브는 형식에서 막는다.
SW_TEST_CASE( ModManifestTest, IDRuleBlocksPathEscape )
{
    SW_EXPECT_TRUE( ModManifest::isValidID( "demo_lantern" ) );
    SW_EXPECT_FALSE( ModManifest::isValidID( "" ) );
    SW_EXPECT_FALSE( ModManifest::isValidID( ".." ) );
    SW_EXPECT_FALSE( ModManifest::isValidID( "../evil" ) );
    SW_EXPECT_FALSE( ModManifest::isValidID( "a/b" ) );
    SW_EXPECT_FALSE( ModManifest::isValidID( "a\\b" ) );
    SW_EXPECT_FALSE( ModManifest::isValidID( "C:" ) );
    SW_EXPECT_FALSE( ModManifest::isValidID( "Lantern" ) );
    SW_EXPECT_FALSE( ModManifest::isValidID( string( ModManifest::kMaxIDLength + 1, 'a' ) ) );
}

SW_TEST_CASE( ModManifestTest, RejectsMalformedManifests )
{
    ModManifest manifest;
    SW_EXPECT_LOG( "Xml.ParseError" ); // 문서 파서가 먼저 알린다
    SW_EXPECT_LOG( "ModManifest.NotXML" );
    SW_EXPECT_FALSE( ModManifest::parseXMLText( "<Mod", "test", manifest ) );
    SW_EXPECT_LOG( "ModManifest.WrongRoot" );
    SW_EXPECT_FALSE( ModManifest::parseXMLText( R"(<Plugin id="a"/>)", "test", manifest ) );
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" ); // 속성은 리플렉션 필수 칸이다(ModManifestRootDef)
    SW_EXPECT_FALSE( ModManifest::parseXMLText( R"(<Mod id="a" version="1.0.0" minContentVersion="1" maxContentVersion="1"/>)", "test", manifest ) );
    SW_EXPECT_LOG( "ModManifest.BadID" );
    SW_EXPECT_FALSE( ModManifest::parseXMLText( R"(<Mod id="../a" version="1.0.0" minContentVersion="1" maxContentVersion="1" priority="0"/>)", "test", manifest ) );
    SW_EXPECT_LOG( "ModManifest.BadVersion" );
    SW_EXPECT_FALSE( ModManifest::parseXMLText( R"(<Mod id="a" version="1.0" minContentVersion="1" maxContentVersion="1" priority="0"/>)", "test", manifest ) );
    SW_EXPECT_LOG( "ModManifest.BadContentRange" );
    SW_EXPECT_FALSE( ModManifest::parseXMLText( R"(<Mod id="a" version="1.0.0" minContentVersion="3" maxContentVersion="1" priority="0"/>)", "test", manifest ) );
    SW_EXPECT_LOG( "Xml.UnknownElement" ); // 스크립트 · 네이티브 코드를 가리키는 원소는 형식에 없다
    SW_EXPECT_FALSE( ModManifest::parseXMLText( R"(<Mod id="a" version="1.0.0" minContentVersion="1" maxContentVersion="1" priority="0"><Script file="x.lua"/></Mod>)", "test", manifest ) );
    SW_EXPECT_LOG( "ModManifest.BadDependency" );
    SW_EXPECT_FALSE( ModManifest::parseXMLText(
        R"(<Mod id="a" version="1.0.0" minContentVersion="1" maxContentVersion="1" priority="0"><Dependency id="a" minVersion="1.0.0" optional="false"/></Mod>)", "test", manifest ) );
    SW_EXPECT_LOG( "ModManifest.DependsOnConflict" );
    SW_EXPECT_FALSE( ModManifest::parseXMLText(
        R"(<Mod id="a" version="1.0.0" minContentVersion="1" maxContentVersion="1" priority="0"><Dependency id="b" minVersion="1.0.0" optional="false"/><Conflict id="b"/></Mod>)", "test",
        manifest ) );
}

// 덮어쓰기는 정규형 기본 에셋 id 만 — 경로 탈출 · 절대 경로 · 대문자 · 다른 모드의 에셋은 거절한다.
SW_TEST_CASE( ModManifestTest, RejectsOverridesOutsideBaseContent )
{
    using Internal = ModManifestTestInternal;
    SW_EXPECT_LOG( "ModManifest.BadOverride" );
    SW_EXPECT_FALSE( Internal::parseOverride( "game/test/../../secret.xml" ) );
    SW_EXPECT_FALSE( Internal::parseOverride( "C:/Windows/system.ini" ) );
    SW_EXPECT_FALSE( Internal::parseOverride( "Game/Test/Data/Welcome.xml" ) );
    SW_EXPECT_FALSE( Internal::parseOverride( "welcome.xml" ) );
    SW_EXPECT_LOG( "ModManifest.OverridesModContent" );
    SW_EXPECT_FALSE( Internal::parseOverride( "mods/other/data/x.xml" ) );
    SW_EXPECT_TRUE( Internal::parseOverride( "game/data/test/welcome.xml" ) );
}

// 같은 집합이면 넣은 순서와 상관없이 같은 순서 — 의존이 아래, 그다음 우선순위 · id.
SW_TEST_CASE( ModResolverTest, OrderIsDeterministic )
{
    using Internal  = ModManifestTestInternal;
    ModManifest top = Internal::makeManifest( "top", -10 );
    Internal::addDependency( top, "base", false );
    Internal::addDependency( top, "absent", true ); // 켜지 않은 선택 의존은 무시한다
    const ModManifest base  = Internal::makeManifest( "base", 50 );
    const ModManifest alpha = Internal::makeManifest( "alpha", 0 );
    const ModManifest beta  = Internal::makeManifest( "beta", 0 );

    SW_EXPECT_EQUAL( string( "alpha,beta,base,top" ), Internal::resolveIDs( { top, base, alpha, beta } ) );
    SW_EXPECT_EQUAL( string( "alpha,beta,base,top" ), Internal::resolveIDs( { beta, alpha, top, base } ) );
}

SW_TEST_CASE( ModResolverTest, RejectsBrokenSets )
{
    using Internal        = ModManifestTestInternal;
    ModManifest needsBase = Internal::makeManifest( "needs_base", 0 );
    Internal::addDependency( needsBase, "base", false );
    SW_EXPECT_LOG( "ModResolver.MissingDependency" );
    SW_EXPECT_EQUAL( string( "<rejected>" ), Internal::resolveIDs( { needsBase } ) );

    needsBase._listDependency[0]._minVersion = ModuleVersion{ 2, 0, 0 };
    SW_EXPECT_LOG( "ModResolver.DependencyTooOld" );
    SW_EXPECT_EQUAL( string( "<rejected>" ), Internal::resolveIDs( { needsBase, Internal::makeManifest( "base", 0 ) } ) );

    ModManifest first  = Internal::makeManifest( "first", 0 );
    ModManifest second = Internal::makeManifest( "second", 0 );
    Internal::addDependency( first, "second", false );
    Internal::addDependency( second, "first", false );
    SW_EXPECT_LOG( "ModResolver.DependencyCycle" );
    SW_EXPECT_EQUAL( string( "<rejected>" ), Internal::resolveIDs( { first, second } ) );

    ModManifest light = Internal::makeManifest( "light", 0 );
    light._listConflict.push_back( "dark" );
    SW_EXPECT_LOG( "ModResolver.Conflict" );
    SW_EXPECT_EQUAL( string( "<rejected>" ), Internal::resolveIDs( { light, Internal::makeManifest( "dark", 0 ) } ) );

    ModManifest future        = Internal::makeManifest( "future", 0 );
    future._minContentVersion = 3;
    SW_EXPECT_LOG( "ModResolver.ContentVersion" );
    SW_EXPECT_EQUAL( string( "<rejected>" ), Internal::resolveIDs( { future } ) );

    ModManifest engineSkin = Internal::makeManifest( "engine_skin", 0 );
    engineSkin._listOverride.push_back( "engine/shaders/core.hlsl" );
    SW_EXPECT_LOG( "ModResolver.OverrideNotAllowed" );
    SW_EXPECT_EQUAL( string( "<rejected>" ), Internal::resolveIDs( { engineSkin } ) );

    SW_EXPECT_LOG( "ModResolver.DuplicateID" );
    SW_EXPECT_EQUAL( string( "<rejected>" ), Internal::resolveIDs( { Internal::makeManifest( "twin", 0 ), Internal::makeManifest( "twin", 1 ) } ) );
    SW_EXPECT_LOG( "ModResolver.TooManyMods" );
    SW_EXPECT_EQUAL( string( "<rejected>" ), Internal::resolveIDs( { Internal::makeManifest( "m1", 0 ), Internal::makeManifest( "m2", 0 ), Internal::makeManifest( "m3", 0 ),
                                                                     Internal::makeManifest( "m4", 0 ), Internal::makeManifest( "m5", 0 ) } ) );
}

// 두 모드가 같은 기본 에셋을 덮어쓰면 우선순위 숫자의 우연으로 정하지 않는다 — 뒤 모드가 앞 모드에 의존할 때만 받는다.
SW_TEST_CASE( ModResolverTest, OverrideCollisionNeedsADependency )
{
    using Internal  = ModManifestTestInternal;
    ModManifest red = Internal::makeManifest( "red", 0 );
    red._listOverride.push_back( "game/data/test/welcome.xml" );
    ModManifest blue = Internal::makeManifest( "blue", 1 );
    blue._listOverride.push_back( "game/data/test/welcome.xml" );
    SW_EXPECT_LOG( "ModResolver.OverrideCollision" );
    SW_EXPECT_EQUAL( string( "<rejected>" ), Internal::resolveIDs( { red, blue } ) );

    Internal::addDependency( blue, "red", false );
    SW_EXPECT_EQUAL( string( "red,blue" ), Internal::resolveIDs( { blue, red } ) );
}

SW_TEST_CASE( ModSetDigestTest, SameSetSameHashAndEmptyChangesNothing )
{
    // 게임 인스턴스가 세션을 열 때의 길이다: 구성 해시(`ModSession::getContentConfigHash`)를 넷 세션 한 곳의 규칙으로 섞는다.
    const auto foldWireVersion = []( const ModSetDigest& digest )
    {
        NetSessionWireContent wireContent;
        wireContent._contentConfigHash = digest._configHash;
        return NetSessionSubsystemTestAccess::combineWireContent( 0x1234u, wireContent );
    };
    const ModSetDigest empty = ModSetDigest::make( {} );
    SW_EXPECT_EQUAL( uint64{ 0 }, empty._configHash );
    SW_EXPECT_EQUAL( 0x1234u, foldWireVersion( empty ) ); // 모드 없는 실행의 와이어 버전은 그대로다

    const ModSetDigest one   = ModSetDigest::make( {
        ModDigestEntry{ "lantern", ModuleVersion{ 1, 0, 0 }, ModManifestTestInternal::makeDigest( 0xABCD ) }
    } );
    const ModSetDigest again = ModSetDigest::make( {
        ModDigestEntry{ "lantern", ModuleVersion{ 1, 0, 0 }, ModManifestTestInternal::makeDigest( 0xABCD ) }
    } );
    const ModSetDigest other = ModSetDigest::make( {
        ModDigestEntry{ "lantern", ModuleVersion{ 1, 0, 0 }, ModManifestTestInternal::makeDigest( 0xABCE ) }
    } );
    SW_EXPECT_EQUAL( one._configHash, again._configHash );
    SW_EXPECT_TRUE( one._configHash != other._configHash ); // 같은 판의 다른 내용
    SW_EXPECT_TRUE( foldWireVersion( one ) != 0x1234u );
    SW_EXPECT_TRUE( foldWireVersion( one ) != foldWireVersion( other ) ); // 다른 구성의 클라이언트는 핸드셰이크에서 갈린다

    ModSetDigest parsed;
    SW_EXPECT_EQUAL( string( "lantern@1.0.0#000000000000000000000000000000000000000000000000000000000000abcd" ), one.toText() );
    SW_REQUIRE_TRUE( ModSetDigest::parseText( one.toText(), parsed ) );
    SW_EXPECT_EQUAL( one._configHash, parsed._configHash );
    SW_EXPECT_LOG( "ModSetDigest.BadText" );
    SW_EXPECT_FALSE( ModSetDigest::parseText( "../x@1.0.0#000000000000000000000000000000000000000000000000000000000000abcd", parsed ) );
    SW_EXPECT_LOG( "ModSetDigest.BadText" );
    SW_EXPECT_FALSE( ModSetDigest::parseText( "lantern@1.0.0#000000000000abcd", parsed ) ); // 예전 FNV-1a 64 글(16 자리)은 받지 않는다
}

// 세이브 머리의 구성 글은 바깥 입력이다 — 같은 id 가 둘이거나 항목이 상한을 넘으면 거절한다(허용 목록 읽기와 같은 기준).
SW_TEST_CASE( ModSetDigestTest, ForgedTextWithDuplicatesOrTooManyEntriesIsRefused )
{
    ModSetDigest parsed;
    SW_EXPECT_LOG( "ModSetDigest.DuplicateID" );
    SW_EXPECT_FALSE( ModSetDigest::parseText(
        "lantern@1.0.0#000000000000000000000000000000000000000000000000000000000000abcd;lantern@2.0.0#000000000000000000000000000000000000000000000000000000000000abcd", parsed ) );

    string many;
    for ( uint32 index = 0; index <= ModSetDigest::kMaxEntryCount; ++index )
    {
        many += many.empty() ? "m@1.0.0#000000000000000000000000000000000000000000000000000000000000abcd" : ";m@1.0.0#000000000000000000000000000000000000000000000000000000000000abcd";
    }
    SW_EXPECT_LOG( "ModSetDigest.TooManyEntries" );
    SW_EXPECT_FALSE( ModSetDigest::parseText( many, parsed ) );
    SW_EXPECT_TRUE( parsed._listEntry.empty() );
}

// 제거된 모드가 든 세이브는 읽지 않는다. 새로 켠 모드는 받는다.
SW_TEST_CASE( ModSetDigestTest, SaveWithRemovedModIsRejected )
{
    const ModSetDigest saved   = ModSetDigest::make( {
        ModDigestEntry{ "lantern", ModuleVersion{ 1, 0, 0 }, ModManifestTestInternal::makeDigest( 1 ) }
    } );
    const ModSetDigest none    = ModSetDigest::make( {} );
    const ModSetDigest more    = ModSetDigest::make( {
        ModDigestEntry{"lantern", ModuleVersion{ 1, 0, 0 }, ModManifestTestInternal::makeDigest( 2 )},
        ModDigestEntry{  "extra", ModuleVersion{ 1, 0, 0 }, ModManifestTestInternal::makeDigest( 3 )}
    } );
    const ModSetDigest updated = ModSetDigest::make( {
        ModDigestEntry{ "lantern", ModuleVersion{ 2, 0, 0 }, ModManifestTestInternal::makeDigest( 1 ) }
    } );
    SW_EXPECT_TRUE( none.validateSaveCompatible( none ) ); // 모드 없는 세이브 · 실행은 그대로다
    SW_EXPECT_TRUE( more.validateSaveCompatible( saved ) );
    SW_EXPECT_LOG( "ModSetDigest.SaveModMissing" );
    SW_EXPECT_TRUE( none.validateSaveCompatible( saved ) ); // 빠진 모드는 경고 뒤 불러온다(상용 대조 — ModSetDigest::validateSaveCompatible)
    SW_EXPECT_LOG( "ModSetDigest.SaveModVersion" );
    SW_EXPECT_FALSE( updated.validateSaveCompatible( saved ) );
}

SW_TEST_CASE( ModAllowListTest, AllowsOnlyListedContent )
{
    ModAllowList list;
    SW_REQUIRE_TRUE( ModAllowListTestAccess::parseXMLText( R"(<ModAllowList><Mod id="lantern" version="1.0.0" contentHash="000000000000000000000000000000000000000000000000000000000000abcd"/></ModAllowList>)", "test", list ) );
    SW_EXPECT_TRUE( list.validateDigest( ModSetDigest::make( {
        ModDigestEntry{ "lantern", ModuleVersion{ 1, 0, 0 }, ModManifestTestInternal::makeDigest( 0xABCD ) }
    } ) ) );
    SW_EXPECT_TRUE( list.validateDigest( ModSetDigest::make( {} ) ) );
    SW_EXPECT_LOG( "ModAllowList.Mismatch" );
    SW_EXPECT_FALSE( list.validateDigest( ModSetDigest::make( {
        ModDigestEntry{ "lantern", ModuleVersion{ 1, 0, 0 }, ModManifestTestInternal::makeDigest( 0xABCE ) }
    } ) ) );
    SW_EXPECT_LOG( "ModAllowList.NotAllowed" );
    SW_EXPECT_FALSE( list.validateDigest( ModSetDigest::make( {
        ModDigestEntry{ "cheat", ModuleVersion{ 1, 0, 0 }, ModManifestTestInternal::makeDigest( 0xABCD ) }
    } ) ) );
    SW_EXPECT_LOG( "ModAllowList.BadEntry" );
    SW_EXPECT_FALSE( ModAllowListTestAccess::parseXMLText( R"(<ModAllowList><Mod id="lantern" version="1.0.0" contentHash="abcd"/></ModAllowList>)", "test", list ) );
    SW_EXPECT_LOG( "XMLFields.UnknownField" ); // 운영자가 손으로 쓰는 파일이다 — 오타 속성이 조용히 지나가지 않는다
    SW_EXPECT_FALSE( ModAllowListTestAccess::parseXMLText( R"(<ModAllowList><Mod id="lantern" version="1.0.0" contentHash="000000000000000000000000000000000000000000000000000000000000abcd" conentHash="0"/></ModAllowList>)", "test", list ) );
    SW_EXPECT_LOG( "ModAllowList.DuplicateID" );
    SW_EXPECT_FALSE( ModAllowListTestAccess::parseXMLText(
        R"(<ModAllowList><Mod id="a" version="1.0.0" contentHash="000000000000000000000000000000000000000000000000000000000000abcd"/><Mod id="a" version="1.0.1" contentHash="000000000000000000000000000000000000000000000000000000000000abcd"/></ModAllowList>)",
        "test", list ) );
    SW_EXPECT_LOG( "ModAllowList.BadEntry" ); // 예전 FNV-1a 64 값(16 자리)은 받지 않는다 — 운영자가 SHA-256 으로 다시 적는다
    SW_EXPECT_FALSE( ModAllowListTestAccess::parseXMLText( R"(<ModAllowList><Mod id="lantern" version="1.0.0" contentHash="000000000000abcd"/></ModAllowList>)", "test", list ) );
}

SW_TEST_CASE( ModSupportSettingsTest, EveryLimitIsRequired )
{
    ModSupportSettings settings;
    SW_REQUIRE_TRUE( ModSupportSettings::parseXMLText(
        R"(<ModSupportSettings contentVersion="1" maxModCount="2" maxManifestBytes="100" maxPackBytes="5000000000" maxEntryCount="3" maxEntryBytes="4" maxUnpackedBytes="12" packBlockSize="65536"><Overridable prefix="game/data/test/"/></ModSupportSettings>)",
        "test", settings ) );
    SW_EXPECT_EQUAL( uint64{ 5000000000ull }, settings._maxPackBytes );
    SW_EXPECT_TRUE( settings.isOverridable( "game/data/test/welcome.xml" ) );
    SW_EXPECT_FALSE( settings.isOverridable( "game/test/database.xml" ) );
    SW_EXPECT_FALSE( settings.isOverridable( "game/test/tables/quests.xml" ) );
    // 파일 하나만 여는 줄 — 같은 폴더의 다른 표는 열리지 않는다
    SW_REQUIRE_TRUE( ModSupportSettings::parseXMLText(
        R"(<ModSupportSettings contentVersion="1" maxModCount="2" maxManifestBytes="100" maxPackBytes="5" maxEntryCount="3" maxEntryBytes="4" maxUnpackedBytes="12" packBlockSize="65536"><Overridable path="game/test/tables/quests.xml"/></ModSupportSettings>)",
        "test", settings ) );
    SW_EXPECT_TRUE( settings.isOverridable( "game/test/tables/quests.xml" ) );
    SW_EXPECT_FALSE( settings.isOverridable( "game/test/tables/quests.xml.bak" ) );
    SW_EXPECT_FALSE( settings.isOverridable( "game/test/tables/gamesettings.xml" ) );
    SW_EXPECT_LOG( "ModSupportSettings.BadPath" ); // 접두와 파일을 한 줄에 적었다
    SW_EXPECT_FALSE( ModSupportSettings::parseXMLText(
        R"(<ModSupportSettings contentVersion="1" maxModCount="1" maxManifestBytes="1" maxPackBytes="1" maxEntryCount="1" maxEntryBytes="1" maxUnpackedBytes="1" packBlockSize="65536"><Overridable prefix="game/data/test/" path="game/test/tables/quests.xml"/></ModSupportSettings>)",
        "test", settings ) );
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" ); // 한계는 리플렉션 필수 칸이다(XMLFields)
    SW_EXPECT_FALSE( ModSupportSettings::parseXMLText( R"(<ModSupportSettings contentVersion="1"/>)", "test", settings ) );
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" ); // 0 인 한계는 Min = 1 밖이다
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_FALSE( ModSupportSettings::parseXMLText(
        R"(<ModSupportSettings contentVersion="1" maxModCount="0" maxManifestBytes="1" maxPackBytes="1" maxEntryCount="1" maxEntryBytes="1" maxUnpackedBytes="1" packBlockSize="65536"/>)", "test", settings ) );
    SW_EXPECT_LOG( "ModSupportSettings.BadPrefix" );
    SW_EXPECT_FALSE( ModSupportSettings::parseXMLText(
        R"(<ModSupportSettings contentVersion="1" maxModCount="1" maxManifestBytes="1" maxPackBytes="1" maxEntryCount="1" maxEntryBytes="1" maxUnpackedBytes="1" packBlockSize="65536"><Overridable prefix="game/data/test"/></ModSupportSettings>)",
        "test", settings ) );
}

SW_TEST_FILE_END()
