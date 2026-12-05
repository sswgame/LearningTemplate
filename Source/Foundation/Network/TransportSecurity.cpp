#include "pch.h"

#include "Foundation/Network/TransportSecurity.h"

#include "Core/Base/CharUtil.h"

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
        // libpq 의 소켓 경로 판정(`is_absolute_path`)과 같다: Windows 는 드라이브 글자 뒤에 구분자까지 있어야 경로다.
        const bool bDrivePath = host.size() >= 3 && CharUtil::isAlpha( host[0] ) && host[1] == ':' && ( host[2] == '\\' || host[2] == '/' );
        return host.front() == '/' || bDrivePath;
    }

    expected<void> TransportSecurity::validate( string_view host, TransportProtection protection, const utf8* pMessage )
    {
        if ( protection == TransportProtection::VerifiedTLS || isLocalHost( host ) )
            return {};
        return unexpected( Error{ ErrorKind::InvalidArgument, pMessage, host } );
    }
} // namespace sw
