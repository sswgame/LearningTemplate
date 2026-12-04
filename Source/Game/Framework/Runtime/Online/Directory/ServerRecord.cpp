#include "pch.h"

#include "Game/Framework/Runtime/Online/Directory/ServerRecord.h"

#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

namespace sw
{
    string ServerRecord::makeMember( uint64 serverID )
    {
        return ServiceKeyUtil::makeHex64( serverID );
    }

    bool ServerRecord::parseMember( string_view member, uint64& outServerID )
    {
        return ServiceKeyUtil::parseHex64( member, outServerID );
    }

    bool ServerRecord::isValidName( string_view name )
    {
        return StringUtil::isTokenText( name, kMaxNameSize, "_-" );
    }
} // namespace sw
