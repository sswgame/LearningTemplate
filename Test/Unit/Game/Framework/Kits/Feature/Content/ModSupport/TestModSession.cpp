#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Gameplay/Behavior/FlagRegistry.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다
#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Codec/IAnimationCodec.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/Pack/PackManager.h"
#include "Engine/Data/Content/Pack/PackReader.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Data/Serialization/Reference/AssetMeta.h"
#include "Engine/Rendering/Graphics/Material/MaterialDef.h"
#include "Engine/Rendering/Graphics/Material/MaterialTagIndex.h"
#include "Engine/System/Config/Pack/PackStorageSettings.h"

#include "Game/Framework/Kits/Feature/Content/ModSupport/ModAllowList.h"
#include "Game/Framework/Kits/Feature/Content/ModSupport/ModPackBuilder.h"
#include "Game/Framework/Kits/Feature/Content/ModSupport/ModSession.h"
#include "Game/Framework/Kits/Feature/Content/ModSupport/ModSupportSettings.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestCatalog.h"

#include "Foundation/AsyncFile/IContentFileSource.h"
#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Unit/Engine/Animation/TestPlayable.h"
#include "Unit/Engine/Data/Content/AssetIndexTestAccess.h"
#include "Unit/Engine/Data/Content/Pack/PackTestUtil.h"
#include "Unit/Engine/Data/Content/ScopedAssetIndex.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Game/Framework/Runtime/Base/Flow/ContentPreparationTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestModSession )

// 모드 세션 — 엔진 팩 VFS 에 올리고 · 덮어쓰기가 낱개 파일 위에 서고 · 세션이 끝나면 내려간다. 바깥 폴더의 잘못된 모드는 하나도 올리지 않고 거절한다.
// 기본 에셋은 케이스 도메인(`testproject/…`, 붙인 디스크 도메인 — 낱개 파일을 먼저 읽는 자리)이다.

using namespace sw;

namespace
{
    /** @struct ModSessionTestAccess @brief `ModSession` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ModSessionTestAccess
    {
        static constexpr const utf8* kGetInstallFolder = "getInstallFolder";
        static constexpr const utf8* kMakeInstallFolder = "makeInstallFolder";

        static constexpr const utf8* kApply = "apply";

        static bool         apply( ModSession& self, const ContentPreparationKey& token, const ModSessionRequest& request, const ModSupportSettings& settings ) { return test::ReflectedMethod<bool( const ContentPreparationKey&, const ModSessionRequest&, const ModSupportSettings& )>::call( self, kApply, token, request, settings ); }
        static AbsolutePath getInstallFolder() { return test::ReflectedMethod<AbsolutePath()>::callStatic<ModSession>( kGetInstallFolder ); }
        static AbsolutePath getInstallFolder( const ProcessRoots& roots ) { return test::ReflectedMethod<AbsolutePath( const ProcessRoots& )>::callStatic<ModSession>( kMakeInstallFolder, roots ); }
    };

    struct ModSessionTestInternal
    {
        static constexpr const utf8* kBasePath = "testproject/data/welcome.xml";

        static ModSupportSettings makeSettings()
        {
            ModSupportSettings settings;
            settings._contentVersion        = 1;
            settings._maxModCount           = 4;
            settings._maxManifestBytes      = 4096;
            settings._maxPackBytes          = 1u << 20;
            settings._maxEntryCount         = 8;
            settings._maxEntryBytes         = 4096;
            settings._maxUnpackedBytes      = 8 * 4096;
            settings._packBlockSize         = kPackMinBlockSize;
            settings._listOverridablePrefix = { "testproject/data/" };
            return settings;
        }

        static PackStorageSettings makeStorage()
        {
            PackStorageSettings storage;
            storage._listStoredExtension = { ".dds" };
            return storage;
        }

        static bool writeText( const AbsolutePath& path, string_view text )
        {
            return FileUtil::writeFile( path, text ).has_value();
        }

        /** @brief 글 에셋과 그 GUID @p guidText 를 든 곁 `.meta` 를 씁니다. */
        static bool writeAsset( const AbsolutePath& path, string_view guidText, string_view text )
        {
            return writeText( path, text ) && AssetMeta::saveSidecar( path, *AssetGUID::tryParse( guidText ) );
        }

        /** @brief 설치 폴더에 매니페스트를 씁니다(덮어쓰기는 기본 에셋 하나). */
        static bool writeManifest( const AbsolutePath& installFolder, string_view id )
        {
            StringBuilder<constant::buffer::kMax512> text;
            text.appendFormat( R"(<Mod id="%#" version="1.0.0" minContentVersion="1" maxContentVersion="1" priority="0"><Override path="%#"/></Mod>)", id, kBasePath );
            return writeText( installFolder.join( id ).join( ModManifest::kFileName ), text.view() );
        }

        /** @brief 소스 모드 하나(새 에셋 하나 + 기본 에셋 덮어쓰기)를 씁니다. */
        static bool writeSourceMod( const AbsolutePath& installFolder, string_view id )
        {
            const AbsolutePath                       content = installFolder.join( id ).join( ModPackBuilder::kSourceFolderName );
            StringBuilder<constant::buffer::kMax256> dataFilePath;
            dataFilePath.appendFormat( "mods/%#/data/lamp.txt", id );
            return writeManifest( installFolder, id ) && writeText( content.join( dataFilePath.view() ), "lamp" ) &&
                   writeText( content.join( kBasePath ), "modded" );
        }

        static string read( string_view assetID )
        {
            string text;
            if ( AssetIO::readTextAsset( AssetID{ string{ assetID } }, text ) == false )
                text = string{ "<missing>" };
            return text;
        }

        static ModSessionRequest makeRequest( const AbsolutePath& root, vector<string> listID )
        {
            ModSessionRequest request;
            request._installFolder = root.join( "Mods" );
            request._buildFolder   = root.join( "Built" );
            request._listEnabledID = std::move( listID );
            return request;
        }
    };
} // namespace

SW_TEST_CASE( ModSessionTest, SourceModOverridesAndReleases )
{
    using Internal = ModSessionTestInternal;
    test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( Internal::writeText( domain.makeDiskPath( "data/welcome.xml" ), "base" ) );
    const AbsolutePath      root    = test::TestRunner::makeScratchPath( "ModRoot" );
    const ModSessionRequest request = Internal::makeRequest( root, { "lantern" } );
    SW_REQUIRE_TRUE( Internal::writeSourceMod( request._installFolder, "lantern" ) );

    AssetManager& assets = engine::EngineScopeUtil::getSubsystem<AssetManager>();
    {
        ModSession session( assets );
        SW_REQUIRE_TRUE( ModSessionTestAccess::apply( session, ContentPreparationTestAccess::getToken(), request, Internal::makeSettings() ) );
        SW_EXPECT_EQUAL( string( "modded" ), Internal::read( Internal::kBasePath ) ); // 패치 팩이 붙인 디스크 도메인의 낱개 파일 위에 선다
        SW_EXPECT_EQUAL( string( "lamp" ), Internal::read( "mods/lantern/data/lamp.txt" ) );
        SW_REQUIRE_EQUAL( size_t{ 1 }, session.getDigest()._listEntry.size() );
        SW_EXPECT_TRUE( session.getDigest()._configHash != 0 );

        SW_EXPECT_LOG( "ModSession.AppliedTwice" ); // 구성은 세션 시작 때 한 번 고정한다
        SW_EXPECT_FALSE( ModSessionTestAccess::apply( session, ContentPreparationTestAccess::getToken(), request, Internal::makeSettings() ) );
    }
    SW_EXPECT_FALSE( assets.getContentMount().getPackManager().hasPatchPacks() );
    SW_EXPECT_EQUAL( string( "base" ), Internal::read( Internal::kBasePath ) );
    SW_EXPECT_EQUAL( string( "<missing>" ), Internal::read( "mods/lantern/data/lamp.txt" ) );
}

/**
 * @brief [ModSessionTest] 덮어쓰는 파일이 기본 에셋의 `.meta` 를 함께 베껴 와도 모드가 켜진다
 * @details 옛 빌더는 덮어쓰기 파일의 정체성까지 팩 색인에 실어, 마운트 검사가 `mods/<id>/` 밖 줄(`ModSession.IndexOutsideMod`)로 모드 전체를 거절했다.
 */
SW_TEST_CASE( ModSessionTest, OverrideKeepingTheBaseMetaApplies )
{
    using Internal = ModSessionTestInternal;
    test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( Internal::writeAsset( domain.makeDiskPath( "data/welcome.xml" ), "5b0f3c1e2d6a4f7e9c8b1a2d3e4f5a6b", "base" ) );
    const AbsolutePath      root    = test::TestRunner::makeScratchPath( "ModGUIDRoot" );
    const ModSessionRequest request = Internal::makeRequest( root, { "lantern" } );
    SW_REQUIRE_TRUE( Internal::writeSourceMod( request._installFolder, "lantern" ) );
    const AbsolutePath content = request._installFolder.join( "lantern" ).join( ModPackBuilder::kSourceFolderName );
    SW_REQUIRE_TRUE( Internal::writeAsset( content.join( Internal::kBasePath ), "5b0f3c1e2d6a4f7e9c8b1a2d3e4f5a6b", "modded" ) );
    SW_REQUIRE_TRUE( Internal::writeAsset( content.join( "mods/lantern/data/flags.xml" ), "6c1a4d2f3e7b4a8f0d9c2b3e4f5a6b7c", R"(<Flags/>)" ) ); // 색인이 생기는 모드 자기 에셋

    ModSession session( engine::EngineScopeUtil::getSubsystem<AssetManager>() );
    SW_REQUIRE_TRUE( ModSessionTestAccess::apply( session, ContentPreparationTestAccess::getToken(), request, Internal::makeSettings() ) );
    SW_EXPECT_TRUE( StringUtil::contains( Internal::read( Internal::kBasePath ), "modded" ) );
}

/**
 * @brief [ModSessionTest] 모드 팩의 선언 표(`mods/<id>/data/tags.xml` · `flags.xml`)는 켜는 동안만 선언된다. 기본 팩이 이미 선언한 이름은 내려도 남는다
 */
SW_TEST_CASE( ModSessionTest, ModDeclarationTablesLastWhileApplied )
{
    using Internal = ModSessionTestInternal;
    test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( Internal::writeText( domain.makeDiskPath( "data/welcome.xml" ), "base" ) );
    const AbsolutePath      root    = test::TestRunner::makeScratchPath( "ModRoot" );
    const ModSessionRequest request = Internal::makeRequest( root, { "lantern" } );
    SW_REQUIRE_TRUE( Internal::writeSourceMod( request._installFolder, "lantern" ) );
    const AbsolutePath content = request._installFolder.join( "lantern" ).join( ModPackBuilder::kSourceFolderName );
    // 선언 표는 팩 매니페스트(`mods/<id>/<id>.pack.xml`)가 GUID 로 적은 것만 읽힌다(`DeclarationCatalogSubsystem::declarePack`) — 표의 `.meta` 와 매니페스트를 함께 쓴다
    SW_REQUIRE_TRUE( Internal::writeAsset( content.join( "mods/lantern/data/flags.xml" ), "3d222b2018984a0da9b8133581c56c1f",
                                          R"(<Flags><Flag name="modSessionTest.lit"/><Flag name="modSessionTest.shared"/></Flags>)" ) );
    SW_REQUIRE_TRUE( Internal::writeAsset( content.join( "mods/lantern/data/tags.xml" ), "40f758a563414b3a84b901ae4e14d56b", R"(<Tags><Tag name="ModSessionTest"><Tag name="Glow"/></Tag></Tags>)" ) );
    SW_REQUIRE_TRUE( Internal::writeText( content.join( "mods/lantern/lantern.pack.xml" ),
                                          R"(<ContentPack><Data asset="40f758a563414b3a84b901ae4e14d56b"/><Data asset="3d222b2018984a0da9b8133581c56c1f"/></ContentPack>)" ) );
    (void)test::TestRunner::declareTestFlag( "modSessionTest.shared" ); // 기본 팩이 선언한 이름의 자리

    {
        ModSession session( engine::EngineScopeUtil::getSubsystem<AssetManager>() );
        SW_REQUIRE_TRUE( ModSessionTestAccess::apply( session, ContentPreparationTestAccess::getToken(), request, Internal::makeSettings() ) );
        SW_EXPECT_TRUE( FlagRegistry::isDeclared( "modSessionTest.lit" ) );
        SW_EXPECT_TRUE( TagRegistry::find( "ModSessionTest.Glow" ).has_value() );
    }
    SW_EXPECT_FALSE( FlagRegistry::isDeclared( "modSessionTest.lit" ) );
    SW_EXPECT_FALSE( TagRegistry::find( "ModSessionTest.Glow" ).has_value() );
    SW_EXPECT_FALSE( TagRegistry::find( "ModSessionTest" ).has_value() );
    SW_EXPECT_TRUE( FlagRegistry::isDeclared( "modSessionTest.shared" ) );
}

// 같은 내용이면 소스 모드와 묶은 모드가 같은 구성 해시다 — 서버(묶은 팩)와 제작자(소스 폴더)가 대조된다.
SW_TEST_CASE( ModSessionTest, PackedModMatchesItsSourceHash )
{
    using Internal = ModSessionTestInternal;
    test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( Internal::writeText( domain.makeDiskPath( "data/welcome.xml" ), "base" ) );
    const AbsolutePath      root    = test::TestRunner::makeScratchPath( "ModRoot" );
    const ModSessionRequest request = Internal::makeRequest( root, { "lantern" } );
    const AbsolutePath      modDir  = request._installFolder.join( "lantern" );
    const AbsolutePath      source  = modDir.join( ModPackBuilder::kSourceFolderName );
    AssetManager&           assets  = engine::EngineScopeUtil::getSubsystem<AssetManager>();
    SW_REQUIRE_TRUE( Internal::writeSourceMod( request._installFolder, "lantern" ) );

    uint64 sourceHash = 0;
    {
        ModSession session( assets );
        SW_REQUIRE_TRUE( ModSessionTestAccess::apply( session, ContentPreparationTestAccess::getToken(), request, Internal::makeSettings() ) );
        sourceHash = session.getDigest()._configHash;
    }
    SW_REQUIRE_TRUE( ModPackBuilder::buildFromFolder( source, modDir.join( ModPackBuilder::kPackFileName ), Internal::makeSettings(), Internal::makeStorage() ) );
    SW_REQUIRE_TRUE( FileUtil::removeFolder( source ).has_value() );

    ModAllowList allowList;
    {
        ModSession session( assets );
        SW_REQUIRE_TRUE( ModSessionTestAccess::apply( session, ContentPreparationTestAccess::getToken(), request, Internal::makeSettings() ) );
        SW_EXPECT_EQUAL( sourceHash, session.getDigest()._configHash );
        SW_EXPECT_EQUAL( string( "modded" ), Internal::read( Internal::kBasePath ) );
        allowList._listEntry = session.getDigest()._listEntry; // 운영자가 이 내용을 허락한다
    }
    // 내용 요약은 팩 파일 1 MiB 조각마다의 SHA-256 을 이어 다시 SHA-256 한 값이다(이 팩은 조각 하나다). 운영자가 서버 밖에서 같은 값을 셀 수 있다.
    INetSecurityProvider* const pProvider = GameInstanceSubsystem::findSubsystem<INetSecurityProvider>();
    SW_REQUIRE_NOT_NULL( pProvider );
    vector<uint8> packBytes;
    SW_REQUIRE_TRUE( FileUtil::readFile( modDir.join( ModPackBuilder::kPackFileName ), packBytes ).has_value() );
    PackDigest chunkDigest;
    PackDigest expectedDigest;
    SW_REQUIRE_TRUE( pProvider->tryComputeSHA256( packBytes.data(), static_cast<int32>( packBytes.size() ), chunkDigest._arrByte ) );
    SW_REQUIRE_TRUE( pProvider->tryComputeSHA256( chunkDigest._arrByte, static_cast<int32>( kPackDigestSize ), expectedDigest._arrByte ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, allowList._listEntry.size() );
    SW_EXPECT_TRUE( allowList._listEntry[0]._contentHash == expectedDigest );

    // 서버: 허용 목록과 다른 내용은 올리지 않는다.
    allowList._listEntry[0]._contentHash._arrByte[0] ^= 1u;
    ModSessionRequest serverRequest = request;
    serverRequest._pAllowList       = &allowList;
    ModSession server( assets );
    SW_EXPECT_LOG( "ModAllowList.Mismatch" );
    SW_EXPECT_FALSE( ModSessionTestAccess::apply( server, ContentPreparationTestAccess::getToken(), serverRequest, Internal::makeSettings() ) );
    SW_EXPECT_FALSE( assets.getContentMount().getPackManager().hasPatchPacks() );
    SW_EXPECT_EQUAL( string( "base" ), Internal::read( Internal::kBasePath ) );
}

/**
 * @brief [ModSessionTest] 전용 서버는 허용 목록 없이 모드를 올리지 않는다. 목록 파일이 없으면 읽기부터 진다.
 * @details 음성 대조: `apply` 가 전용 서버의 빈 목록을 "목록 없음 = 모두 허락" 으로 지나가면 첫 적용이 붙어 진다.
 */
SW_TEST_CASE( ModSessionTest, DedicatedServerRequiresAnAllowList )
{
    using Internal = ModSessionTestInternal;
    test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( Internal::writeText( domain.makeDiskPath( "data/welcome.xml" ), "base" ) );
    const AbsolutePath root    = test::TestRunner::makeScratchPath( "ModServerRoot" );
    ModSessionRequest  request = Internal::makeRequest( root, { "lantern" } );
    SW_REQUIRE_TRUE( Internal::writeSourceMod( request._installFolder, "lantern" ) );
    request._role = ModSessionRole::DedicatedServer;

    AssetManager& assets = engine::EngineScopeUtil::getSubsystem<AssetManager>();
    ModSession    session( assets );
    SW_EXPECT_LOG( "ModSession.NoAllowList" );
    SW_EXPECT_FALSE( ModSessionTestAccess::apply( session, ContentPreparationTestAccess::getToken(), request, Internal::makeSettings() ) );
    SW_EXPECT_FALSE( assets.getContentMount().getPackManager().hasPatchPacks() );
    SW_EXPECT_EQUAL( string( "base" ), Internal::read( Internal::kBasePath ) );

    ModAllowList allowList;
    SW_EXPECT_LOG( "ModAllowList.Missing" );
    SW_EXPECT_FALSE( ModAllowList::loadFile( request._installFolder.join( ModAllowList::kFileName ), allowList ) );
}

// 설치 폴더는 바깥 입력이다 — 경로 탈출 id · 없는 모드 · 모양이 둘인 모드 · 밝히지 않은 항목 · 경로 탈출 항목 · 한계를 넘는 팩은 하나도 올리지 않는다.
SW_TEST_CASE( ModSessionTest, RejectsUntrustedFolders )
{
    using Internal = ModSessionTestInternal;
    test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( Internal::writeText( domain.makeDiskPath( "data/welcome.xml" ), "base" ) );
    const AbsolutePath root     = test::TestRunner::makeScratchPath( "ModRoot" );
    AssetManager&      assets   = engine::EngineScopeUtil::getSubsystem<AssetManager>();
    const auto         tryApply = [&assets, &root]( vector<string> listID )
    {
        ModSession session( assets );
        const bool bApplied = ModSessionTestAccess::apply( session, ContentPreparationTestAccess::getToken(), ModSessionTestInternal::makeRequest( root, std::move( listID ) ), ModSessionTestInternal::makeSettings() );
        return bApplied || assets.getContentMount().getPackManager().hasPatchPacks(); // 실패한 적용은 아무것도 남기지 않는다
    };
    const AbsolutePath installFolder = Internal::makeRequest( root, {} )._installFolder;

    SW_EXPECT_LOG( "ModSession.BadID" );
    SW_EXPECT_FALSE( tryApply( { "../outside" } ) );
    SW_EXPECT_LOG( "ModSession.MissingMod" );
    SW_EXPECT_FALSE( tryApply( { "absent" } ) );

    // 묶은 팩과 소스 폴더가 함께 있으면 어느 쪽이 켜졌는지 모른다.
    SW_REQUIRE_TRUE( Internal::writeSourceMod( installFolder, "both" ) );
    SW_REQUIRE_TRUE( Internal::writeText( installFolder.join( "both" ).join( ModPackBuilder::kPackFileName ), "not a pack" ) );
    SW_EXPECT_LOG( "ModSession.PackShape" );
    SW_EXPECT_FALSE( tryApply( { "both" } ) );

    // 밝히지 않은 기본 에셋을 덮어쓰는 항목.
    const auto writePack = [&installFolder]( string_view id, const vector<pair<string, string>>& listEntry )
    {
        return ModSessionTestInternal::writeManifest( installFolder, id ) &&
               PackTestUtil::writeTextPack( installFolder.join( id ).join( ModPackBuilder::kPackFileName ), "", listEntry );
    };
    SW_REQUIRE_TRUE( writePack( "sneaky", {
                                              {         Internal::kBasePath, "modded"},
                                              {"testproject/data/other.xml", "hijack"}
    } ) );
    SW_EXPECT_LOG( "ModSession.UndeclaredEntry" );
    SW_EXPECT_FALSE( tryApply( { "sneaky" } ) );

    // 밝힌 덮어쓰기가 팩에 없다.
    SW_REQUIRE_TRUE( writePack( "hollow", {
                                              { "mods/hollow/data/a.txt", "a" }
    } ) );
    SW_EXPECT_LOG( "ModSession.OverrideNotInPack" );
    SW_EXPECT_FALSE( tryApply( { "hollow" } ) );

    // 항목 수 한계(8)를 넘는 팩.
    vector<pair<string, string>> listMany{
        { Internal::kBasePath, "modded" }
    };
    for ( int32 index = 0; index < 9; ++index )
    {
        StringBuilder<constant::buffer::kMax256> textBuilder;
        textBuilder.appendFormat( "mods/crowd/data/%#.txt", index );
        listMany.emplace_back( textBuilder.toString(), "x" );
    }
    SW_REQUIRE_TRUE( writePack( "crowd", listMany ) );
    SW_EXPECT_LOG( "ModSession.TooManyEntries" );
    SW_EXPECT_FALSE( tryApply( { "crowd" } ) );

    // 매니페스트 id 와 폴더 이름이 다르다(다른 모드를 흉내 낸다).
    SW_REQUIRE_TRUE( Internal::writeManifest( installFolder, "real" ) );
    SW_REQUIRE_TRUE( FileUtil::ensureFolderExists( installFolder.join( "fake" ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::copyFile( installFolder.join( "real" ).join( ModManifest::kFileName ),
                                         installFolder.join( "fake" ).join( ModManifest::kFileName ) )
                         .has_value() );
    SW_EXPECT_LOG( "ModSession.IDMismatch" );
    SW_EXPECT_FALSE( tryApply( { "fake" } ) );

    SW_EXPECT_EQUAL( string( "base" ), Internal::read( Internal::kBasePath ) );
}

// 항목마다 한계 안이어도 풀린 크기의 합이 한계를 넘는 팩은 올리지 않는다(항목 수 × 항목 한계만 보면 수십 GB 를 받는다).
SW_TEST_CASE( ModSessionTest, RejectsPackWhoseUnpackedSumIsTooLarge )
{
    using Internal = ModSessionTestInternal;
    test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( Internal::writeText( domain.makeDiskPath( "data/welcome.xml" ), "base" ) );
    const AbsolutePath      root          = test::TestRunner::makeScratchPath( "ModUnpackedRoot" );
    const ModSessionRequest request       = Internal::makeRequest( root, { "bulky" } );
    const string            bulk( 3000, 'x' );
    SW_REQUIRE_TRUE( Internal::writeManifest( request._installFolder, "bulky" ) );
    SW_REQUIRE_TRUE( PackTestUtil::writeTextPack( request._installFolder.join( "bulky" ).join( ModPackBuilder::kPackFileName ), "",
                                                  {
                                                      { Internal::kBasePath, "modded" },
                                                      { "mods/bulky/data/a.txt", bulk },
                                                      { "mods/bulky/data/b.txt", bulk },
    } ) );
    ModSupportSettings settings = Internal::makeSettings();
    settings._maxUnpackedBytes  = 4096; // 항목 셋은 저마다 한계(4096) 안이고 합은 6006 바이트다

    AssetManager& assets = engine::EngineScopeUtil::getSubsystem<AssetManager>();
    ModSession    session( assets );
    SW_EXPECT_LOG( "ModSession.PackUnpackedTooLarge" );
    SW_EXPECT_FALSE( ModSessionTestAccess::apply( session, ContentPreparationTestAccess::getToken(), request, settings ) );
    SW_EXPECT_FALSE( assets.getContentMount().getPackManager().hasPatchPacks() );
    SW_EXPECT_EQUAL( string( "base" ), Internal::read( Internal::kBasePath ) );
}

/**
 * @brief [ModSessionTest] 결함: 모드 팩의 클립이 ACL 블롭을 실으면 읽기가 머리 · 해시까지만 보았다. ACL 디코더는 블롭 안의 오프셋을 믿고 읽어, 해시를 다시 맞춘 꾸민 블롭이 버퍼 밖을 읽게 한다.
 *        모드 팩의 클립은 엔진이 바이트 수까지 검사하는 원본 코덱의 것만 받는다
 * @details 같은 원본 표본을 두 코덱으로 압축한 클립을 실은 모드 둘을 견준다. 변이: 클립 검사를 빼면 ACL 클립을 실은 모드가 켜진다.
 */
SW_TEST_CASE( ModSessionTest, RefusesClipsOfACodecThatTrustsItsBlob )
{
    using Internal = ModSessionTestInternal;
    test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( Internal::writeText( domain.makeDiskPath( "data/welcome.xml" ), "base" ) );
    const AnimationRawClip rawClip = test::PlayableTestUtil::makeChainRawClip( test::PlayableTestUtil::makeChainSkeleton( 2u ), 8u, 30.0f, 0.5f );
    // 소스 모드 @p id 에 코덱 @p pCodecName 으로 압축한 클립 하나를 더 씁니다.
    const auto writeClipMod = [&rawClip]( const AbsolutePath& installFolder, string_view id, const utf8* pCodecName )
    {
        const IAnimationCodec* pCodec = IAnimationCodec::getEntries().findByName( pCodecName );
        AnimationClip          clip;
        if ( pCodec == nullptr || clip.compressFrom( rawClip, *pCodec, AnimationCodecSettings{}, nullptr ) == false )
            return false;
        StringBuilder<constant::buffer::kMax256> clipPath;
        clipPath.appendFormat( "mods/%#/animation/wave.animclip", id );
        return Internal::writeSourceMod( installFolder, id ) && clip.saveToFile( installFolder.join( id ).join( ModPackBuilder::kSourceFolderName ).join( clipPath.view() ) );
    };
    const AbsolutePath root   = test::TestRunner::makeScratchPath( "ModClipRoot" );
    AssetManager&      assets = engine::EngineScopeUtil::getSubsystem<AssetManager>();
    {
        const ModSessionRequest checkedRequest = Internal::makeRequest( root, { "rawclips" } );
        SW_REQUIRE_TRUE( writeClipMod( checkedRequest._installFolder, "rawclips", "raw" ) );
        ModSession checkedSession( assets );
        SW_EXPECT_TRUE( ModSessionTestAccess::apply( checkedSession, ContentPreparationTestAccess::getToken(), checkedRequest, Internal::makeSettings() ) ); // 대조: 원본 코덱의 클립은 받는다
    }
    const ModSessionRequest request = Internal::makeRequest( root, { "aclclips" } );
    SW_REQUIRE_TRUE( writeClipMod( request._installFolder, "aclclips", "acl" ) );
    ModSession session( assets );
    SW_EXPECT_LOG( "ModSession.ClipCodecRefused" );
    SW_EXPECT_FALSE( ModSessionTestAccess::apply( session, ContentPreparationTestAccess::getToken(), request, Internal::makeSettings() ) );
    SW_EXPECT_FALSE( assets.getContentMount().getPackManager().hasPatchPacks() );
}

// 층을 밝힌 모드는 엔진 덮어쓰기 층 끝에 자기 층 뿌리를 더하고, 기본 표는 원본을 부모로 항목이 더해져 읽힌다. 세션이 끝나면 층 목록이 앞 값으로 돌아간다.
// 층 폴더에 밝히지 않은 파일이 있으면(정책을 지나지 않고 기본 에셋을 바꾼다) 하나도 올리지 않는다.
SW_TEST_CASE( ModSessionTest, LayerModAddsEntriesAndReleases )
{
    using Internal = ModSessionTestInternal;
    test::ScopedScratchDomain domain;
    const string              basePath = "testproject/data/quests.xml";
    SW_REQUIRE_TRUE( Internal::writeText( domain.makeDiskPath( "data/quests.xml" ),
                                          R"(<QuestCatalog><Quest id="base_quest"><Stage id="done" complete="true"/></Quest></QuestCatalog>)" ) );
    const AbsolutePath                       root    = test::TestRunner::makeScratchPath( "ModRoot" );
    const ModSessionRequest                  request = Internal::makeRequest( root, { "tide" } );
    const AbsolutePath                       modDir  = request._installFolder.join( "tide" );
    const AbsolutePath                       content = modDir.join( ModPackBuilder::kSourceFolderName );
    const AbsolutePath                       layerFile     = content.join( ModManifest::makeLayerRoot( "tide" ) ).join( basePath );
    const vector<string>                     listLayerBase = engine::EngineScopeUtil::getSubsystem<AssetComposition>().getLayers();
    StringBuilder<constant::buffer::kMax512> manifestText;
    manifestText.appendFormat( R"(<Mod id="tide" version="1.0.0" minContentVersion="1" maxContentVersion="1" priority="0"><Layer path="%#"/></Mod>)", basePath );
    SW_REQUIRE_TRUE( Internal::writeText( modDir.join( ModManifest::kFileName ), manifestText.view() ) );
    StringBuilder<constant::buffer::kMax512> layerText;
    layerText.appendFormat( R"(<QuestCatalog _base="%#"><Quest id="tide_quest"><Stage id="done" complete="true"/></Quest></QuestCatalog>)", basePath );
    SW_REQUIRE_TRUE( Internal::writeText( layerFile, layerText.view() ) );

    AssetManager& assets = engine::EngineScopeUtil::getSubsystem<AssetManager>();
    {
        ModSession session( assets );
        SW_REQUIRE_TRUE( ModSessionTestAccess::apply( session, ContentPreparationTestAccess::getToken(), request, Internal::makeSettings() ) );
        vector<string> listExpected = listLayerBase;
        listExpected.push_back( "mods/tide/layer" );
        SW_EXPECT_TRUE( engine::EngineScopeUtil::getSubsystem<AssetComposition>().getLayers() == listExpected );
        const shared_ptr<const QuestCatalog> pQuests = SharedAssetCache<QuestCatalog>::load( basePath ).snapshot();
        SW_REQUIRE_TRUE( pQuests != nullptr );
        SW_EXPECT_TRUE( pQuests->find( hashed_string( "base_quest" ) ) != nullptr ); // 원본 항목은 그대로
        SW_EXPECT_TRUE( pQuests->find( hashed_string( "tide_quest" ) ) != nullptr ); // 층이 더한 항목
    }
    SW_EXPECT_TRUE( engine::EngineScopeUtil::getSubsystem<AssetComposition>().getLayers() == listLayerBase );
    SW_EXPECT_FALSE( assets.getContentMount().getPackManager().hasPatchPacks() );

    // 밝히지 않은 층 파일.
    SW_REQUIRE_TRUE( Internal::writeText( content.join( ModManifest::makeLayerRoot( "tide" ) ).join( "testproject/data/welcome.xml" ), "sneaky" ) );
    SW_REQUIRE_TRUE( Internal::writeText( domain.makeDiskPath( "data/welcome.xml" ), "base" ) );
    ModSession sneaky( assets );
    SW_EXPECT_LOG( "ModSession.UndeclaredLayer" );
    SW_EXPECT_FALSE( ModSessionTestAccess::apply( sneaky, ContentPreparationTestAccess::getToken(), request, Internal::makeSettings() ) );
    SW_EXPECT_TRUE( engine::EngineScopeUtil::getSubsystem<AssetComposition>().getLayers() == listLayerBase );
    SW_EXPECT_FALSE( assets.getContentMount().getPackManager().hasPatchPacks() );
}

// 켤 모드가 없으면 아무것도 하지 않는다 — 모드 없는 실행은 이 키트가 있어도 그대로다.
SW_TEST_CASE( ModSessionTest, NoModsChangesNothing )
{
    AssetManager& assets = engine::EngineScopeUtil::getSubsystem<AssetManager>();
    ModSession    session( assets );
    SW_EXPECT_TRUE( ModSessionTestAccess::apply( session, ContentPreparationTestAccess::getToken(), ModSessionTestInternal::makeRequest( test::TestRunner::makeScratchPath( "ModRoot" ), {} ), ModSessionTestInternal::makeSettings() ) );
    SW_EXPECT_EQUAL( uint64{ 0 }, session.getDigest()._configHash );
    SW_EXPECT_FALSE( assets.getContentMount().getPackManager().hasPatchPacks() );
}

/**
 * @brief [ModSessionTest] 모드가 새로 더한 에셋도 GUID 참조로 풀린다 — 모드 팩이 자기 색인(`assetindex.xml`)을 싣고, 세션이 런타임 색인에 합쳤다가 풀면 걷는다
 */
SW_TEST_CASE( ModSessionTest, ModAssetsResolveByGUIDWhileApplied )
{
    using Internal = ModSessionTestInternal;
    test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( Internal::writeText( domain.makeDiskPath( "data/welcome.xml" ), "base" ) );
    const AbsolutePath      root    = test::TestRunner::makeScratchPath( "ModIndexRoot" );
    const ModSessionRequest request = Internal::makeRequest( root, { "lantern" } );
    const AbsolutePath      source  = request._installFolder.join( "lantern" ).join( ModPackBuilder::kSourceFolderName );
    SW_REQUIRE_TRUE( Internal::writeSourceMod( request._installFolder, "lantern" ) );
    SW_REQUIRE_TRUE( Internal::writeAsset( source.join( "mods/lantern/data/lamp.xml" ), "0000000000000000000000000000c0de", R"(<Lamp/>)" ) );
    const AssetGUID guid = *AssetGUID::tryParse( "0000000000000000000000000000c0de" );

    AssetManager& assets = engine::EngineScopeUtil::getSubsystem<AssetManager>();
    {
        ModSession session( assets );
        SW_REQUIRE_TRUE( ModSessionTestAccess::apply( session, ContentPreparationTestAccess::getToken(), request, Internal::makeSettings() ) );
        SW_EXPECT_EQUAL( string( "mods/lantern/data/lamp.xml" ), AssetIndex::resolve( guid ).value_or( string{} ) );
    }
    SW_EXPECT_FALSE( AssetIndex::resolve( guid ).has_value() );
}

/**
 * @brief [ModSessionTest] 모드 팩 색인이 이미 풀리는 GUID(기본 에셋)를 자기 파일로 돌리면 적용을 거절한다 — 덮어쓰기는 밝힌 `<Override>` 로만 한다
 */
SW_TEST_CASE( ModSessionTest, ModIndexCannotRedirectAKnownGUID )
{
    using Internal = ModSessionTestInternal;
    SW_EXPECT_LOG( "ModSession.IndexRedirectsAsset" );
    test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( Internal::writeText( domain.makeDiskPath( "data/welcome.xml" ), "base" ) );
    const AbsolutePath      root    = test::TestRunner::makeScratchPath( "ModIndexRedirectRoot" );
    const ModSessionRequest request = Internal::makeRequest( root, { "lantern" } );
    const AbsolutePath      source  = request._installFolder.join( "lantern" ).join( ModPackBuilder::kSourceFolderName );
    SW_REQUIRE_TRUE( Internal::writeSourceMod( request._installFolder, "lantern" ) );
    SW_REQUIRE_TRUE( Internal::writeAsset( source.join( "mods/lantern/data/lamp.xml" ), "0000000000000000000000000000beef", R"(<Lamp/>)" ) );
    const AssetGUID guid = *AssetGUID::tryParse( "0000000000000000000000000000beef" );

    AssetManager& assets = engine::EngineScopeUtil::getSubsystem<AssetManager>();
    // 같은 GUID 가 이미 기본 에셋으로 풀리게 둔다 — 프로세스 표에 한 줄을 더해 걸고, 끝에 원래 표로 되돌린다.
    const test::ScopedAssetIndex index;
    AssetIndex                   withBase = AssetIndexTestAccess::install( AssetIndex{} );
    AssetIndexTestAccess::assign( withBase, guid, "data/welcome.xml" );
    (void)AssetIndexTestAccess::install( std::move( withBase ) );
    ModSession session( assets );
    SW_EXPECT_FALSE( ModSessionTestAccess::apply( session, ContentPreparationTestAccess::getToken(), request, Internal::makeSettings() ) );
}

/**
 * @brief [ModSessionTest] 켠 두 모드가 같은 GUID 를 차지하면 적용을 거절한다. 검사는 마운트 전이라 기본 색인만으로는 서로를 보지 못한다
 * @details 음성 대조: 팩마다 따로 기본 색인과만 견주면 두 팩이 모두 지나가 적용이 붙고, 다시 지은 색인에서 뒤 팩이 그 GUID 를 말없이 가져간다.
 */
SW_TEST_CASE( ModSessionTest, TwoModsCannotClaimOneGUID )
{
    using Internal = ModSessionTestInternal;
    test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( Internal::writeText( domain.makeDiskPath( "data/welcome.xml" ), "base" ) );
    const AbsolutePath      root    = test::TestRunner::makeScratchPath( "ModGUIDClaimRoot" );
    const ModSessionRequest request = Internal::makeRequest( root, { "lantern", "torch" } );
    const AbsolutePath      torch   = request._installFolder.join( "torch" );
    SW_REQUIRE_TRUE( Internal::writeSourceMod( request._installFolder, "lantern" ) );
    SW_REQUIRE_TRUE( Internal::writeText( torch.join( ModManifest::kFileName ), R"(<Mod id="torch" version="1.0.0" minContentVersion="1" maxContentVersion="1" priority="1"/>)" ) );
    const string_view assetText = R"(<Lamp/>)";
    SW_REQUIRE_TRUE( Internal::writeAsset( request._installFolder.join( "lantern" ).join( ModPackBuilder::kSourceFolderName ).join( "mods/lantern/data/lamp.xml" ), "0000000000000000000000000000c1a1", assetText ) );
    SW_REQUIRE_TRUE( Internal::writeAsset( torch.join( ModPackBuilder::kSourceFolderName ).join( "mods/torch/data/lamp.xml" ), "0000000000000000000000000000c1a1", assetText ) );

    AssetManager& assets = engine::EngineScopeUtil::getSubsystem<AssetManager>();
    ModSession    session( assets );
    SW_EXPECT_LOG( "ModSession.GUIDClaimedTwice" );
    SW_EXPECT_FALSE( ModSessionTestAccess::apply( session, ContentPreparationTestAccess::getToken(), request, Internal::makeSettings() ) );
    SW_EXPECT_FALSE( assets.getContentMount().getPackManager().hasPatchPacks() );
    SW_EXPECT_FALSE( AssetIndex::resolve( *AssetGUID::tryParse( "0000000000000000000000000000c1a1" ) ).has_value() );
}

/**
 * @brief [ModSessionTest] 모드 머티리얼은 모드 팩의 `materialindex.xml` 로 실려, 적용하는 동안 태그 질의(`MaterialTagIndex::loadMounted`)에 든다. 풀면 빠진다
 * @details 음성 대조: 빌더가 색인을 싣지 않거나 `loadMounted` 가 패치 팩 층을 쌓지 않으면 첫 개수 단언이 진다. 세션이 색인 항목을 밝히지 않은 항목으로 거절하면 적용이 진다.
 */
SW_TEST_CASE( ModSessionTest, ModMaterialsJoinTheTagIndexWhileApplied )
{
    using Internal = ModSessionTestInternal;
    test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( Internal::writeText( domain.makeDiskPath( "data/welcome.xml" ), "base" ) );
    const AbsolutePath      root    = test::TestRunner::makeScratchPath( "ModMaterialIndexRoot" );
    const ModSessionRequest request = Internal::makeRequest( root, { "lantern" } );
    const AbsolutePath      source  = request._installFolder.join( "lantern" ).join( ModPackBuilder::kSourceFolderName );
    SW_REQUIRE_TRUE( Internal::writeSourceMod( request._installFolder, "lantern" ) );
    SW_REQUIRE_TRUE( Internal::writeAsset( source.join( "mods/lantern/materials/glow.material" ), "0000000000000000000000000000c0ff", R"(
<MaterialDef formatVersion="0" name="Glow" shaderPath="engine/shaders/surface/pbr_lit.hlsl" surfaceModel="Lit" alphaMode="Opaque">
 <_permutations quality="High" shaderLOD="300" usage="StaticMesh">
  <_staticSwitches>
   <item name="Glow" keyword="MATERIAL_GLOW" bEnabled="1" bShaderFeature="1"/>
  </_staticSwitches>
 </_permutations>
</MaterialDef>
)" ) );
    const string reference = AssetIndex::makeReferenceText( *AssetGUID::tryParse( "0000000000000000000000000000c0ff" ) );

    AssetManager& assets = engine::EngineScopeUtil::getSubsystem<AssetManager>();
    {
        ModSession session( assets );
        SW_REQUIRE_TRUE( ModSessionTestAccess::apply( session, ContentPreparationTestAccess::getToken(), request, Internal::makeSettings() ) );
        const expected<MaterialTagIndex> index = MaterialTagIndex::loadMounted( {} ); // 도메인 없이 — 모드 팩 층만
        SW_REQUIRE_TRUE( index.has_value() );
        const vector<string> listGlow = index->findByKeyword( "MATERIAL_GLOW" );
        SW_REQUIRE_EQUAL( size_t{ 1 }, listGlow.size() );
        SW_EXPECT_TRUE( listGlow[0] == reference );
    }
    const expected<MaterialTagIndex> released = MaterialTagIndex::loadMounted( {} );
    SW_REQUIRE_TRUE( released.has_value() );
    SW_EXPECT_TRUE( released->findByKeyword( "MATERIAL_GLOW" ).empty() );
}

// 모드 팩도 배포 팩과 같은 저장 방식 규칙(PackEntryStorageRule)을 쓴다 — 범위로 읽는 텍스처(.dds)는 Stored, 글은 블록 압축이다.
// 변이: 빌더가 저장 방식을 Blocks 로 고정하면(예전 길) 첫 단언이 진다.
SW_TEST_CASE( ModSessionTest, ModPackStoresTexturesUncompressed )
{
    using Internal                 = ModSessionTestInternal;
    const AbsolutePath root        = test::TestRunner::makeScratchPath( "ModPackStorage" );
    const AbsolutePath source      = root.join( ModPackBuilder::kSourceFolderName );
    const AbsolutePath packPath    = root.join( ModPackBuilder::kPackFileName );
    const string       texturePath = "mods/stone/textures/stone.dds";
    const string       dataPath    = "mods/stone/data/stone.txt";
    SW_REQUIRE_TRUE( Internal::writeText( source.join( texturePath ), "not really a dds - bytes only" ) );
    SW_REQUIRE_TRUE( Internal::writeText( source.join( dataPath ), "stone" ) );
    SW_REQUIRE_TRUE( ModPackBuilder::buildFromFolder( source, packPath, Internal::makeSettings(), Internal::makeStorage() ) );

    PackReader reader;
    SW_REQUIRE_TRUE( reader.open( DiskContentFileSource{}, packPath ) );
    PackReader::FileEntry texture;
    PackReader::FileEntry data;
    SW_REQUIRE_TRUE( reader.tryGetFileEntry( texturePath, texture ) );
    SW_REQUIRE_TRUE( reader.tryGetFileEntry( dataPath, data ) );
    SW_EXPECT_TRUE( texture._storage == PackEntryStorage::Stored );
    SW_EXPECT_TRUE( data._storage == PackEntryStorage::Blocks );
    reader.close();
    SW_EXPECT_TRUE( FileUtil::removeFolder( root ).has_value() );
}

// 설치 폴더 판정은 ProcessRoots 의 소스 트리 판정 하나로 갈린다: 패키지 · Android 는 실행 파일 옆 `Mods`, 저장소는 `Test/Mods`(사용자 결정 ffdb3912e4).
SW_TEST_CASE( ModSessionTest, InstallFolderFollowsSourceTree )
{
    ProcessRoots roots = ProcessRoots::get();
    roots._bSourceTree = 0;
    SW_EXPECT_EQUAL( roots._binary.join( "Mods" ).str(), ModSessionTestAccess::getInstallFolder( roots ).str() );
    roots._bSourceTree = 1;
    SW_EXPECT_EQUAL( roots._project.join( "Test/Mods" ).str(), ModSessionTestAccess::getInstallFolder( roots ).str() );
}

// 저장소의 시연 모드는 `Test/Mods` 에 있고 맨 위 `Mods/` 는 없다. 시연 모드를 리소스처럼 맨 위로 다시 옮기면(db5d2c4f57) 여기서 멈춘다.
SW_TEST_CASE( ModSessionTest, InstallFolderHoldsDemoModsInSourceTree )
{
    const ProcessRoots& roots = ProcessRoots::get();
    SW_REQUIRE_TRUE( roots._bSourceTree );
    const AbsolutePath installFolder = ModSessionTestAccess::getInstallFolder();
    SW_EXPECT_TRUE( FileUtil::isRegularFile( installFolder.join( "demo_lantern" ).join( ModManifest::kFileName ) ) );
    SW_EXPECT_TRUE( FileUtil::isRegularFile( installFolder.join( "velmora_tidecaves" ).join( ModManifest::kFileName ) ) );
    SW_EXPECT_FALSE( FileUtil::isFolder( roots._project.join( "Mods" ) ) );
}

SW_TEST_FILE_END()
