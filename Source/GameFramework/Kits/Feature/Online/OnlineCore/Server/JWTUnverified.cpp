#include "pch.h"

#include "GameFramework/Kits/Feature/Online/OnlineCore/Server/JWTUnverified.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Encoding/Base64Util.h"
#include "Core/Foundation/Constants.h"
#include "Core/Network/Security/INetSecurityProvider.h"
#include "Core/Serialization/JSONWriter.h"

#include "Engine/Serialization/JSON/JSONDocument.h"

namespace sw
{
    namespace
    {
        struct JSONWebTokenInternal
        {
            static constexpr int32 kMaxCompactSize = 16 * 1024;
            /** @brief JSON 숫자(IEEE double)가 정수를 잃지 않는 상한 2^53 입니다. 넘는 값은 int64 로 옮기면 정의되지 않거나 뭉개지므로 클레임을 거절한다. */
            static constexpr float64 kMaxSafeInteger = 9007199254740992.0;
            /** @brief NumericDate(초)의 상한입니다. 밀리초로 바꿔도 2^53 안에 남아 시각 비교의 덧셈 · 곱셈이 넘치지 않는다. */
            static constexpr float64 kMaxNumericDateSeconds = kMaxSafeInteger / static_cast<float64>( constant::time::kMillisecondsPerSecond );

            /** @brief 클레임 숫자를 읽습니다. 없거나 숫자가 아니거나 유한하지 않거나 ±@p limit 밖이면 비어 있다. */
            static optional<float64> readBoundedNumber( const JSONValue& value, float64 limit )
            {
                const optional<float64> number = value.isNumber() ? value.read<float64>() : nullopt;
                if ( number.has_value() == false || ( *number >= -limit && *number <= limit ) == false ) // NaN 은 비교가 모두 거짓이라 여기서 걸린다
                    return nullopt;
                return number;
            }

            static const utf8* getAlgorithmName( NetSignatureAlgorithm algorithm ) { return algorithm == NetSignatureAlgorithm::RsaPkcs1SHA256 ? "RS256" : "ES256"; }

            [[nodiscard]] static bool decodeJSON( string_view encoded, JSONDocument& outDocument )
            {
                vector<uint8> bytes;
                if ( Base64Util::decode( encoded, bytes, Base64Alphabet::URLSafe ) == false )
                    return false;
                const string_view text( reinterpret_cast<const utf8*>( bytes.data() ), bytes.size() );
                return outDocument.tryParse( text ) && outDocument.getRoot().isObject();
            }

            static string encodeText( string_view text ) { return Base64Util::encode( reinterpret_cast<const uint8*>( text.data() ), text.size(), Base64Alphabet::URLSafe ); }

            [[nodiscard]] static bool decodeField( const JSONValue& key, const utf8* pName, vector<uint8>& outBytes )
            {
                const JSONValue field = key.get( pName );
                return field.isString() && Base64Util::decode( field.asString(), outBytes, Base64Alphabet::URLSafe ) && outBytes.empty() == false;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    JWTUnverified::JWTUnverified()
        : _payload{ make_unique<JSONDocument>( TextCase::Exact ) } // JWT 클레임 이름은 철자 그대로다(RFC 7519 4절)
        , _listCertificateDer{}
        , _signatureBytes{}
        , _signingInput{}
        , _keyID{}
        , _algorithm{ NetSignatureAlgorithm::RsaPkcs1SHA256 }
    {
    }

    JWTUnverified::~JWTUnverified() = default;

    JWTVerified::JWTVerified( unique_ptr<JSONDocument> payload, string keyID )
        : _payload{ std::move( payload ) }
        , _keyID{ std::move( keyID ) }
    {
    }

    JWTVerified::~JWTVerified()                                         = default;
    JWTVerified::JWTVerified( JWTVerified&& other ) noexcept            = default;
    JWTVerified& JWTVerified::operator=( JWTVerified&& other ) noexcept = default;

    bool JWTUnverified::parse( string_view compact )
    {
        using Internal = JSONWebTokenInternal;
        if ( compact.empty() || compact.size() > static_cast<size_t>( Internal::kMaxCompactSize ) )
            return false;
        const size_t firstDot  = compact.find( '.' );
        const size_t secondDot = firstDot == string_view::npos ? string_view::npos : compact.find( '.', firstDot + 1 );
        if ( secondDot == string_view::npos || compact.find( '.', secondDot + 1 ) != string_view::npos )
            return false;
        JSONDocument header{ TextCase::Exact };
        if ( Internal::decodeJSON( compact.substr( 0, firstDot ), header ) == false )
            return false;
        if ( Internal::decodeJSON( compact.substr( firstDot + 1, secondDot - firstDot - 1 ), *_payload ) == false )
            return false;
        if ( Base64Util::decode( compact.substr( secondDot + 1 ), _signatureBytes, Base64Alphabet::URLSafe ) == false || _signatureBytes.empty() )
            return false;
        const JSONValue algorithm = header.getRoot().get( "alg" );
        if ( algorithm.isString() == false )
            return false;
        const string algorithmName = algorithm.asString();
        if ( algorithmName == "RS256" )
            _algorithm = NetSignatureAlgorithm::RsaPkcs1SHA256;
        else if ( algorithmName == "ES256" )
            _algorithm = NetSignatureAlgorithm::EcdsaP256Sha256;
        else
            return false; // none, HS256, 그 밖의 알고리즘은 받지 않는다
        const JSONValue keyID = header.getRoot().get( "kid" );
        _keyID                = keyID.isString() ? keyID.asString() : string{};
        _listCertificateDer.clear();
        const JSONValue chain = header.getRoot().get( "x5c" );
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

    optional<JWTVerified> JWTUnverified::verify( INetSecurityProvider& provider, const NetPublicKey& publicKey, const JWTClaimRule& rule ) &&
    {
        if ( _signingInput.empty() || publicKey._algorithm != _algorithm )
            return nullopt; // 읽지 않았거나 키 알고리즘이 머리와 다르다
        const bool bSigned = provider.verifySignature( publicKey, reinterpret_cast<const uint8*>( _signingInput.data() ), static_cast<int32>( _signingInput.size() ),
                                                       _signatureBytes.data(), static_cast<int32>( _signatureBytes.size() ) );
        if ( bSigned == false )
            return nullopt;
        JWTVerified verified( std::move( _payload ), std::move( _keyID ) );
        _payload = make_unique<JSONDocument>( TextCase::Exact ); // 넘긴 뒤에도 객체는 쓸 수 있는 빈 상태로 둔다
        _signingInput.clear();
        if ( rule._bCheckClaims == SW_FALSE )
            return verified;
        SW_ASSERT( rule._pListAudience != nullptr );
        string           issuer;
        UnixMilliseconds expiresAt{};
        UnixMilliseconds issuedAt{};
        bool             bAudience = false;
        const bool       bIssuerOk = verified.findText( "iss", issuer ) && issuer == rule._issuer;
        for ( const string& audience : *rule._pListAudience )
        {
            bAudience = bAudience || verified.hasAudience( audience );
        }
        // 시각은 범위를 확인한 밀리초로만 비교한다. iat 는 없어도 되지만, 있는데 범위 밖이면 토큰을 거절한다.
        const bool bExpiresOk = verified.findNumericDateMs( "exp", expiresAt ) && rule._now < expiresAt + rule._clockSkewMs;
        const bool bIssuedOk  = verified.hasClaim( "iat" ) == false || ( verified.findNumericDateMs( "iat", issuedAt ) && issuedAt <= rule._now + rule._clockSkewMs );
        const bool bClaimsOk  = bIssuerOk && bAudience && bExpiresOk && bIssuedOk;
        if ( bClaimsOk == false )
            return nullopt;
        return verified;
    }

    bool JWTVerified::findText( string_view claim, string& outValue ) const
    {
        const JSONValue value = _payload->getRoot().get( claim );
        if ( value.isString() == false )
            return false;
        outValue = value.asString();
        return true;
    }

    bool JWTVerified::findTextPath( string_view path, string& outValue ) const
    {
        JSONValue current = _payload->getRoot();
        while ( path.empty() == false )
        {
            const size_t      dot  = path.find( '.' );
            const string_view part = path.substr( 0, dot );
            path                   = dot == string_view::npos ? string_view{} : path.substr( dot + 1 );
            if ( current.isObject() == false )
                return false;
            current = current.get( part );
            if ( current.isValid() == false )
                return false;
        }
        if ( current.isString() == false )
            return false;
        outValue = current.asString();
        return true;
    }

    bool JWTVerified::hasClaim( string_view claim ) const
    {
        return _payload->getRoot().get( claim ).isValid();
    }

    bool JWTVerified::findInteger( string_view claim, int64& outValue ) const
    {
        using Internal                 = JSONWebTokenInternal;
        const optional<float64> number = Internal::readBoundedNumber( _payload->getRoot().get( claim ), Internal::kMaxSafeInteger );
        if ( number.has_value() == false || static_cast<float64>( static_cast<int64>( *number ) ) != *number )
            return false; // 범위 밖이거나 소수다
        outValue = static_cast<int64>( *number );
        return true;
    }

    bool JWTVerified::findNumericDateMs( string_view claim, UnixMilliseconds& outTime ) const
    {
        // NumericDate 는 소수 초도 허용된다(RFC 7519 2절). 범위를 본 뒤 밀리초로 바꾸므로 곱셈이 넘치지 않는다.
        using Internal                  = JSONWebTokenInternal;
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
                              string_view privateKeyPem, string& outCompact )
    {
        using Internal = JSONWebTokenInternal;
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
        if ( provider.signData( algorithm, privateKeyPem, reinterpret_cast<const uint8*>( signingInput.data() ), static_cast<int32>( signingInput.size() ), signature ) ==
             false )
            return false;
        StringBuilder<constant::buffer::kMax2048> compact;
        compact.appendFormat( "%#.%#", signingInput, Base64Util::encode( signature.data(), signature.size(), Base64Alphabet::URLSafe ) );
        outCompact = string( compact.view() );
        return true;
    }

    string JWKSKeyCache::writeJwk( const NetPublicKey& publicKey, string_view keyID )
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
        using Internal = JSONWebTokenInternal;
        JSONDocument document{ TextCase::Exact };
        if ( document.tryParse( jwksJSON ) == false )
            return false;
        const JSONValue keys = document.getRoot().get( "keys" );
        if ( keys.isArray() == false )
            return false;
        vector<Entry> listEntry;
        for ( size_t index = 0; index < keys.size(); ++index )
        {
            const JSONValue key      = keys.at( index );
            const JSONValue use      = key.get( "use" );
            const JSONValue kid      = key.get( "kid" );
            const JSONValue type     = key.get( "kty" );
            const bool      bSign    = use.isValid() == false || use.isNull() || use.asString() == "sig";
            const bool      bSkipKey = key.isObject() == false || bSign == false || kid.isString() == false || type.isString() == false;
            if ( bSkipKey )
                continue;
            Entry entry;
            entry._keyID          = kid.asString();
            const string typeName = type.asString();
            bool         bRead    = false;
            if ( typeName == "RSA" )
            {
                entry._publicKey._algorithm = NetSignatureAlgorithm::RsaPkcs1SHA256;
                bRead                       = Internal::decodeField( key, "n", entry._publicKey._modulus ) && Internal::decodeField( key, "e", entry._publicKey._exponent );
            }
            else if ( typeName == "EC" && key.get( "crv" ).asString() == "P-256" )
            {
                entry._publicKey._algorithm = NetSignatureAlgorithm::EcdsaP256Sha256;
                bRead                       = Internal::decodeField( key, "x", entry._publicKey._x ) && Internal::decodeField( key, "y", entry._publicKey._y );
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
