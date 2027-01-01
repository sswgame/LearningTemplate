/**
 * @file ServiceOperatorTestUtil.h
 * @brief 운영 쓰기(`ServiceOperator`)를 거는 테스트가 함께 쓰는, 답이 정해진 권한 가드입니다. 실제 등급 읽기는 Admin 키트의 테스트가 본다.
 */
#pragma once
#include "Game/Framework/Runtime/Online/Audit/Server/ServiceAuditLog.h"

namespace sw::test
{
    /** @brief 늘 같은 답을 주는 가드입니다. */
    class FixedWriteGuard final : public IServiceWriteGuard
    {
    public:
        explicit FixedWriteGuard( ServiceStoreResult answer )
            : _answer{ answer }
        {
        }

        ServiceStoreResult validateAllowed( IServiceStoreConnection& /*connection*/ ) const override { return _answer; }

    private:
        ServiceStoreResult _answer;
    };

    struct ServiceOperatorTestUtil
    {
        static ServiceOperator makeAllowed( uint64 operatorID = 1 ) { return ServiceOperator{ operatorID, make_shared<const FixedWriteGuard>( ServiceStoreResult::Ok ) }; }
        /** @brief 운영자가 아닌 계정입니다(허락할 근거가 없다). */
        static ServiceOperator makeDenied( uint64 operatorID ) { return ServiceOperator{ operatorID, make_shared<const FixedWriteGuard>( ServiceStoreResult::NotFound ) }; }
    };
} // namespace sw::test
