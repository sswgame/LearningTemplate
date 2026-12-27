#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/UnverifiedJWT.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Encoding/Base64Util.h"
#include "Core/Serialization/JSONWriter.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/JSON/JSONFields.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief `verify` 가 서명을 확인한 뒤 구조체로 읽는 등록 클레임(RFC 7519 4.1)입니다.
     * @details aud 는 글이나 글 배열이라 `hasAudience` 가, exp · iat 는 소수 초도 되는 NumericDate 라 `tryGetNumericDateMs` 가 따로 읽는다.
     */
    REFLECT()
    struct JWTIssuerClaim
    {
        REFLECT_BODY();
        PROPERTY( Name = "iss" )
        string _issuer{};
    };

    /**
     * @brief JWKS(RFC 7517)의 키 하나에서 서명 확인에 쓰는 칸입니다. 키 바이트(n · e · x · y)는 base64url 글이고 `replaceFromJWKS` 가 푼다.
     * @details 칸이 틀렸거나 모자란 키는 문서째가 아니라 그 키만 버린다. 공급자는 다른 형식의 키(OKP · 암호화 키)를 같은 문서에 싣는다.
     */
    REFLECT()
    struct JWKSKey
    {
        REFLECT_BODY();
        PROPERTY( Name = "kid" )
        string _keyID{};
        PROPERTY( Name = "use" )
        optional<string> _use{}; ///< 없거나 null 이면 서명 키로 본다
        PROPERTY( Name = "kty" )
        string _type{};
        PROPERTY( Name = "crv" )
        string _curve{};
        PROPERTY( Name = "n" )
        string _modulus{};
        PROPERTY( Name = "e" )
        string _exponent{};
        PROPERTY( Name = "x" )
        string _x{};
        PROPERTY( Name = "y" )
        string _y{};
    };

    namespace
    {
        struct UnverifiedJWTInternal
        {
            static constexpr int32 kMaxCompactSize = 16 * 1024;
            /** @brief JSON 숫자(IEEE double)가 정수를 잃지 않는 상한 2^53 입니다. 넘는 값은 int64 로 옮기면 정의되지 않거나 뭉개지므로 클레임을 거절한다. */
            static constexpr float64 kMaxSafeInteger = 9007199254740992.0;
            /** @brief NumericDate(초)의 상한입니다. 밀리초로 바꿔도 2^53 안에 남아 시각 비교의 덧셈 · 곱셈이 넘치지 않는다. */
            static constexpr float64 kMaxNumericDateSeconds = kMaxSafeInteger / static_cast<float64>( constant::time::kMillisecondsPerSecond );

            /** @brief 클레임 숫자를 읽습니다. 없거나 숫자가 아니거나 유한하지 않거나 ±@p limit 밖이면 비어 있다. */
            static optional<float64> readBoundedNumber( const JSONValue& value, float64 limit )
            {
                const optional<float64> number   = value.isNumber() ? value.read<float64>() : nullopt;
                const bool              bInRange = number.has_value() && -limit <= *number && *number <= limit; // NaN 은 비교가 모두 거짓이라 여기서 걸린다
                if ( bInRange == false )
                    return nullopt;
                return number;
            }

            static const utf8* getAlgorithmName( NetSignatureAlgorithm algorithm ) { return algorithm == NetSignatureAlgorithm::RsaPkcs1SHA256 ? "RS256" : "ES256"; }

            /** @brief base64url 조각 하나를 JSON 객체 문서로 풉니다. 이름은 철자 그대로다(RFC 7519 4절). 못 풀거나 객체가 아니면 비어 있다. */
            [[nodiscard]] static optional<JSONDocument> decodeJSON( string_view encoded )
            {
                vector<uint8> bytes;
                if ( Base64Util::decode( encoded, bytes, Base64Alphabet::URLSafe ) == false )
                    return nullopt;
                const string_view text( reinterpret_cast<const utf8*>( bytes.data() ), bytes.size() );
                JSONDocument      document{ TextCase::Exact };
                if ( document.tryParse( text ) == false || document.getRoot().isObject() == false )
                    return nullopt;
                return document;
            }

            static string encodeText( string_view text ) { return Base64Util::encode( reinterpret_cast<const uint8*>( text.data() ), text.size(), Base64Alphabet::URLSafe ); }

            /** @brief JWK 의 키 바이트 칸(base64url 글)을 풉니다. 비었거나 풀지 못하면 false 입니다. */
            [[nodiscard]] static bool decodeKeyBytes( string_view text, vector<uint8>& outBytes )
            {
                return Base64Util::decode( text, outBytes, Base64Alphabet::URLSafe ) && outBytes.empty() == false;
            }
        };
    } // namespace

    UnverifiedJWT::UnverifiedJWT()
        : _payload{ make_unique<JSONDocument>( TextCase::Exact ) }
        , _listCertificateDer{}
        , _signatureBytes{}
        , _signingInput{}
        , _keyID{}
        , _algorithm{ NetSignatureAlgorithm::RsaPkcs1SHA256 }
    {
    }

    UnverifiedJWT::~UnverifiedJWT() = default;

    JWTVerified::JWTVerified( unique_ptr<JSONDocument> payload )
        : _payload{ std::move( payload ) }
    {
    }

    JWTVerified::~JWTVerified()                                         = default;
    JWTVerified::JWTVerified( JWTVerified&& other ) noexcept            = default;
    JWTVerified& JWTVerified::operator=( JWTVerified&& other ) noexcept = default;

    bool UnverifiedJWT::parse( string_view compact )
    {
        using Internal = UnverifiedJWTInternal;
        if ( compact.empty() || compact.size() > static_cast<size_t>( Internal::kMaxCompactSize ) )
            return false;
        const size_t firstDot  = compact.find( '.' );
        const size_t secondDot = firstDot == string_view::npos ? string_view::npos : compact.find( '.', firstDot + 1 );
        if ( secondDot == string_view::npos || compact.find( '.', secondDot + 1 ) != string_view::npos )
            return false;
        const optional<JSONDocument> header  = Internal::decodeJSON( compact.substr( 0, firstDot ) );
        optional<JSONDocument>       payload = Internal::decodeJSON( compact.substr( firstDot + 1, secondDot - firstDot - 1 ) );
        if ( header.has_value() == false || payload.has_value() == false )
            return false;
        *_payload = std::move( *payload );
        if ( Base64Util::decode( compact.substr( secondDot + 1 ), _signatureBytes, Base64Alphabet::URLSafe ) == false || _signatureBytes.empty() )
            return false;
        const JSONValue algorithm = header->getRoot().get( "alg" );
        if ( algorithm.isString() == false )
            return false;
        const string algorithmName = algorithm.asString();
        if ( algorithmName == "RS256" )
            _algorithm = NetSignatureAlgorithm::RsaPkcs1SHA256;
        else if ( algorithmName == "ES256" )
            _algorithm = NetSignatureAlgorithm::EcdsaP256Sha256;
        else
            return false; // none, HS256, 그 밖의 알고리즘은 받지 않는다
        const JSONValue keyID = header->getRoot().get( "kid" );
        _keyID                = keyID.isString() ? keyID.asString() : string{};
        _listCertificateDer.clear();
        const JSONValue chain = header->getRoot().get( "x5c" );
        if ( chain.isValid() )
        {
            if ( chain.isArray() == false )
                return false;
            for ( size_t index = 0; index < chain.size(); ++index )
            {
                const JSONValue element = chain.at( index );
                vector<uint8>   listDer;
                const bool      bDecoded = element.isString() && Base64Util::decode( element.asString(), listDer );
                if ( bDecoded == false || listDer.empty() )
                    return false; // 사슬이 깨졌다 — 일부만 믿지 않는다
                _listCertificateDer.push_back( std::move( listDer ) );
            }
        }
        _signingInput = string( compact.substr( 0, secondDot ) );
        return true;
    }

    optional<JWTVerified> UnverifiedJWT::verify( INetSecurityProvider& provider, const NetPublicKey& publicKey, const JWTClaimRule& rule ) &&
    {
        if ( _signingInput.empty() || publicKey._algorithm != _algorithm )
            return nullopt; // 읽지 않았거나 키 알고리즘이 머리와 다르다
        const bool bSigned = provider.verifySignature( publicKey, reinterpret_cast<const uint8*>( _signingInput.data() ), static_cast<int32>( _signingInput.size() ),
                                                       _signatureBytes.data(), static_cast<int32>( _signatureBytes.size() ) );
        if ( bSigned == false )
            return nullopt;
        JWTVerified verified( std::move( _payload ) );
        _payload = make_unique<JSONDocument>( TextCase::Exact ); // 넘긴 뒤에도 객체는 쓸 수 있는 빈 상태로 둔다
        _signingInput.clear();
        if ( rule._bCheckClaims == SW_FALSE )
            return verified;
        SW_ASSERT( rule._pListAudience != nullptr );
        vector<string>                           listIgnoredKey;
        const PropertyReadResult<JWTIssuerClaim> issuer = JSONFields::readExternal<JWTIssuerClaim>( verified.getClaims(), "jwt claims", listIgnoredKey );
        UnixMilliseconds                         expiresAt{};
        UnixMilliseconds                         issuedAt{};
        bool                                     bAudience = false;
        const bool                               bIssuerOk = issuer._bValid && issuer._value._issuer.empty() == false && issuer._value._issuer == rule._issuer; // 없거나 글이 아닌 iss 는 거절한다
        for ( const string& audience : *rule._pListAudience )
        {
            bAudience = bAudience || verified.hasAudience( audience );
        }
        // 시각은 범위를 확인한 밀리초로만 비교한다. iat 는 없어도 되지만, 있는데 범위 밖이면 토큰을 거절한다.
        const bool bExpiresOk = verified.tryGetNumericDateMs( "exp", expiresAt ) && rule._now < expiresAt + rule._clockSkew;
        const bool bIssuedOk  = verified.hasClaim( "iat" ) == false || ( verified.tryGetNumericDateMs( "iat", issuedAt ) && issuedAt <= rule._now + rule._clockSkew );
        const bool bClaimsOk  = bIssuerOk && bAudience && bExpiresOk && bIssuedOk;
        if ( bClaimsOk == false )
            return nullopt;
        return verified;
    }

    JSONValue JWTVerified::getClaims() const
    {
        return _payload->getRoot();
    }

    bool JWTVerified::hasClaim( string_view claim ) const
    {
        return _payload->getRoot().get( claim ).isValid();
    }

    bool JWTVerified::tryGetNumericDateMs( string_view claim, UnixMilliseconds& outTime ) const
    {
        // NumericDate 는 소수 초도 허용된다(RFC 7519 2절). 범위를 본 뒤 밀리초로 바꾸므로 곱셈이 넘치지 않는다.
        using Internal                  = UnverifiedJWTInternal;
        const optional<float64> seconds = Internal::readBoundedNumber( _payload->getRoot().get( claim ), Internal::kMaxNumericDateSeconds );
        if ( seconds.has_value() == false )
            return false;
        outTime = UnixMilliseconds{ static_cast<int64>( *seconds * static_cast<float64>( constant::time::kMillisecondsPerSecond ) ) };
        return true;
    }

    bool JWTVerified::hasAudience( string_view audience ) const
    {
        const JSONValue value = _payload->getRoot().get( "aud" );
        if ( value.isString() )
            return value.asString() == audience;
        if ( value.isArray() == false )
            return false;
        for ( size_t index = 0; index < value.size(); ++index )
        {
            const JSONValue element = value.at( index );
            if ( element.isString() && element.asString() == audience )
                return true;
        }
        return false;
    }

    bool JWTUtil::makeSigned( INetSecurityProvider& provider, NetSignatureAlgorithm algorithm, string_view keyID, const JSONText& payload,
                              string_view privateKeyPEM, string& outCompact )
    {
        using Internal = UnverifiedJWTInternal;
        string     header;
        JSONWriter writer{ header };
        writer.beginObject();
        writer.key( "alg" );
        writer.valueString( Internal::getAlgorithmName( algorithm ) );
        writer.key( "typ" );
        writer.valueString( "JWT" );
        writer.key( "kid" );
        writer.valueString( keyID );
        writer.endObject();
        string signingInput = Internal::encodeText( header );
        signingInput.push_back( '.' );
        signingInput += Internal::encodeText( payload.view() );
        vector<uint8> signature;
        if ( provider.signData( algorithm, privateKeyPEM, reinterpret_cast<const uint8*>( signingInput.data() ), static_cast<int32>( signingInput.size() ), signature ) ==
             false )
            return false;
        signingInput.push_back( '.' );
        signingInput += Base64Util::encode( signature.data(), signature.size(), Base64Alphabet::URLSafe );
        outCompact = std::move( signingInput );
        return true;
    }

    bool JWTClaims::trySign( INetSecurityProvider& provider, NetSignatureAlgorithm algorithm, string_view keyID, string_view privateKeyPEM, string& outCompact ) const
    {
        JSONWriter writer;
        writer.beginObject();
        writer.key( "iss" );
        writer.valueString( _issuer );
        writer.key( "iat" );
        writer.valueInt( _issuedAt.toSeconds() );
        if ( _expires.has_value() )
        {
            writer.key( "exp" );
            writer.valueInt( _expires->toSeconds() );
        }
        if ( _audience.empty() == false )
        {
            writer.key( "aud" );
            writer.valueString( _audience );
        }
        if ( _extraName.empty() == false )
        {
            writer.key( _extraName );
            writer.valueString( _extraValue );
        }
        writer.endObject();
        const optional<JSONText> payload = writer.finish();
        return payload.has_value() && JWTUtil::makeSigned( provider, algorithm, keyID, *payload, privateKeyPEM, outCompact );
    }

    string JWKSKeyCache::writeJWK( const NetPublicKey& publicKey, string_view keyID )
    {
        string     jwk;
        JSONWriter writer{ jwk };
        writer.beginObject();
        writer.key( "kid" );
        writer.valueString( keyID );
        writer.key( "use" );
        writer.valueString( "sig" );
        if ( publicKey._algorithm == NetSignatureAlgorithm::RsaPkcs1SHA256 )
        {
            writer.key( "kty" );
            writer.valueString( "RSA" );
            writer.key( "alg" );
            writer.valueString( "RS256" );
            writer.key( "n" );
            writer.valueString( Base64Util::encode( publicKey._modulus.data(), publicKey._modulus.size(), Base64Alphabet::URLSafe ) );
            writer.key( "e" );
            writer.valueString( Base64Util::encode( publicKey._exponent.data(), publicKey._exponent.size(), Base64Alphabet::URLSafe ) );
        }
        else
        {
            writer.key( "kty" );
            writer.valueString( "EC" );
            writer.key( "alg" );
            writer.valueString( "ES256" );
            writer.key( "crv" );
            writer.valueString( "P-256" );
            writer.key( "x" );
            writer.valueString( Base64Util::encode( publicKey._x.data(), publicKey._x.size(), Base64Alphabet::URLSafe ) );
            writer.key( "y" );
            writer.valueString( Base64Util::encode( publicKey._y.data(), publicKey._y.size(), Base64Alphabet::URLSafe ) );
        }
        writer.endObject();
        return jwk;
    }

    JWKSKeyCache::JWKSKeyCache()
        : _listEntry{}
        , _fetchedAt{ 0 }
    {
    }

    bool JWKSKeyCache::replaceFromJWKS( string_view jwksJSON, UnixMilliseconds now )
    {
        using Internal = UnverifiedJWTInternal;
        JSONDocument document{ TextCase::Exact };
        if ( document.tryParse( jwksJSON ) == false )
            return false;
        const JSONValue keys = document.getRoot().get( "keys" );
        if ( keys.isArray() == false )
            return false;
        vector<Entry>  listEntry;
        vector<string> listIgnoredKey;
        for ( size_t index = 0; index < keys.size(); ++index )
        {
            // 오류 글에는 키 이름 · 형식만 실린다(`readExternal`). 키 바이트 글은 로그에 남지 않는다.
            const PropertyReadResult<JWKSKey> read     = JSONFields::readExternal<JWKSKey>( keys.at( index ), "jwks key", listIgnoredKey );
            const JWKSKey&                    key      = read._value;
            const bool                        bSign    = key._use.has_value() == false || *key._use == "sig";
            const bool                        bSkipKey = read._bValid == false || bSign == false || key._keyID.empty() || key._type.empty();
            if ( bSkipKey )
                continue;
            Entry entry;
            entry._keyID = key._keyID;
            bool bRead   = false;
            if ( key._type == "RSA" )
            {
                entry._publicKey._algorithm = NetSignatureAlgorithm::RsaPkcs1SHA256;
                bRead                       = Internal::decodeKeyBytes( key._modulus, entry._publicKey._modulus ) && Internal::decodeKeyBytes( key._exponent, entry._publicKey._exponent );
            }
            else if ( key._type == "EC" && key._curve == "P-256" )
            {
                entry._publicKey._algorithm = NetSignatureAlgorithm::EcdsaP256Sha256;
                bRead                       = Internal::decodeKeyBytes( key._x, entry._publicKey._x ) && Internal::decodeKeyBytes( key._y, entry._publicKey._y );
            }
            if ( bRead )
                listEntry.push_back( std::move( entry ) );
        }
        if ( listEntry.empty() )
            return false;
        _listEntry = std::move( listEntry );
        _fetchedAt = now;
        return true;
    }

    const NetPublicKey* JWKSKeyCache::findKey( string_view keyID ) const
    {
        const Entry* pEntry = VectorUtil::findBy<&Entry::_keyID>( _listEntry, keyID );
        return pEntry != nullptr ? &pEntry->_publicKey : nullptr;
    }
} // namespace sw

#include "UnverifiedJWT.cpp.gen.inl"
