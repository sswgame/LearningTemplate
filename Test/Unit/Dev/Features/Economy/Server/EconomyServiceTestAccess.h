/**
 * @file EconomyServiceTestAccess.h
 * @brief 경제 서비스의 비공개 보존 검사를 개발 메서드(`FUNCTION( TestCallable )`)로 부르는 테스트 도우미입니다. friend 가 아니다.
 */
#pragma once
#include "Core/Time/TimePointFwd.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyService.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

namespace sw
{
    struct EconomyServiceTestAccess
    {
        static constexpr const utf8* kUpdate = "update";

        static constexpr const utf8* kRequestLedgerAudit     = "requestLedgerAudit";
        static constexpr const utf8* kLastAuditBalancedField = "_bLastAuditBalanced";

        /** @brief 보존 검사 한 번을 맡깁니다. 예약 회차(하루 한 번)를 기다리지 않고 검사를 돌릴 때 쓴다. */
        static void requestLedgerAudit( EconomyService& service ) { test::ReflectedMethod<void()>::call( service, kRequestLedgerAudit ); }

        /** @brief 마지막 보존 검사가 맞았으면 true 입니다(검사 전에는 false). `_bLastAuditBalanced` 의 `PROPERTY( NoSave )` 칸을 읽는다. */
        static bool wasLastAuditBalanced( const EconomyService& service ) { return test::ReflectedFieldRead::read<uint8>( service, kLastAuditBalancedField ) == SW_TRUE; }
        static void update( EconomyService& self, UnixMilliseconds now ) { test::ReflectedMethod<void( UnixMilliseconds )>::call( self, kUpdate, now ); }
    };
} // namespace sw
