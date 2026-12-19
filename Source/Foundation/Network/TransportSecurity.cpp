#include "pch.h"

#include "Foundation/Network/TransportSecurity.h"

#include "Core/Path/PathRules.h"

#include "Foundation/Network/NetAddress.h"

namespace sw
{
    bool TransportSecurity::isLocalHost( string_view host )
    {
        if ( host.empty() )
            return false;
        if ( host == "localhost" )
            return true;
        NetAddress address{};
        if ( NetAddress::parse( host, 0, address ) )
            return address.isLoopback();
        // libpq 의 소켓 경로 판정(`is_absolute_path`)과 같다: 드라이브 글자 뒤에 구분자까지 있어야 경로다. 플랫폼마다 다른 `AbsolutePath::isStrictAbsolute` 가 아니라 libpq 규칙이다.
        const bool bDrivePath = PathRules::hasDrivePrefix( host ) && host.size() >= 3 && CharUtil::isPathSeparator( host[2] );
        return host.front() == '/' || bDrivePath;
    }

    expected<void> TransportSecurity::validate( string_view host, TransportProtection protection, const utf8* pMessage )
    {
        if ( protection == TransportProtection::VerifiedTLS || isLocalHost( host ) )
            return {};
        return unexpected( Error{ ErrorKind::InvalidArgument, pMessage, host } );
    }
} // namespace sw
