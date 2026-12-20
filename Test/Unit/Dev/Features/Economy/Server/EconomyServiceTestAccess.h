/**
 * @file EconomyServiceTestAccess.h
 * @brief 경제 서비스 안을 보는 테스트 창구입니다(`EconomyService` 의 `friend`).
 */
#pragma once
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyService.h"

namespace sw
{
    struct EconomyServiceTestAccess
    {
        /** @brief 보존 검사 한 번을 맡깁니다. 예약 회차(하루 한 번)를 기다리지 않고 검사를 돌릴 때 쓴다. */
        static void requestLedgerAudit( EconomyService& service ) { service.requestLedgerAudit(); }
    };
} // namespace sw
