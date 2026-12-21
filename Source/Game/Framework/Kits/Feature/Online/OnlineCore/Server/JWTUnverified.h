/**
 * @file JWTUnverified.h
 * @brief JWT(JWS 압축 형식)를 읽고 서명하며 JWKS 키를 캐시합니다. OIDC ID 토큰 확인, 클라이언트 비밀 JWT(애플), 테스트 발급자가 씁니다.
 * @details 받아들이는 알고리즘은 RS256 과 ES256 뿐이다. 알고리즘 바꿔치기 공격을 막으려고 `none` 과 HS256 은 거절한다. 서명 확인은 네트워크 보안 제공자(OpenSSL)가 한다.
 *          클레임은 서명을 확인한 형식(`JWTVerified`)에서만 읽는다. 읽기만 한 토큰(`JWTUnverified`)은 머리(알고리즘 · kid · x5c)만 보이고,
 *          `verify` 가 서명과 시각 · 발급자 · 대상 클레임(`JWTClaimRule`)을 한 번에 확인한 뒤에야 본문을 넘긴다. 호출부마다 exp · iss · aud 검사를 빠뜨릴 틈을 없앤다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/TimePoint.h"

#include "Foundation/Network/Security/NetSecurity.h"

namespace sw
{
    class INetSecurityProvider;
    class JSONDocument;
    class JSONText;
    class JSONValue;

    /**
     * @struct JWTClaims
     * @brief 서버가 서명해 보내는 JWT 의 클레임입니다(애플 client secret · 애플 App Store 인증 · APNs 제공자 토큰 · 서비스 계정 단언).
     * @details 호출부마다 `JSONWriter` 로 같은 클레임 객체를 쓰던 것을 한 곳에 모은다. 값은 `trySign` 이 끝날 때까지 살아 있어야 한다.
     *          추가 클레임은 이름 · 값 문자열 하나뿐이다(`sub` · `bid` · `scope`). 더 필요하면 `JSONText` 를 받는 `JWTUtil::makeSigned` 를 쓴다.
     */
    struct SW_ONLINE_CORE_SERVER_API JWTClaims
    {
        string_view                _issuer{};
        UnixMilliseconds           _issuedAt{};
        optional<UnixMilliseconds> _expires{};   ///< 없으면 `exp` 를 쓰지 않는다(APNs 제공자 토큰)
        string_view                _audience{};  ///< 비어 있으면 `aud` 를 쓰지 않는다
        string_view                _extraName{}; ///< 비어 있으면 추가 클레임을 쓰지 않는다
        string_view                _extraValue{};

        /** @brief 이 클레임을 본문으로 서명한 압축 JWT 를 @p outCompact 에 만듭니다. 서명하지 못하면 false 입니다. 클레임 객체는 `JSONWriter` 가 쓰므로 값이 다른 클레임을 끼워 넣을 수 없습니다. */
        [[nodiscard]] bool trySign( INetSecurityProvider& provider, NetSignatureAlgorithm algorithm, string_view keyID, string_view privateKeyPem, string& outCompact ) const;
    };

    /** @brief JWT 를 서명해 만드는 쪽입니다(클라이언트 비밀 · 서비스 계정 단언 · 테스트 발급자). */
    struct SW_ONLINE_CORE_SERVER_API JWTUtil
    {
        /** @brief @p payload(`JSONWriter::finish` 의 결과만 받는다 — 클레임 값을 글로 이어 붙여 다른 클레임을 끼워 넣는 모양을 형식으로 막는다)를 본문으로 서명한 압축 JWT 를 만듭니다. 헤더에는 `alg`, `typ`, `kid` 를 넣습니다. */
        [[nodiscard]] static bool makeSigned( INetSecurityProvider& provider, NetSignatureAlgorithm algorithm, string_view keyID, const JSONText& payload,
                                              string_view privateKeyPem, string& outCompact );
    };
} // namespace sw

namespace sw
{
    /**
     * @struct JWTClaimRule
     * @brief `JWTUnverified::verify` 가 서명과 함께 확인할 클레임입니다. 만드는 길은 아래 둘뿐이라 "무엇을 확인하는가" 가 호출부에 이름으로 남는다.
     */
    struct JWTClaimRule
    {
        /**
         * @brief ID 토큰 규칙 — `iss` 가 @p issuer 와 같고, `aud` 가 @p listAudience 중 하나를 담고, `exp` 가 있어 아직 지나지 않았고, `iat` 가 있으면 미래가 아니다.
         * @details @p clockSkew 는 exp · iat 양쪽의 허용 오차다. @p issuer 와 @p listAudience 는 `verify` 가 끝날 때까지 살아 있어야 한다.
         */
        static JWTClaimRule makeIDToken( string_view issuer, const vector<string>& listAudience, UnixMilliseconds now, Duration clockSkew )
        {
            return JWTClaimRule{ issuer, &listAudience, now, clockSkew, SW_TRUE };
        }
        /** @brief 서명만 확인합니다. 신뢰가 서명 키 자체에서 오고 시각 · 발급자 클레임이 없는 JWS(애플 x5c 서명 거래, 테스트의 가짜 상대가 받는 단언)에만 쓴다. */
        static JWTClaimRule makeSignatureOnly() { return JWTClaimRule{ string_view{}, nullptr, UnixMilliseconds{}, Duration::zero(), SW_FALSE }; }

        string_view           _issuer;
        const vector<string>* _pListAudience;
        UnixMilliseconds      _now;
        Duration              _clockSkew;
        uint8                 _bCheckClaims;
    };
} // namespace sw

namespace sw
{
    class JWTUnverified;

    /**
     * @class JWTVerified
     * @brief 서명과 클레임 규칙을 통과한 JWT 의 본문입니다. `JWTUnverified::verify` 만 만든다.
     */
    class SW_ONLINE_CORE_SERVER_API JWTVerified
    {
    public:
        ~JWTVerified();
        JWTVerified( JWTVerified&& other ) noexcept;
        JWTVerified& operator=( JWTVerified&& other ) noexcept;
        JWTVerified( const JWTVerified& )            = delete;
        JWTVerified& operator=( const JWTVerified& ) = delete;

        const string& getKeyID() const { return _keyID; }
        /**
         * @brief 본문의 뿌리 객체입니다. 이름이 정해진 클레임은 리플렉션 구조체로 읽고(`JSONFields::readExternal`), 설정이 고른 경로(로그인 주체)는 `JSONValue::findPathText` 로 읽는다.
         * @details 값은 이 객체가 쥔 문서를 가리킨다. 이 객체보다 오래 쓰지 않는다.
         */
        [[nodiscard]] JSONValue getClaims() const;
        /** @brief 클레임이 있으면(값의 종류는 묻지 않는다) true 입니다. */
        bool hasClaim( string_view claim ) const;
        /** @brief 시각 클레임(NumericDate, 초 · 소수 허용)을 유닉스 시각으로 읽습니다. 없거나 숫자가 아니거나 밀리초가 ±2^53 밖이면 false 를 반환합니다. */
        [[nodiscard]] bool findNumericDateMs( string_view claim, UnixMilliseconds& outTime ) const;
        /** @brief `aud` 가 @p audience 와 같거나 그것을 담은 배열이면 true 입니다. */
        bool hasAudience( string_view audience ) const;

    private:
        friend class JWTUnverified;
        JWTVerified( unique_ptr<JSONDocument> payload, string keyID );

    private:
        unique_ptr<JSONDocument> _payload;
        string                   _keyID;
    };
} // namespace sw

namespace sw
{
    /**
     * @class JWTUnverified
     * @brief 읽기만 한 JWT 하나입니다. 머리(알고리즘 · kid · x5c)만 보이고, 본문 클레임은 `verify` 가 돌려준 `JWTVerified` 에서 읽는다.
     */
    class SW_ONLINE_CORE_SERVER_API JWTUnverified
    {
    public:
        JWTUnverified();
        ~JWTUnverified();

        JWTUnverified( const JWTUnverified& )            = delete;
        JWTUnverified& operator=( const JWTUnverified& ) = delete;

        /** @brief `헤더.본문.서명` 을 읽습니다. 형식, base64url, JSON, 알고리즘(RS256, ES256 외)이 틀리면 false 를 반환합니다. */
        [[nodiscard]] bool parse( string_view compact );

        NetSignatureAlgorithm getAlgorithm() const { return _algorithm; }
        const string&         getKeyID() const { return _keyID; }
        /** @brief 머리의 `x5c`(표준 base64 DER 인증서 배열 — 리프가 먼저)를 풀어 둔 것입니다. 머리에 없으면 비어 있습니다. 사슬을 믿을지는 부르는 쪽이 정한다(`INetSecurityProvider::verifyCertificateChain`). */
        const vector<vector<uint8>>& getCertificateChain() const { return _listCertificateDer; }
        /**
         * @brief @p publicKey 로 서명을 확인하고 @p rule 의 클레임을 확인합니다. 둘 다 맞으면 본문을 넘긴 `JWTVerified` 이고, 아니면 비어 있습니다.
         * @details 키 알고리즘이 헤더와 달라도 비어 있습니다. 본문을 넘기므로 rvalue 에서만 부른다(`std::move( token ).verify( … )`).
         */
        [[nodiscard]] optional<JWTVerified> verify( INetSecurityProvider& provider, const NetPublicKey& publicKey, const JWTClaimRule& rule ) &&;

    private:
        unique_ptr<JSONDocument> _payload;
        vector<vector<uint8>>    _listCertificateDer;
        vector<uint8>            _signatureBytes;
        string                   _signingInput;
        string                   _keyID;
        NetSignatureAlgorithm    _algorithm;
    };
} // namespace sw

namespace sw
{
    /**
     * @class JWKSKeyCache
     * @brief 발급자 하나의 JWKS 키(kid에서 공개 키로 가는 맵) 캐시입니다. 받은 시각과 다시 받을 시각을 보관합니다.
     */
    class SW_ONLINE_CORE_SERVER_API JWKSKeyCache
    {
    public:
        /** @brief 공개 키를 JWK(JSON 객체 문자열)로 씁니다. 테스트의 가짜 JWKS 에 씁니다. */
        static string writeJwk( const NetPublicKey& publicKey, string_view keyID );

        struct Entry
        {
            string       _keyID{};
            NetPublicKey _publicKey{};
        };

        JWKSKeyCache();

        /** @brief JWKS 문자열(`{"keys":[…]}`)로 키를 교체합니다. RSA(n, e)와 EC P-256(x, y) 서명 키만 읽고 다른 키는 건너뜁니다. 읽은 키가 하나도 없으면 false 를 반환하고 이전 키를 그대로 둡니다. */
        [[nodiscard]] bool  replaceFromJWKS( string_view jwksJSON, UnixMilliseconds now );
        const NetPublicKey* findKey( string_view keyID ) const;
        UnixMilliseconds    getFetchedAt() const { return _fetchedAt; }
        bool                hasKeys() const { return _listEntry.empty() == false; }

    private:
        vector<Entry>    _listEntry;
        UnixMilliseconds _fetchedAt;
    };
} // namespace sw
