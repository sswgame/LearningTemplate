/**
 * @file OnlineProtocolEntryTestAccess.h
 * @brief 테스트가 `OnlineProtocolEntry` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Runtime/Online/Service/OnlineProtocolRegistry.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "OnlineProtocolEntryTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct OnlineProtocolEntryTestAccess @brief `OnlineProtocolEntry` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct OnlineProtocolEntryTestAccess
    {
        static constexpr const utf8* kComputeNameOrderHash = "computeNameOrderHash";

        static uint64 computeNameOrderHash( const vector<string>& listMethodName, const vector<string>& listPushName ) { return test::ReflectedMethod<uint64( const vector<string>&, const vector<string>& )>::callStatic<OnlineProtocolEntry>( kComputeNameOrderHash, listMethodName, listPushName ); }

        template <typename TTable>
        static uint64 computeMethodHash()
        {
            return computeNameOrderHash( TTable::makeListMethodName(), TTable::makeListPushName() );
        }
    };
} // namespace sw
