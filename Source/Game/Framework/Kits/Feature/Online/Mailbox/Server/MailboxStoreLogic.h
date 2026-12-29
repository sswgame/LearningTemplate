/**
 * @file MailboxStoreLogic.h
 * @brief 우편함의 저장 부분입니다. 목록, 읽음, 수령, 모두 받기, 지우기, 캠페인 수령, 만료 정리를 처리하는 저장소 스레드의 동기 함수입니다.
 * @details - 수령은 (재원에서 계정으로) 원장 이동, 우편 상태를 "받음" 으로 바꾸기, 만료를 "받은 뒤 보관 기간" 으로 다시 걸기(우편의 만료 시각과 만료 인덱스)를 한 트랜잭션으로 처리한다. 분개 키 `mail.claim/<우편 토큰>` 이 두 번째 수령을 막으므로 두 기기에서 동시에 눌러도 원장은 한 번만 움직인다.
 *            상한을 넘으면 우편이 그대로 남는다(`OnlineError::kCapExceeded`).
 *          - 지우기는 받았거나 첨부가 없는 우편만 지울 수 있다. 첨부가 남은 우편을 지우면 재화가 사라지기 때문이다.
 *          - 받은 우편도 받은 뒤 보관 기간(`MailboxKitConfig::_claimedRetentionDays`)이 지나면 만료 정리가 지운다. PlayFab · 국내 MMO 우편함처럼 받은 우편을 서버가 영원히 들고 있지 않는다.
 *            목록은 만료된 우편을 숨기므로 받은 우편은 사라지는 그때 함께 보이지 않는다. 우편을 지워도 원장 분개(`mail.claim/<토큰>`)는 남아 같은 우편의 두 번째 수령은 우편이 없어 NotFound 이다.
 *            보낸 기록(`mail_sent`, 보내기 멱등)은 우편과 따로 TTL 규칙(`OnlineServerConfig::_mailSentTTL`)이 지운다 — 우편을 지운 뒤에도 보내는 쪽의 재시도를 가려야 하기 때문이다.
 *          - 만료 정리는 만료 인덱스를 시각 순서로 처리한다. 발행한 재원은 지우기만 한다. 맡긴 첨부는 우편의 만료 처리를 따른다. 버림은 맡긴 것을 소각하고, 돌려줌은 보낸 계정에 돌려주며 상한을 무시한다.
 *            기본 처리는 우편을 넣을 때 정해진다(`ServiceMailStore::getDefaultExpiryAction`). 운영 우편과 보상 우편은 소멸이고, 플레이어 우편은 반환이며 보관 기간은 30일이다.
 *          - 소포(`sendParcel`)는 첨부를 보낸 계정에서 맡기고 요금을 같은 분개로 소각한다. 도착 시각 전에는 받는 쪽에 보이지 않는다. 착불은 수령 때 받는 계정이 내고, 받는 쪽은 `returnParcel` 로 돌려보낼 수 있다.
 *            분실은 보낼 때 한 번 정한다(보험 소포는 없다). 잃은 소포는 첨부를 소각하고 보낸 계정에 알림 우편만 보낸다. 요청의 재전송은 보낸 계정 앞의 보낸 기록이 가린다.
 *          - @p ledgerPolicy 는 계정 상한과 이전 가능 여부다. 게임이 CurrencyCatalog 를 넘기며, 기반 계층의 계약 ILedgerPolicy 라서 키트끼리 몰라도 된다.
 *            계정이 맡긴 첨부(플레이어 우편)에 이전 불가 자산(유료 재화)이 있으면 수령을 거절하고, 우편은 만료 때 보낸 계정으로 돌아간다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Kits/Feature/Online/Mailbox/Runtime/MailboxProtocol.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountDeletionHook.h"
#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Mail/Server/ServiceMailCampaign.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"
#include "Game/Framework/Runtime/Online/Store/ServiceRecordUnknownFields.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IAccountBlockList;
    class IAccountNameIndex;
    class ILedgerPolicy;
    struct MailboxParcelSettings;
    template <typename TShape>
    class ServiceKey;
    template <typename TRecord>
    class ServiceRecordTable;

    /** @brief 계정의 하루 소포 보내기 수(`mail_parcel_quota`, 키 `<계정 16진>`)입니다. */
    REFLECT()
    struct MailboxParcelQuotaRecord
    {
        REFLECT_BODY();
        PROPERTY()
        int64 _day{ 0 }; ///< 유닉스 시각을 하루로 나눈 값(UTC)
        PROPERTY( Min = 0 )
        int32 _count{ 0 };

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /** @brief 소포 보내기의 서버 입력입니다. 요청 본문에 없는 값(보낸 계정 · 키 · 시각 · 분실 난수)은 서버가 채웁니다. */
    struct MailboxParcelInput
    {
        const MailboxParcelSettings& _policy;
        const IAccountNameIndex&     _nameIndex;
        const IAccountBlockList*     _pBlockList{ nullptr }; ///< 친구 키트가 없으면 차단도 없다
        uint64                       _accountID{ 0 };
        uint64                       _keyHigh{ 0 }; ///< 요청 멱등 키
        uint64                       _keyLow{ 0 };
        UnixMilliseconds             _now{};
        int32                        _lossRoll{ 0 }; ///< 0 ~ 999. `_lossPermille` 보다 작으면 잃는다
    };

    /** @brief 저장 함수의 결과입니다. 업무 결과이거나 공통 범주(충돌 `kBusy` · 일시 장애 `kUnavailable`)입니다. */
    using MailboxServiceResult = OnlineServiceResult<MailboxResult>;

    /** @brief 수령 입력입니다. */
    struct MailboxClaimInput
    {
        string           _mailKey{};
        uint64           _accountID{ 0 };
        UnixMilliseconds _now{};
        Duration         _claimedRetention{}; ///< 필수. 받은 우편을 남기는 기간이며 0 이하면 수령을 거절한다(`kInvalidRequest`)
        uint64           _issueSeed{ 0 };     ///< 발행 우편 · 캠페인의 장비 개체를 만드는 서버 보안 난수. 0 이면 장비가 든 우편을 받지 못한다
        MailboxMailType  _type{ MailboxMailType::Account };
    };

    /** @brief 목록에 실린 캠페인 우편의 키 `campaign/<캠페인 16진>` 입니다. 개인 우편 키는 받는 계정 16진으로 시작하므로 겹치지 않는다. */
    struct MailboxCampaignMailKeyLayout
    {
        static constexpr const utf8* kLayout = "campaign/%x";
    };
    using MailboxCampaignMailKey = ServiceKey<MailboxCampaignMailKeyLayout>;

    /** @brief 만료 정리 한 번의 처리 수입니다. */
    struct MailboxSweepStats
    {
        vector<LedgerBalanceChange> _listChange{}; ///< 보낸 쪽에 돌려준 재화로 잔액이 바뀐 계정이다. 서비스가 그 계정에 알린다
        int32                       _discardedCount{ 0 };
        int32                       _returnedCount{ 0 };
        int32                       _removedCount{ 0 }; ///< 발행 재원, 받은 뒤 보관 기간이 지난 우편, 없는 우편이며 지우기만 한 수이다
        ServiceTTLDuePass           _pass{};            ///< 다음 묶음에 넘길 바퀴다. 남긴 줄은 다음 바퀴가 다시 한다(서버 둘이 같은 우편을 처리하면 진 쪽이 센다)
    };

    /** @brief 우편함 저장 함수 모음입니다. 저장소 스레드에서 부릅니다. */
    struct SW_KIT_SERVER_API MailboxStoreLogic
    {
        /** @brief 개인 우편을 최근 것부터 @p outReply 에 채우고, 활성이고 받지 않은 캠페인은 첫 페이지의 맨 앞에 채웁니다. 만료된 것은 뺍니다. */
        static MailboxServiceResult listMail( IServiceStoreConnection& connection, uint64 accountID, UnixMilliseconds now, const vector<ServiceMailCampaign>& listActiveCampaign,
                                              const MailboxListRequest& request, MailboxListReply& outReply );
        static MailboxServiceResult markRead( IServiceStoreConnection& connection, uint64 accountID, string_view mailKey );
        static MailboxServiceResult claim( IServiceStoreConnection& connection, const MailboxClaimInput& input, const ILedgerPolicy& ledgerPolicy, MailboxClaimReply& outReply );
        /**
         * @brief 첨부가 있고 받지 않은 우편을 @p maxClaimCount 개까지 우편마다 따로 커밋합니다. 하나가 상한에 걸려도 나머지는 받습니다.
         * @details 최근 것부터 쪽으로 넘기며 @p maxScanCount 개까지 훑는다(둘 다 키트 설정 `_maxClaimAllCount` · `_maxClaimAllScanCount`) — 첫 쪽(최근 50 통)이 받은 우편 · 첨부 없는 우편이면 그 뒤의 첨부를 못 받던 구멍(감사 O-18).
         *          상한에서 멈추면 `_bMoreRemaining` 을 켠다.
         * @param issueSeed 장비 개체를 만드는 서버 보안 난수입니다. 우편마다 다른 값으로 섞어 쓴다.
         */
        static MailboxServiceResult claimAll( IServiceStoreConnection& connection, uint64 accountID, UnixMilliseconds now, Duration claimedRetention, uint64 issueSeed, int32 maxClaimCount,
                                              int32 maxScanCount, const ILedgerPolicy& ledgerPolicy, MailboxClaimReply& outReply );
        static MailboxServiceResult deleteMail( IServiceStoreConnection& connection, uint64 accountID, string_view mailKey );
        /**
         * @brief 소포 하나를 보냅니다(한 트랜잭션: 이름 · 차단 · 이전 가능 · 하루 상한 확인, 맡김과 요금 이동, 우편).
         * @param outReply 요금 · 도착 시각 · 바뀐 보낸 계정 잔액입니다. 같은 멱등 키의 재전송은 옮기지 않고 Ok 입니다.
         */
        static MailboxServiceResult sendParcel( IServiceStoreConnection& connection, const MailboxParcelRequest& request, const MailboxParcelInput& input, const ILedgerPolicy& ledgerPolicy,
                                                MailboxParcelReply& outReply );
        /** @brief 도착한 소포를 받지 않고 보낸 계정에 돌려보냅니다. @param outListChange 잔액이 바뀐 보낸 계정입니다. */
        static MailboxServiceResult returnParcel( IServiceStoreConnection& connection, uint64 accountID, string_view mailKey, UnixMilliseconds now, vector<LedgerBalanceChange>& outListChange );
        /** @brief 바퀴 @p pass 의 다음 묶음입니다. 만료 인덱스를 시각 순서로 @p maxCount 줄까지 처리합니다. 돌려줄 보낸 계정이 탈퇴로 지워졌으면 첨부를 소각합니다. */
        static void sweepExpired( IServiceStoreConnection& connection, UnixMilliseconds now, int32 maxCount, const ServiceTTLDuePass& pass, MailboxSweepStats& outStats );
        /**
         * @brief 탈퇴한 계정 @p accountID 의 우편 레코드를 모두 지웁니다(`IAccountDeletionHook` — 키트 조립이 훅으로 내놓는다).
         * @details 받은 우편(`mail_item`)과 그 만료 색인 · 알림, 보낸 기록(`mail_sent`), 캠페인 수령(`mail_campaign_claim`)이다. 받지 않은 맡긴 첨부는 소각한다
         *          (분개 키는 만료와 같은 `mail.expire/<우편 토큰>` 이라 만료 정리와 겹쳐도 한 번만 움직인다). 우편마다 커밋하고 멱등이다.
         * @return 다 지웠으면 Ok, 우편이 그사이 바뀌었으면 Conflict(다음 회차), 저장소 문제면 Unavailable 입니다.
         */
        [[nodiscard]] static ServiceStoreResult deleteAccount( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds now );

    private:
        /** @brief 계정의 하루 소포 보내기 수 표입니다. */
        static const ServiceRecordTable<MailboxParcelQuotaRecord>& getParcelQuotaTable();
    };
} // namespace sw
