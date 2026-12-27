#include "pch.h"

#include "Game/Framework/Runtime/Online/Security/OpenSSL/OpenSSLNetSecurityProvider.h"

#include "Core/Container/SecretBuffer.h"
#include "Core/Container/vector.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Base/Module/ModuleSubsystemAutoRegister.h"

#include <openssl/bio.h>
#include <openssl/bn.h>
#include <openssl/core_names.h>
#include <openssl/ecdsa.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/param_build.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

// 할당은 엔진 할당기로 돌리지 않는다(`CRYPTO_set_mem_functions`). OpenSSL 4 는 처음 쓸 때 만든 전역(제공자 · 알고리즘 캐시)을 프로세스가 끝날 때까지 놓지 않고,
// `OPENSSL_cleanup` 뒤에는 다시 초기화할 수 없다 — 엔진 종료의 누수 창이 그 전역을 누수로 센다.
// 출처: https://github.com/openssl/openssl/blob/openssl-4.1.1/doc/man3/OPENSSL_init_crypto.pod
namespace sw
{
    namespace
    {
        struct OpenSSLNetSecurityProviderInternal
        {
            static constexpr uint8  kUncompressedPointTag = 0x04; ///< 압축하지 않은 타원 곡선 점의 첫 바이트(SEC 1)
            static constexpr int32  kSearchFromStart      = -1;   ///< `X509_get_ext_by_OBJ` 의 lastpos — 처음부터 찾는다
            static constexpr int32  kNullTerminatedLength = -1;   ///< OpenSSL 의 길이 인자 — 널 종료까지 읽는다
            static constexpr int32  kAppendLocation       = -1;   ///< OpenSSL 의 loc 인자 — 끝에 더한다
            static constexpr int32  kSerialBytes          = 16;   ///< 인증서 일련번호의 바이트 수
            static constexpr uint8  kPositiveSerialMask   = 0x7F; ///< 일련번호의 부호 비트를 지워 양수로 만든다
            static constexpr int32  kNotBeforeMargin      = 60;   ///< 유효 시작을 이만큼(초) 앞당겨 시계가 조금 느린 상대도 받는다
            static constexpr uint32 kSHA256DigestBytes    = 32;

            /** @brief 자체 서명 인증서에 붙이는 확장 하나입니다. */
            struct ExtensionRow
            {
                int32       _nid;
                const utf8* _pValue;
            };

            /** @brief OpenSSL 오류 큐를 비우며 마지막 것을 글로 — 큐를 남기면 다음 호출의 오류로 섞인다. */
            static string takeErrorText()
            {
                string text;
                while ( ERR_peek_error() != 0 )
                {
                    utf8 arrBuffer[constant::buffer::kMax256];
                    ERR_error_string_n( ERR_get_error(), arrBuffer, sizeof( arrBuffer ) );
                    text = arrBuffer;
                }
                return text.empty() ? string( "unknown OpenSSL error" ) : text;
            }

            static int32 toOpenSSLVersion( TLSVersion version ) { return version == TLSVersion::TLS12 ? TLS1_2_VERSION : TLS1_3_VERSION; }

            /** @brief 쥔 X509 를 소멸자에서 모두 놓는 목록입니다. */
            struct CertificateList
            {
                vector<X509*> _listCertificate;

                CertificateList() = default;
                ~CertificateList()
                {
                    for ( X509* pCertificate : _listCertificate )
                    {
                        X509_free( pCertificate );
                    }
                }
                CertificateList( const CertificateList& )            = delete;
                CertificateList& operator=( const CertificateList& ) = delete;
            };

            /** @brief PEM 의 인증서를 모두(체인) @p outList 에 읽습니다. 없으면 빈 목록. */
            static void readCertificates( const string& pem, CertificateList& outList )
            {
                BIO* pBio = BIO_new_mem_buf( pem.data(), static_cast<int32>( pem.size() ) );
                if ( pBio == nullptr )
                    return;
                for ( X509* pCertificate = PEM_read_bio_X509( pBio, nullptr, nullptr, nullptr ); pCertificate != nullptr;
                      pCertificate       = PEM_read_bio_X509( pBio, nullptr, nullptr, nullptr ) )
                {
                    outList._listCertificate.push_back( pCertificate );
                }
                ERR_clear_error(); // 끝까지 읽으면 "no start line" 이 남는다
                BIO_free( pBio );
            }

            /** @brief @p write 가 메모리 BIO 에 쓴 PEM 을 @p outPEM 에 옮깁니다. */
            template <typename TOutput, typename TWrite>
            [[nodiscard]] static bool writePEM( TWrite write, TOutput& outPEM )
            {
                BIO*       pBio     = BIO_new( BIO_s_mem() );
                const bool bWritten = pBio != nullptr && write( pBio ) == 1;
                if ( bWritten )
                {
                    BUF_MEM* pBuffer = nullptr;
                    BIO_get_mem_ptr( pBio, &pBuffer );
                    outPEM.assign( pBuffer->data, pBuffer->length );
                }
                BIO_free( pBio );
                return bWritten;
            }

            [[nodiscard]] static bool writeCertificatePEM( X509* pCertificate, string& outPEM )
            {
                return writePEM( [pCertificate]( BIO* pBio )
                { return PEM_write_bio_X509( pBio, pCertificate ); }, outPEM );
            }

            /** @brief 비밀 키를 암호 없는 PKCS#8 PEM 으로 씁니다(@p TOutput 은 string 이나 지우는 그릇 `SecretBuffer`). */
            template <typename TOutput>
            [[nodiscard]] static bool writePrivateKeyPEM( EVP_PKEY* pKey, TOutput& outPEM )
            {
                return writePEM( [pKey]( BIO* pBio )
                { return PEM_write_bio_PrivateKey( pBio, pKey, nullptr, nullptr, 0, nullptr, nullptr ); }, outPEM );
            }

            static bool computeSHA256Hex( X509* pCertificate, string& outHex )
            {
                uint8  arrDigest[EVP_MAX_MD_SIZE];
                uint32 digestSize = 0;
                if ( X509_digest( pCertificate, EVP_sha256(), arrDigest, &digestSize ) != 1 )
                    return false;
                outHex = HexUtil::encodeBytes( arrDigest, static_cast<size_t>( digestSize ) );
                return true;
            }

            /**
             * @brief PEM 키 암호 콜백 — 설정의 암호를 그대로 준다. 암호가 없으면 0(실패)을 돌려준다: 기본 콜백은 콘솔에서 암호를 묻는데, 서버가 그대로 멈추면 안 된다.
             */
            static int32 providePassphrase( utf8* pBuffer, int32 size, int32 /*writing*/, void* pUserData )
            {
                const SecretBuffer* pPassphrase        = static_cast<const SecretBuffer*>( pUserData );
                const bool          bInvalidPassphrase = pPassphrase == nullptr || pPassphrase->empty() || static_cast<int32>( pPassphrase->size() ) > size;
                if ( bInvalidPassphrase )
                    return 0;
                Memory::copy( pBuffer, pPassphrase->data(), pPassphrase->size() );
                return static_cast<int32>( pPassphrase->size() );
            }

            // 서명 확인 · 서명 · 키 쌍 — EVP_PKEY 를 JWK 구성 요소에서 만들고 ES256 의 r ‖ s 와 DER 를 오간다.
            static constexpr int32 kEcCoordinateSize = NetPublicKey::kP256CoordinateSize;
            static constexpr int32 kMinRsaBits       = 2048;

            /** @brief 공개 키 구성 요소에서 EVP_PKEY 를 만듭니다. 실패하면 nullptr. */
            static EVP_PKEY* createPublicKey( const NetPublicKey& publicKey )
            {
                OSSL_PARAM_BLD* pBuilder = OSSL_PARAM_BLD_new();
                if ( pBuilder == nullptr )
                    return nullptr;
                BIGNUM* pModulus  = nullptr;
                BIGNUM* pExponent = nullptr;
                // OSSL_PARAM_BLD 의 push_* 는 포인터만 적어 두고 OSSL_PARAM_BLD_to_param 에서 복사한다 — 넘기는 버퍼는 to_param 까지 살아 있어야 한다.
                vector<uint8> pointBytes;
                utf8          arrGroup[] = "prime256v1";
                const utf8*   pKeyType   = "RSA";
                bool          bBuilt     = false;
                if ( publicKey._algorithm == NetSignatureAlgorithm::RsaPkcs1SHA256 )
                {
                    pModulus  = BN_bin2bn( publicKey._modulus.data(), static_cast<int32>( publicKey._modulus.size() ), nullptr );
                    pExponent = BN_bin2bn( publicKey._exponent.data(), static_cast<int32>( publicKey._exponent.size() ), nullptr );
                    bBuilt    = publicKey._modulus.empty() == false && publicKey._exponent.empty() == false && pModulus != nullptr && pExponent != nullptr &&
                                OSSL_PARAM_BLD_push_BN( pBuilder, OSSL_PKEY_PARAM_RSA_N, pModulus ) == 1 &&
                                OSSL_PARAM_BLD_push_BN( pBuilder, OSSL_PKEY_PARAM_RSA_E, pExponent ) == 1;
                }
                else
                {
                    pKeyType           = "EC";
                    const bool bSizeOk = static_cast<int32>( publicKey._x.size() ) == kEcCoordinateSize && static_cast<int32>( publicKey._y.size() ) == kEcCoordinateSize;
                    if ( bSizeOk )
                    {
                        pointBytes.push_back( kUncompressedPointTag ); // 압축하지 않은 점
                        pointBytes.insert( pointBytes.end(), publicKey._x.begin(), publicKey._x.end() );
                        pointBytes.insert( pointBytes.end(), publicKey._y.begin(), publicKey._y.end() );
                    }
                    bBuilt = bSizeOk && OSSL_PARAM_BLD_push_utf8_string( pBuilder, OSSL_PKEY_PARAM_GROUP_NAME, arrGroup, 0 ) == 1 &&
                             OSSL_PARAM_BLD_push_octet_string( pBuilder, OSSL_PKEY_PARAM_PUB_KEY, pointBytes.data(), pointBytes.size() ) == 1;
                }
                OSSL_PARAM*   pParams  = bBuilt ? OSSL_PARAM_BLD_to_param( pBuilder ) : nullptr;
                EVP_PKEY_CTX* pContext = pParams != nullptr ? EVP_PKEY_CTX_new_from_name( nullptr, pKeyType, nullptr ) : nullptr;
                EVP_PKEY*     pKey     = nullptr;
                const bool    bMade    = pContext != nullptr && EVP_PKEY_fromdata_init( pContext ) == 1 && EVP_PKEY_fromdata( pContext, &pKey, EVP_PKEY_PUBLIC_KEY, pParams ) == 1;
                if ( bMade == false )
                {
                    EVP_PKEY_free( pKey );
                    pKey = nullptr;
                }
                EVP_PKEY_CTX_free( pContext );
                OSSL_PARAM_free( pParams );
                OSSL_PARAM_BLD_free( pBuilder );
                BN_free( pModulus );
                BN_free( pExponent );
                return pKey;
            }

            /** @brief r ‖ s(64 B)를 DER ECDSA 서명으로 바꿉니다. */
            [[nodiscard]] static bool convertRawToDer( const uint8* pSignature, int32 signatureSize, vector<uint8>& outDer )
            {
                if ( signatureSize != kEcCoordinateSize * 2 )
                    return false;
                ECDSA_SIG* pSignatureObject = ECDSA_SIG_new();
                BIGNUM*    pR               = BN_bin2bn( pSignature, kEcCoordinateSize, nullptr );
                BIGNUM*    pS               = BN_bin2bn( pSignature + kEcCoordinateSize, kEcCoordinateSize, nullptr );
                const bool bSet             = pSignatureObject != nullptr && pR != nullptr && pS != nullptr && ECDSA_SIG_set0( pSignatureObject, pR, pS ) == 1;
                if ( bSet == false )
                {
                    BN_free( pR );
                    BN_free( pS );
                    ECDSA_SIG_free( pSignatureObject );
                    return false;
                }
                const int32 derSize = i2d_ECDSA_SIG( pSignatureObject, nullptr );
                bool        bDone   = derSize > 0;
                if ( bDone )
                {
                    outDer.resize( static_cast<size_t>( derSize ) );
                    uint8* pCursor = outDer.data();
                    bDone          = i2d_ECDSA_SIG( pSignatureObject, &pCursor ) == derSize;
                }
                ECDSA_SIG_free( pSignatureObject );
                return bDone;
            }

            /** @brief DER ECDSA 서명을 r ‖ s(64 B)로 바꿉니다. */
            [[nodiscard]] static bool convertDerToRaw( const vector<uint8>& der, vector<uint8>& outRaw )
            {
                const uint8* pCursor          = der.data();
                ECDSA_SIG*   pSignatureObject = d2i_ECDSA_SIG( nullptr, &pCursor, static_cast<int32>( der.size() ) );
                if ( pSignatureObject == nullptr )
                    return false;
                const BIGNUM* pR = nullptr;
                const BIGNUM* pS = nullptr;
                ECDSA_SIG_get0( pSignatureObject, &pR, &pS );
                outRaw.assign( static_cast<size_t>( kEcCoordinateSize ) * 2, 0 );
                const bool bDone = BN_bn2binpad( pR, outRaw.data(), kEcCoordinateSize ) == kEcCoordinateSize &&
                                   BN_bn2binpad( pS, outRaw.data() + kEcCoordinateSize, kEcCoordinateSize ) == kEcCoordinateSize;
                ECDSA_SIG_free( pSignatureObject );
                return bDone;
            }

            static constexpr size_t kMaxChainLength = 8;

            /** @brief 인증서가 OID @p oid 의 확장을 가지면 true 입니다. */
            static bool hasExtension( X509* pCertificate, string_view oid )
            {
                const string name( oid );
                ASN1_OBJECT* pObject = OBJ_txt2obj( name.c_str(), 1 );
                const bool   bHas    = pObject != nullptr && X509_get_ext_by_OBJ( pCertificate, pObject, kSearchFromStart ) >= 0;
                ASN1_OBJECT_free( pObject );
                return bHas;
            }

            [[nodiscard]] static bool readBignumParam( EVP_PKEY* pKey, const utf8* pName, vector<uint8>& outBytes )
            {
                BIGNUM* pNumber = nullptr;
                if ( EVP_PKEY_get_bn_param( pKey, pName, &pNumber ) != 1 || pNumber == nullptr )
                    return false;
                outBytes.assign( static_cast<size_t>( BN_num_bytes( pNumber ) ), 0 );
                const bool bDone = BN_bn2bin( pNumber, outBytes.data() ) == static_cast<int32>( outBytes.size() );
                BN_free( pNumber );
                return bDone;
            }

            /** @brief 키에서 공개 구성 요소(RSA 의 n · e, EC P-256 의 x · y)를 꺼냅니다. 지원하지 않는 키면 false 입니다. */
            [[nodiscard]] static bool readPublicKey( EVP_PKEY* pKey, NetPublicKey& outPublicKey )
            {
                outPublicKey = NetPublicKey{};
                if ( pKey == nullptr )
                    return false;
                if ( EVP_PKEY_is_a( pKey, "RSA" ) == 1 )
                {
                    outPublicKey._algorithm = NetSignatureAlgorithm::RsaPkcs1SHA256;
                    return readBignumParam( pKey, OSSL_PKEY_PARAM_RSA_N, outPublicKey._modulus ) && readBignumParam( pKey, OSSL_PKEY_PARAM_RSA_E, outPublicKey._exponent );
                }
                if ( EVP_PKEY_is_a( pKey, "EC" ) != 1 )
                    return false;
                outPublicKey._algorithm = NetSignatureAlgorithm::EcdsaP256Sha256;
                uint8      arrPoint[1 + kEcCoordinateSize * 2];
                size_t     pointSize = 0;
                const bool bRead     = EVP_PKEY_get_octet_string_param( pKey, OSSL_PKEY_PARAM_ENCODED_PUBLIC_KEY, arrPoint, sizeof( arrPoint ), &pointSize ) == 1 &&
                                       pointSize == sizeof( arrPoint ) && arrPoint[0] == kUncompressedPointTag;
                if ( bRead == false )
                    return false;
                outPublicKey._x.assign( arrPoint + 1, arrPoint + 1 + kEcCoordinateSize );
                outPublicKey._y.assign( arrPoint + 1 + kEcCoordinateSize, arrPoint + sizeof( arrPoint ) );
                return true;
            }

            /**
             * @brief 인증서 하나를 만들어 서명합니다(일련번호는 128 비트 난수). @p pIssuer 가 없으면 @p pSubjectKey 로 자체 서명합니다.
             *        @p oid 가 비어 있지 않으면 그 OID 의 확장(값 ASN.1 NULL)을 더 넣습니다. 실패하면 nullptr, 받은 X509 는 부르는 쪽이 X509_free.
             */
            static X509* makeCertificate( EVP_PKEY* pSubjectKey, const utf8* pCommonName, X509* pIssuer, EVP_PKEY* pIssuerKey, std::initializer_list<ExtensionRow> listExtension,
                                          string_view oid, int32 validDays )
            {
                // 끝 시각은 `long` 초로 넘긴다(Windows 는 32 비트). 그 안에 드는 날 수만 받아 좁히기가 값을 자르지 않게 한다.
                constexpr int64 kMaxValidDays = static_cast<int64>( MathUtil::kMaxInt32 ) / constant::time::kSecondsPerDay;
                if ( validDays < 1 || validDays > kMaxValidDays )
                {
                    SW_LOG_ERROR_ID( "OpenSSLNetSecurity.SelfSignedValidDays", "Self-signed certificate validity of %# days is outside 1 .. %#", validDays, kMaxValidDays );
                    return nullptr;
                }
                X509* pCertificate = X509_new();
                bool  bMade        = pCertificate != nullptr && X509_set_version( pCertificate, X509_VERSION_3 ) == 1;
                uint8 arrSerial[kSerialBytes]{}; // 앞 단계가 지면 RAND_bytes 를 건너뛰고도 아래 줄이 첫 바이트를 고친다
                bMade = bMade && RAND_bytes( arrSerial, static_cast<int32>( sizeof( arrSerial ) ) ) == 1;
                arrSerial[0] &= kPositiveSerialMask; // 양수
                BIGNUM* pSerial = bMade ? BN_bin2bn( arrSerial, static_cast<int32>( sizeof( arrSerial ) ), nullptr ) : nullptr;
                bMade           = bMade && pSerial != nullptr && BN_to_ASN1_INTEGER( pSerial, X509_get_serialNumber( pCertificate ) ) != nullptr;
                BN_free( pSerial );
                bMade = bMade && X509_gmtime_adj( X509_getm_notBefore( pCertificate ), -kNotBeforeMargin ) != nullptr &&
                        X509_gmtime_adj( X509_getm_notAfter( pCertificate ), static_cast<long>( validDays * constant::time::kSecondsPerDay ) ) != nullptr && // NOLINT(google-runtime-int): OpenSSL `X509_gmtime_adj` 의 인자 형식이 long 이다
                        X509_set_pubkey( pCertificate, pSubjectKey ) == 1;
                // OpenSSL 4 의 `X509_get_subject_name` 은 const 라 이름을 따로 만들어 넣는다(`X509_set_subject_name` 은 복사한다).
                X509_NAME* pName = bMade ? X509_NAME_new() : nullptr;
                bMade            = bMade && pName != nullptr &&
                                   X509_NAME_add_entry_by_txt( pName, "CN", MBSTRING_UTF8, reinterpret_cast<const uint8*>( pCommonName ), kNullTerminatedLength, kAppendLocation, 0 ) == 1 &&
                                   X509_set_subject_name( pCertificate, pName ) == 1 &&
                                   X509_set_issuer_name( pCertificate, pIssuer == nullptr ? pName : X509_get_subject_name( pIssuer ) ) == 1;
                X509_NAME_free( pName );
                if ( bMade )
                {
                    X509V3_CTX extensionContext{}; // db 는 0(X509V3_set_ctx_nodb 와 같다)
                    X509V3_set_ctx( &extensionContext, pIssuer == nullptr ? pCertificate : pIssuer, pCertificate, nullptr, nullptr, 0 );
                    for ( const ExtensionRow& row : listExtension )
                    {
                        X509_EXTENSION* pExtension = X509V3_EXT_conf_nid( nullptr, &extensionContext, row._nid, row._pValue );
                        bMade                      = bMade && pExtension != nullptr && X509_add_ext( pCertificate, pExtension, kAppendLocation ) == 1;
                        X509_EXTENSION_free( pExtension );
                    }
                }
                if ( bMade && oid.empty() == false )
                {
                    const string       oidText( oid );
                    ASN1_OBJECT*       pObject = OBJ_txt2obj( oidText.c_str(), 1 );
                    ASN1_OCTET_STRING* pValue  = ASN1_OCTET_STRING_new();
                    constexpr uint8    kArrNullValue[2]{ 0x05, 0x00 }; // ASN.1 NULL 의 DER 인코딩
                    X509_EXTENSION*    pExtension = pObject != nullptr && pValue != nullptr && ASN1_OCTET_STRING_set( pValue, kArrNullValue, sizeof( kArrNullValue ) ) == 1
                                                      ? X509_EXTENSION_create_by_OBJ( nullptr, pObject, 0, pValue )
                                                      : nullptr;
                    bMade                         = pExtension != nullptr && X509_add_ext( pCertificate, pExtension, kAppendLocation ) == 1;
                    X509_EXTENSION_free( pExtension );
                    ASN1_OCTET_STRING_free( pValue );
                    ASN1_OBJECT_free( pObject );
                }
                bMade = bMade && X509_sign( pCertificate, pIssuer == nullptr ? pSubjectKey : pIssuerKey, EVP_sha256() ) > 0;
                if ( bMade == false )
                {
                    X509_free( pCertificate );
                    return nullptr;
                }
                return pCertificate;
            }
        };

        /** @brief AEAD 하나 — 키를 박은 암호 · 복호 문맥 둘을 들고, 호출마다 nonce 만 바꾼다. */
        class OpenSSLSealer final : public INetAEAD
        {
        public:
            OpenSSLSealer( const EVP_CIPHER* pCipher, const uint8* pKey )
                : _pEncrypt{ EVP_CIPHER_CTX_new() }
                , _pDecrypt{ EVP_CIPHER_CTX_new() }
                , _bValid{ SW_FALSE }
            {
                const bool bReady = _pEncrypt != nullptr && _pDecrypt != nullptr && EVP_EncryptInit_ex( _pEncrypt, pCipher, nullptr, pKey, nullptr ) == 1 &&
                                    EVP_DecryptInit_ex( _pDecrypt, pCipher, nullptr, pKey, nullptr ) == 1;
                _bValid           = bReady ? SW_TRUE : SW_FALSE;
            }
            ~OpenSSLSealer() override
            {
                EVP_CIPHER_CTX_free( _pEncrypt );
                EVP_CIPHER_CTX_free( _pDecrypt );
            }

            OpenSSLSealer( const OpenSSLSealer& )            = delete;
            OpenSSLSealer& operator=( const OpenSSLSealer& ) = delete;

            bool isValid() const { return _bValid == SW_TRUE; }

            [[nodiscard]] bool seal( const uint8* pNonce, const uint8* pAad, int32 aadSize, const uint8* pPlain, int32 plainSize, uint8* pOut ) override
            {
                int32      length      = 0;
                int32      finalLength = 0;
                const bool bSealed     = EVP_EncryptInit_ex( _pEncrypt, nullptr, nullptr, nullptr, pNonce ) == 1 &&
                                         ( aadSize == 0 || EVP_EncryptUpdate( _pEncrypt, nullptr, &length, pAad, aadSize ) == 1 ) &&
                                         ( plainSize == 0 || EVP_EncryptUpdate( _pEncrypt, pOut, &length, pPlain, plainSize ) == 1 ) &&
                                         EVP_EncryptFinal_ex( _pEncrypt, pOut + ( plainSize == 0 ? 0 : length ), &finalLength ) == 1 &&
                                         EVP_CIPHER_CTX_ctrl( _pEncrypt, EVP_CTRL_AEAD_GET_TAG, NetSecurityConstant::kAEADTagSize, pOut + plainSize ) == 1;
                return bSealed;
            }

            [[nodiscard]] bool open( const uint8* pNonce, const uint8* pAad, int32 aadSize, const uint8* pCipher, int32 cipherSize, uint8* pOut ) override
            {
                const int32 plainSize = cipherSize - NetSecurityConstant::kAEADTagSize;
                if ( plainSize < 0 )
                    return false;
                int32 length      = 0;
                int32 finalLength = 0;
                // 태그는 const 가 아닌 포인터를 받지만 읽기만 한다. 마지막 Final 이 태그를 대조한다 — 틀리면 0.
                const bool bOpened = EVP_DecryptInit_ex( _pDecrypt, nullptr, nullptr, nullptr, pNonce ) == 1 &&
                                     ( aadSize == 0 || EVP_DecryptUpdate( _pDecrypt, nullptr, &length, pAad, aadSize ) == 1 ) &&
                                     ( plainSize == 0 || EVP_DecryptUpdate( _pDecrypt, pOut, &length, pCipher, plainSize ) == 1 ) &&
                                     EVP_CIPHER_CTX_ctrl( _pDecrypt, EVP_CTRL_AEAD_SET_TAG, NetSecurityConstant::kAEADTagSize, const_cast<uint8*>( pCipher + plainSize ) ) == 1 &&
                                     EVP_DecryptFinal_ex( _pDecrypt, pOut + ( plainSize == 0 ? 0 : length ), &finalLength ) == 1;
                if ( bOpened == false )
                {
                    // DecryptUpdate 는 태그를 대조하기 전에 평문을 pOut 에 쓴다 — 검증 못 한 평문을 부르는 쪽 버퍼에 남기지 않는다.
                    Memory::secureZero( pOut, static_cast<size_t>( plainSize ) );
                    ERR_clear_error();
                }
                return bOpened;
            }

        private:
            EVP_CIPHER_CTX* _pEncrypt;
            EVP_CIPHER_CTX* _pDecrypt;
            uint8           _bValid;
        };

        /** @brief 메모리 BIO 둘 위의 TLS 세션 — 핸드셰이크 전에 쓴 평문은 모아 두었다가 핸드셰이크가 끝나면 보낸다. */
        class OpenSSLSession final : public ITLSSession
        {
        public:
            OpenSSLSession( SSL_CTX* pContext, NetPeerRole role, const string& serverName, string pinnedSHA256Hex )
                : _pendingBytes{}
                , _pinnedSHA256Hex{ std::move( pinnedSHA256Hex ) }
                , _failureText{}
                , _pSSL{ SSL_new( pContext ) }
                , _pReadBio{ BIO_new( BIO_s_mem() ) }
                , _pWriteBio{ BIO_new( BIO_s_mem() ) }
                , _state{ TLSSessionState::Handshaking }
            {
                const bool bSSLSetupFailed = _pSSL == nullptr || _pReadBio == nullptr || _pWriteBio == nullptr;
                if ( bSSLSetupFailed )
                {
                    SSL_free( _pSSL ); // BIO 를 넘기기 전이라 BIO 는 소멸자가 따로 놓는다
                    _pSSL = nullptr;
                    (void)fail( "SSL_new failed" );
                    return;
                }
                SSL_set_bio( _pSSL, _pReadBio, _pWriteBio ); // BIO 는 SSL 이 소유한다
                // 받은 평문의 레코드 버퍼 사본을 읽어 간 뒤 · SSL_free 때 OPENSSL_cleanse 로 지운다(OpenSSL 3.0+, 기본은 다음 레코드가 덮을 때까지 남긴다).
                // 보내기 평문은 TLS 가 버퍼에 두지 않고, 두 메모리 BIO 에는 암호문만 지난다. https://docs.openssl.org/3.6/man3/SSL_CTX_set_options/
                (void)SSL_set_options( _pSSL, SSL_OP_CLEANSE_PLAINTEXT );
                if ( role == NetPeerRole::Server )
                {
                    SSL_set_accept_state( _pSSL );
                    return;
                }
                SSL_set_connect_state( _pSSL );
                if ( serverName.empty() == false )
                {
                    (void)SSL_set_tlsext_host_name( _pSSL, serverName.c_str() ); // SNI 는 알림일 뿐이다 — 실패해도 검증은 아래가 한다
                    // 인증서 SAN 이 같아야 검증이 통과한다. IP 글자면 IP 로, 아니면 DNS 이름으로 걸고, 둘 다 못 걸면 이름 검증 없이 잇지 않는다.
                    // 출처: https://docs.openssl.org/4.1/man3/SSL_set1_host/
                    const bool bNameSet = SSL_set1_ipaddr( _pSSL, serverName.c_str() ) == 1 || SSL_set1_dnsname( _pSSL, serverName.c_str() ) == 1;
                    if ( bNameSet == false )
                    {
                        (void)fail( "the expected server name could not be set on the TLS session" );
                        return;
                    }
                }
                advanceHandshake(); // ClientHello
            }

            ~OpenSSLSession() override
            {
                if ( _pSSL != nullptr )
                {
                    SSL_free( _pSSL );
                    return;
                }
                BIO_free( _pReadBio ); // SSL 에 넘기지 못한 BIO
                BIO_free( _pWriteBio );
            }

            OpenSSLSession( const OpenSSLSession& )            = delete;
            OpenSSLSession& operator=( const OpenSSLSession& ) = delete;

            TLSSessionState getState() const override { return _state; }
            const utf8*     getFailureText() const override { return _failureText.c_str(); }

            [[nodiscard]] bool feedCiphertext( const uint8* pData, int32 size ) override
            {
                if ( _state == TLSSessionState::Failed )
                    return false;
                if ( size > 0 && BIO_write( _pReadBio, pData, size ) != size )
                    return fail( "BIO_write failed" );
                if ( _state == TLSSessionState::Handshaking )
                    advanceHandshake();
                return _state != TLSSessionState::Failed;
            }

            [[nodiscard]] bool readPlaintext( SecretBuffer& outBytes ) override
            {
                if ( _state != TLSSessionState::Established )
                    return _state != TLSSessionState::Failed;
                uint8 arrBuffer[constant::buffer::kMax8192];
                int32 touched = 0; // 스택 버퍼에서 평문이 닿은 앞부분 — 나갈 때 그만큼만 지운다
                bool  bRead   = true;
                for ( ;; )
                {
                    // TLS I/O 앞에는 스레드의 오류 큐가 비어 있어야 `SSL_get_error` 가 맞다 — 다른 세션 · AEAD 가 남긴 오류가 이 세션을 끊는다.
                    // 출처: https://docs.openssl.org/3.6/man3/SSL_get_error/
                    ERR_clear_error();
                    const int32 read = SSL_read( _pSSL, arrBuffer, static_cast<int32>( sizeof( arrBuffer ) ) );
                    if ( read > 0 )
                    {
                        touched = read > touched ? read : touched;
                        outBytes.append( arrBuffer, static_cast<size_t>( read ) );
                        continue;
                    }
                    const int32 error = SSL_get_error( _pSSL, read );
                    if ( error == SSL_ERROR_ZERO_RETURN )
                        _state = TLSSessionState::Closed; // 저쪽 close_notify
                    else if ( error != SSL_ERROR_WANT_READ && error != SSL_ERROR_WANT_WRITE )
                        bRead = fail( OpenSSLNetSecurityProviderInternal::takeErrorText() ); // 변조된 레코드는 여기(bad record mac)
                    break;
                }
                Memory::secureZero( arrBuffer, static_cast<size_t>( touched ) );
                return bRead;
            }

            [[nodiscard]] bool writePlaintext( const uint8* pData, int32 size ) override
            {
                if ( _state == TLSSessionState::Handshaking )
                {
                    _pendingBytes.append( pData, static_cast<size_t>( size ) );
                    return true;
                }
                if ( _state != TLSSessionState::Established )
                    return false;
                return writeEstablished( pData, size );
            }

            void takeCiphertext( vector<uint8>& outBytes ) override
            {
                if ( _pWriteBio == nullptr )
                    return;
                const size_t pending = BIO_ctrl_pending( _pWriteBio );
                if ( pending == 0 )
                    return;
                const size_t offset = outBytes.size();
                outBytes.resize( offset + pending );
                const int32 read = BIO_read( _pWriteBio, outBytes.data() + offset, static_cast<int32>( pending ) );
                outBytes.resize( offset + static_cast<size_t>( read > 0 ? read : 0 ) );
            }

            void close() override
            {
                if ( _state == TLSSessionState::Established )
                    (void)SSL_shutdown( _pSSL );
                if ( _state != TLSSessionState::Failed )
                    _state = TLSSessionState::Closed;
            }

            string getNegotiatedProtocol() const override
            {
                if ( _pSSL == nullptr || _state != TLSSessionState::Established )
                    return {};
                const uint8* pProtocol = nullptr;
                uint32       length    = 0;
                SSL_get0_alpn_selected( _pSSL, &pProtocol, &length );
                if ( pProtocol == nullptr )
                    return {};
                return string( reinterpret_cast<const utf8*>( pProtocol ), length );
            }

        private:
            bool fail( const string& text )
            {
                _state       = TLSSessionState::Failed;
                _failureText = text;
                return false;
            }

            [[nodiscard]] bool writeEstablished( const uint8* pData, int32 size )
            {
                int32 offset = 0;
                while ( offset < size )
                {
                    ERR_clear_error();                                                       // `SSL_get_error` 를 부르지 않지만 실패 글(`takeErrorText`)에 남의 오류가 섞이지 않게
                    const int32 written = SSL_write( _pSSL, pData + offset, size - offset ); // 메모리 BIO 라 늘 다 받는다
                    if ( written <= 0 )
                        return fail( OpenSSLNetSecurityProviderInternal::takeErrorText() );
                    offset += written;
                }
                return true;
            }

            void advanceHandshake()
            {
                ERR_clear_error(); // `SSL_get_error` 의 전제(`readPlaintext` 의 출처)
                const int32 result = SSL_do_handshake( _pSSL );
                if ( result == 1 )
                {
                    if ( _pinnedSHA256Hex.empty() == false && matchesPin() == false )
                    {
                        (void)fail( "server certificate does not match the pinned SHA-256" );
                        return;
                    }
                    _state = TLSSessionState::Established;
                    if ( _pendingBytes.empty() == false )
                    {
                        // 실패는 fail 이 상태(Failed)와 오류 글자로 남긴다
                        (void)writeEstablished( _pendingBytes.data(), static_cast<int32>( _pendingBytes.size() ) );
                        _pendingBytes.secureZero();
                    }
                    return;
                }
                const int32 error = SSL_get_error( _pSSL, result );
                if ( error == SSL_ERROR_WANT_READ || error == SSL_ERROR_WANT_WRITE )
                    return;
                const bool bVerifyFailed = SSL_get_verify_result( _pSSL ) != X509_V_OK;
                (void)fail( bVerifyFailed ? string( X509_verify_cert_error_string( SSL_get_verify_result( _pSSL ) ) ) : OpenSSLNetSecurityProviderInternal::takeErrorText() );
                ERR_clear_error();
            }

            bool matchesPin() const
            {
                X509* pPeer = SSL_get1_peer_certificate( _pSSL );
                if ( pPeer == nullptr )
                    return false;
                string     hex;
                const bool bComputed = OpenSSLNetSecurityProviderInternal::computeSHA256Hex( pPeer, hex );
                X509_free( pPeer );
                return bComputed && hex == _pinnedSHA256Hex;
            }

        private:
            SecretBuffer    _pendingBytes; ///< 핸드셰이크 전에 받은 평문(HTTP 요청 머리의 토큰). 보낸 뒤 지운다
            string          _pinnedSHA256Hex;
            string          _failureText;
            SSL*            _pSSL;
            BIO*            _pReadBio;
            BIO*            _pWriteBio;
            TLSSessionState _state;
        };

        class OpenSSLContext final : public ITLSContext
        {
        public:
            /** @param alpnWire `makeALPNWire` 로 이미 만든 와이어 형식이다(컨텍스트를 만드는 쪽이 같은 목록으로 한 번 만들었다). */
            OpenSSLContext( SSL_CTX* pContext, const TLSContextDesc& settings, string&& alpnWire )
                : _serverName{ settings._serverName }
                , _pinnedSHA256Hex{ settings._pinnedCertificateSHA256Hex }
                , _alpnWire{ std::move( alpnWire ) }
                , _pContext{ pContext }
                , _role{ settings._role }
            {
                // 콜백 인자가 이 객체의 멤버라 객체가 선 뒤에 건다(복사 · 이동이 막혀 주소가 바뀌지 않는다)
                if ( _role == NetPeerRole::Server && _alpnWire.empty() == false )
                    SSL_CTX_set_alpn_select_cb( _pContext, &selectALPN, &_alpnWire );
            }

            /**
             * @brief ALPN 와이어 형식입니다: 이름마다 길이 1 바이트 + 이름을 목록 순서(좋아하는 순서)로 잇는다. 이름 하나라도 비었거나 255 바이트를 넘으면 빈 문자열.
             * @details 출처: https://docs.openssl.org/3.6/man3/SSL_CTX_set_alpn_select_cb/#notes "a vector of nonempty, 8-bit length-prefixed, byte strings ... Each string is limited to 255 bytes."
             */
            static string makeALPNWire( const vector<string>& listProtocol )
            {
                string wire;
                for ( const string& protocol : listProtocol )
                {
                    if ( protocol.empty() || protocol.size() > kMaxALPNNameSize )
                        return {};
                    wire.push_back( static_cast<utf8>( protocol.size() ) );
                    wire.append( protocol.data(), protocol.size() );
                }
                return wire;
            }
            ~OpenSSLContext() override { SSL_CTX_free( _pContext ); }

            OpenSSLContext( const OpenSSLContext& )            = delete;
            OpenSSLContext& operator=( const OpenSSLContext& ) = delete;

            unique_ptr<ITLSSession> createSession() override { return sw::make_unique<OpenSSLSession>( _pContext, _role, _serverName, _pinnedSHA256Hex ); }
            NetPeerRole             getRole() const override { return _role; }

        private:
            static constexpr size_t kMaxALPNNameSize = 255; ///< 이름 길이를 1 바이트로 적는다

            /** @brief 서버의 ALPN 선택 — 설정한 목록에서 클라이언트도 제시한 첫 이름을 고르고, 겹치는 이름이 없으면 ALPN 없이 진행한다(거절은 부르는 쪽이 협상 결과를 보고 정한다). */
            static int32 selectALPN( SSL* /*pSSL*/, const uint8** ppOut, uint8* pOutLength, const uint8* pIn, uint32 inLength, void* pArgument )
            {
                const string* pWire   = static_cast<const string*>( pArgument );
                uint8*        pPicked = nullptr;
                const int32   result  = SSL_select_next_proto( &pPicked, pOutLength, reinterpret_cast<const uint8*>( pWire->data() ),
                                                               static_cast<uint32>( pWire->size() ), pIn, inLength );
                if ( result != OPENSSL_NPN_NEGOTIATED )
                    return SSL_TLSEXT_ERR_NOACK;
                *ppOut = pPicked;
                return SSL_TLSEXT_ERR_OK;
            }

            string      _serverName;
            string      _pinnedSHA256Hex;
            string      _alpnWire;
            SSL_CTX*    _pContext;
            NetPeerRole _role;
        };
    } // namespace

    bool OpenSSLNetSecurityProvider::fillRandomBytes( uint8* pOut, int32 size )
    {
        return size <= 0 || RAND_bytes( pOut, size ) == 1;
    }

    bool OpenSSLNetSecurityProvider::tryMakeX25519KeyPair( NetX25519KeyPair& outKeyPair )
    {
        EVP_PKEY* pKey = EVP_PKEY_Q_keygen( nullptr, nullptr, "X25519" );
        if ( pKey == nullptr )
            return false;
        size_t     publicSize  = NetSecurityConstant::kX25519KeySize;
        size_t     privateSize = NetSecurityConstant::kX25519KeySize;
        const bool bExtracted  = EVP_PKEY_get_raw_public_key( pKey, outKeyPair._arrPublicKey, &publicSize ) == 1 &&
                                 EVP_PKEY_get_raw_private_key( pKey, outKeyPair._arrPrivateKey, &privateSize ) == 1;
        EVP_PKEY_free( pKey );
        return bExtracted;
    }

    bool OpenSSLNetSecurityProvider::tryComputeX25519SharedSecret( const uint8* pPrivateKey, const uint8* pPeerPublicKey, uint8* pOutSecret )
    {
        EVP_PKEY*     pPrivate = EVP_PKEY_new_raw_private_key( EVP_PKEY_X25519, nullptr, pPrivateKey, NetSecurityConstant::kX25519KeySize );
        EVP_PKEY*     pPeer    = EVP_PKEY_new_raw_public_key( EVP_PKEY_X25519, nullptr, pPeerPublicKey, NetSecurityConstant::kX25519KeySize );
        EVP_PKEY_CTX* pContext = pPrivate != nullptr ? EVP_PKEY_CTX_new( pPrivate, nullptr ) : nullptr;
        size_t        size     = NetSecurityConstant::kX25519KeySize;
        bool          bDerived = pContext != nullptr && pPeer != nullptr && EVP_PKEY_derive_init( pContext ) == 1 && EVP_PKEY_derive_set_peer( pContext, pPeer ) == 1 &&
                                 EVP_PKEY_derive( pContext, pOutSecret, &size ) == 1 && size == static_cast<size_t>( NetSecurityConstant::kX25519KeySize );
        // 작은 차수 점(위조한 공개 키)이면 공유 비밀이 0 이다 — OpenSSL 은 이미 실패로 돌려주지만 한 번 더 본다.
        uint8 accumulated = 0;
        for ( int32 index = 0; bDerived && index < NetSecurityConstant::kX25519KeySize; ++index )
        {
            accumulated |= pOutSecret[index];
        }
        bDerived = bDerived && accumulated != 0;
        if ( bDerived == false )
            ERR_clear_error();
        EVP_PKEY_CTX_free( pContext );
        EVP_PKEY_free( pPeer );
        EVP_PKEY_free( pPrivate );
        return bDerived;
    }

    bool OpenSSLNetSecurityProvider::tryComputeHKDFSHA256( const uint8* pSecret, int32 secretSize, const uint8* pSalt, int32 saltSize, const uint8* pInfo, int32 infoSize,
                                                           uint8* pOut, int32 outSize )
    {
        EVP_KDF*     pKdf     = EVP_KDF_fetch( nullptr, OSSL_KDF_NAME_HKDF, nullptr );
        EVP_KDF_CTX* pContext = pKdf != nullptr ? EVP_KDF_CTX_new( pKdf ) : nullptr;
        EVP_KDF_free( pKdf );
        if ( pContext == nullptr )
            return false;
        utf8       arrDigest[] = "SHA256";
        OSSL_PARAM arrParam[5];
        int32      paramCount  = 0;
        arrParam[paramCount++] = OSSL_PARAM_construct_utf8_string( OSSL_KDF_PARAM_DIGEST, arrDigest, 0 );
        arrParam[paramCount++] = OSSL_PARAM_construct_octet_string( OSSL_KDF_PARAM_KEY, const_cast<uint8*>( pSecret ), static_cast<size_t>( secretSize ) );
        if ( saltSize > 0 )
            arrParam[paramCount++] = OSSL_PARAM_construct_octet_string( OSSL_KDF_PARAM_SALT, const_cast<uint8*>( pSalt ), static_cast<size_t>( saltSize ) );
        if ( infoSize > 0 )
            arrParam[paramCount++] = OSSL_PARAM_construct_octet_string( OSSL_KDF_PARAM_INFO, const_cast<uint8*>( pInfo ), static_cast<size_t>( infoSize ) );
        arrParam[paramCount] = OSSL_PARAM_construct_end();
        const bool bDerived  = EVP_KDF_derive( pContext, pOut, static_cast<size_t>( outSize ), arrParam ) == 1;
        if ( bDerived == false )
            SW_LOG_ERROR_ID( "OpenSSLNetSecurity.HKDFSHA256Failed", "HKDF-SHA256 failed: %#", OpenSSLNetSecurityProviderInternal::takeErrorText().c_str() );
        EVP_KDF_CTX_free( pContext );
        return bDerived;
    }

    bool OpenSSLNetSecurityProvider::tryComputePasswordHash( const uint8* pPassword, int32 passwordSize, const uint8* pSalt, int32 saltSize, const NetPasswordHashParams& params,
                                                             uint8* pOut, int32 outSize )
    {
        // Argon2id 는 OpenSSL 3.2 부터(EVP_KDF "ARGON2ID"). 스레드는 1 — 서버가 요청마다 스레드를 늘리지 않게(병렬도는 레인 수로만, 결과는 스레드 수와 무관).
        EVP_KDF*     pKdf     = EVP_KDF_fetch( nullptr, "ARGON2ID", nullptr );
        EVP_KDF_CTX* pContext = pKdf != nullptr ? EVP_KDF_CTX_new( pKdf ) : nullptr;
        EVP_KDF_free( pKdf );
        if ( pContext == nullptr )
        {
            SW_LOG_ERROR_ID( "OpenSSLNetSecurity.Argon2idNotAvailableOpenSSL", "Argon2id is not available in this OpenSSL build: %#", OpenSSLNetSecurityProviderInternal::takeErrorText().c_str() );
            return false;
        }
        uint8      emptyPassword  = 0; // 빈 비밀번호에도 널이 아닌 포인터를 준다
        uint32     iterationCount = params._iterationCount;
        uint32     laneCount      = params._parallelism;
        uint32     memoryKiB      = params._memoryKiB;
        uint32     threadCount    = 1;
        uint8*     pPasswordBytes = passwordSize > 0 ? const_cast<uint8*>( pPassword ) : &emptyPassword;
        OSSL_PARAM arrParam[]     = { OSSL_PARAM_construct_octet_string( OSSL_KDF_PARAM_PASSWORD, pPasswordBytes, static_cast<size_t>( passwordSize > 0 ? passwordSize : 0 ) ),
                                      OSSL_PARAM_construct_octet_string( OSSL_KDF_PARAM_SALT, const_cast<uint8*>( pSalt ), static_cast<size_t>( saltSize ) ),
                                      OSSL_PARAM_construct_uint32( OSSL_KDF_PARAM_ITER, &iterationCount ),
                                      OSSL_PARAM_construct_uint32( OSSL_KDF_PARAM_THREADS, &threadCount ),
                                      OSSL_PARAM_construct_uint32( OSSL_KDF_PARAM_ARGON2_LANES, &laneCount ),
                                      OSSL_PARAM_construct_uint32( OSSL_KDF_PARAM_ARGON2_MEMCOST, &memoryKiB ),
                                      OSSL_PARAM_construct_end() };
        const bool bDerived       = EVP_KDF_derive( pContext, pOut, static_cast<size_t>( outSize ), arrParam ) == 1;
        if ( bDerived == false )
            SW_LOG_ERROR_ID( "OpenSSLNetSecurity.Argon2idFailed", "Argon2id failed: %#", OpenSSLNetSecurityProviderInternal::takeErrorText().c_str() );
        EVP_KDF_CTX_free( pContext );
        return bDerived;
    }

    unique_ptr<INetAEAD> OpenSSLNetSecurityProvider::createAEAD( NetAEADAlgorithm algorithm, const uint8* pKey )
    {
        const EVP_CIPHER*         pCipher = algorithm == NetAEADAlgorithm::AES256Gcm ? EVP_aes_256_gcm() : EVP_chacha20_poly1305();
        unique_ptr<OpenSSLSealer> aead    = sw::make_unique<OpenSSLSealer>( pCipher, pKey );
        if ( aead->isValid() == false )
        {
            SW_LOG_ERROR_ID( "OpenSSLNetSecurity.CouldNotCreateAEAD", "Could not create an AEAD context: %#", OpenSSLNetSecurityProviderInternal::takeErrorText().c_str() );
            return nullptr;
        }
        return aead;
    }

    expected<unique_ptr<ITLSContext>> OpenSSLNetSecurityProvider::createTLSContext( const TLSContextDesc& settings )
    {
        using Internal = OpenSSLNetSecurityProviderInternal;
        ERR_clear_error();
        const bool bServer  = settings._role == NetPeerRole::Server;
        SSL_CTX*   pContext = SSL_CTX_new( bServer ? TLS_server_method() : TLS_client_method() );
        bool       bReady   = pContext != nullptr && SSL_CTX_set_min_proto_version( pContext, Internal::toOpenSSLVersion( settings._minVersion ) ) == 1 &&
                              SSL_CTX_set_max_proto_version( pContext, Internal::toOpenSSLVersion( settings._maxVersion ) ) == 1;
        // 쓸 수 없는 ALPN 이름을 받으면 컨텍스트를 만들지 않는다. ALPN 없이 서면 부르는 쪽이 청한 프로토콜 협상이 말없이 빠진다.
        string alpnWire = OpenSSLContext::makeALPNWire( settings._listALPNProtocol );
        bReady          = bReady && alpnWire.empty() == settings._listALPNProtocol.empty();
        if ( bReady && bServer )
        {
            Internal::CertificateList certificates;
            Internal::readCertificates( settings._certificatePEM, certificates );
            const vector<X509*>& listCertificate = certificates._listCertificate;
            BIO*                 pKeyBio         = BIO_new_mem_buf( settings._privateKeyPEM.data(), static_cast<int32>( settings._privateKeyPEM.size() ) );
            EVP_PKEY*            pKey            = pKeyBio != nullptr ? PEM_read_bio_PrivateKey( pKeyBio, nullptr, &Internal::providePassphrase,
                                                                                                 const_cast<SecretBuffer*>( &settings._privateKeyPassphrase ) )
                                                                      : nullptr;
            BIO_free( pKeyBio );
            bReady = listCertificate.empty() == false && pKey != nullptr && SSL_CTX_use_certificate( pContext, listCertificate[0] ) == 1;
            for ( size_t index = 1; bReady && index < listCertificate.size(); ++index )
            {
                bReady = SSL_CTX_add1_chain_cert( pContext, listCertificate[index] ) == 1; // 중간 인증서 — add1 은 참조 횟수를 늘린다
            }
            bReady = bReady && SSL_CTX_use_PrivateKey( pContext, pKey ) == 1 && SSL_CTX_check_private_key( pContext ) == 1;
            EVP_PKEY_free( pKey );
        }
        else if ( bReady )
        {
            Internal::CertificateList trust;
            Internal::readCertificates( settings._trustPEM, trust );
            X509_STORE* pStore = SSL_CTX_get_cert_store( pContext );
            bReady             = trust._listCertificate.empty() == false;
            for ( X509* pCertificate : trust._listCertificate )
            {
                bReady = bReady && X509_STORE_add_cert( pStore, pCertificate ) == 1;
            }
            // 신뢰 목록에 포함된 끝 인증서(개발용 자체 서명 · 고정한 서버 인증서)를 CA 없이 그대로 믿는다.
            X509_VERIFY_PARAM_set_flags( SSL_CTX_get0_param( pContext ), X509_V_FLAG_PARTIAL_CHAIN );
            SSL_CTX_set_verify( pContext, SSL_VERIFY_PEER, nullptr );
            if ( alpnWire.empty() == false )
                bReady = bReady && SSL_CTX_set_alpn_protos( pContext, reinterpret_cast<const uint8*>( alpnWire.data() ), static_cast<uint32>( alpnWire.size() ) ) == 0; // 0 이 성공
        }
        if ( bReady == false )
        {
            Error error{ ErrorKind::ExternalFailure, "OpenSSL could not create the TLS context", Internal::takeErrorText() };
            SSL_CTX_free( pContext );
            return unexpected( error );
        }
        return unique_ptr<ITLSContext>{ sw::make_unique<OpenSSLContext>( pContext, settings, std::move( alpnWire ) ) };
    }

    bool OpenSSLNetSecurityProvider::tryMakeSelfSignedCertificate( string_view commonName, int32 validDays, string& outCertificatePEM, SecretBuffer& outPrivateKeyPEM )
    {
        using Internal                                      = OpenSSLNetSecurityProviderInternal;
        utf8                                     arrCurve[] = "P-256"; // 가변 인자 keygen 이 const 가 아닌 문자열을 받는다
        EVP_PKEY*                                pKey       = EVP_PKEY_Q_keygen( nullptr, nullptr, "EC", arrCurve );
        const string                             name( commonName );
        StringBuilder<constant::buffer::kMax512> alternativeNameBuilder;
        alternativeNameBuilder.appendFormat( "DNS:%#,DNS:localhost,IP:127.0.0.1", name );
        const string                                        alternativeName = alternativeNameBuilder.toString();
        const std::initializer_list<Internal::ExtensionRow> listExtension   = {
            { NID_subject_alt_name,     alternativeName.c_str()},
            {NID_basic_constraints,         "critical,CA:FALSE"},
            {        NID_key_usage, "critical,digitalSignature"},
            {    NID_ext_key_usage,                "serverAuth"}
        };
        X509*      pCertificate = pKey != nullptr ? Internal::makeCertificate( pKey, name.c_str(), nullptr, nullptr, listExtension, {}, validDays ) : nullptr;
        const bool bSigned      = pCertificate != nullptr && Internal::writeCertificatePEM( pCertificate, outCertificatePEM ) && Internal::writePrivateKeyPEM( pKey, outPrivateKeyPEM );
        if ( bSigned == false )
            SW_LOG_ERROR_ID( "OpenSSLNetSecurity.CouldNotCreateSelf", "Could not create a self-signed certificate: %#", Internal::takeErrorText().c_str() );
        X509_free( pCertificate );
        EVP_PKEY_free( pKey );
        return bSigned;
    }

    bool OpenSSLNetSecurityProvider::tryComputeCertificateSHA256( const string& certificatePEM, string& outHex )
    {
        using Internal = OpenSSLNetSecurityProviderInternal;
        Internal::CertificateList certificates;
        Internal::readCertificates( certificatePEM, certificates );
        return certificates._listCertificate.empty() == false && Internal::computeSHA256Hex( certificates._listCertificate[0], outHex );
    }

    bool OpenSSLNetSecurityProvider::tryComputeSHA256( const uint8* pData, int32 dataSize, uint8* pOutDigest )
    {
        const bool bInvalidDigestArguments = pOutDigest == nullptr || dataSize < 0 || ( pData == nullptr && dataSize > 0 );
        if ( bInvalidDigestArguments )
            return false;
        uint32 digestSize = 0;
        return EVP_Digest( pData, static_cast<size_t>( dataSize ), pOutDigest, &digestSize, EVP_sha256(), nullptr ) == 1 && digestSize == OpenSSLNetSecurityProviderInternal::kSHA256DigestBytes;
    }

    bool OpenSSLNetSecurityProvider::verifySignature( const NetPublicKey& publicKey, const uint8* pData, int32 dataSize, const uint8* pSignature, int32 signatureSize )
    {
        using Internal                        = OpenSSLNetSecurityProviderInternal;
        const bool bInvalidSignatureArguments = pSignature == nullptr || signatureSize <= 0 || dataSize < 0;
        if ( bInvalidSignatureArguments )
            return false;
        EVP_PKEY* pKey = Internal::createPublicKey( publicKey );
        if ( pKey == nullptr )
        {
            ERR_clear_error();
            return false;
        }
        const bool    bRsa      = publicKey._algorithm == NetSignatureAlgorithm::RsaPkcs1SHA256;
        const bool    bStrongOk = bRsa == false || EVP_PKEY_get_bits( pKey ) >= Internal::kMinRsaBits;
        vector<uint8> derSignatureBytes;
        const bool    bShapeOk    = bRsa || Internal::convertRawToDer( pSignature, signatureSize, derSignatureBytes );
        const uint8*  pChecked    = bRsa ? pSignature : derSignatureBytes.data();
        const size_t  checkedSize = bRsa ? static_cast<size_t>( signatureSize ) : derSignatureBytes.size();
        EVP_MD_CTX*   pDigest     = EVP_MD_CTX_new();
        const bool    bVerified   = bStrongOk && bShapeOk && pDigest != nullptr && EVP_DigestVerifyInit( pDigest, nullptr, EVP_sha256(), nullptr, pKey ) == 1 &&
                                    EVP_DigestVerify( pDigest, pChecked, checkedSize, pData, static_cast<size_t>( dataSize ) ) == 1;
        EVP_MD_CTX_free( pDigest );
        EVP_PKEY_free( pKey );
        ERR_clear_error(); // 틀린 서명은 정상 흐름이다 — 오류 큐를 남기지 않는다
        return bVerified;
    }

    bool OpenSSLNetSecurityProvider::tryMakeSigningKeyPair( NetSignatureAlgorithm algorithm, string& outPrivateKeyPEM, NetPublicKey& outPublicKey )
    {
        using Internal        = OpenSSLNetSecurityProviderInternal;
        utf8       arrCurve[] = "P-256";
        const bool bRsa       = algorithm == NetSignatureAlgorithm::RsaPkcs1SHA256;
        EVP_PKEY*  pKey       = nullptr;
        if ( bRsa )
            pKey = EVP_PKEY_Q_keygen( nullptr, nullptr, "RSA", static_cast<size_t>( Internal::kMinRsaBits ) );
        else
            pKey = EVP_PKEY_Q_keygen( nullptr, nullptr, "EC", arrCurve );
        const bool bMade = Internal::readPublicKey( pKey, outPublicKey ) && Internal::writePrivateKeyPEM( pKey, outPrivateKeyPEM );
        if ( bMade == false )
            SW_LOG_ERROR_ID( "OpenSSLNetSecurity.CouldNotCreateSigning", "Could not create a signing key pair: %#", Internal::takeErrorText().c_str() );
        EVP_PKEY_free( pKey );
        return bMade;
    }

    bool OpenSSLNetSecurityProvider::signData( NetSignatureAlgorithm algorithm, string_view privateKeyPEM, const uint8* pData, int32 dataSize, vector<uint8>& outSignatureBytes )
    {
        using Internal = OpenSSLNetSecurityProviderInternal;
        outSignatureBytes.clear();
        const bool bMissingData = pData == nullptr && dataSize > 0;
        if ( dataSize < 0 || bMissingData )
            return false;
        BIO* pKeyBio = BIO_new_mem_buf( privateKeyPEM.data(), static_cast<int32>( privateKeyPEM.size() ) );
        // 콜백이 비면 OpenSSL 기본 콜백이 암호 걸린 키의 암호를 콘솔에서 물어 서버 스레드가 멈춘다. 암호 없는 콜백은 0 을 돌려 읽기를 실패시킨다
        EVP_PKEY*     pKey       = pKeyBio != nullptr ? PEM_read_bio_PrivateKey( pKeyBio, nullptr, &Internal::providePassphrase, nullptr ) : nullptr;
        const bool    bTypeOk    = pKey != nullptr && EVP_PKEY_is_a( pKey, algorithm == NetSignatureAlgorithm::RsaPkcs1SHA256 ? "RSA" : "EC" ) == 1;
        EVP_MD_CTX*   pDigest    = EVP_MD_CTX_new();
        size_t        signedSize = 0;
        bool          bSigned    = bTypeOk && pDigest != nullptr && EVP_DigestSignInit( pDigest, nullptr, EVP_sha256(), nullptr, pKey ) == 1 &&
                                   EVP_DigestSign( pDigest, nullptr, &signedSize, pData, static_cast<size_t>( dataSize ) ) == 1;
        vector<uint8> signature( signedSize, 0 );
        bSigned = bSigned && EVP_DigestSign( pDigest, signature.data(), &signedSize, pData, static_cast<size_t>( dataSize ) ) == 1;
        signature.resize( signedSize );
        if ( bSigned && algorithm == NetSignatureAlgorithm::EcdsaP256Sha256 )
            bSigned = Internal::convertDerToRaw( signature, outSignatureBytes );
        else if ( bSigned )
            outSignatureBytes = std::move( signature );
        if ( bSigned == false )
            SW_LOG_ERROR_ID( "OpenSSLNetSecurity.CouldNotSign", "Could not sign: %#", OpenSSLNetSecurityProviderInternal::takeErrorText().c_str() );
        EVP_MD_CTX_free( pDigest );
        EVP_PKEY_free( pKey );
        BIO_free( pKeyBio );
        return bSigned;
    }
    bool OpenSSLNetSecurityProvider::verifyCertificateChain( const vector<vector<uint8>>& listChainDer, const string& trustedRootsPEM, int64 unixSeconds, string_view leafRequiredOid,
                                                             string_view issuerRequiredOid, NetPublicKey& outLeafPublicKey )
    {
        using Internal       = OpenSSLNetSecurityProviderInternal;
        outLeafPublicKey     = NetPublicKey{};
        const bool bLengthOk = listChainDer.empty() == false && listChainDer.size() <= Internal::kMaxChainLength;
        if ( bLengthOk == false )
            return false;
        Internal::CertificateList chain;
        vector<X509*>&            listCertificate = chain._listCertificate;
        bool                      bParsed         = true;
        for ( const vector<uint8>& der : listChainDer )
        {
            const uint8* pCursor      = der.data();
            X509*        pCertificate = der.empty() ? nullptr : d2i_X509( nullptr, &pCursor, static_cast<int32>( der.size() ) );
            if ( pCertificate == nullptr )
            {
                bParsed = false;
                break;
            }
            listCertificate.push_back( pCertificate );
        }
        Internal::CertificateList roots;
        Internal::readCertificates( trustedRootsPEM, roots );
        X509_STORE*     pStore       = X509_STORE_new();
        X509_STORE_CTX* pContext     = X509_STORE_CTX_new();
        STACK_OF( X509 )* pUntrusted = sk_X509_new_null();
        bool bVerified               = bParsed && roots._listCertificate.empty() == false && pStore != nullptr && pContext != nullptr && pUntrusted != nullptr;
        for ( X509* pRoot : roots._listCertificate )
        {
            bVerified = bVerified && X509_STORE_add_cert( pStore, pRoot ) == 1;
        }
        for ( size_t index = 1; bVerified && index < listCertificate.size(); ++index )
        {
            bVerified = sk_X509_push( pUntrusted, listCertificate[index] ) > 0; // 스택은 소유하지 않는다
        }
        bVerified = bVerified && X509_STORE_CTX_init( pContext, pStore, listCertificate[0], pUntrusted ) == 1;
        if ( bVerified )
        {
            X509_STORE_CTX_set_time( pContext, 0, static_cast<time_t>( unixSeconds ) );
            bVerified = X509_verify_cert( pContext ) == 1;
        }
        if ( bVerified )
        {
            // 확인된 사슬의 둘째(리프를 발급한 인증서)가 표지를 가져야 한다 — 같은 루트가 발급한 다른 인증서로 서명을 꾸미지 못하게 한다.
            STACK_OF( X509 )* pChain = X509_STORE_CTX_get0_chain( pContext );
            X509*      pIssuer       = pChain != nullptr && sk_X509_num( pChain ) >= 2 ? sk_X509_value( pChain, 1 ) : nullptr;
            const bool bLeafOk       = leafRequiredOid.empty() || Internal::hasExtension( listCertificate[0], leafRequiredOid );
            const bool bIssuerOk     = issuerRequiredOid.empty() || ( pIssuer != nullptr && Internal::hasExtension( pIssuer, issuerRequiredOid ) );
            bVerified                = bLeafOk && bIssuerOk && Internal::readPublicKey( X509_get0_pubkey( listCertificate[0] ), outLeafPublicKey );
        }
        ERR_clear_error(); // 틀린 사슬은 정상 흐름이다 — 오류 큐를 남기지 않는다
        sk_X509_free( pUntrusted );
        X509_STORE_CTX_free( pContext );
        X509_STORE_free( pStore );
        return bVerified;
    }

    bool OpenSSLNetSecurityProvider::tryMakeTestCertificateChain( int32 validDays, string_view leafOid, string_view issuerOid, vector<string>& outListChainPEM, string& outLeafPrivateKeyPEM )
    {
        using Internal = OpenSSLNetSecurityProviderInternal;
        outListChainPEM.clear();
        outLeafPrivateKeyPEM.clear();
        utf8                                                arrCurve[]             = "P-256";
        EVP_PKEY*                                           pRootKey               = EVP_PKEY_Q_keygen( nullptr, nullptr, "EC", arrCurve );
        EVP_PKEY*                                           pIssuerKey             = EVP_PKEY_Q_keygen( nullptr, nullptr, "EC", arrCurve );
        EVP_PKEY*                                           pLeafKey               = EVP_PKEY_Q_keygen( nullptr, nullptr, "EC", arrCurve );
        const std::initializer_list<Internal::ExtensionRow> listAuthorityExtension = {
            {NID_basic_constraints,             "critical,CA:TRUE"},
            {        NID_key_usage, "critical,keyCertSign,cRLSign"}
        };
        X509* pRoot = pRootKey != nullptr ? Internal::makeCertificate( pRootKey, "Test Root CA", nullptr, nullptr, listAuthorityExtension, {}, validDays ) : nullptr;
        // NOLINTNEXTLINE(readability-suspicious-call-argument): 중간 CA 인증서다 — 그 키(pIssuerKey)가 주체이고 루트(pRoot · pRootKey)가 서명한다
        X509*                                               pIssuer           = pRoot != nullptr && pIssuerKey != nullptr ? Internal::makeCertificate( pIssuerKey, "Test Intermediate CA", pRoot, pRootKey, listAuthorityExtension, issuerOid, validDays )
                                                                                                                          : nullptr;
        const std::initializer_list<Internal::ExtensionRow> listLeafExtension = {
            {NID_basic_constraints,         "critical,CA:FALSE"},
            {        NID_key_usage, "critical,digitalSignature"}
        };
        X509* pLeaf = pIssuer != nullptr && pLeafKey != nullptr ? Internal::makeCertificate( pLeafKey, "Test Leaf", pIssuer, pIssuerKey, listLeafExtension, leafOid, validDays ) : nullptr;
        bool  bMade = pLeaf != nullptr && Internal::writePrivateKeyPEM( pLeafKey, outLeafPrivateKeyPEM );
        for ( X509* pCertificate : { pLeaf, pIssuer, pRoot } )
        {
            outListChainPEM.emplace_back();
            bMade = bMade && Internal::writeCertificatePEM( pCertificate, outListChainPEM.back() );
        }
        if ( bMade == false )
        {
            outListChainPEM.clear();
            outLeafPrivateKeyPEM.clear();
            SW_LOG_ERROR_ID( "OpenSSLNetSecurity.CouldNotCreateTest", "Could not create a test certificate chain: %#", Internal::takeErrorText().c_str() );
        }
        X509_free( pLeaf );
        X509_free( pIssuer );
        X509_free( pRoot );
        EVP_PKEY_free( pLeafKey );
        EVP_PKEY_free( pIssuerKey );
        EVP_PKEY_free( pRootKey );
        return bMade;
    }

    /**
     * @class OpenSSLNetSecuritySubsystem
     * @brief OpenSSL 제공자를 멤버로 들고 `INetSecurityProvider` 로 공개하는 모듈 서브시스템입니다. 초기화는 할 일이 없고, 종료는 모듈이 내려가기 전에 쥔 쪽(엔진의 세션 · 팩)이 놓게 한다(`retire`).
     * @details 제공자가 `Subsystem` 을 함께 상속하지 않게 수명 짝만 여기 둔다 — 제공자는 서브시스템 없이도 쓰인다(테스트). 이름 해시가 함수 서명 글이라
     *          익명 이름공간이 아닌 `sw` 에 둔다(`CacheStoreSubsystem` 와 같다).
     */
    class OpenSSLNetSecuritySubsystem final : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다. */
        SW_SUBSYSTEM_NAME( "NetSecurity", MemoryTag::Game );

        void shutdownSubsystem() override { _provider.retire(); }

        /** @brief 공개할 제공자입니다(`ModuleSubsystemRegistration` 이 `INetSecurityProvider` 로 공개한다). 이 서브시스템과 수명이 같습니다. */
        OpenSSLNetSecurityProvider& getPublishedProvider() { return _provider; }

    private:
        OpenSSLNetSecurityProvider _provider;
    };

    // 프로세스 범위 아래 GameFramework 의 자식 범위에 서고 제공자를 `INetSecurityProvider` 로 공개한다 — 엔진(팩 패치 서명)도 그 타입으로 찾는다.
    SW_MODULE_SUBSYSTEM( Process, OpenSSLNetSecuritySubsystem, INetSecurityProvider );
} // namespace sw
