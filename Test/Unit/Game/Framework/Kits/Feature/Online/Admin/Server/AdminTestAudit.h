/**
 * @file AdminTestAudit.h
 * @brief GM 키트 테스트가 감사 줄을 세는 도우미입니다.
 */
#pragma once
#include "Core/String/StringBuilder.h"

#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"

#include "Framework/TestCaseRegistration.h"

namespace sw::test
{
    struct AdminTestAudit
    {
        /** @brief 운영자 @p adminID 의 거절 감사 줄(`admin.command.denied`) 수입니다. 앞 16 줄만 본다. */
        static int32 countDenied( MemoryServiceDatabase& database, AccountID adminID )
        {
            vector<ServiceAuditEntry>               listEntry;
            string                                  nextCursor;
            StringBuilder<constant::buffer::kMax32> subjectPrefix;
            subjectPrefix.appendFormat( "%#/", ServiceAuditLog::makeOperatorInstigator( adminID ) );
            SW_EXPECT_TRUE( ServiceAuditLog::listEntries( database, subjectPrefix.view(), "", 16, listEntry, nextCursor ) == ServiceStoreResult::Ok );
            int32 count = 0;
            for ( const ServiceAuditEntry& entry : listEntry )
            {
                if ( entry._action == "admin.command.denied" )
                    ++count;
            }
            return count;
        }
    };
} // namespace sw::test
