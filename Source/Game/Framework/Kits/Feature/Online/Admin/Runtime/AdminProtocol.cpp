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

    AdminRole AdminProtocol::getRequiredRole( uint16 method )
    {
        switch ( method )
        {
            case AdminProtocol::Table::getIDOf<AdminLookupAccountMethod>():
            case AdminProtocol::Table::getIDOf<AdminListAuditMethod>():
            case AdminProtocol::Table::getIDOf<AdminListReportsMethod>():
            case AdminProtocol::Table::getIDOf<AdminListLiveEventsMethod>():
            {
                return AdminRole::Viewer;
            }
            case AdminProtocol::Table::getIDOf<AdminResolveReportMethod>():
            {
                return AdminRole::Support;
            }
            case AdminProtocol::Table::getIDOf<AdminAdjustAssetMethod>():
            case AdminProtocol::Table::getIDOf<AdminSendMailMethod>():
            case AdminProtocol::Table::getIDOf<AdminSetMaintenanceMethod>():
            case AdminProtocol::Table::getIDOf<AdminClearMaintenanceMethod>():
            case AdminProtocol::Table::getIDOf<AdminPostAnnouncementMethod>():
            case AdminProtocol::Table::getIDOf<AdminRemoveAnnouncementMethod>():
            case AdminProtocol::Table::getIDOf<AdminSetLiveEventMethod>():
            case AdminProtocol::Table::getIDOf<AdminRemoveLiveEventMethod>():
            {
                return AdminRole::Operator;
            }
            case AdminProtocol::Table::getIDOf<AdminBulkMailMethod>():
            case AdminProtocol::Table::getIDOf<AdminCreateCampaignMethod>():
            case AdminProtocol::Table::getIDOf<AdminSetRoleMethod>():
            case AdminProtocol::Table::getIDOf<AdminSetChannelOperatorMethod>():
            {
                return AdminRole::Super;
            }
            case AdminProtocol::Table::getIDOf<AdminSetSanctionMethod>():
            default:
            {
                return AdminRole::Count; // 모르는 메서드이므로 누구도 가질 수 없는 등급이다
            }
        }
    }

    const OnlineProtocolEntry AdminProtocol::kOnlineEntry{ "Admin", AdminProtocol::Table{} };
} // namespace sw
