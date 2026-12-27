/**
 * @file LedgerStore.h
 * @brief 원장을 정의합니다. 테이블 일곱(`ledger_balance`, `ledger_journal`, `ledger_history`, `ledger_item`, `ledger_carry`, `ledger_tombstone`, `ledger_deletion_queue`) 위의 복식 이동입니다.
 * @details 모두 저장소 스레드(`ServiceStoreJob::run`)에서 도는 동기 함수이다.
 *          PlayFab Economy v2 의 거래 기록이나 Nakama 의 wallet_ledger(단식)와 달리 복식이며 분개 키로 멱등하다. 회계의 차변과 대변이 같다.
 *
 *          - 잔액: 계정과 맡김마다 (보유자, 자산) 레코드 하나를 둔다(키 `<보유자 키>/<자산>`). 0 이 되면 지운다. 발행과 소각에는 잔액이 없다.
 *          - 분개: 이동 한 건의 원본이다(다리, 사유, 주체, 시각, 이동 뒤 잔액, 키는 분개 키). "없어야 한다" 조건으로 넣으므로 분개 키가 멱등 키이다.
 *          - 내역 색인: 계정과 맡김마다 `<보유자 키>/<시각 16 진 16>/<분개 키>` 를 두며 값은 없다. 최근 것부터 읽는다.
 *          - 이월: 보존 쓸기가 분개를 지울 때 그 분개의 발행 · 소각 합을 자산별 이월 레코드(키 `<자산>`)에 같은 트랜잭션으로 더한다.
 *            같은 트랜잭션이 그 분개의 내역 색인 줄도 지운다 — 내역은 분개의 색인이라 분개와 함께 사라진다(가리키는 분개가 없는 내역이 남지 않는다).
 *            분개를 넣는 트랜잭션이 TTL 색인 `ledger_journal_expiry`(`<이동 시각>/<분개 키>`)를 함께 넣어 쓸기가 기간이 지난 분개만 범위로 읽는다.
 *            분개는 감사 내역이라 지워지지만 공급 합은 남는다. 멱등 기록이 필요한 쪽(영수증 지급)은 분개가 아니라 자기 표에 지우지 않는 레코드를 둔다.
 *            PlayFab 이 영수증 거래 id 를 거래 내역과 따로 타이틀 수명 동안 두는 자리다. 분개 쓸기 규칙은 `makeJournalTTLRule` 하나로만 만든다.
 *          - 계정 삭제: 탈퇴 정리가 계정을 지우는 트랜잭션에 묘비(`ledger_tombstone`, 키 `LedgerHolder::makeAccountKey` 꼴 `acct.<16 진>`)와 소각 대기(`ledger_deletion_queue`)를 함께 넣는다(`stageAccountDeletion`).
 *            묘비가 선 계정은 어떤 이동에도 들 수 없고(`AccountDeleted` — 묘비가 없어야 함을 커밋 조건으로 건다), 남은 잔액은 `burnDeletedAccounts` 가 소각 분개(사유
 *            `account.delete`)로 Sink 에 보내고 빚은 Mint 에서 메워 0 으로 만든다. 잔액 레코드는 사라지고 공급 합은 분개 · 이월에 남아 감사 균형이 맞는다.
 *            Nakama 의 DeleteAccount 가 남기는 user_tombstone, 회계의 잔액 소각 · 대손 상각과 같은 자리다. 묘비는 지우지 않는다(지우면 늦게 온 이동이 유령 잔액을 만든다).
 *          - 불변식: 자산마다 계정 잔액과 맡김 잔액의 합은 이월과 남은 분개의 발행 합에서 소각 합을 뺀 값과 같다.
 *            맡김 잔액은 0 이상이고, 계정 잔액은 빚(환불 회수)일 때만 음수이다(`LedgerAuditReport`).
 *          - 잔액은 버전 조건으로 쓴다. 읽은 뒤 다른 이동이 끼면 커밋이 `Conflict` 이고, `executeTransfer` 가 다시 읽어 다시 한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"
#include "Game/Framework/Runtime/Online/Service/OnlineMethodTable.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceStore.h"
#include "Game/Framework/Runtime/Online/Store/ServiceRecordUnknownFields.h"

namespace sw
{
    class ServiceCommitAttempt;
    struct ServiceRecordPage;
    struct ServiceTTLRule;
    /** @brief 자산 하나의 공급 합입니다. 분개 하나 이상 또는 이월 레코드에서 셉니다. */
    struct LedgerSupplyStats
    {
        LedgerAssetID _assetID{};
        int64         _issued{ 0 }; ///< 발행에서 나간 양의 합
        int64         _burned{ 0 }; ///< 소각으로 들어간 양의 합
    };

    /** @brief 잔액 하나(`ledger_balance`, 키 `<보유자 키>/<자산>`)입니다. 0 이 되면 레코드를 지운다. */
    REFLECT()
    struct LedgerBalanceRecord
    {
        REFLECT_BODY();
        PROPERTY()
        int64 _amount{ 0 };

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /** @brief 분개가 남긴 이동 뒤 잔액 하나입니다(같은 키의 다시 보내기가 같은 답을 내도록). */
    REFLECT()
    struct LedgerJournalBalance
    {
        REFLECT_BODY();
        PROPERTY()
        LedgerHolder _holder{};
        PROPERTY()
        LedgerAssetID _assetID{};
        PROPERTY()
        int64 _amount{ 0 };
    };

    /**
     * @brief 분개 하나(`ledger_journal`, 키는 분개 키)입니다.
     * @details 다른 레코드와 같은 자기 기술형이다 — 스키마 결합형은 같은 빌드끼리만 읽으므로(`LayoutSerializer.h`) 순차 배포 중 다른 빌드가 쓴 분개를 손상으로 볼 수 있어 쓰지 않는다.
     *          내용 해시(`_contentHash`)는 저장 배치가 아니라 멱등 키의 뜻이라 원장의 손 해시(`LedgerPosting::write`)를 그대로 쓴다.
     */
    REFLECT()
    struct LedgerJournalRecord
    {
        REFLECT_BODY();
        PROPERTY( MaxCount = LedgerConstant::kMaxPostingCount )
        vector<LedgerPosting> _listPosting{};
        PROPERTY( MaxCount = LedgerConstant::kMaxHolderBalanceCount )
        vector<LedgerJournalBalance> _listHolderBalance{};
        PROPERTY( MaxCount = LedgerConstant::kMaxReasonSize )
        string _reason{};
        PROPERTY( MaxCount = LedgerConstant::kMaxStoredTextSize )
        string _memo{};
        PROPERTY( Name = "_timeMs" )
        UnixMilliseconds _time{};
        PROPERTY()
        uint64 _instigatorID{ 0 };
        PROPERTY()
        uint64 _contentHash{ 0 };
        PROPERTY()
        LedgerInstigatorKind _instigatorKind{ LedgerInstigatorKind::System };

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /**
     * @brief 인스턴스 아이템 하나의 개체 상태(`ledger_item`, 키는 자산 id)입니다. 소유는 잔액이 말하고 여기는 상태만 둔다.
     * @details 발행 이동이 "없어야 한다" 조건으로 만들고, 다른 계정에 들어갈 때마다 마지막 주인과 남은 횟수를, 주인의 작업장 명령마다 상태를 고친다(`LedgerStore::stageItemState`). 소각해도 지우지 않는다 — 같은 id 를 다시 발행하지 못하게 한다.
     *          `_ownerID` 는 맡김을 거쳐 본인에게 돌아온 것(창고 · 반송 · 취소)을 이전으로 세지 않으려고 든다. 분개처럼 계정 번호만 남아 탈퇴 정리의 대상이 아니다.
     */
    REFLECT()
    struct LedgerItemRecord
    {
        REFLECT_BODY();
        PROPERTY()
        LedgerItemState _state{};
        PROPERTY()
        LedgerAssetID _originID{}; ///< 진화로 생긴 개체의 처음 개체. 빈 id 는 자기가 처음이다
        PROPERTY()
        LedgerAssetID _currentID{}; ///< 처음 개체의 레코드만. 진화한 지금 개체이며 빈 id 는 그대로라는 뜻이다. 산 기록(분개)의 개체 id 로 지금 것을 한 번에 찾는다
        PROPERTY()
        uint64 _ownerID{ 0 };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bModified{ SW_FALSE }; ///< 작업장이 손봤거나 다른 계정으로 넘어간 적이 있다. 수리 · 되돌려받기로 지워지지 않는다(쓴 것의 환불을 막는다)

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /** @brief 산 기록의 개체 id 로 찾은 지금 상태입니다(`LedgerStore::readItemTrace`). */
    struct LedgerItemTrace
    {
        LedgerAssetID _currentID{}; ///< 진화했으면 지금 개체, 아니면 물어본 개체
        uint8         _bModified{ SW_FALSE };
    };

    /** @brief 지운 분개의 발행 · 소각 이월(`ledger_carry`, 키는 자산)입니다. */
    REFLECT()
    struct LedgerCarryRecord
    {
        REFLECT_BODY();
        PROPERTY()
        int64 _issued{ 0 };
        PROPERTY()
        int64 _burned{ 0 };

        ServiceRecordUnknownFields _unknownProperties{};
    };

    /** @brief 지운 계정의 묘비(`ledger_tombstone`, 키는 계정 보유자 키)입니다. 있으면 그 계정의 다리는 `AccountDeleted` 다. */
    REFLECT()
    struct LedgerTombstoneRecord
    {
        REFLECT_BODY();
        PROPERTY( Name = "_deletedMs" )
        UnixMilliseconds _deleted{};

        ServiceRecordUnknownFields _unknownProperties{};
    };

    template <typename TRecord>
    class ServiceRecordTable;

    /** @brief 분개를 운영 롤백으로 거꾸로 적지 못하는 까닭입니다. `None` 이면 적을 수 있습니다. */
    ENUM()
    enum class LedgerRevertBlockReason : uint8
    {
        None = 0,
        Rollback,        ///< 이미 롤백이 적은 분개다(되돌린 것을 다시 되돌리지 않는다)
        AccountDeletion, ///< 탈퇴 소각
        Escrow,          ///< 맡김 다리 — 우편 · 거래 레코드는 남는데 맡긴 자산만 빠진다
        ItemInstance,    ///< 인스턴스 아이템 — 소유 · 장착 · 상태 레코드가 따로 있다
    };

    /** @brief 원장 함수 모음입니다. 저장소 스레드에서 부릅니다. */
    struct SW_GAME_API LedgerStore
    {
        static const ServiceRecordTable<LedgerBalanceRecord>& getBalanceTable();
        static const ServiceRecordTable<LedgerJournalRecord>& getJournalTable();
        static const ServiceIndexTable&                       getHistoryTable();
        static const ServiceRecordTable<LedgerItemRecord>&    getItemTable();  ///< "ledger_item" — 키 `<인스턴스 자산>`, 장비 개체 상태
        static const ServiceRecordTable<LedgerCarryRecord>&   getCarryTable(); ///< "ledger_carry" — 키 `<자산>`, 지운 분개의 공급 합이며 지우지 않는다
        /** @brief 인스턴스 아이템 @p assetID 의 상태를 읽습니다. Ok 일 때만 @p outState 를 채운다. */
        [[nodiscard]] static ServiceStoreResult readItem( IServiceStoreConnection& connection, const LedgerAssetID& assetID, LedgerItemState& outState );
        /** @brief 발행한 개체 @p assetID 가 지금 어느 개체이고 손댄 적이 있는지 읽습니다. 환불 · 회수가 지급 분개의 개체로 부릅니다. Ok 일 때만 @p outTrace 를 채운다. */
        [[nodiscard]] static ServiceStoreResult readItemTrace( IServiceStoreConnection& connection, const LedgerAssetID& assetID, LedgerItemTrace& outTrace );
        /**
         * @brief 계정 @p accountID 가 가진 개체 @p assetID 의 상태를 제자리에서 @p state 로 바꾸는 쓰기를 붙입니다(강화 · 마모 · 수리). 읽은 버전이 커밋 조건입니다.
         * @details 이전 규칙(귀속 · 남은 이전 횟수)은 저장된 값을 지키고 @p state 의 값을 쓰지 않는다. 소유(잔액)는 부르는 쪽이 같은 시도에서 읽어 확인한다.
         * @return 레코드가 없으면 NotFound, @p state 가 규칙 밖이거나 마지막 주인이 @p accountID 가 아니면 Invalid 입니다.
         */
        [[nodiscard]] static ServiceStoreResult                 stageItemState( IServiceStoreConnection& connection, uint64 accountID, const LedgerAssetID& assetID, const LedgerItemState& state,
                                                                                ServiceTransaction& inoutTransaction );
        static const ServiceRecordTable<LedgerTombstoneRecord>& getTombstoneTable();     ///< "ledger_tombstone" — 키 `acct.<16 진>`, 지운 계정이며 지우지 않는다
        static const ServiceIndexTable&                         getDeletionQueueTable(); ///< "ledger_deletion_queue" — 키 `acct.<16 진>`, 값 없음. 잔액을 아직 다 소각하지 않은 지운 계정
        /**
         * @brief 계정 @p accountID 를 지우는 쓰기(묘비와 소각 대기)를 @p inoutTransaction 에 붙입니다. 탈퇴 정리가 계정 레코드를 지우는 트랜잭션에 넣습니다.
         * @details 함께 커밋되므로 탈퇴가 취소돼 계정 커밋이 지면 묘비도 서지 않는다. 잔액은 커밋 뒤 `burnDeletedAccounts` 가 소각한다.
         */
        static void stageAccountDeletion( uint64 accountID, int64 timeMs, ServiceTransaction& inoutTransaction );
        /** @brief 계정 @p accountID 가 탈퇴로 지워졌는지(묘비가 섰는지) 읽습니다. 읽은 결과는 @p bOutDeleted 이고, 저장소가 답하지 못하면 Ok 가 아닙니다. */
        [[nodiscard]] static ServiceStoreResult readIsAccountDeleted( IServiceStoreConnection& connection, uint64 accountID, bool& bOutDeleted );
        /**
         * @brief 계정 @p accountID 에 묘비가 없어야 함을 @p inoutTransaction 의 조건으로 겁니다. 새 계정을 만드는 트랜잭션이 넣습니다.
         * @details 계정 id 는 64 비트 난수이고 지운 계정의 프로필은 사라지므로 같은 id 가 다시 뽑힐 수 있다(확률 2^-64). 그 id 는 묘비가 막아 커밋이 Conflict 이고, 만드는 쪽이 새 id 로 다시 한다 —
         *          계정 id 는 다시 쓰지 않는다.
         */
        static void requireNoTombstone( uint64 accountID, ServiceTransaction& inoutTransaction );
        /**
         * @brief 묘비가 선(탈퇴를 마친) 계정을 계정 id 순으로 @p cursorKey 다음부터 @p maxCount 개까지 @p outListAccountID 뒤에 붙입니다. 다음 쪽 커서는 결과의 `_nextCursor` 입니다.
         * @details 계정 키트의 탈퇴 훅 다시 돌기(`LoginStoreLogic::replayAccountDeletionHook`)만 부른다. 다른 키트는 묘비를 읽지 않고 판 있는 탈퇴 훅(`IAccountDeletionHook`)으로 받는다.
         *          유예 중인 탈퇴 예약은 묘비가 없어 들지 않는다(취소할 수 있다). 키가 깨진 묘비는 건너뛴다.
         */
        [[nodiscard]] static ServiceRecordPage readDeletedAccounts( IServiceStoreConnection& connection, string_view cursorKey, int32 maxCount, vector<uint64>& outListAccountID );
        /**
         * @brief 소각 대기의 계정을 키 순으로 훑어 @p maxCount 개를 다 소각할 때까지 남은 잔액을 소각합니다. 다 소각한 계정은 대기에서 뺍니다.
         * @details 분개 하나에 자산 `kMaxPostingCount` 개씩, 분개 키는 `acct.<16 진>/delete.<첫 자산>` 이다.
         *          커밋이 지면 다음 회차가 다시 읽어 남은 것만 소각하므로 두 번 소각하지 않는다.
         *          태우지 못한 항목(깨진 키 · 거절 · 이어진 충돌)은 대기에 남고 세지 않는다. 앞 @p maxCount 개만 읽으면 그런 항목이 쌓인 머리가 뒤 계정을 영영 막으므로 다음 쪽으로 넘어간다.
         * @return 저장소에 문제가 생기면 그 결과로 멈춥니다. 다 소각한 계정 수는 @p outBurnedCount 입니다.
         */
        [[nodiscard]] static ServiceStoreResult burnDeletedAccounts( IServiceStoreConnection& connection, int64 timeMs, int32 maxCount, int32& outBurnedCount );
        /**
         * @brief 분개 표의 TTL 규칙을 만듭니다(TTL 색인 + 색인 없는 옛 분개의 백필). 지우는 분개의 발행 · 소각 합을 이월 레코드에 더하고 내역 줄을 지우는 쓰기를 같은 트랜잭션에 넣습니다.
         * @details 분개를 끝까지 읽지 못하면 시각도 읽지 않은 것으로 보고 지우지 않는다 — 이월에 넣지 못하는 분개를 지우면 감사 균형이 깨진다.
         */
        [[nodiscard]] static ServiceTTLRule makeJournalTTLRule( Duration retention );
        /**
         * @brief 분개 @p entry 의 발행 · 소각 다리를 자산별로 @p inoutMapSupply 에 더합니다. 이월과 감사(`LedgerAuditReport`)가 같은 셈을 씁니다.
         * @details 자산 id 로 찾는 맵이다 — 감사는 분개 전부(보존 기간만큼)를 더하므로 목록을 훑으면 분개 수 × 자산 수였다.
         */
        static void addSupply( const LedgerJournalEntry& entry, map<LedgerAssetID, LedgerSupplyStats>& inoutMapSupply );
        /** @brief 이월 레코드를 모두 읽어 @p inoutMapSupply 에 더합니다. 읽지 못한 레코드는 @p outUnreadableCount 에 셉니다. */
        [[nodiscard]] static ServiceStoreResult addCarriedSupply( IServiceStoreConnection& connection, map<LedgerAssetID, LedgerSupplyStats>& inoutMapSupply, int32& outUnreadableCount );

        /**
         * @brief 이동을 @p inoutTransaction 에 붙입니다. 커밋은 하지 않으며, 자기 레코드와 한 트랜잭션에 넣는 쪽(거래, 우편 수령, 구매 한도)이 씁니다.
         * @details 분개 키가 이미 있으면 붙이지 않고 `Ok` 와 `_bReplayed` 를 반환한다. 내용이 다르면 `JournalKeyReused` 이다. 실패하면 아무것도 붙이지 않는다.
         *          붙이는 쓰기 수는 바뀐 잔액 수에 분개 1, 분개의 TTL 색인 1 과 계정, 맡김 보유자 수(내역)와 계정 보유자 수(묘비가 없어야 한다는 조건)를 더한 값이다.
         *          다리의 계정에 묘비가 서 있으면(탈퇴로 지움) `AccountDeleted` 이다.
         *          부르는 쪽 쓰기와 합쳐 `ServiceTransaction::kMaxWriteCount` 를 넘으면 `Invalid` 이다.
         *          커밋은 `commitTransfer` 로 한다.
         */
        [[nodiscard]] static LedgerResult stageTransfer( IServiceStoreConnection& connection, const LedgerTransferRequest& request, ServiceTransaction& inoutTransaction,
                                                         LedgerTransferResult& outResult );
        /**
         * @brief 맡긴 자산을 계정에 돌려주는 이동 @p inoutRequest 를 붙입니다. 받을 계정이 탈퇴로 지워졌으면 돌려줄 곳이 없으므로 같은 분개 키로 소각합니다.
         * @details 만료 정리(우편 · 거래소)가 씁니다. `AccountDeleted` 를 실패로 두면 그 만료 줄이 영영 남아 회차마다 다시 진다. 소각으로 바꾼 요청은 커밋에도 그대로 넘깁니다.
         * @param burnReason 소각으로 바꿀 때의 사유 코드
         * @param bOutBurned 소각으로 바꿨으면 true
         */
        [[nodiscard]] static LedgerResult stageReturnOrBurn( IServiceStoreConnection& connection, string_view burnReason, LedgerTransferRequest& inoutRequest, ServiceTransaction& inoutTransaction,
                                                             LedgerTransferResult& outResult, bool& bOutBurned );
        /** @brief 붙인 트랜잭션의 커밋이 실패했을 때 결과를 가립니다. 분개가 이제 있으면 `Ok` 와 `_bReplayed` 이며(다른 서버가 먼저 했거나 응답만 잃은 경우), 없으면 `Conflict` 이고, 읽지 못하면 `Unavailable` 입니다. */
        [[nodiscard]] static LedgerResult resolveConflict( IServiceStoreConnection& connection, const LedgerTransferRequest& request, LedgerTransferResult& outResult );
        /**
         * @brief 붙인 이동이 든 트랜잭션을 커밋하고 결과를 가립니다(멱등 규칙 하나 — 분개가 적용 여부를 안다).
         * @return `Ok`(이번에 썼으면 새 버전, 이미 쓰였으면 `_bReplayed`), `Invalid`, `Conflict`(시도 함수는 빈 값으로 다시 한다), `Unavailable`(적용됐는지 모르고 분개도 없다 — 같은 키로 나중에), 또는 분개가 말하는 실패입니다.
         */
        [[nodiscard]] static LedgerResult commitTransfer( ServiceCommitAttempt& attempt, const ServiceTransaction& transaction, const LedgerTransferRequest& request,
                                                          LedgerTransferResult& outResult );
        /**
         * @brief 이동 하나를 혼자 커밋합니다. 붙이고, 커밋하고, 버전 충돌이면 다시 읽어 다시 합니다(`ServiceCommitRunner`).
         * @details 커밋이 `Unavailable` 이고 분개가 없으면 `Unavailable` 이다. 적용 여부를 모르는 상태이며, 같은 키로 나중에 다시 하면 가려진다.
         */
        [[nodiscard]] static LedgerResult executeTransfer( IServiceStoreConnection& connection, const LedgerTransferRequest& request, LedgerTransferResult& outResult );

        /**
         * @brief 요청이 다리를 정한 이동(GM 지급 · 구매 · 길드 창고)의 원장 결과를 키트 결과로 옮깁니다. @p TResult 는 `Ok` 를 가진다.
         * @details 잔액 부족은 `kInsufficientFunds`, 상한은 `kCapExceeded`, 충돌은 `kBusy`, 저장소 장애는 `kUnavailable`, 나머지(규칙 위반 · 다른 내용에 다시 쓴 멱등 키 · 탈퇴 계정)는 `kInvalidRequest` 다.
         *          우편 수령처럼 서버가 다리를 정하는 이동은 잔액 부족 · 규칙 위반을 요청 탓으로 돌리지 않아 자기 표를 둔다(`MailboxStoreLogic`).
         */
        template <typename TResult>
        [[nodiscard]] static OnlineServiceResult<TResult> toRequestResult( LedgerResult result )
        {
            using ServiceResult = OnlineServiceResult<TResult>;
            // 줄 순서는 `LedgerResult` 열거자 순서다. 열거자를 더하면 항목 수가 어긋나 컴파일이 멈춘다.
            static constexpr auto kArrResult = EnumArray<LedgerResult, ServiceResult>::makeKeyed( {
                {               LedgerResult::Ok,                                            TResult::Ok},
                // Ok
                {LedgerResult::InsufficientFunds, ServiceResult::fail( OnlineError::kInsufficientFunds )},
                // InsufficientFunds
                {      LedgerResult::CapExceeded,       ServiceResult::fail( OnlineError::kCapExceeded )},
                // CapExceeded
                { LedgerResult::JournalKeyReused,    ServiceResult::fail( OnlineError::kInvalidRequest )},
                // JournalKeyReused
                {         LedgerResult::Conflict,              ServiceResult::fail( OnlineError::kBusy )},
                // Conflict
                {          LedgerResult::Invalid,    ServiceResult::fail( OnlineError::kInvalidRequest )},
                // Invalid
                {      LedgerResult::Unavailable,       ServiceResult::fail( OnlineError::kUnavailable )},
                // Unavailable
                {   LedgerResult::AccountDeleted,    ServiceResult::fail( OnlineError::kInvalidRequest )},
            } ); // AccountDeleted
            return kArrResult[result];
        }

        /** @brief 계정이나 맡김의 모든 잔액을 자산 id 순으로 @p outListBalance 뒤에 붙입니다. 시스템 보유자와 무효 보유자는 `Invalid` 입니다. */
        [[nodiscard]] static ServiceStoreResult listBalances( IServiceStoreConnection& connection, const LedgerHolder& holder, vector<LedgerBalance>& outListBalance );
        /** @brief 보유자가 이미 든 자산이거나 자산 종류가 @p maxKindCount 보다 적으면 true 입니다(@p listBalance 는 그 보유자의 잔액 전부). 창고의 칸 판정입니다. */
        [[nodiscard]] static bool hasRoomForAsset( const vector<LedgerBalance>& listBalance, const LedgerAssetID& assetID, int32 maxKindCount );
        /**
         * @brief 맡김 @p holder 의 잔액을 모두 소각합니다(탈퇴 정리 · 해산). 분개는 자산 `kMaxPostingCount` 개씩, 키는 @p journalPrefix + 첫 자산, 사유는 "account.delete" 입니다.
         * @details 단계마다 커밋하고 멱등입니다. 충돌이면 `Conflict`, 저장소 장애면 `Unavailable` 입니다.
         */
        [[nodiscard]] static ServiceStoreResult burnEscrow( IServiceStoreConnection& connection, const LedgerHolder& holder, string_view journalPrefix, UnixMilliseconds now );
        /**
         * @brief 계정이나 맡김의 잔액을 자산 id 순으로 @p afterAssetID 다음부터 @p maxCount 개까지 @p outListBalance 뒤에 붙입니다(키셋 쪽 읽기 — 빈 글이면 처음부터).
         * @details 붙인 수가 @p maxCount 이면 뒤가 더 있을 수 있다 — 마지막 자산 id 가 다음 쪽의 커서다. @p maxCount 가 1 보다 작으면 `Invalid` 입니다. 커서는 검증된 자산 id 이고 처음 쪽은 비어 있다.
         */
        [[nodiscard]] static ServiceStoreResult listBalancePage( IServiceStoreConnection& connection, const LedgerHolder& holder, const optional<LedgerAssetID>& afterAssetID, int32 maxCount,
                                                                 vector<LedgerBalance>& outListBalance );
        /** @brief 잔액 하나를 읽습니다. 레코드가 없으면 `Ok` 와 0(버전 0)을 반환합니다. */
        [[nodiscard]] static ServiceStoreResult readBalance( IServiceStoreConnection& connection, const LedgerHolder& holder, const LedgerAssetID& assetID, LedgerBalance& outBalance );
        /** @brief 최근 것부터 분개를 읽습니다. @p cursor 는 앞 쪽이 반환한 @p outNextCursor 이며 처음은 빈 글입니다. 다 읽었으면 @p outNextCursor 가 빕니다. */
        [[nodiscard]] static ServiceStoreResult listHistory( IServiceStoreConnection& connection, const LedgerHolder& holder, string_view cursor, int32 maxCount,
                                                             vector<LedgerJournalEntry>& outListEntry, string& outNextCursor );
        /** @brief 분개 하나를 읽습니다. 없으면 `NotFound`, 키가 규칙 밖이면 `Invalid` 입니다. @p pOutListHolderBalance 를 주면 그 이동 뒤의 보유자 잔액도 채웁니다(재시도의 재생 답). */
        [[nodiscard]] static ServiceStoreResult findJournal( IServiceStoreConnection& connection, string_view journalKey, LedgerJournalEntry& outEntry,
                                                             vector<LedgerTransferResult::HolderBalance>* pOutListHolderBalance = nullptr );
        /** @brief `listHistory` 가 @p before 보다 앞선 분개부터 읽게 하는 첫 커서입니다. 보유자 키를 만들 수 없으면 없음입니다. */
        [[nodiscard]] static optional<string> tryMakeHistoryCursor( const LedgerHolder& holder, UnixMilliseconds before );

        static constexpr const utf8* kRevertReason         = "admin.rollback"; ///< 운영 롤백 분개의 사유 코드
        static constexpr const utf8* kWorkshopReasonPrefix = "item.";          ///< 작업장 분개(강화 · 진화 · 수리)의 사유 접두. 값만 되돌리면 개체의 새 상태가 공짜로 남아 롤백하지 않는다

        /** @brief 분개 @p entry 를 거꾸로 적을 수 있는지 봅니다. */
        [[nodiscard]] static LedgerRevertBlockReason findRevertBlock( const LedgerJournalEntry& entry );
        /**
         * @brief 원 분개 @p journalKey 를 되돌리는 분개의 키(`rollback/<원 키의 해시>`)입니다.
         * @details 원 키에서만 정해진다 — 다른 운영자가 겹치는 기간으로 다시 돌려도 같은 키라 한 번만 되돌린다.
         */
        [[nodiscard]] static string makeRevertKey( string_view journalKey );
        /** @brief @p entry 의 다리를 거꾸로 @p outRequest 에 더합니다. 발행의 역은 소각, 소각의 역은 발행이라 공급 합이 맞습니다. `findRevertBlock` 이 None 인 분개에만 씁니다. */
        static void addReversePosting( const LedgerJournalEntry& entry, LedgerTransferRequest& outRequest );
        /** @brief 이미 읽은 분개 레코드를 해독합니다(`findJournal` 이 읽기 뒤에 부른다). 페이지로 훑는 검사가 레코드마다 다시 읽지 않게 한다. 깨졌으면 false 입니다. */
        [[nodiscard]] static bool decodeJournalRecord( const ServiceRecord& raw, LedgerJournalEntry& outEntry );
        /** @brief 잔액 레코드 바이트를 읽습니다. 검사와 테스트가 씁니다. */
        [[nodiscard]] static bool decodeBalanceRecord( const ServiceRecord& raw, int64& outAmount );
        /** @brief 잔액 키 `<보유자 키>/<자산 id>` 를 읽습니다. 보유자 키(`LedgerHolder::tryParseKey`)나 자산 id 가 규칙 밖이면 false 입니다. */
        [[nodiscard]] static bool parseBalanceKey( string_view key, LedgerHolder& outHolder, LedgerAssetID& outAssetID );
    };
} // namespace sw
