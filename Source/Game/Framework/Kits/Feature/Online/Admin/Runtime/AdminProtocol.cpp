#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Admin/Runtime/AdminProtocol.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    const utf8* AdminProtocol::toString( AdminRole role )
    {
        return role < AdminRole::Count ? EnumNameCache::getEnumText( role ) : "unknown";
    }

    AdminRole AdminProtocol::getRequiredRole( uint16 method, ServiceSanctionType sanctionType, const AdminSanctionRoleTable& table )
    {
        if ( method != AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>() )
            return getRequiredRole( method );
        return sanctionType < ServiceSanctionType::Count ? table[sanctionType] : AdminRole::Super;
    }

    const OnlineProtocolEntry AdminProtocol::kOnlineEntry{ "Admin", AdminProtocol::Table{} };
} // namespace sw
