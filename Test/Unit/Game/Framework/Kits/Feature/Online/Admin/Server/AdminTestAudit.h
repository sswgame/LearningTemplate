/**
 * @file AdminTestAudit.h
 * @brief GM 키트 테스트가 감사 줄을 세는 도우미입니다.
 */
#pragma once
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
} // namespace sw::test
