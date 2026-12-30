// NetSecurityTest — TLS 컨텍스트 도우미: 설정 경로 풀기, 짝 없는 인증서 · 키와 없는 파일의 거절, 이름도 지문도 없는 클라이언트를 만들지 않는 것, 모드 팩이 덮은 믿을 인증서의 거절(nogpu).
#include "pch.h"

#include "Core/Base/ScopedRollback.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/Pack/PackManager.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"

#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Security/NetSecurity.h"
#include "Game/Framework/Runtime/Online/Security/OpenSSL/OpenSSLNetSecurityProvider.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/Pack/PackTestUtil.h"

SW_TEST_FILE_BEGIN( TestNetSecurity )

using namespace sw;

namespace
{
    /** @brief 자체 서명 인증서와 키를 테스트 폴더에 쓴 것입니다. */
    struct NetSecurityTestFiles
    {
        OpenSSLNetSecurityProvider _provider{};
        AbsolutePath               _folder;
        string                     _certificateFile{};
        string                     _privateKeyFile{};
        string                     _keyAndCertificateFile{}; ///< 키 뒤에 인증서를 붙인 한 파일(개발 인증서 파일과 같은 꼴, 차례만 반대)
        string                     _garbageFile{};

        explicit NetSecurityTestFiles( string_view caseName )
            : _folder{ test::TestRunner::makeScratchPath( caseName ) }
        {
            string       certificatePEM;
            SecretBuffer privateKeyPEM;
            const bool   bMade = FileUtil::ensureFolderExists( _folder ).has_value() && _provider.tryMakeSelfSignedCertificate( "localhost", 1, certificatePEM, privateKeyPEM );
            SW_EXPECT_TRUE( bMade );
            _certificateFile = writeFile( "server.crt", certificatePEM );
            _privateKeyFile = writeFile( "server.key", privateKeyPEM.view() );
            SecretBuffer pemFileText;
            pemFileText.append( privateKeyPEM.view() );
            pemFileText.append( certificatePEM );
            _keyAndCertificateFile = writeFile( "key_and_certificate.pem", pemFileText.view() );
            _garbageFile = writeFile( "garbage.pem", "this is not a certificate" );
        }

        string writeFile( string_view name, string_view text ) const
        {
            const AbsolutePath path = _folder.join( name );
            SW_EXPECT_TRUE( FileUtil::writeFile( path, text ).has_value() );
            return string( path.str() );
        }
    };

    template <typename T>
    bool hasErrorType( const expected<T>& result, Error::Type type )
    {
        return result.has_value() == false && result.error().type() == type;
    }
} // namespace

/** @brief [NetSecurityTest] 빈 경로는 "정하지 않음"이라 빈 경로이고, 상대 경로는 프로젝트 아래이며, 풀 수 없는 경로(드라이브 상대 · 뿌리 위)는 오류다(빈 글로 바꾸면 개발 인증서로 물러난다) */
SW_TEST_CASE( NetSecurityTest, ResolvesProjectPaths )
{
    const expected<AbsolutePath> unset = NetSecurity::resolveProjectPath( "" );
    SW_REQUIRE_TRUE( unset.has_value() );
    SW_EXPECT_TRUE( unset->empty() );
    const expected<AbsolutePath> relative = NetSecurity::resolveProjectPath( "Certificates/server.crt" );
    SW_REQUIRE_TRUE( relative.has_value() );
    const string& project = ProcessRoots::get()._project.str();
    SW_EXPECT_TRUE( relative->str().substr( 0, project.size() ) == project && relative->str().find( "server.crt" ) != string::npos );
#if defined( SW_PLATFORM_WINDOWS )
    SW_EXPECT_TRUE( hasErrorType( NetSecurity::resolveProjectPath( "C:server.crt" ), Error::Type::InvalidArgument ) ); // 드라이브 상대는 경로가 아니다
    const utf8* const pAboveRoot = "C:/../server.crt";
#elif defined( SW_PLATFORM_POSIX )
    SW_EXPECT_TRUE( NetSecurity::resolveProjectPath( "C:server.crt" ).has_value() ); // POSIX 에는 드라이브가 없어 `:` 가 든 이름이다
    const utf8* const pAboveRoot = "/../server.crt";
#else
    #error "Unsupported platform"
#endif
    SW_EXPECT_TRUE( hasErrorType( NetSecurity::resolveProjectPath( pAboveRoot ), Error::Type::InvalidArgument ) ); // 절대 꼴이어도 뿌리 위로 나가면 경로가 아니다
}

/** @brief [NetSecurityTest] 서버는 짝이 맞는 인증서 · 키로만 선다. 하나만 있거나 없는 파일 · 인증서가 아닌 파일이면 오류이고 개발 인증서로 물러나지 않는다 */
SW_TEST_CASE( NetSecurityTest, ServerNeedsACertificatePair )
{
    NetSecurityTestFiles files( "net_security_server" );
    SW_EXPECT_TRUE( NetSecurity::createServerTLSContext( files._provider, files._certificateFile, files._privateKeyFile, "" ).has_value() );
    SW_EXPECT_TRUE( hasErrorType( NetSecurity::createServerTLSContext( files._provider, files._certificateFile, "", "" ), Error::Type::InvalidArgument ) );
    SW_EXPECT_TRUE( hasErrorType( NetSecurity::createServerTLSContext( files._provider, "", files._privateKeyFile, "" ), Error::Type::InvalidArgument ) );
    const string missing = string( files._folder.join( "missing.key" ).str() );
    SW_EXPECT_LOG( "File.NotFound" );
    SW_EXPECT_TRUE( hasErrorType( NetSecurity::createServerTLSContext( files._provider, files._certificateFile, missing, "" ), Error::Type::NotFound ) );
    SW_EXPECT_FALSE( NetSecurity::createServerTLSContext( files._provider, files._garbageFile, files._privateKeyFile, "" ).has_value() );
}

/** @brief [NetSecurityTest] 이름 없는 클라이언트는 믿을 인증서의 지문을 고정해야 하고, 인증서가 아닌 파일이면 만들지 않는다 — 이름도 지문도 없이 검증을 건너뛰지 않는다 */
SW_TEST_CASE( NetSecurityTest, ClientNeedsANameOrAPinnedCertificate )
{
    NetSecurityTestFiles files( "net_security_client" );
    SW_EXPECT_TRUE( NetSecurity::createClientTLSContext( files._provider, files._certificateFile, "localhost" ).has_value() );
    SW_EXPECT_TRUE( NetSecurity::createClientTLSContext( files._provider, files._certificateFile, "" ).has_value() );
    SW_EXPECT_TRUE( hasErrorType( NetSecurity::createClientTLSContext( files._provider, files._garbageFile, "" ), Error::Type::InvalidArgument ) );
    const string missing = string( files._folder.join( "missing.pem" ).str() );
    SW_EXPECT_LOG( "File.NotFound" );
    SW_EXPECT_TRUE( hasErrorType( NetSecurity::createClientTLSContext( files._provider, missing, "localhost" ), Error::Type::NotFound ) );
}

/**
 * @brief [NetSecurityTest] 인증서와 키가 한 파일에 들어도(개발 인증서 꼴) 서버 · 클라이언트가 읽는다. 인증서 칸에는 인증서 블록만 옮기고 키는 지우는 그릇에만 둔다
 * @details 변이: 인증서 블록을 찾는 범위가 어긋나면(키 블록을 인증서로 옮기거나 키 뒤의 인증서를 놓치면) 컨텍스트를 만들지 못한다.
 */
SW_TEST_CASE( NetSecurityTest, ReadsTheCertificateBlocksOfAKeyAndCertificateFile )
{
    NetSecurityTestFiles files( "net_security_key_and_certificate" );
    SW_EXPECT_TRUE( NetSecurity::createServerTLSContext( files._provider, files._keyAndCertificateFile, files._keyAndCertificateFile, "" ).has_value() );
    SW_EXPECT_TRUE( NetSecurity::createClientTLSContext( files._provider, files._keyAndCertificateFile, "" ).has_value() );
    SW_EXPECT_TRUE( hasErrorType( NetSecurity::createServerTLSContext( files._provider, files._privateKeyFile, files._privateKeyFile, "" ), Error::Type::InvalidArgument ) );
}

/**
 * @brief [NetSecurityTest] 모드 팩(설치된 팩 폴더 밖의 패치 팩)이 덮은 믿을 인증서 에셋은 받지 않는다. 받으면 모드가 서버를 사칭할 앵커를 심는다
 * @details 변이: 읽은 자리(`AssetReadOrigin`) 검사를 빼면 모드 팩의 인증서로 컨텍스트가 선다.
 */
SW_TEST_CASE( NetSecurityTest, ClientRefusesATrustAssetFromAModPack )
{
    NetSecurityTestFiles files( "net_security_mod_trust" );
    string               certificatePEM;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( files._folder.join( "server.crt" ), certificatePEM ).has_value() );
    constexpr string_view kTrustAssetID = "game/definitions/hub/netsecuritytest_mod_trust.pem";
    const AbsolutePath    modPack       = files._folder.join( "mod.pack" );
    SW_REQUIRE_TRUE( PackTestUtil::writeTextPack( modPack, {}, { { string( kTrustAssetID ), certificatePEM } } ) );

    PackManager& packs = GameInstanceSubsystem::getSubsystem<AssetManager>().getContentMount().getPackManager();
    SW_REQUIRE_TRUE( packs.mountPatchPack( modPack, packs.getTopPriority() + 1000, {} ) );
    const ScopeExit unmountPack{ [&packs, &modPack]() { (void)packs.unmountPack( modPack ); } };

    GameSettings settings;
    SW_REQUIRE_TRUE( PropertySerializer::applyPropertyText( settings, hashed_string( "_onlineTrustFile" ), kTrustAssetID ) );
    SW_EXPECT_TRUE( hasErrorType( NetSecurity::createClientTLSContextFromAsset( files._provider, settings._onlineTrustFile, "localhost" ), Error::Type::AccessDenied ) );
}

/**
 * @brief [NetSecurityTest] 암호 걸린 서명 키는 암호를 묻지 않고 서명에 실패한다. 서명 키는 암호 없이 둔다(`tryMakeSigningKeyPair` 가 그렇게 쓴다)
 * @details 변이: 암호 콜백을 비우면 OpenSSL 기본 콜백이 콘솔에서 암호를 물어 콘솔이 붙은 서버 스레드가 멈춘다. 콘솔이 없으면 기본 콜백도 실패해 이 테스트만으로는 가르지 못한다.
 */
SW_TEST_CASE( NetSecurityTest, EncryptedSigningKeyFailsWithoutAPrompt )
{
    // openssl genpkey -algorithm EC -pkeyopt ec_paramgen_curve:P-256 -aes-256-cbc -pass pass:test-passphrase
    const string_view encryptedKeyPEM = "-----BEGIN ENCRYPTED PRIVATE KEY-----\n"
                                        "MIH0MF8GCSqGSIb3DQEFDTBSMDEGCSqGSIb3DQEFDDAkBBCamoqGjmIPN1q5UHvp\n"
                                        "6wb4AgIIADAMBggqhkiG9w0CCQUAMB0GCWCGSAFlAwQBKgQQPSjJaPFQz64KRdBC\n"
                                        "TqCpmQSBkMZxFxo9HQHCB+p+2IypuhtiySJQ9jpO3KzVbD6izC9uf/OUQJHIOBSC\n"
                                        "R5ENBqqFaET8jesksgtNl9HLw5693FwCPxCxa/hILYyLImrC933jkpwbH5f55Rk3\n"
                                        "HpfY2AiIB1OzwD9estAmKcaTcT8SwoR5mGrHgryKfOat0+ta95YXXAYSaE4pv08H\n"
                                        "W5gYYglhcQ==\n"
                                        "-----END ENCRYPTED PRIVATE KEY-----\n";
    OpenSSLNetSecurityProvider provider{};
    const uint8                data[] = { 1, 2, 3 };
    vector<uint8>              signature;
    SW_EXPECT_LOG( "OpenSSLNetSecurity.CouldNotSign" );
    SW_EXPECT_FALSE( provider.signData( NetSignatureAlgorithm::EcdsaP256Sha256, encryptedKeyPEM, data, 3, signature ) );
    SW_EXPECT_TRUE( signature.empty() );
}

SW_TEST_FILE_END()
