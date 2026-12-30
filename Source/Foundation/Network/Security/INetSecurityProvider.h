/**
 * @file INetSecurityProvider.h
 * @brief AEAD · X25519 · HKDF-SHA256 · Argon2id · 난수 · TLS 1.3 세션 · 개발용 인증서 API입니다.
 * @details Core 와 Engine 은 이 인터페이스만 사용하고, OpenSSL 구현은 GameFramework 의 `OpenSSLNetSecuritySubsystem` 이 제공합니다.
 *          따라서 `Engine.dll` 은 `libssl` 에 의존하지 않습니다. Godot 도 TLS 와 암호 기능을 별도 인터페이스로 나누고 mbedtls 모듈에서 구현합니다.
 *
 *          TLS 세션은 소켓을 소유하지 않습니다. 엔드포인트가 암호문을 전달하고 세션에서 평문을 꺼냅니다.
 *          OpenSSL 메모리 BIO 나 SChannel 버퍼처럼 전송 계층과 암호 계층을 분리합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Network/Security/NetSecurityConstant.h"

namespace sw
{
    class INetSecurityProvider;
    class SecretBuffer;

    /**
     * @class INetAEAD
     * @brief AEAD 하나(키 고정)입니다. `seal` 은 암호문 뒤에 태그 16 바이트를 붙이고, `open` 은 태그가 틀리면 false 입니다.
     * @details 한 스레드가 씁니다(연결마다 하나). nonce 는 키마다 한 번만 — 부르는 쪽이 패킷 번호로 만든다(`NetSessionKeys::makeNonce`).
     */
    class INetAEAD
    {
    public:
        INetAEAD()          = default;
        virtual ~INetAEAD() = default;

        INetAEAD( const INetAEAD& )            = delete;
        INetAEAD& operator=( const INetAEAD& ) = delete;

        /** @brief @p pOut 은 plainSize + kAEADTagSize 바이트입니다. */
        [[nodiscard]] virtual bool seal( const uint8* pNonce, const uint8* pAad, int32 aadSize, const uint8* pPlain, int32 plainSize, uint8* pOut ) = 0;
        /** @brief @p cipherSize 는 태그 포함입니다. @p pOut 은 cipherSize - kAEADTagSize 바이트. 태그가 틀리면 false 이고 @p pOut 은 믿지 않는다. */
        [[nodiscard]] virtual bool open( const uint8* pNonce, const uint8* pAad, int32 aadSize, const uint8* pCipher, int32 cipherSize, uint8* pOut ) = 0;
    };

    /**
     * @class ITLSSession
     * @brief 메모리 위의 TLS 세션입니다 — 소켓을 모른다. 받은 암호문을 넣고 평문을 꺼내고, 평문을 넣고 보낼 암호문을 꺼냅니다.
     * @details 한 스레드가 씁니다(연결마다 하나). 핸드셰이크 · 레코드 검증이 실패하면 상태가 `Failed` 가 되고 다시 살아나지 않는다.
     */
    class ITLSSession
    {
    public:
        ITLSSession()          = default;
        virtual ~ITLSSession() = default;

        ITLSSession( const ITLSSession& )            = delete;
        ITLSSession& operator=( const ITLSSession& ) = delete;

        virtual TLSSessionState getState() const = 0;
        /** @brief 저쪽에서 받은 암호문을 넣습니다. false = 실패(변조 · 핸드셰이크 실패) — 상태 `Failed`. */
        [[nodiscard]] virtual bool feedCiphertext( const uint8* pData, int32 size ) = 0;
        /** @brief 풀린 평문을 @p outBytes 뒤에 붙입니다. false = 실패. 평문에는 토큰 · 키(HTTP 응답 · 게임 서비스 메시지)가 실리므로 지우는 버퍼에만 꺼낸다. */
        [[nodiscard]] virtual bool readPlaintext( SecretBuffer& outBytes ) = 0;
        /** @brief 보낼 평문을 넣습니다. 핸드셰이크 전이면 모아 두었다가 핸드셰이크가 끝나면 보낸다. */
        [[nodiscard]] virtual bool writePlaintext( const uint8* pData, int32 size ) = 0;
        /** @brief 저쪽에 보낼 레코드를 @p outBytes 뒤에 붙입니다. */
        virtual void takeCiphertext( vector<uint8>& outBytes ) = 0;
        /** @brief close_notify 를 보냅니다(보낼 레코드는 `takeCiphertext` 로). */
        virtual void        close()                = 0;
        virtual const utf8* getFailureText() const = 0;
        /** @brief 핸드셰이크가 끝난 뒤 협상된 ALPN 프로토콜 이름입니다. 협상하지 않았거나 합의가 없으면 빈 문자열(`TLSContextDesc::_listALPNProtocol`). */
        virtual string getNegotiatedProtocol() const = 0;
    };

    /**
     * @class ITLSContext
     * @brief TLS 컨텍스트(인증서 · 신뢰 · 판)입니다 — 연결마다 세션을 만듭니다. `createSession` 은 아무 스레드에서나.
     */
    class ITLSContext
    {
    public:
        ITLSContext()          = default;
        virtual ~ITLSContext() = default;

        ITLSContext( const ITLSContext& )            = delete;
        ITLSContext& operator=( const ITLSContext& ) = delete;

        virtual unique_ptr<ITLSSession> createSession() = 0;
    };

    /**
     * @class NetSecurityProviderRef
     * @brief 제공자보다 오래 살 수 있는 쪽(걸린 읽기 · 엔진 서비스)이 드는 제공자 참조입니다. 제공자가 내려가면(`INetSecurityProvider::retire`) 사본까지 모두 빕니다.
     * @details 제공자마다 칸이 하나이고 사본은 그 칸을 함께 든다. 알림을 구독하지 않으므로 아무 스레드에서나 복사하고 지운다. 비지 않은 참조만 있다(복사만 되고 옮겨지지 않는다).
     *          `WeakRef` 를 쓰지 않는 까닭: 한 스레드 형식이라, 다른 스레드가 부르는 중인 함수를 내려감이 기다리게 할 수 없다.
     */
    class NetSecurityProviderRef
    {
    private:
        /** @brief 제공자 하나의 칸입니다. 부르는 쪽은 공유로, 내려감은 독점으로 잡는다. 다른 잠금 안에서 잡아도 되고, 이 안에서는 제공자 함수만 부른다. */
        struct Slot
        {
            spin_lock                        _mutex{};
            INetSecurityProvider* _pProvider SW_GUARDED_BY( _mutex ){ nullptr }; ///< 내려갔으면 null
        };

    public:
        /**
         * @class ScopedAccess
         * @brief 제공자의 함수를 부르는 범위입니다. 살아 있는 동안 제공자의 내려감이 기다립니다. 이 범위 안에서 로그를 쓰거나 다른 잠금을 잡지 않습니다.
         */
        class [[nodiscard]] ScopedAccess final
        {
        public:
            explicit ScopedAccess( const NetSecurityProviderRef& provider ) SW_NO_THREAD_SAFETY_ANALYSIS
                : _lock{ provider._pSlot->_mutex },
                  _pProvider{ provider._pSlot->_pProvider }
            {
            }

            /** @brief 제공자입니다. 이미 내려갔으면 nullptr 입니다. */
            INetSecurityProvider* get() const { return _pProvider; }

        private:
            shared_lock<spin_lock> _lock;
            INetSecurityProvider*  _pProvider;
        };

        NetSecurityProviderRef( const NetSecurityProviderRef& )            = default;
        NetSecurityProviderRef& operator=( const NetSecurityProviderRef& ) = default;

    private:
        friend class INetSecurityProvider;

        /** @brief 칸은 엔진 이미지에서 만든다(`INetSecurityProvider.cpp`). 구현 모듈이 만들면 마지막 사본이 내려간 모듈의 코드로 칸을 지운다. */
        SW_API explicit NetSecurityProviderRef( INetSecurityProvider& provider );
        /** @brief 칸을 비웁니다. 부르는 중인 `ScopedAccess` 가 끝나기를 기다립니다. */
        SW_API void clear();

    private:
        shared_ptr<Slot> _pSlot; ///< null 이 아니다
    };

    /**
     * @class INetSecurityProvider
     * @brief 암호 원시 연산의 API 입니다. 모든 함수는 아무 스레드에서나 부른다(구현이 스레드 안전). `subscribeRetiring` · `retire` 만 게임 스레드다.
     * @details 구현은 모듈의 것이다. 제공자와 제공자가 만든 객체(`INetAEAD` · `ITLSContext` · `ITLSSession`)는 구현 모듈의 코드라 그 라이브러리가 내려가면 쓸 수 없다 —
     *          모듈보다 오래 사는 쪽(엔진 서비스)은 제공자만 부르면 `getRef` 의 사본을 들고, 제공자가 만든 객체를 쥐면 `subscribeRetiring` 으로 놓을 일을 건다. 구현을 든 모듈 서브시스템이 내려가기 전에 `retire` 를 부르므로,
     *          서브시스템의 종료 순서가 어떻든 쥔 쪽은 코드가 살아 있을 때 놓는다.
     */
    class SW_API INetSecurityProvider
    {
    public:
        INetSecurityProvider();
        /** @brief `retire` 를 잊은 구현도 쥔 쪽을 남기지 않습니다(이때 제공자의 가상 함수는 이미 부를 수 없다 — 쥔 쪽이 만든 객체만 놓는다). */
        virtual ~INetSecurityProvider() { retire(); }

        INetSecurityProvider( const INetSecurityProvider& )            = delete;
        INetSecurityProvider& operator=( const INetSecurityProvider& ) = delete;

        virtual const utf8* getName() const = 0;

        /** @brief 이 제공자가 내려가기 전에 부를 함수를 겁니다 — 제공자의 포인터와 제공자가 만든 객체를 모두 놓아야 합니다. 구독이 사라지면 풀립니다. */
        [[nodiscard]] Subscription subscribeRetiring( const Delegate<void()>& onRetiring ) { return _onRetiring.add( onRetiring ); }
        /** @brief 제공자보다 오래 살 수 있는 쪽이 들 참조입니다. 아무 스레드에서나 복사한다. */
        const NetSecurityProviderRef& getRef() const { return _ref; }
        /** @brief 참조를 비우고 쥔 쪽이 모두 놓게 합니다. 구현을 든 쪽이 구현을 지우기 전에 부릅니다. 두 번 불러도 됩니다. */
        void retire();

        /** @brief 암호용 난수(CSPRNG)로 채웁니다. */
        [[nodiscard]] virtual bool fillRandomBytes( uint8* pOut, int32 size )           = 0;
        [[nodiscard]] virtual bool tryMakeX25519KeyPair( NetX25519KeyPair& outKeyPair ) = 0;
        /** @brief X25519 공유 비밀 32 바이트입니다. 작은 차수 점(공유 비밀이 0)이면 false. */
        [[nodiscard]] virtual bool tryComputeX25519SharedSecret( const uint8* pPrivateKey, const uint8* pPeerPublicKey, uint8* pOutSecret ) = 0;
        /** @brief HKDF-SHA256(RFC 5869) — 소금 · 정보는 비워도 된다(크기 0). */
        [[nodiscard]] virtual bool tryComputeHKDFSHA256( const uint8* pSecret, int32 secretSize, const uint8* pSalt, int32 saltSize, const uint8* pInfo, int32 infoSize,
                                                         uint8* pOut, int32 outSize ) = 0;
        /**
         * @brief 느린 비밀번호 해시 Argon2id(RFC 9106) → @p outSize 바이트입니다.
         * @details 느리다(기본 매개변수로 수십 ms · 19 MiB) — 게임 스레드에서 부르지 않는다(계정 서버는 저장소 워커에서). 비밀번호 · 소금 외의 입력(비밀 · 연관 자료)은 쓰지 않는다.
         */
        [[nodiscard]] virtual bool tryComputePasswordHash( const uint8* pPassword, int32 passwordSize, const uint8* pSalt, int32 saltSize, const NetPasswordHashParams& params,
                                                           uint8* pOut, int32 outSize ) = 0;
        /** @brief 키를 박은 AEAD 를 만듭니다(@p pKey 는 kAEADKeySize 바이트). 실패하면 nullptr. */
        virtual unique_ptr<INetAEAD> createAEAD( NetAEADAlgorithm algorithm, const uint8* pKey ) = 0;

        /** @brief TLS 컨텍스트를 만듭니다. 실패하면 오류(바깥 라이브러리 실패는 `Error::Type::ExternalFailure`, 대상은 그 쪽 오류 글)입니다. */
        virtual expected<unique_ptr<ITLSContext>> createTLSContext( const TLSContextDesc& settings ) = 0;
        /** @brief 개발용 자체 서명 인증서(EC P-256, SAN = @p commonName · localhost · 127.0.0.1)와 키를 PEM 으로 만듭니다. 키는 지우는 그릇에만 담는다(`TLSContextDesc::_privateKeyPEM` 과 같은 형식). */
        [[nodiscard]] virtual bool tryMakeSelfSignedCertificate( string_view commonName, int32 validDays, string& outCertificatePEM, SecretBuffer& outPrivateKeyPEM ) = 0;
        /** @brief PEM 인증서(첫 장)의 DER SHA-256 을 소문자 16 진 64 자로 줍니다. */
        [[nodiscard]] virtual bool tryComputeCertificateSHA256( const string& certificatePEM, string& outHex ) = 0;
        /** @brief SHA-256 다이제스트(32 B)입니다 — PKCE 코드 확인 · 내용 해시. */
        [[nodiscard]] virtual bool tryComputeSHA256( const uint8* pData, int32 dataSize, uint8* pOutDigest ) = 0;
        /**
         * @brief 서명을 확인합니다(외부 로그인 ID 토큰). 키 구성 요소가 틀렸거나 서명이 맞지 않으면 false 입니다.
         * @details ES256 서명은 JWS 형식(r ‖ s, 64 B)이다. RSA 는 2048 비트 미만 키를 거절한다.
         */
        [[nodiscard]] virtual bool verifySignature( const NetPublicKey& publicKey, const uint8* pData, int32 dataSize, const uint8* pSignature, int32 signatureSize ) = 0;
        /** @brief 서명 키 쌍을 만듭니다 — 비밀 키는 PEM(PKCS#8), 공개 키는 구성 요소. 테스트의 가짜 발급자 · 개발 서버가 쓴다. */
        [[nodiscard]] virtual bool tryMakeSigningKeyPair( NetSignatureAlgorithm algorithm, string& outPrivateKeyPEM, NetPublicKey& outPublicKey ) = 0;
        /** @brief PEM 비밀 키로 서명합니다(ES256 은 r ‖ s 64 B) — 클라이언트 비밀 JWT(애플) · 테스트 발급자. 키는 보기로 받아 지우는 형식(`SecretText`)에서 사본 없이 넘긴다. */
        [[nodiscard]] virtual bool signData( NetSignatureAlgorithm algorithm, string_view privateKeyPEM, const uint8* pData, int32 dataSize, vector<uint8>& outSignatureBytes ) = 0;
        /**
         * @brief 인증서 사슬(DER, 리프가 먼저)이 신뢰 루트(@p trustedRootsPEM — PEM 여러 장)까지 이어지고 시각 @p unixSeconds 에 유효한지 확인해 리프의 공개 키를 꺼냅니다(스토어가 JWS 의 `x5c` 로 주는 사슬).
         * @param leafRequiredOid 비어 있지 않으면 리프가 이 OID 의 확장을 가져야 합니다. @param issuerRequiredOid 비어 있지 않으면 리프를 발급한 인증서가 가져야 합니다(애플의 사슬 표지).
         * @details 지원하지 않는 제공자도 직접 false 를 돌려준다(확인한 것처럼 true 를 주지 않는다). 순수 가상이라 새 제공자가 이 판정을 빠뜨릴 수 없다. 사슬 길이는 8 장까지.
         */
        [[nodiscard]] virtual bool verifyCertificateChain( const vector<vector<uint8>>& listChainDer, const string& trustedRootsPEM, int64 unixSeconds, string_view leafRequiredOid,
                                                           string_view issuerRequiredOid, NetPublicKey& outLeafPublicKey ) = 0;
        /**
         * @brief 루트 → 중간 → 리프(EC P-256) 인증서 사슬과 리프의 서명 키를 만듭니다 — 사슬을 확인하는 코드의 테스트가 가짜 스토어의 서명자로 씁니다.
         * @param outListChainPEM 리프, 중간, 루트 순(PEM). @param leafOid · @param issuerOid 는 비어 있지 않으면 리프 · 중간 인증서에 그 OID 의 확장을 넣는다.
         */
        [[nodiscard]] virtual bool tryMakeTestCertificateChain( int32 validDays, string_view leafOid, string_view issuerOid, vector<string>& outListChainPEM,
                                                                string& outLeafPrivateKeyPEM ) = 0;

    private:
        NetSecurityProviderRef    _ref;
        MulticastDelegate<void()> _onRetiring; ///< 쥔 쪽이 놓을 일(`subscribeRetiring`)
    };
} // namespace sw
