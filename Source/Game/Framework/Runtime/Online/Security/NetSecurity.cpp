#include "pch.h"

#include "Game/Framework/Runtime/Online/Security/NetSecurity.h"

#include "Core/Container/SecretBuffer.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/AssetReadOrigin.h"
#include "Engine/Content/Pack/PackManager.h"
#include "Engine/Serialization/Reference/DataPath.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Network/DevOnlineExtension.h"
#include "Foundation/Network/Security/INetSecurityProvider.h"

namespace sw
{
    namespace
    {
        struct NetSecurityInternal
        {
            /** @brief PEM 파일을 지우는 그릇에 읽습니다. 읽은 글 사본은 옮긴 뒤 지운다. */
            [[nodiscard]] static expected<void> readSecretPem( const AbsolutePath& fileName, SecretBuffer& outPem )
            {
                string     text;
                const bool bRead = FileUtil::readTextFile( fileName, text ).has_value();
                outPem.assign( text.data(), text.size() );
                StringUtil::wipeSecret( text );
                if ( bRead )
                    return {};
                return unexpected( Error{ ErrorKind::NotFound, "cannot read the PEM file", fileName.str() } );
            }

            /**
             * @brief PEM 글 @p text 의 인증서 블록만 @p outCertificatePem 에 옮깁니다. @p sourceLabel 은 오류 대상(파일 경로 · 에셋 id)이다.
             * @return 인증서 블록이 하나도 없으면 InvalidArgument 입니다.
             */
            [[nodiscard]] static expected<void> extractCertificatePem( string_view text, string_view sourceLabel, string& outCertificatePem )
            {
                constexpr string_view kBeginMarker = "-----BEGIN CERTIFICATE-----";
                constexpr string_view kEndMarker   = "-----END CERTIFICATE-----";
                outCertificatePem.clear();
                size_t begin = text.find( kBeginMarker );
                while ( begin != string_view::npos )
                {
                    const size_t end = text.find( kEndMarker, begin );
                    if ( end == string_view::npos )
                        break; // 닫히지 않은 블록은 옮기지 않는다
                    outCertificatePem += text.substr( begin, end + kEndMarker.size() - begin );
                    outCertificatePem += '\n';
                    begin = text.find( kBeginMarker, end );
                }
                if ( outCertificatePem.empty() )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the PEM file has no certificate", sourceLabel } );
                return {};
            }

            /** @brief PEM 파일의 인증서 블록만 @p outCertificatePem 에 옮깁니다. 같은 파일의 개인 키(개발 인증서 묶음 · 인증서와 키를 합친 파일)는 지우는 그릇에만 머문다. */
            [[nodiscard]] static expected<void> readCertificatePem( const AbsolutePath& fileName, string& outCertificatePem )
            {
                SecretBuffer   pem;
                expected<void> read = readSecretPem( fileName, pem );
                if ( read.has_value() == false )
                    return read;
                return extractCertificatePem( pem.view(), fileName.str(), outCertificatePem );
            }

            /**
             * @brief 믿을 인증서 PEM 글 @p trustText 로 클라이언트 TLS 컨텍스트를 만듭니다(디스크 · 에셋 두 입구가 함께 지난다). @p sourceLabel 은 오류 대상이다.
             * @param bDevCertificate 개발 인증서면 그 인증서를 지문으로 못 박는다
             */
            [[nodiscard]] static expected<unique_ptr<ITLSContext>> makeClientContext( INetSecurityProvider& provider, string_view trustText, string_view sourceLabel, bool bDevCertificate,
                                                                                      string_view serverName, const vector<string>& listALPNProtocol )
            {
                TLSContextDesc settings;
                settings._role             = NetPeerRole::Client;
                settings._serverName       = string( serverName );
                settings._listALPNProtocol = listALPNProtocol;
                expected<void> pem         = extractCertificatePem( trustText, sourceLabel, settings._trustPem );
                if ( pem.has_value() == false )
                    return unexpected( pem.error() );
                if ( bDevCertificate && provider.computeCertificateSHA256( settings._trustPem, settings._pinnedCertificateSHA256Hex ) == false )
                    return unexpected( Error{ ErrorKind::ExternalFailure, "cannot compute the SHA-256 of the development certificate", sourceLabel } );
                // 서버 이름도 지문도 없는 클라이언트는 없다(감사 O-2): 이름 없이 믿을 파일을 주면 그 파일이 곧 서버 인증서다 — 지문을 고정한다. 예전에는 이름 검증을 건너뛰어
                // 믿을 파일에 공인 CA 번들을 넣으면 그 CA 가 낸 아무 도메인의 인증서로 로그인 · 세션 토큰 · GM 연결을 가로챌 수 있었다. CA 번들을 쓰려면 이름을 준다
                // (언리얼 SSL 모듈의 호스트 이름 검증 · 공개 키 고정 자리).
                const bool bNeedsPin = settings._serverName.empty() && settings._pinnedCertificateSHA256Hex.empty();
                if ( bNeedsPin && provider.computeCertificateSHA256( settings._trustPem, settings._pinnedCertificateSHA256Hex ) == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "a client TLS context needs a server name or a pinned certificate - the trust file is not one certificate", sourceLabel } );
                return provider.createTLSContext( settings );
            }
        };

        struct NetSecurityDevOnlineInternal
        {
            static constexpr int32 kDevCertificateValidDays = 825; ///< 브라우저 상한과 같은 값 — 개발 PC 에서 2 년 남짓 쓰고 지워 다시 만든다

            [[nodiscard]] static expected<void> ensureDevCertificate( INetSecurityProvider& provider, AbsolutePath& outCertificateFile, AbsolutePath& outPrivateKeyFile )
            {
                const AbsolutePath folder = ProcessRoots::get()._derivedData.join( NetSecurity::kDevCertificateFolder );
                outCertificateFile        = folder.join( NetSecurity::kDevCertificateBundleFile );
                outPrivateKeyFile         = outCertificateFile;
                if ( FileUtil::isRegularFile( outCertificateFile ) )
                    return {};
                string       certificatePem;
                SecretBuffer privateKeyPem;
                const bool   bMade = provider.tryMakeSelfSignedCertificate( "localhost", kDevCertificateValidDays, certificatePem, privateKeyPem );
                SecretBuffer pemFileText; // 한 번의 원자적 쓰기라 늘 한 쌍이다. 키가 든 글은 지우는 그릇에만 둔다
                pemFileText.reserve( certificatePem.size() + privateKeyPem.size() );
                pemFileText.append( certificatePem );
                pemFileText.append( privateKeyPem.view() );
                const bool bCreated = bMade && FileUtil::writeFile( outCertificateFile, pemFileText.view() ).has_value();
                if ( bCreated == false )
                    return unexpected( Error{ ErrorKind::ExternalFailure, "cannot create the development certificate", folder.str() } );
                SW_LOG_INFO_ID( "NetSecurity.CreatedDevelopmentTLSCertificate", "Created a development TLS certificate: %#", outCertificateFile.c_str() );
                return {};
            }

            static constexpr NetSecurityDevExtension kDevExtension{ &ensureDevCertificate };
        };
    } // namespace
} // namespace sw

namespace sw
{
    SW_DEFINE_DEV_ONLINE_EXTENSION( NetSecurityDevExtension, "the development TLS certificate (empty certificate / trust file)" )

    expected<AbsolutePath> NetSecurity::resolveProjectPath( string_view path )
    {
        // 설정 파일의 상대 경로는 프로젝트 기준이다(작업 폴더가 아니다). 해석 규칙은 `AbsolutePath::tryResolve` 하나 - 드라이브 상대(`C:foo`)는 풀지 않는다.
        if ( path.empty() )
            return AbsolutePath{};
        const optional<AbsolutePath> resolved = AbsolutePath::tryResolve( path, ProcessRoots::get()._project );
        if ( resolved.has_value() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "not a file path (absolute or relative to the project root)", path } );
        return *resolved;
    }

    expected<void> NetSecurity::ensureDevCertificate( INetSecurityProvider& provider, AbsolutePath& outCertificateFile, AbsolutePath& outPrivateKeyFile )
    {
        expected<const NetSecurityDevExtension*> devExtension = DevOnlineExtension<NetSecurityDevExtension>::require();
        if ( devExtension.has_value() == false )
            return unexpected( std::move( devExtension.error().appendDetail( " - configure the TLS certificate and private key files" ) ) );
        return ( *devExtension )->_pEnsureDevCertificate( provider, outCertificateFile, outPrivateKeyFile );
    }

    expected<unique_ptr<ITLSContext>> NetSecurity::createServerTLSContext( INetSecurityProvider& provider, string_view certificateFile, string_view privateKeyFile,
                                                                           string_view privateKeyPassphrase )
    {
        using Internal                         = NetSecurityInternal;
        expected<AbsolutePath> certificatePath = resolveProjectPath( certificateFile );
        if ( certificatePath.has_value() == false )
            return unexpected( certificatePath.error() );
        expected<AbsolutePath> privateKeyPath = resolveProjectPath( privateKeyFile );
        if ( privateKeyPath.has_value() == false )
            return unexpected( privateKeyPath.error() );
        if ( certificatePath->empty() != privateKeyPath->empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the TLS certificate and private key files must be configured together" } );
        if ( certificatePath->empty() )
        {
            expected<void> dev = ensureDevCertificate( provider, *certificatePath, *privateKeyPath );
            if ( dev.has_value() == false )
                return unexpected( dev.error() );
        }
        TLSContextDesc settings;
        settings._role = NetPeerRole::Server;
        settings._privateKeyPassphrase.assign( privateKeyPassphrase.data(), privateKeyPassphrase.size() );
        expected<void> pem = Internal::readCertificatePem( *certificatePath, settings._certificatePem );
        if ( pem.has_value() )
            pem = Internal::readSecretPem( *privateKeyPath, settings._privateKeyPem );
        if ( pem.has_value() == false )
            return unexpected( pem.error() );
        return provider.createTLSContext( settings ); // 키 · 암호는 `settings` 가 사라질 때 지워진다
    }

    expected<unique_ptr<ITLSContext>> NetSecurity::createClientTLSContext( INetSecurityProvider& provider, string_view trustFile, string_view serverName, const vector<string>& listALPNProtocol )
    {
        expected<AbsolutePath> trustPath = resolveProjectPath( trustFile );
        if ( trustPath.has_value() == false )
            return unexpected( trustPath.error() );
        const bool bDevCertificate = trustPath->empty();
        if ( bDevCertificate )
        {
            AbsolutePath   privateKeyPath;
            expected<void> dev = ensureDevCertificate( provider, *trustPath, privateKeyPath );
            if ( dev.has_value() == false )
                return unexpected( dev.error() );
        }
        SecretBuffer   pem; // 개발 인증서 묶음은 개인 키도 담는다 — 지우는 그릇에만 둔다
        expected<void> read = NetSecurityInternal::readSecretPem( *trustPath, pem );
        if ( read.has_value() == false )
            return unexpected( read.error() );
        return NetSecurityInternal::makeClientContext( provider, pem.view(), trustPath->str(), bDevCertificate, serverName, listALPNProtocol );
    }

    expected<unique_ptr<ITLSContext>> NetSecurity::createClientTLSContextFromAsset( INetSecurityProvider& provider, const DataPath& trustAsset, string_view serverName )
    {
        if ( trustAsset.isSet() == false )
            return createClientTLSContext( provider, string_view{}, serverName );
        string          pem;
        AssetReadOrigin origin;
        if ( AssetIO::readTextAsset( AssetID{ trustAsset.get() }, pem, &origin ) == false )
            return unexpected( Error{ ErrorKind::NotFound, "cannot read the trust PEM asset", trustAsset.get() } );
        // 앵커는 설치된 팩 폴더(기본 팩 · 서명된 패치 · 청크)나 소스 트리의 낱개 파일에서만 받는다. 모드 팩(`Mods/<id>/content.pack`)은 패치 팩으로 붙어 같은 id 를 덮을 수 있고,
        // 덮인 앵커는 서버 사칭을 연다. 덮어쓰기 정책(`ModSupportSettings <Overridable>`)이 넓어져도 여기서 닫힌다. 언리얼은 CA 묶음을 엔진 pak 에만 둔다.
        if ( origin.isPackEntry() && origin.getFilePath().getParent().isSamePath( engine::getSubsystem<AssetManager>().getPackManager().getPacksFolder() ) == false )
            return unexpected( Error{ ErrorKind::AccessDenied, "the trust PEM asset must come from the installed packs, not a mod pack", origin.toString() } );
        return NetSecurityInternal::makeClientContext( provider, pem, trustAsset.get(), false, serverName, {} );
    }

    SW_REGISTER_DEV_ONLINE_EXTENSION( NetSecurityDevExtension, NetSecurityDevOnlineInternal::kDevExtension );
} // namespace sw
