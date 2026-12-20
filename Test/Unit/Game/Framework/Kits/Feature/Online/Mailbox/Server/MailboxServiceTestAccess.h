/**
 * @file MailboxServiceTestAccess.h
 * @brief 우편함 서비스 안을 보는 테스트 창구입니다. `_sweepJob` 을 `PROPERTY( Transient )` 개발 구성 칸으로 읽습니다.
 */
#pragma once
#include "Game/Framework/Kits/Feature/Online/Mailbox/Server/MailboxService.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#if defined( SW_SHIPPING )
    #error "MailboxServiceTestAccess.h is test-only"
#endif

namespace sw
{
    struct MailboxServiceTestAccess
    {
        static constexpr const utf8* kSweepJobField = "_sweepJob";

        /** @brief 만료 정리 한 번을 다음 `update` 에 맡깁니다. 주기를 기다리지 않고 정리를 돌릴 때 쓴다(이미 돌고 있으면 무시). */
        static void requestSweep( MailboxService& service ) { test::ReflectedFieldRead::edit<ServicePeriodicJob>( service, kSweepJobField ).request(); }
    };
} // namespace sw
