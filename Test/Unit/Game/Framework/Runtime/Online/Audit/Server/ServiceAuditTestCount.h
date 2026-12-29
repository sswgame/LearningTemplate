/**
 * @file ServiceAuditTestCount.h
 * @brief 온라인 서버 테스트가 감사 줄을 세는 도우미입니다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringBuilder.h"

#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"
#include "Game/Framework/Runtime/Online/Store/Server/MemoryServiceStore.h"

#include "Framework/TestCaseRegistration.h"

namespace sw::test
{
    struct ServiceAuditTestCount
    {
        /** @brief 행위자 @p instigator(`acct.<16 진>` · `gm.<16 진>`)가 대상인 감사 줄 가운데 동작 코드가 @p action 인 줄 수입니다. 앞 16 줄만 본다. */
        static int32 countAction( MemoryServiceDatabase& database, string_view instigator, string_view action )
        {
            vector<ServiceAuditEntry>               listEntry;
            string                                  nextCursor;
            StringBuilder<constant::buffer::kMax32> subjectPrefix;
            subjectPrefix.appendFormat( "%#/", instigator );
            SW_EXPECT_TRUE( ServiceAuditLog::listEntries( database, subjectPrefix.view(), "", 16, listEntry, nextCursor ) == ServiceStoreResult::Ok );
            return VectorUtil::countBy<&ServiceAuditEntry::_action>( listEntry, action );
        }
    };
} // namespace sw::test
