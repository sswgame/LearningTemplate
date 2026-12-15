#include "pch.h"

#include "Engine/Network/SecureURL.h"

#include "Core/Base/CharUtil.h"
#include "Core/Base/Constants.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Foundation/Network/NetAddress.h"
#include "Foundation/Network/TransportSecurity.h"

namespace sw
{
    namespace
    {
        struct SecureURLInternal
        {
            static constexpr uint8 kDeleteByte = 0x7F; ///< ASCII DEL — 공백 아래와 함께 요청 줄에 쓸 수 없는 제어 문자다

            /** @brief 10 진 포트 글(1~65535)을 읽습니다. 부호 · 공백 · 범위 밖은 false 입니다. */
            [[nodiscard]] static bool parsePort( string_view text, uint16& outPort )
            {
                uint64 value = 0;
                if ( StringUtil::parseDecimalDigits( text, value, static_cast<uint64>( constant::network::kMaxPort ) ) == false || value == 0 )
                    return false;
                outPort = static_cast<uint16>( value );
                return true;
            }
        };
    } // namespace

    bool HTTPAddress::parse( string_view url, HTTPAddress& outAddress )
    {
        outAddress = HTTPAddress{};
        string_view rest;
        // 방식 · 호스트는 대소문자를 가리지 않는다(RFC 3986 3.1 · 3.2.2). 호스트를 소문자로 두어 같은 출처 비교가 글자 그대로 견준다.
        if ( StringUtil::startsWith( url, "https://", TextCase::IgnoreCase ) )
        {
            outAddress._bSecure = SW_TRUE;
            outAddress._port    = kDefaultHTTPSPort;
            rest                = url.substr( 8 );
        }
        else if ( StringUtil::startsWith( url, "http://", TextCase::IgnoreCase ) )
        {
            outAddress._port = kDefaultHTTPPort;
            rest             = url.substr( 7 );
        }
        else
        {
            return false;
        }
        if ( rest.find( '#' ) != string_view::npos )
            return false;
        const size_t slash = rest.find_first_of( "/?" );
        if ( parseAuthority( rest.substr( 0, slash ), outAddress ) == false )
            return false;
        if ( slash != string_view::npos )
        {
            outAddress._target = string( rest.substr( slash ) );
            if ( outAddress._target.front() == '?' )
                outAddress._target.insert( outAddress._target.begin(), '/' );
        }
        return outAddress.isWritable();
    }

    bool HTTPAddress::parseAuthority( string_view authority, HTTPAddress& inoutAddress )
    {
        if ( authority.empty() || authority.find( '@' ) != string_view::npos )
            return false;
        // 호스트와 그 뒤(`:포트` 또는 없음)로 가른다. IPv6 의 쌍점은 대괄호 안에서만 나온다.
        string_view afterHost;
        if ( authority.front() == '[' )
        {
            const size_t close = authority.find( ']' );
            NetAddress   literal{};
            if ( close == string_view::npos || NetAddress::parse( authority.substr( 0, close + 1 ), 0, literal ) == false )
                return false;
            inoutAddress._host = StringUtil::toLower( authority.substr( 1, close - 1 ) );
            afterHost          = authority.substr( close + 1 );
        }
        else
        {
            const string_view host = authority.substr( 0, authority.find( ':' ) );
            if ( host.find_first_of( "[]" ) != string_view::npos )
                return false;
            inoutAddress._host = StringUtil::toLower( host );
            afterHost          = authority.substr( host.size() );
        }
        if ( afterHost.empty() == false )
        {
            if ( afterHost.front() != ':' || SecureURLInternal::parsePort( afterHost.substr( 1 ), inoutAddress._port ) == false )
                return false;
        }
        return inoutAddress.isWritable(); // 빈 호스트 · 이름 글자가 아닌 호스트를 거른다
    }

    bool HTTPAddress::isWritable() const
    {
        for ( const utf8 ch : _target )
        {
            const uint8 byte = static_cast<uint8>( ch );
            if ( byte <= static_cast<uint8>( ' ' ) || byte == SecureURLInternal::kDeleteByte )
                return false;
        }
        for ( const utf8 ch : _host )
        {
            if ( CharUtil::isAlphaNumeric( ch ) == false && CharUtil::isAnyOf( ch, "-._:" ) == false )
                return false;
        }
        return _host.empty() == false;
    }

    string HTTPAddress::makeAuthority() const
    {
        const bool                               bIpv6 = _host.find( ':' ) != string::npos;
        StringBuilder<constant::buffer::kMax256> authority;
        authority.appendFormat( "%#%#%#", bIpv6 ? "[" : "", _host, bIpv6 ? "]" : "" );
        if ( _port != ( _bSecure == SW_TRUE ? kDefaultHTTPSPort : kDefaultHTTPPort ) )
            authority.appendFormat( ":%#", static_cast<int32>( _port ) );
        return string( authority.view() );
    }

    expected<SecureURL> SecureURL::parse( string_view url )
    {
        SecureURL result;
        if ( HTTPAddress::parse( url, result._address ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "malformed URL", url } );
        if ( result._address._bSecure == SW_FALSE )
            return unexpected( Error{ ErrorKind::InvalidArgument, "a provider URL must be https - secrets and tokens would go out in plain text", url } );
        result._text = string( url );
        return result;
    }

    expected<SecureURL> SecureURL::parseFromConfig( string_view url )
    {
        using ParseFunction                       = expected<SecureURL> ( * )( string_view );
        static const ParseFunction s_pDevelopment = SW_DEV_ONLY_FUNCTION( &SecureURL::parseDevelopmentLoopback ); // 배포에는 평문 길이 없다
        return s_pDevelopment != nullptr ? s_pDevelopment( url ) : parse( url );
    }

    expected<SecureURL> SecureURL::parseSameOrigin( string_view url ) const
    {
        // 오류의 대상 글에 요청 주소를 싣지 않는다. 경로 · 쿼리에 키 · 토큰이 있고, 오류는 로그로 나간다. 대상은 출처(호스트 · 포트)만이다.
        SecureURL result;
        if ( empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the base URL of a same-origin request is empty" } );
        if ( HTTPAddress::parse( url, result._address ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "malformed request URL", _address.makeAuthority() } );
        const bool bSameOrigin = result._address._bSecure == _address._bSecure && result._address._host == _address._host && result._address._port == _address._port;
        if ( bSameOrigin == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the request URL leaves the scheme, host or port of its configured base URL", result._address.makeAuthority() } );
        result._text = string( url );
        return result;
    }

    expected<void> SecureURL::overrideFromConfig( string_view url )
    {
        if ( url.empty() )
            return {};
        expected<SecureURL> parsed = parseFromConfig( url );
        if ( parsed.has_value() == false )
            return unexpected( parsed.error() );
        *this = std::move( *parsed );
        return {};
    }

    expected<SecureURL> SecureURL::parseDevelopmentLoopback( string_view url )
    {
        SecureURL result;
        if ( HTTPAddress::parse( url, result._address ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "malformed URL", url } );
        if ( result._address._bSecure == SW_FALSE && TransportSecurity::isLocalHost( result._address._host ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "a plain http URL is only taken for a loopback host in a development build", url } );
        result._text = string( url );
        return result;
    }
} // namespace sw
