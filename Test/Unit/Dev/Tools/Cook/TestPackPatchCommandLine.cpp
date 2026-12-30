#include "pch.h"

#include "Core/Encoding/HexUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Tools/Cook/PackCooker.h"
#include "Dev/Tools/Cook/PackPatchBuilder.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/Pack/PackChunkManifest.h"
#include "Engine/Data/Content/Pack/PackManager.h"
#include "Engine/Data/Content/Pack/PackPatchManifest.h"

#include "Foundation/AsyncFile/IContentFileSource.h"
#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Dev/Tools/Cook/PackPatchBuilderTestAccess.h"
#include "Unit/Engine/Data/Content/Pack/PackTestUtil.h"

SW_TEST_FILE_BEGIN( TestPackPatchCommandLine )

// `App -make-patch` 명령줄 길(ctest `Pack.MakePatch` — Test/Integration/Pack/RunMakePatch.cmake)의 앞뒤 단계다. 팩 쿠킹은 셰이더까지 굽느라 수백 초라 입력 팩은 이 역할이 작게 쓰고,
// 명령줄이 만든 패치는 런타임 적용 길(`PackManager::setPatchTrust` → `PackManager::FolderScan::readFolder` → `mountPackFolder`)로 얹어 새 빌드의 내용과 견준다 — 언리얼 `-generatepatch` 의 기준 → 새 빌드 → 패치 → 적용과 같은 한 바퀴.
// 서명 키는 실행마다 새로 만드는 테스트 키다(저장소에 개인 키를 두지 않는다).

using namespace sw;

namespace
{
    struct PackPatchCommandLineTestUtil
    {
        static constexpr string_view kOldFolder          = "old";
        static constexpr string_view kNewFolder          = "new";
        static constexpr string_view kOutFolder          = "out";
        static constexpr string_view kSignedFolder       = "signed"; ///< 서명한 청크 목록을 읽어 보는 팩 폴더
        static constexpr string_view kKeyFileName        = "signing.pem";
        static constexpr string_view kPublicKeyXFileName = "signing.x";
        static constexpr string_view kPublicKeyYFileName = "signing.y";
        static constexpr string_view kNewBuild           = "2"; // RunMakePatch.cmake 의 -pack-build 와 같다

        static bool writePack( const AbsolutePath& folder, const vector<pair<string, string>>& listEntry )
        {
            return PackTestUtil::writeTextPack( folder.join( "game" ).join( "game.pack" ), "game", listEntry );
        }

        static string read( const PackManager& packs, string_view path )
        {
            string text;
            if ( packs.readTextFile( path, text ) == false )
                text = string{ "<missing>" };
            return text;
        }

        /** @brief 팩 폴더 @p folder 를 훑어 새 관리자에 마운트합니다. @p pTrust 가 있으면 서명 채널입니다. */
        [[nodiscard]] static bool mountFolder( const AbsolutePath& folder, const PackPatchTrust* pTrust )
        {
            const DiskContentFileSource diskSource;
            PackManager                 packs{ diskSource };
            PackManager::FolderScan     scan;
            if ( pTrust != nullptr )
                packs.setPatchTrust( *pTrust );
            return PackManager::FolderScan::readFolder( diskSource, folder, scan ) && packs.mountPackFolder( scan ).has_value();
        }
    };
    using Util = PackPatchCommandLineTestUtil;
} // namespace

/** @brief [PackPatchCommandLineTest] `-make-patch` 의 입력 — 이전 빌드 팩 · 그 빌드 기록(1) · 새 빌드 팩과 테스트 서명 키를 인자 폴더에 쓴다 */
SW_TEST_CHILD_ROLE( PackPatchCommandLineTest, WriteInputs )
{
    const AbsolutePath root = FileUtil::toDiskPath( test::TestRunner::getChildRoleArgument() );
    SW_REQUIRE_TRUE( root.empty() == false );
    INetSecurityProvider* const pProvider = engine::EngineScopeUtil::findSubsystem<INetSecurityProvider>();
    SW_REQUIRE_TRUE_MSG( pProvider != nullptr, "no INetSecurityProvider is published - GameFramework is not loaded" );

    const AbsolutePath oldFolder = root.join( Util::kOldFolder );
    SW_REQUIRE_TRUE( Util::writePack( oldFolder, {
                                                     {"keep.txt", "same"},
                                                     {"edit.txt",  "old"},
                                                     {"gone.txt",  "bye"}
    } ) );
    SW_REQUIRE_TRUE( Util::writePack( root.join( Util::kNewFolder ), {
                                                                         {"keep.txt", "same"},
                                                                         {"edit.txt",  "new"},
                                                                         {"made.txt",   "hi"}
    } ) );
    SW_REQUIRE_TRUE( PackPatchBuilder::writeBuildRecord( oldFolder, "1", oldFolder.join( PackBuildRecord::kFileName ) ) );

    string       privateKeyPEM;
    NetPublicKey publicKey;
    SW_REQUIRE_TRUE( pProvider->tryMakeSigningKeyPair( NetSignatureAlgorithm::EcdsaP256Sha256, privateKeyPEM, publicKey ) );
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( Util::kKeyFileName ), privateKeyPEM ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( Util::kPublicKeyXFileName ), HexUtil::encodeBytes( publicKey._x.data(), publicKey._x.size() ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::writeFile( root.join( Util::kPublicKeyYFileName ), HexUtil::encodeBytes( publicKey._y.data(), publicKey._y.size() ) ).has_value() );
}

/** @brief [PackPatchCommandLineTest] `-make-patch` 의 산출 — 서명된 패치를 이전 빌드 폴더에 얹어 마운트하면 새 빌드의 내용이 보이고, 새 빌드 기록(2)이 다음 패치의 기준이 된다 */
SW_TEST_CHILD_ROLE( PackPatchCommandLineTest, CheckPatch )
{
    const AbsolutePath root = FileUtil::toDiskPath( test::TestRunner::getChildRoleArgument() );
    SW_REQUIRE_TRUE( root.empty() == false );
    INetSecurityProvider* const pProvider = engine::EngineScopeUtil::findSubsystem<INetSecurityProvider>();
    SW_REQUIRE_TRUE_MSG( pProvider != nullptr, "no INetSecurityProvider is published - GameFramework is not loaded" );

    const AbsolutePath outFolder    = root.join( Util::kOutFolder );
    const string       manifestName = PackPatchBuilderTestAccess::makeManifestFileName( Util::kNewBuild );
    vector<uint8>      manifestBytes;
    SW_REQUIRE_TRUE( FileUtil::readFile( outFolder.join( manifestName ), manifestBytes ).has_value() );
    PackPatchManifest manifest;
    SW_REQUIRE_TRUE( manifest.readFromBytes( manifestBytes.data(), manifestBytes.size(), manifestName ) );
    SW_EXPECT_EQUAL( string( "1" ), manifest._fromBuild );
    SW_EXPECT_EQUAL( string( Util::kNewBuild ), manifest._toBuild );
    SW_REQUIRE_TRUE_MSG( manifest._signatureHex.empty() == false, "-patch-sign-key was given but the manifest is not signed" );

    string xHex;
    string yHex;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( root.join( Util::kPublicKeyXFileName ), xHex ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( root.join( Util::kPublicKeyYFileName ), yHex ).has_value() );
    NetPublicKey publicKey;
    publicKey._algorithm = NetSignatureAlgorithm::EcdsaP256Sha256;
    SW_REQUIRE_TRUE( HexUtil::decodeBytes( xHex, publicKey._x ) && HexUtil::decodeBytes( yHex, publicKey._y ) );
    const PackPatchTrust trust{ *pProvider, std::move( publicKey ) };

    // 런타임 적용 길 그대로 — 패치 팩 · 목록을 설치된 빌드(1) 폴더에 두고 폴더를 훑는다. 서명이 틀리면 마운트가 진다.
    const AbsolutePath oldFolder = root.join( Util::kOldFolder );
    SW_REQUIRE_TRUE( FileUtil::copyFile( outFolder.join( manifest._packFileName ), oldFolder.join( manifest._packFileName ) ).has_value() );
    SW_REQUIRE_TRUE( FileUtil::copyFile( outFolder.join( manifestName ), oldFolder.join( manifestName ) ).has_value() );
    const DiskContentFileSource diskSource;
    PackManager                 packs{ diskSource };
    PackManager::FolderScan     folder;
    packs.setPatchTrust( trust );
    SW_REQUIRE_TRUE( PackManager::FolderScan::readFolder( diskSource, oldFolder, folder ) && packs.mountPackFolder( folder ) );
    SW_EXPECT_EQUAL( string( "same" ), Util::read( packs, "game/keep.txt" ) );
    SW_EXPECT_EQUAL( string( "new" ), Util::read( packs, "game/edit.txt" ) );
    SW_EXPECT_EQUAL( string( "hi" ), Util::read( packs, "game/made.txt" ) );
    SW_EXPECT_FALSE( packs.hasFile( "game/gone.txt" ) );

    vector<uint8>                           recordBytes;
    fixed_string<constant::buffer::kMax128> recordFileName;
    formatstring( recordFileName, "%#%#", Util::kNewBuild, PackBuildRecord::kExtension );
    SW_REQUIRE_TRUE( FileUtil::readFile( outFolder.join( recordFileName ), recordBytes ).has_value() );
    PackBuildRecord record;
    SW_REQUIRE_TRUE( record.readFromBytes( recordBytes.data(), recordBytes.size(), "record" ) );
    SW_EXPECT_EQUAL( string( Util::kNewBuild ), record._build );
    SW_EXPECT_EQUAL( 3u, static_cast<uint32>( record._listEntry.size() ) );

    // 청크 목록도 같은 키로 서명해 도메인 기본 팩에 담는다. 서명 채널의 마운트는 서명한 목록만 받고, 바이트가 바뀌었거나 서명이 없는 목록은 거절한다.
    string keyPEM;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( root.join( Util::kKeyFileName ), keyPEM ).has_value() );
    const PackPatchSigner signer{ *pProvider, keyPEM };
    const AbsolutePath    signedFolder = root.join( Util::kSignedFolder );
    const AbsolutePath    basePack     = signedFolder.join( "game" ).join( "game.pack" );
    PackChunkManifest     chunkManifest;
    SW_REQUIRE_TRUE( chunkManifest.addScene( PackSceneEntry{ "game/maps/a.scene.xml", {} }, "test" ) );
    vector<uint8> chunkBytes;
    string        signatureHex;
    SW_REQUIRE_TRUE( PackCooker::tryMakeChunkManifestBytes( chunkManifest, &signer, chunkBytes, signatureHex ) && signatureHex.empty() == false );
    SW_REQUIRE_TRUE( PackTestUtil::writeManifestPack( basePack, "game", chunkBytes, signatureHex ) );
    SW_EXPECT_TRUE( Util::mountFolder( signedFolder, &trust ) );

    chunkBytes[chunkBytes.size() - 5] ^= 1; // 씬 id 의 끝 글자(뒤는 청크 수 uint32)를 `l` → `m` 으로 — 바이트 꼴은 그대로 맞고 서명만 어긋난다
    SW_REQUIRE_TRUE( PackTestUtil::writeManifestPack( basePack, "game", chunkBytes, signatureHex ) );
    SW_EXPECT_LOG( "PackManager.ChunkManifestSignature" );
    SW_EXPECT_FALSE( Util::mountFolder( signedFolder, &trust ) );
    SW_EXPECT_TRUE( Util::mountFolder( signedFolder, nullptr ) ); // 스토어 채널은 서명을 보지 않는다

    // 서명하지 않는 쿠킹의 팩에는 서명 항목이 없다. 서명 채널은 서명 없는 목록을 거절한다.
    SW_REQUIRE_TRUE( PackCooker::tryMakeChunkManifestBytes( chunkManifest, nullptr, chunkBytes, signatureHex ) && signatureHex.empty() );
    SW_REQUIRE_TRUE( PackTestUtil::writeManifestPack( basePack, "game", chunkBytes ) );
    SW_EXPECT_LOG( "PackManager.ChunkManifestUnsigned" );
    SW_EXPECT_FALSE( Util::mountFolder( signedFolder, &trust ) );
}

SW_TEST_FILE_END()
