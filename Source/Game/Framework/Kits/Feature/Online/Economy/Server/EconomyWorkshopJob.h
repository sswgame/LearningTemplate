/**
 * @file EconomyWorkshopJob.h
 * @brief 장비 작업장(강화 · 진화 · 되돌리기 · 마모 · 수리)의 저장 함수입니다. 서버가 가진 상태와 아이템 카탈로그로 판정하고 값 · 상태 · 응답을 한 트랜잭션에 넣습니다.
 * @details - 클라이언트는 개체 id 와 할 일만 보낸다. 성패 · 값 · 새 상태는 서버가 정하고 난수는 서버 보안 난수다(PlayFab CloudScript · 검은사막의 서버 강화와 같다).
 *          - 응답을 멱등 기록(`ServiceIdempotency`, 주인은 계정, 범위 `item`)에 남긴다. 같은 키의 재시도는 그 응답을 받아 다시 굴리지도 값을 두 번 내지도 않는다.
 *          - 강화 판정(`ItemWorkshop::rollEnhance`)과 진화 뒤 형태 검사(`ItemWorkshop::canHoldForm`)는 가방의 로컬 작업장과 같은 함수다.
 *          저장소 스레드에서 부릅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Hash/ID128.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyProtocol.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyKitConfig.h"

namespace sw
{
    class CurrencyCatalog;
    class IServiceStoreConnection;
    class ItemCatalog;

    /** @brief 작업장 요청 하나와 그 판정입니다. 요청은 와이어에서 온 그대로이고 나머지는 서비스가 채웁니다. */
    struct SW_KIT_SERVER_API EconomyWorkshopJob
    {
        EconomyWorkshopRequest _request{};
        NetIdempotencyKey      _idempotencyKey{};
        string                 _journalKey{}; ///< `LedgerJournalKey::makeFromIdempotency( makeAccountScope( 계정 ), 멱등 키 )`
        const ItemCatalog*     _pItemCatalog{ nullptr };
        uint64                 _accountID{ 0 };
        UnixMilliseconds       _now{};
        uint64                 _randomRoll{ 0 };          ///< 강화의 성패와 진화한 개체의 id. 서비스가 보안 난수로 채운다(클라이언트 값이 아니다)
        uint8                  _bRandomReady{ SW_FALSE }; ///< 난수를 채웠다. 거짓이면 강화 · 진화 · 되돌리기는 `kUnavailable` 이다

        /**
         * @brief 계정이 가진 장비 개체에 일 하나를 합니다. 작업장이 닫혔으면 `WorkshopClosed`, 이 계정의 것이 아니면 `ItemNotOwned`, 할 수 없는 일이면 `ActionNotAllowed` 입니다.
         * @details 값이나 재료가 모자라면 `kInsufficientFunds`, 규칙 밖 요청이나 다른 요청에 쓴 멱등 키는 `kInvalidRequest` 다. 거절하면 아무것도 바뀌지 않는다.
         */
        EconomyServiceResult execute( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const EconomyWorkshopSettings& policy, EconomyWorkshopReply& outReply ) const;
    };
} // namespace sw
