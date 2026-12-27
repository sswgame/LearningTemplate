/**
 * @file AdminTestAudit.h
 * @brief GM 키트 테스트가 함께 쓰는 등급별 상한과, 감사 줄을 세는 도우미입니다.
 */
#pragma once
#include "Game/Framework/Kits/Feature/Online/Admin/Server/AdminStoreLogic.h"

#include "Unit/Game/Framework/Runtime/Online/Audit/Server/ServiceAuditTestCount.h"

namespace sw::test
{
    struct AdminTestAudit
    {
        /** @brief 운영자 @p adminID 의 거절 감사 줄(`admin.command.denied`) 수입니다. 앞 16 줄만 본다. */
        static int32 countDenied( MemoryServiceDatabase& database, AccountID adminID )
        {
            return ServiceAuditTestCount::countAction( database, ServiceAuditLog::makeOperatorInstigator( adminID ), "admin.command.denied" );
        }
    };

    /** @brief 테스트 GM 키트의 등급별 상한(키트 설정 값)입니다. */
    struct AdminTestRoleLimit
    {
        static constexpr Duration kSupportMaxSanction  = Duration::fromDays( 1 );
        static constexpr Duration kOperatorMaxSanction = Duration::fromDays( 30 );
        static constexpr Duration kOperatorMaxMatchBan = Duration::fromDays( 1 );
        static constexpr int64    kOperatorMaxGrant    = 1000;
        static constexpr int64    kSuperMaxGrant       = 100000;
        static constexpr int64    kOperatorMaxEquipment = 2;
        static constexpr int64    kSuperMaxEquipment    = 16;

        /** @brief 모든 칸을 채운 상한입니다. 칸 하나를 비우거나 바꿔 보는 테스트는 받은 값을 고친다. */
        static AdminRoleLimit make()
        {
            AdminRoleLimit limit;
            limit._supportMaxSanction  = kSupportMaxSanction;
            limit._operatorMaxSanction = kOperatorMaxSanction;
            limit._operatorMaxMatchBan = kOperatorMaxMatchBan;
            limit._operatorMaxGrant    = kOperatorMaxGrant;
            limit._superMaxGrant       = kSuperMaxGrant;
            limit._operatorMaxEquipmentGrant = kOperatorMaxEquipment;
            limit._superMaxEquipmentGrant    = kSuperMaxEquipment;
            limit._sanctionRole        = EnumArray<ServiceSanctionType, AdminRole>::makeKeyed( {
                {ServiceSanctionType::ChatMute,  AdminRole::Support},
                { ServiceSanctionType::Suspend, AdminRole::Operator},
                {     ServiceSanctionType::Ban,    AdminRole::Super},
                {ServiceSanctionType::MatchBan, AdminRole::Operator},
            } );
            limit._scopedRole          = EnumArray<ServiceScopedSanctionType, AdminRole>::makeKeyed( {
                {ServiceScopedSanctionType::EntryBan, AdminRole::Support},
                {ServiceScopedSanctionType::ChatMute, AdminRole::Support},
            } );
            limit._rollbackRole        = AdminRole::Super;
            limit._rollbackMaxSpan     = Duration::fromDays( 30 );
            limit._contentTakeDownRole = AdminRole::Operator;
            return limit;
        }
    };
} // namespace sw::test
