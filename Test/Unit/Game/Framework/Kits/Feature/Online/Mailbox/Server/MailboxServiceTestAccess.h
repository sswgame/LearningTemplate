/**
 * @file MailboxServiceTestAccess.h
 * @brief 우편함 서비스 안을 보는 테스트 창구입니다(`MailboxService` 의 `friend`).
 */
#pragma once
#include "Game/Framework/Kits/Feature/Online/Mailbox/Server/MailboxService.h"

namespace sw
{
    struct MailboxServiceTestAccess
    {
        /** @brief 만료 정리 한 번을 다음 `update` 에 맡깁니다. 주기를 기다리지 않고 정리를 돌릴 때 쓴다(이미 돌고 있으면 무시). */
        static void requestSweep( MailboxService& service ) { service._sweepJob.request(); }
    };
} // namespace sw
