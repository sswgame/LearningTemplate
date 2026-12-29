#include "pch.h"

#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Hash/Hash.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Runtime/Online/Service/OnlineLimit.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceTTLRule.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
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

    template <>
    struct ServiceConflictResult<LedgerResult>
    {
        [[nodiscard]] static LedgerResult make() { return LedgerResult::Conflict; }
    };

    namespace
    {
        /** @brief 잔액(`ledger_balance`) 키 `<보유자 키>/<자산 id>` 입니다. 보유자의 잔액은 `<보유자 키>/` 로 열거한다. */
        struct LedgerBalanceKeyLayout
        {
            static constexpr const utf8* kLayout = "%s/%s";
        };
        /** @brief 내역 색인(`ledger_history`) 키 `<보유자 키>/<이동 시각 16진>/<분개 키>` 입니다. 키 순서가 보유자 안 시각 순서다. */
        struct LedgerHistoryKeyLayout
        {
            static constexpr const utf8* kLayout = "%s/%t/%s";
        };
        using LedgerBalanceKey = ServiceKey<LedgerBalanceKeyLayout>;
        using LedgerHistoryKey = ServiceKey<LedgerHistoryKeyLayout>;

        /** @brief 지운 계정의 빚을 메워 0 으로 만드는 다리에 쓰는 정책입니다. 잔액이 0 까지만 올라 상한에 닿지 않는다. */
        class DebtClearLedgerPolicy final : public ILedgerPolicy
        {
        public:
            int64 getBalanceCap( string_view /*assetID*/ ) const override { return 0; }
            bool  isTransferable( string_view /*assetID*/ ) const override { return true; }
        };

        struct LedgerStoreInternal
        {
            static constexpr int32 kListPageSize = 64;

            /** @brief 한 (보유자, 자산)의 순변화입니다. */
            struct Delta
            {
                LedgerHolder    _holder{};
                string          _holderKey{};
                LedgerAssetID   _assetID{};
                int64           _delta{ 0 };
                optional<int32> _firstDebitIndex;  ///< 이 보유자가 보낸 첫 다리(모자람 보고)
                optional<int32> _firstCreditIndex; ///< 이 보유자가 받은 첫 다리(상한 보고)
            };

            static LedgerResult finish( LedgerTransferResult& outResult, LedgerResult result )
            {
                outResult._result = result;
                return result;
            }

            static uint64 computeContentHash( const LedgerTransferRequest& request )
            {
                BitWriter writer;
                ServiceKeyUtil::writeString( writer, request._reason );
                writer.writeBool( request._bAllowDebt == SW_TRUE );
                writer.writeBool( request._bOwnerStorage == SW_TRUE );
                writer.writeVarUint( request._listPosting.size() );
                for ( const LedgerPosting& posting : request._listPosting )
                {
                    LedgerPosting::write( writer, posting );
                }
                // 발행 상태도 멱등 키의 뜻이다 — 같은 키에 다른 상태면 `JournalKeyReused`
                for ( const LedgerItem& item : request._listMintItem )
                {
                    ServiceKeyUtil::writeString( writer, item._assetID.getText() );
                    LedgerItemState::write( writer, item._state );
                }
                const vector<uint8>& bytes = writer.getBytes();
                return Hash::compute( reinterpret_cast<const utf8*>( bytes.data() ), bytes.size() );
            }

            static LedgerJournalRecord encodeJournal( const LedgerTransferRequest& request, uint64 contentHash, const vector<LedgerTransferResult::HolderBalance>& listHolderBalance )
            {
                LedgerJournalRecord record;
                record._time           = request._time;
                record._instigatorType = request._instigatorType;
                record._instigatorID   = request._instigatorID;
                record._contentHash    = contentHash;
                record._reason         = request._reason;
                record._memo           = request._memo;
                record._listPosting    = request._listPosting;
                for ( const LedgerTransferResult::HolderBalance& holderBalance : listHolderBalance )
                {
                    record._listHolderBalance.push_back( LedgerJournalBalance{ holderBalance._holder, holderBalance._balance._assetID, holderBalance._balance._amount } );
                }
                return record;
            }

            /** @brief 받은 분개를 읽습니다. 깨졌거나(표가 오류 로그를 남긴다) 보유자 · 행위자가 규칙 밖이면 false 입니다. */
            [[nodiscard]] static bool decodeJournal( const ServiceRecord& raw, LedgerJournalEntry& outEntry, vector<LedgerTransferResult::HolderBalance>* pOutListHolderBalance )
            {
                LedgerJournalRecord record;
                if ( LedgerStore::getJournalTable().decode( raw, record ) == false || record._instigatorType == LedgerInstigatorType::Count )
                    return false;
                for ( const LedgerPosting& posting : record._listPosting )
                {
                    if ( posting._from.isValid() == false || posting._to.isValid() == false )
                        return false;
                }
                for ( const LedgerJournalBalance& balance : record._listHolderBalance )
                {
                    if ( balance._holder.isValid() == false )
                        return false;
                }
                outEntry._time           = record._time;
                outEntry._instigatorType = record._instigatorType;
                outEntry._instigatorID   = record._instigatorID;
                outEntry._contentHash    = record._contentHash;
                outEntry._reason         = std::move( record._reason );
                outEntry._memo           = std::move( record._memo );
                outEntry._listPosting    = std::move( record._listPosting );
                if ( pOutListHolderBalance != nullptr )
                {
                    pOutListHolderBalance->clear();
                    for ( LedgerJournalBalance& balance : record._listHolderBalance )
                    {
                        LedgerTransferResult::HolderBalance& holderBalance = pOutListHolderBalance->emplace_back();
                        holderBalance._holder                              = std::move( balance._holder );
                        holderBalance._balance._assetID                    = std::move( balance._assetID );
                        holderBalance._balance._amount                     = balance._amount;
                    }
                }
                return true;
            }

            /** @brief 분개 레코드에서 이동 시각을 읽습니다(분개 쓸기 규칙 용). 분개 전체를 읽지 못하면 false 라 지우지 않는다 — 이월에 넣지 못하는 분개다. */
            static bool readJournalTimeMs( const ServiceRecord& record, UnixMilliseconds& outTime )
            {
                LedgerJournalEntry entry;
                if ( decodeJournal( record, entry, nullptr ) == false )
                    return false;
                outTime = entry._time;
                return true;
            }

            [[nodiscard]] static bool decodeCarry( const ServiceRecord& raw, LedgerSupplyStats& inoutSupply )
            {
                LedgerCarryRecord record;
                if ( LedgerStore::getCarryTable().decode( raw, record ) == false )
                    return false;
                inoutSupply._issued = record._issued;
                inoutSupply._burned = record._burned;
                return true;
            }

            static const ServiceIndexTable& getJournalExpiryTable()
            {
                static const ServiceIndexTable s_table{ "ledger_journal_expiry" };
                return s_table;
            }

            /**
             * @brief 지우는 분개 @p journalKey 의 내역 색인 줄(보유자마다 하나)을 지우는 쓰기를 붙입니다. 없는 줄을 지워도 된다(조건 없음).
             * @return 보유자 키가 내역 키 모양에 들지 않으면 false 입니다(넣을 때도 거절했으니 깨진 분개다).
             */
            [[nodiscard]] static bool stageHistoryRemoval( const LedgerJournalEntry& entry, string_view journalKey, ServiceTransaction& inoutTransaction )
            {
                vector<Delta> listDelta;
                if ( collectDeltas( entry._listPosting, listDelta ) == false ) // 넣을 때(`stageTransfer`)와 같은 보유자 키 · 같은 순서다
                    return false;
                for ( const Delta* pDelta : collectHolderDeltas( listDelta ) )
                {
                    const optional<LedgerHistoryKey> historyKey = LedgerHistoryKey::tryMake( pDelta->_holderKey, entry._time, journalKey );
                    if ( historyKey.has_value() == false )
                        return false;
                    inoutTransaction.erase( LedgerStore::getHistoryTable(), historyKey->view() );
                }
                return true;
            }

            /**
             * @brief 지우는 분개들의 공급 합을 자산별 이월 레코드에 더하고 내역 줄을 지우는 쓰기를 붙입니다(`ServiceTTLStageFunction`). 이월 레코드는 읽은 버전을 조건으로 쓴다.
             * @details 분개 하나의 쓰기는 분개 · 색인 줄 2 + 이월(자산 ≤ 16) + 내역(보유자 ≤ 32)이라 쓰기 상한(64) 안이다.
             */
            static ServiceStoreResult stageJournalRemoval( IServiceStoreConnection& connection, const vector<const ServiceRecord*>& listErased, ServiceTransaction& inoutTransaction )
            {
                map<LedgerAssetID, LedgerSupplyStats> mapSupply;
                for ( const ServiceRecord* pRecord : listErased )
                {
                    LedgerJournalEntry entry;
                    if ( decodeJournal( *pRecord, entry, nullptr ) == false )
                        return ServiceStoreResult::Invalid; // 시각을 읽은 분개라 여기 오지 않는다
                    LedgerStore::addSupply( entry, mapSupply );
                    if ( stageHistoryRemoval( entry, pRecord->_key, inoutTransaction ) == false )
                        return ServiceStoreResult::Invalid;
                }
                for ( const auto& [assetID, supply] : mapSupply )
                {
                    ServiceRecord            carryRecord;
                    const ServiceStoreResult read = connection.readRecord( LedgerStore::getCarryTable(), assetID.getText(), carryRecord );
                    if ( ServiceStoreResultInfo::isReadAnswered( read ) == false )
                        return read;
                    LedgerSupplyStats total{ assetID };
                    if ( read == ServiceStoreResult::Ok && decodeCarry( carryRecord, total ) == false )
                        return ServiceStoreResult::Invalid; // 깨진 이월(표가 오류 로그를 남긴다)에 더하면 합이 틀린다 - 지우지 않고 멈춘다
                    total._issued += supply._issued;
                    total._burned += supply._burned;
                    inoutTransaction.put( LedgerStore::getCarryTable(), assetID.getText(), LedgerCarryRecord{ total._issued, total._burned, {} }, carryRecord._version );
                }
                return ServiceStoreResult::Ok;
            }

            static LedgerResult validate( const LedgerTransferRequest& request, optional<int32>& outFailedPostingIndex )
            {
                outFailedPostingIndex        = nullopt;
                const int32 postingCount     = static_cast<int32>( request._listPosting.size() );
                const bool  bCountOk         = 1 <= postingCount && postingCount <= LedgerConstant::kMaxPostingCount;
                const bool  bKeyOk           = LedgerJournalKey::isValid( request._journalKey );
                const bool  bReasonOk        = LedgerTransferRequest::isValidReason( request._reason );
                const bool  bMemoOk          = request._memo.size() <= static_cast<size_t>( LedgerConstant::kMaxMemoSize );
                const bool  bInvalidTransfer = bCountOk == false || bKeyOk == false || bReasonOk == false || bMemoOk == false;
                if ( bInvalidTransfer )
                    return LedgerResult::Invalid;
                for ( int32 postingIndex = 0; postingIndex < postingCount; ++postingIndex )
                {
                    const LedgerPosting& posting     = request._listPosting[static_cast<size_t>( postingIndex )];
                    const bool           bHolderOk   = posting._from.isValid() && posting._to.isValid() && posting._from != posting._to;
                    const bool           bSystemOnly = posting._from.isSystem() && posting._to.isSystem();
                    const bool           bAmountOk   = posting._assetID.isValidAmount( posting._amount );
                    // 정책 없이 만든 요청(`makeWithoutPolicy`)은 계정에 넣지 못한다. 인스턴스 아이템은 상한이 1 로 정해져 있어 정책을 보지 않는다
                    const bool bPolicyMissing = request.findPolicy() == nullptr && posting._to._type == LedgerHolderType::Account &&
                                                posting._assetID.getType() != LedgerAssetType::ItemInstance;
                    // 장비를 수량으로 발행하면 상태 · 이전 횟수가 없는 잔액이 거래를 돈다 — 우편 · GM · 길드 보상 어느 길이든 여기서 막는다
                    const bool bStackedIssue   = posting._from._type == LedgerHolderType::Mint && posting._assetID.getType() == LedgerAssetType::Item &&
                                                 request.findPolicy() != nullptr && request.findPolicy()->needsInstance( posting._assetID.getText() );
                    const bool bRefusedCredit  = bPolicyMissing || bStackedIssue;
                    const bool bInvalidPosting = bHolderOk == false || bSystemOnly || bAmountOk == false || bRefusedCredit || LedgerAssetID::isValid( posting._assetID.getText() ) == false;
                    if ( bInvalidPosting )
                    {
                        outFailedPostingIndex = postingIndex;
                        return LedgerResult::Invalid;
                    }
                }
                return LedgerResult::Ok;
            }

            /** @brief @p holder · @p assetID 의 순변화 칸입니다. 보유자 키를 만들 수 없으면(규칙 밖 맡김 도메인) nullptr 입니다. */
            static Delta* getOrCreateDelta( vector<Delta>& inoutListDelta, const LedgerHolder& holder, const LedgerAssetID& assetID )
            {
                optional<string> holderKey = holder.tryMakeKey();
                if ( holderKey.has_value() == false )
                    return nullptr;
                for ( Delta& delta : inoutListDelta )
                {
                    if ( delta._holderKey == *holderKey && delta._assetID == assetID )
                        return &delta;
                }
                Delta& delta     = inoutListDelta.emplace_back();
                delta._holder    = holder;
                delta._holderKey = std::move( *holderKey );
                delta._assetID   = assetID;
                return &delta;
            }

            /**
             * @brief 계정 · 맡김의 순변화를 (보유자 키, 자산) 순으로 모읍니다 — 읽기 · 쓰기 순서가 결정적이다.
             * @return 보유자 키를 만들 수 없는 다리가 있으면 false 입니다(`validate` 를 지난 요청은 늘 true, 저장된 분개는 깨졌을 때만 false).
             */
            [[nodiscard]] static bool collectDeltas( const vector<LedgerPosting>& listPosting, vector<Delta>& outListDelta )
            {
                outListDelta.clear();
                for ( size_t postingIndex = 0; postingIndex < listPosting.size(); ++postingIndex )
                {
                    const LedgerPosting& posting = listPosting[postingIndex];
                    if ( posting._from.isSystem() == false )
                    {
                        Delta* const pDebit = getOrCreateDelta( outListDelta, posting._from, posting._assetID );
                        if ( pDebit == nullptr )
                            return false;
                        pDebit->_delta -= posting._amount;
                        if ( pDebit->_firstDebitIndex.has_value() == false )
                            pDebit->_firstDebitIndex = static_cast<int32>( postingIndex );
                    }
                    if ( posting._to.isSystem() == false )
                    {
                        Delta* const pCredit = getOrCreateDelta( outListDelta, posting._to, posting._assetID );
                        if ( pCredit == nullptr )
                            return false;
                        pCredit->_delta += posting._amount;
                        if ( pCredit->_firstCreditIndex.has_value() == false )
                            pCredit->_firstCreditIndex = static_cast<int32>( postingIndex );
                    }
                }
                VectorUtil::sort( outListDelta, Ascending<&LedgerStoreInternal::Delta::_holderKey, &LedgerStoreInternal::Delta::_assetID>{} );
                return true;
            }

            /** @brief 보유자마다 첫 순변화입니다. @p listDelta 는 보유자 키 순이다(`collectDeltas`). 보유자마다 한 줄인 묘비 조건 · 내역 색인이 쓴다. */
            static vector<const Delta*> collectHolderDeltas( const vector<Delta>& listDelta )
            {
                vector<const Delta*> listHolderDelta;
                for ( const Delta& delta : listDelta )
                {
                    if ( listHolderDelta.empty() || listHolderDelta.back()->_holderKey != delta._holderKey )
                        listHolderDelta.push_back( &delta );
                }
                return listHolderDelta;
            }

            static int64 computeCap( const LedgerTransferRequest& request, const LedgerHolder& holder, const LedgerAssetID& assetID )
            {
                if ( assetID.getType() == LedgerAssetType::ItemInstance )
                    return 1; // 인스턴스 아이템은 세상에 하나다. 어느 보유자도 둘을 가질 수 없다(같은 id 로 두 번 만들 수 없다)
                if ( holder._type != LedgerHolderType::Account )
                    return LedgerConstant::kMaxBalance;
                // 계정 잔액이 느는 것은 그 계정으로 들어오는 다리가 있을 때뿐이고, 그런 이동은 `validate` 가 정책 없이 거절했다
                const ILedgerPolicy* pPolicy = request.findPolicy();
                SW_ASSERT( pPolicy != nullptr );
                const int64 policyCap = pPolicy->getBalanceCap( assetID.getText() );
                return 0 < policyCap && policyCap < LedgerConstant::kMaxBalance ? policyCap : LedgerConstant::kMaxBalance;
            }

            /** @brief 이동 뒤 잔액 @p nextAmount 가 허락되는가입니다 — 음수는 빚을 갚는 쪽(늘어남)이거나 빚 허용 요청의 계정만, 빚도 `kMaxBalance` 아래. */
            static bool isAmountAllowed( const LedgerTransferRequest& request, const Delta& delta, int64 nextAmount )
            {
                if ( nextAmount >= 0 || delta._delta > 0 )
                    return true;
                const bool bDebtAllowed = request._bAllowDebt == SW_TRUE && delta._holder._type == LedgerHolderType::Account && delta._delta < 0;
                return bDebtAllowed && -LedgerConstant::kMaxBalance <= nextAmount;
            }

            /** @brief 저장된 분개로 결과를 채웁니다(같은 내용이면 Ok + 다시 돌려줌, 다르면 JournalKeyReused). */
            static LedgerResult replayJournal( const ServiceRecord& journalRecord, const LedgerTransferRequest& request, LedgerTransferResult& outResult )
            {
                LedgerJournalEntry entry;
                if ( decodeJournal( journalRecord, entry, &outResult._listHolderBalance ) == false )
                {
                    SW_LOG_ERROR_ID( "Ledger.LedgerJournalUnreadable", "Ledger journal '%#' is unreadable", request._journalKey.c_str() );
                    return finish( outResult, LedgerResult::Unavailable );
                }
                if ( entry._contentHash != computeContentHash( request ) )
                {
                    outResult._listHolderBalance.clear();
                    return finish( outResult, LedgerResult::JournalKeyReused );
                }
                outResult._time      = entry._time;
                outResult._bReplayed = SW_TRUE;
                return finish( outResult, LedgerResult::Ok );
            }

            /** @brief 묘비를 읽을지입니다. 지운 계정의 잔액 소각만 건너뛴다. */
            ENUM()
            enum class TombstoneRule : uint8
            {
                Refuse = 0, ///< 묘비가 선 계정의 다리는 `AccountDeleted`
                Skip,       ///< 지운 계정의 소각(`burnDeletedAccounts`)
            };

            /** @brief 계정 보유자마다 묘비가 없는지 읽고, 없어야 함을 @p inoutTransaction 의 조건으로 겁니다. 묘비가 있으면 `AccountDeleted` 입니다. */
            [[nodiscard]] static LedgerResult stageAliveAccounts( IServiceStoreConnection& connection, const vector<Delta>& listDelta, ServiceTransaction& inoutTransaction )
            {
                for ( const Delta* pDelta : collectHolderDeltas( listDelta ) )
                {
                    if ( pDelta->_holder._type != LedgerHolderType::Account )
                        continue;
                    bool bDeleted = false;
                    if ( LedgerStore::readIsAccountDeleted( connection, pDelta->_holder._accountID, bDeleted ) != ServiceStoreResult::Ok )
                        return LedgerResult::Unavailable;
                    if ( bDeleted )
                        return LedgerResult::AccountDeleted;
                    inoutTransaction.requireVersion( LedgerStore::getTombstoneTable(), pDelta->_holderKey, ServiceRecord::kAbsentVersion ); // 읽은 뒤 선 묘비에 잔액을 만들지 않는다
                }
                return LedgerResult::Ok;
            }

            /** @brief 계정이 장비 개체 @p arrivalCount 개를 더 가질 수 있는지 봅니다. 개체는 하나하나가 잔액이라 상한이 없으면 지갑 응답(`OnlineLimit::kMaxBalanceCount`)에 다 싣지 못한다. */
            [[nodiscard]] static LedgerResult validateInstanceRoom( IServiceStoreConnection& connection, uint64 accountID, int32 arrivalCount )
            {
                static_assert( LedgerConstant::kMaxItemInstancesPerAccount < OnlineLimit::kMaxBalanceCount, "화폐 · 수량 아이템의 잔액이 들어갈 자리를 남긴다" );
                vector<LedgerBalance> listBalance;
                if ( LedgerStore::listBalances( connection, LedgerHolder::makeAccount( accountID ), listBalance ) != ServiceStoreResult::Ok )
                    return LedgerResult::Unavailable;
                int32 ownedCount = 0;
                for ( const LedgerBalance& balance : listBalance )
                {
                    ownedCount += balance._assetID.getType() == LedgerAssetType::ItemInstance ? 1 : 0;
                }
                return ownedCount + arrivalCount <= LedgerConstant::kMaxItemInstancesPerAccount ? LedgerResult::Ok : LedgerResult::CapExceeded;
            }

            /**
             * @brief 진화로 생긴 개체 @p formID 를 처음 개체에 잇습니다. 처음 개체의 레코드에 지금 개체를 적고 @p inoutRecord 에 처음 개체를 적습니다.
             * @details 사슬이 아니라 처음 개체 하나에 지금 개체를 덮어써서, 진화와 되돌리기를 몇 번 해도 레코드 하나로 찾는다.
             */
            [[nodiscard]] static LedgerResult stageFormOrigin( IServiceStoreConnection& connection, const LedgerTransferRequest& request, const LedgerAssetID& formID, LedgerItemRecord& inoutRecord,
                                                               ServiceTransaction& inoutTransaction )
            {
                const bool bBurned = ContainerUtil::containsIf( request._listPosting, [&request]( const LedgerPosting& posting )
                { return posting._assetID == request._previousFormID && posting._to._type == LedgerHolderType::Sink; } );
                if ( bBurned == false || request._listMintItem.size() != 1 )
                    return LedgerResult::Invalid; // 앞 형태가 남으면 하나를 사서 둘을 가진다
                LedgerItemRecord         origin;
                uint64                   version  = ServiceRecord::kAbsentVersion;
                LedgerAssetID            originID = request._previousFormID;
                const ServiceStoreResult read     = LedgerStore::getItemTable().read( connection, originID.getText(), origin, &version );
                if ( read != ServiceStoreResult::Ok )
                    return read == ServiceStoreResult::NotFound ? LedgerResult::Invalid : LedgerResult::Unavailable;
                if ( origin._originID.isEmpty() == false )
                {
                    originID                           = LedgerAssetID{ origin._originID };
                    origin                             = LedgerItemRecord{};
                    const ServiceStoreResult firstRead = LedgerStore::getItemTable().read( connection, originID.getText(), origin, &version );
                    if ( firstRead != ServiceStoreResult::Ok )
                        return LedgerResult::Unavailable; // 레코드는 지우지 않으므로 처음 개체는 늘 있다
                }
                origin._currentID      = formID;
                origin._bModified      = SW_TRUE;
                inoutRecord._originID  = originID;
                inoutRecord._bModified = SW_TRUE;
                inoutTransaction.put( LedgerStore::getItemTable(), originID.getText(), origin, version );
                return LedgerResult::Ok;
            }

            /**
             * @brief 인스턴스 아이템 다리의 개체 레코드를 보고 고칩니다. 모든 통로(거래 · 우편 · 장터 · 창고)가 이 한 곳을 지난다.
             * @details 발행은 상태(`_listMintItem`)를 새 레코드로 붙인다(이미 있는 id 는 복제라 거절). 계정에서 소각이 아닌 곳으로 나가려면 귀속이 아니고 남은 이전 횟수가 있어야
             *          하며, 본인 창고 맡김만 예외다. 횟수는 마지막 주인과 다른 계정에 들어갈 때 하나 줄어 반송 · 취소 · 창고 찾기는 세지 않는다. 주인이 없던 개체(맡김으로 발행)의 첫 주인도 세지 않는다.
             *          개체가 늘어난 계정은 상한을 본다(`CapExceeded`).
             */
            [[nodiscard]] static LedgerResult stageItems( IServiceStoreConnection& connection, const LedgerTransferRequest& request, ServiceTransaction& inoutTransaction )
            {
                // 한 요청의 두 다리가 같은 개체를 옮기면 둘 다 고치기 전 레코드를 읽는다 — 요청 하나에 개체 하나는 한 번이다
                vector<LedgerAssetID> listSeen;
                map<uint64, int32>    mapArrival; ///< 계정마다 느는 개체 수(맞바꾸면 0)
                size_t                issuedCount = 0;
                for ( const LedgerPosting& posting : request._listPosting )
                {
                    if ( posting._assetID.getType() != LedgerAssetType::ItemInstance )
                        continue;
                    if ( VectorUtil::contains( listSeen, posting._assetID ) )
                        return LedgerResult::Invalid;
                    listSeen.push_back( posting._assetID );

                    const bool bMint      = posting._from._type == LedgerHolderType::Mint;
                    const bool bDepart    = posting._from._type == LedgerHolderType::Account && posting._to._type != LedgerHolderType::Sink;
                    const bool bArrive    = posting._to._type == LedgerHolderType::Account;
                    const bool bUnrelated = bMint == false && bDepart == false && bArrive == false;
                    if ( posting._from._type == LedgerHolderType::Account )
                        --mapArrival[posting._from._accountID];
                    if ( bArrive )
                        ++mapArrival[posting._to._accountID];
                    if ( bUnrelated )
                        continue;
                    LedgerItemRecord         record;
                    uint64                   version = ServiceRecord::kAbsentVersion;
                    const ServiceStoreResult read    = LedgerStore::getItemTable().read( connection, posting._assetID.getText(), record, &version );
                    if ( read != ServiceStoreResult::Ok && read != ServiceStoreResult::NotFound )
                        return LedgerResult::Unavailable;
                    if ( bMint )
                    {
                        const LedgerItem* pItem  = VectorUtil::findBy<&LedgerItem::_assetID>( request._listMintItem, posting._assetID );
                        const bool        bState = pItem != nullptr && pItem->_state.isValid();
                        if ( read == ServiceStoreResult::Ok || bState == false )
                            return LedgerResult::Invalid;
                        record          = LedgerItemRecord{};
                        record._state   = pItem->_state;
                        record._ownerID = bArrive ? static_cast<uint64>( posting._to._accountID ) : 0;
                        if ( request._previousFormID.isEmpty() == false )
                        {
                            const LedgerResult linked = stageFormOrigin( connection, request, posting._assetID, record, inoutTransaction );
                            if ( linked != LedgerResult::Ok )
                                return linked;
                        }
                        inoutTransaction.put( LedgerStore::getItemTable(), posting._assetID.getText(), record, ServiceRecord::kAbsentVersion );
                        ++issuedCount;
                        continue;
                    }
                    if ( read == ServiceStoreResult::NotFound )
                        return LedgerResult::Invalid;
                    const bool bOwnStorage = request._bOwnerStorage == SW_TRUE && posting._to._type == LedgerHolderType::Escrow;
                    const bool bLeaving    = bDepart && bOwnStorage == false;
                    if ( bLeaving && record._state.isTransferable() == false )
                        return LedgerResult::Invalid;
                    if ( bArrive == false || record._ownerID == static_cast<uint64>( posting._to._accountID ) )
                        continue;
                    // 맡김으로 발행한 개체(주인 0)의 첫 주인은 넘겨받은 것이 아니다 — 횟수를 세지 않고 고친 표시도 하지 않는다. 주인 칸은 발행과 여기서만 쓰여 0 으로 되돌아가지 않는다.
                    const bool bHandOver = record._ownerID != 0;
                    if ( bHandOver && record._state._transferLeft == 0 )
                        return LedgerResult::Invalid;
                    if ( bHandOver && record._state._transferLeft > 0 )
                        --record._state._transferLeft;
                    record._bModified = bHandOver ? SW_TRUE : record._bModified;
                    record._ownerID   = static_cast<uint64>( posting._to._accountID );
                    inoutTransaction.put( LedgerStore::getItemTable(), posting._assetID.getText(), record, version );
                }
                if ( issuedCount != request._listMintItem.size() )
                    return LedgerResult::Invalid;
                for ( const auto& [accountID, arrivalCount] : mapArrival )
                {
                    const LedgerResult room = arrivalCount > 0 ? validateInstanceRoom( connection, accountID, arrivalCount ) : LedgerResult::Ok;
                    if ( room != LedgerResult::Ok )
                        return room;
                }
                return LedgerResult::Ok;
            }

            /**
             * @brief 이동을 붙입니다(`LedgerStore::stageTransfer` 의 몸통). 계정 다리마다 묘비를 읽어 있으면 `AccountDeleted` 이고, 없어야 함을 커밋 조건으로 건다.
             * @details 지운 계정의 잔액을 소각하는 이동(`burnDeletedAccounts`)만 묘비를 건너뛴다 — 공개 함수로는 그 길을 열 수 없다.
             */
            [[nodiscard]] static LedgerResult stageTransfer( IServiceStoreConnection& connection, const LedgerTransferRequest& request, TombstoneRule tombstoneRule,
                                                             ServiceTransaction& inoutTransaction, LedgerTransferResult& outResult )
            {
                outResult                    = LedgerTransferResult{};
                outResult._journalKey        = request._journalKey;
                outResult._time              = request._time;
                const LedgerResult validated = validate( request, outResult._failedPostingIndex );
                if ( validated != LedgerResult::Ok )
                    return finish( outResult, validated );

                ServiceRecord            journalRecord;
                const ServiceStoreResult journalRead = connection.readRecord( LedgerStore::getJournalTable(), request._journalKey, journalRecord );
                if ( journalRead == ServiceStoreResult::Ok )
                    return replayJournal( journalRecord, request, outResult );
                if ( journalRead != ServiceStoreResult::NotFound )
                    return finish( outResult, LedgerResult::Unavailable );

                vector<Delta> listDelta;
                if ( collectDeltas( request._listPosting, listDelta ) == false )
                    return finish( outResult, LedgerResult::Invalid ); // `validate` 를 지난 보유자는 키가 있다

                ServiceTransaction pending;
                if ( tombstoneRule == TombstoneRule::Refuse )
                {
                    const LedgerResult alive = stageAliveAccounts( connection, listDelta, pending );
                    if ( alive != LedgerResult::Ok )
                        return finish( outResult, alive );
                }
                const LedgerResult items = stageItems( connection, request, pending );
                if ( items != LedgerResult::Ok )
                    return finish( outResult, items );
                for ( const Delta& delta : listDelta )
                {
                    const optional<LedgerBalanceKey> balanceKey = LedgerBalanceKey::tryMake( delta._holderKey, delta._assetID.getText() );
                    if ( balanceKey.has_value() == false )
                        return finish( outResult, LedgerResult::Invalid ); // `validate` 를 지난 보유자 키에는 '/' 가 없다
                    ServiceRecord            balanceRecord;
                    const ServiceStoreResult balanceRead = connection.readRecord( LedgerStore::getBalanceTable(), balanceKey->view(), balanceRecord );
                    if ( ServiceStoreResultInfo::isReadAnswered( balanceRead ) == false )
                        return finish( outResult, LedgerResult::Unavailable );
                    int64 currentAmount = 0;
                    if ( balanceRead == ServiceStoreResult::Ok && LedgerStore::decodeBalanceRecord( balanceRecord, currentAmount ) == false )
                        return finish( outResult, LedgerResult::Unavailable ); // 표가 오류 로그를 남겼다
                    const int64 nextAmount = currentAmount + delta._delta;
                    if ( isAmountAllowed( request, delta, nextAmount ) == false )
                    {
                        outResult._failedPostingIndex = delta._firstDebitIndex;
                        return finish( outResult, LedgerResult::InsufficientFunds );
                    }
                    const bool bIncrease = delta._delta > 0;
                    if ( bIncrease && nextAmount > computeCap( request, delta._holder, delta._assetID ) )
                    {
                        outResult._failedPostingIndex = delta._firstCreditIndex;
                        return finish( outResult, LedgerResult::CapExceeded );
                    }
                    if ( delta._delta != 0 )
                    {
                        if ( nextAmount == 0 )
                            pending.erase( LedgerStore::getBalanceTable(), balanceKey->view(), balanceRecord._version );
                        else
                            pending.put( LedgerStore::getBalanceTable(), balanceKey->view(), LedgerBalanceRecord{ nextAmount, {} }, balanceRecord._version );
                    }
                    LedgerTransferResult::HolderBalance& holderBalance = outResult._listHolderBalance.emplace_back();
                    holderBalance._holder                              = delta._holder;
                    holderBalance._balance._assetID                    = delta._assetID;
                    holderBalance._balance._amount                     = nextAmount;
                    holderBalance._balance._version                    = balanceRecord._version;
                }

                const uint64 contentHash = computeContentHash( request );
                pending.put( LedgerStore::getJournalTable(), request._journalKey, encodeJournal( request, contentHash, outResult._listHolderBalance ),
                             ServiceRecord::kAbsentVersion );
                // 소각 분개(`burnAccount`)도 이 길을 지나 같은 TTL 색인 줄을 넣는다 - 기간 뒤 분개 쓸기가 이월 · 내역과 함께 지운다
                pending.put( getJournalExpiryTable(), ServiceTTLRule::makeTTLIndexKey( request._time, request._journalKey ), ServiceRecord::kAnyVersion );
                for ( const Delta* pDelta : collectHolderDeltas( listDelta ) )
                {
                    const optional<LedgerHistoryKey> historyKey = LedgerHistoryKey::tryMake( pDelta->_holderKey, request._time, request._journalKey );
                    if ( historyKey.has_value() == false )
                    {
                        outResult._listHolderBalance.clear();
                        return finish( outResult, LedgerResult::Invalid );
                    }
                    pending.put( LedgerStore::getHistoryTable(), historyKey->view(), ServiceRecord::kAbsentVersion );
                }

                const size_t totalWriteCount = inoutTransaction.getWrites().size() + pending.getWrites().size();
                if ( totalWriteCount > static_cast<size_t>( ServiceTransaction::kMaxWriteCount ) )
                {
                    outResult._listHolderBalance.clear();
                    return finish( outResult, LedgerResult::Invalid );
                }
                inoutTransaction.append( std::move( pending ) );
                return finish( outResult, LedgerResult::Ok );
            }

            /** @brief 지운 계정의 잔액 @p listBalance 앞쪽(다리 상한까지)을 소각하는 이동을 @p outTransaction 에 붙입니다. 분개 키가 이미 다른 소각에 쓰였으면 Invalid 입니다. */
            [[nodiscard]] static ServiceStoreResult stageBurn( IServiceStoreConnection& connection, uint64 accountID, const vector<LedgerBalance>& listBalance, int64 timeMs,
                                                               ServiceTransaction& outTransaction )
            {
                static const DebtClearLedgerPolicy       s_debtClearPolicy;
                const LedgerHolder                       account = LedgerHolder::makeAccount( accountID );
                LedgerTransferRequest                    request{ s_debtClearPolicy };
                StringBuilder<constant::buffer::kMax128> journalKey;
                journalKey.appendFormat( "%#/delete.%#", LedgerJournalKey::makeAccountScope( accountID ), listBalance.front()._assetID.getText() );
                request._journalKey     = journalKey.toString();
                request._reason         = "account.delete";
                request._time           = UnixMilliseconds{ timeMs };
                request._instigatorType = LedgerInstigatorType::System;
                const size_t burnCount  = MathUtil::min( listBalance.size(), static_cast<size_t>( LedgerConstant::kMaxPostingCount ) );
                for ( size_t balanceIndex = 0; balanceIndex < burnCount; ++balanceIndex )
                {
                    const LedgerBalance& balance = listBalance[balanceIndex]; // 잔액 목록이 읽을 때 자산 id 규칙을 이미 검사했다(`listBalancePage`)
                    if ( balance._amount > 0 )
                        request.addPosting( account, LedgerHolder::makeSink(), balance._assetID, balance._amount );
                    else
                        request.addPosting( LedgerHolder::makeMint(), account, balance._assetID, -balance._amount ); // 빚은 메워 없앤다 — 거둘 사람이 없다
                }
                LedgerTransferResult result;
                const LedgerResult   staged = stageTransfer( connection, request, TombstoneRule::Skip, outTransaction, result );
                if ( staged == LedgerResult::Unavailable )
                    return ServiceStoreResult::Unavailable;
                if ( staged == LedgerResult::Ok && result._bReplayed == SW_FALSE )
                    return ServiceStoreResult::Ok;
                SW_LOG_ERROR_ID( "Ledger.AccountBurnRefused", "Burning the balances of deleted account %# was refused (journal '%#') - the account stays in the deletion queue", accountID,
                                 request._journalKey.c_str() );
                return ServiceStoreResult::Invalid;
            }

            /**
             * @brief 지운 계정 하나의 잔액을 모두 소각하고 소각 대기에서 뺍니다. 잔액은 Sink 로, 빚은 Mint 에서 메워 0 으로 만든다(대손 상각).
             * @return 다 소각했으면 Ok, 충돌이 이어지면 Conflict(다음 회차), 분개 키가 이미 다른 소각에 쓰였으면 Invalid, 저장소 문제면 그 결과입니다.
             */
            [[nodiscard]] static ServiceStoreResult burnAccount( IServiceStoreConnection& connection, uint64 accountID, int64 timeMs )
            {
                const LedgerHolder account = LedgerHolder::makeAccount( accountID );
                bool               bDone   = false;
                // 한 걸음(자산 `kMaxPostingCount` 개까지)마다 커밋한다 — 늦게 닿은 커밋이면 다음 회차가 다시 읽어 남은 것만 소각한다
                const auto burnStep = [&]( ServiceCommitAttempt& attempt ) -> ServiceStoreResult
                {
                    vector<LedgerBalance>    listBalance;
                    const ServiceStoreResult listed = LedgerStore::listBalances( attempt, account, listBalance );
                    if ( listed != ServiceStoreResult::Ok )
                        return listed;
                    ServiceTransaction transaction;
                    bDone = listBalance.empty();
                    if ( bDone )
                    {
                        transaction.erase( LedgerStore::getDeletionQueueTable(), LedgerHolder::makeAccountKey( accountID ) );
                    }
                    else
                    {
                        const ServiceStoreResult staged = stageBurn( attempt, accountID, listBalance, timeMs, transaction );
                        if ( staged != ServiceStoreResult::Ok )
                            return staged;
                    }
                    return attempt.commit( transaction );
                };
                while ( true )
                {
                    const ServiceStoreResult burned = ServiceCommitRunner::runStatus<ServiceStoreResult>( connection, "Ledger.BurnAccount", burnStep );
                    if ( burned != ServiceStoreResult::Ok || bDone )
                        return burned;
                }
            }

            static void applyCommitVersion( LedgerTransferResult& inoutResult, uint64 commitVersion )
            {
                for ( LedgerTransferResult::HolderBalance& holderBalance : inoutResult._listHolderBalance )
                {
                    holderBalance._balance._version = holderBalance._balance._amount == 0 ? 0 : commitVersion;
                }
            }
        };
    } // namespace

    const ServiceRecordTable<LedgerBalanceRecord>& LedgerStore::getBalanceTable()
    {
        static const ServiceRecordTable<LedgerBalanceRecord> s_table{ "ledger_balance" };
        return s_table;
    }

    const ServiceRecordTable<LedgerJournalRecord>& LedgerStore::getJournalTable()
    {
        static const ServiceRecordTable<LedgerJournalRecord> s_table{ "ledger_journal" };
        return s_table;
    }

    const ServiceRecordTable<LedgerItemRecord>& LedgerStore::getItemTable()
    {
        static const ServiceRecordTable<LedgerItemRecord> s_table{ "ledger_item" };
        return s_table;
    }

    ServiceStoreResult LedgerStore::readItem( IServiceStoreConnection& connection, const LedgerAssetID& assetID, LedgerItemState& outState )
    {
        LedgerItemRecord         record;
        const ServiceStoreResult read = getItemTable().read( connection, assetID.getText(), record );
        if ( read == ServiceStoreResult::Ok )
            outState = std::move( record._state );
        return read;
    }

    ServiceStoreResult LedgerStore::readItemTrace( IServiceStoreConnection& connection, const LedgerAssetID& assetID, LedgerItemTrace& outTrace )
    {
        LedgerItemRecord         record;
        const ServiceStoreResult read = getItemTable().read( connection, assetID.getText(), record );
        if ( read != ServiceStoreResult::Ok )
            return read;
        if ( record._currentID.isEmpty() )
            outTrace._currentID = assetID;
        else
            outTrace._currentID = std::move( record._currentID );
        outTrace._bModified = record._bModified;
        return read;
    }

    ServiceStoreResult LedgerStore::stageItemState( IServiceStoreConnection& connection, const uint64 accountID, const LedgerAssetID& assetID, const LedgerItemState& state,
                                                    ServiceTransaction& inoutTransaction )
    {
        LedgerItemRecord         record;
        uint64                   version = ServiceRecord::kAbsentVersion;
        const ServiceStoreResult read    = getItemTable().read( connection, assetID.getText(), record, &version );
        if ( read != ServiceStoreResult::Ok )
            return read;
        if ( state.isValid() == false || record._ownerID != accountID )
            return ServiceStoreResult::Invalid;
        const int32 transferLeft    = record._state._transferLeft;
        const uint8 bBound          = record._state._bBound;
        record._state               = state;
        record._state._transferLeft = transferLeft;
        record._state._bBound       = bBound;
        record._bModified           = SW_TRUE;
        inoutTransaction.put( getItemTable(), assetID.getText(), record, version );
        return ServiceStoreResult::Ok;
    }

    const ServiceRecordTable<LedgerCarryRecord>& LedgerStore::getCarryTable()
    {
        static const ServiceRecordTable<LedgerCarryRecord> s_table{ "ledger_carry" };
        return s_table;
    }

    const ServiceRecordTable<LedgerTombstoneRecord>& LedgerStore::getTombstoneTable()
    {
        static const ServiceRecordTable<LedgerTombstoneRecord> s_table{ "ledger_tombstone" };
        return s_table;
    }

    const ServiceIndexTable& LedgerStore::getDeletionQueueTable()
    {
        static const ServiceIndexTable s_table{ "ledger_deletion_queue" };
        return s_table;
    }

    void LedgerStore::stageAccountDeletion( uint64 accountID, int64 timeMs, ServiceTransaction& inoutTransaction )
    {
        const string key = LedgerHolder::makeAccountKey( accountID );
        inoutTransaction.put( getTombstoneTable(), key, LedgerTombstoneRecord{ UnixMilliseconds{ timeMs }, {} } );
        inoutTransaction.put( getDeletionQueueTable(), key );
    }

    ServiceStoreResult LedgerStore::readIsAccountDeleted( IServiceStoreConnection& connection, uint64 accountID, bool& outbDeleted )
    {
        ServiceRecord            tombstone;
        const ServiceStoreResult read = connection.readRecord( getTombstoneTable(), LedgerHolder::makeAccountKey( accountID ), tombstone );
        outbDeleted                   = read == ServiceStoreResult::Ok;
        return read == ServiceStoreResult::NotFound ? ServiceStoreResult::Ok : read;
    }

    void LedgerStore::requireNoTombstone( uint64 accountID, ServiceTransaction& inoutTransaction )
    {
        inoutTransaction.requireVersion( getTombstoneTable(), LedgerHolder::makeAccountKey( accountID ), ServiceRecord::kAbsentVersion );
    }

    ServiceRecordPage LedgerStore::readDeletedAccounts( IServiceStoreConnection& connection, string_view cursorKey, int32 maxCount, vector<uint64>& outListAccountID )
    {
        // 묘비는 계정 보유자에만 선다(`stageAccountDeletion`) — 접두 없이 표 전체가 계정 순이다
        vector<ServiceRecord>   listTombstone;
        const ServiceRecordPage page = ServiceRecordReader::readPage( connection, getTombstoneTable(), "", cursorKey, maxCount, SortOrder::Ascending, listTombstone );
        for ( const ServiceRecord& tombstone : listTombstone )
        {
            const optional<LedgerHolder> holder = LedgerHolder::tryParseKey( tombstone._key );
            if ( holder.has_value() && holder->_type == LedgerHolderType::Account )
                outListAccountID.push_back( holder->_accountID );
            else
                SW_LOG_WARNING_ID( "Ledger.TombstoneKeyMalformed", "A ledger tombstone key is malformed - it is skipped" ); // 키에 계정 id 가 들 수 있어 남기지 않는다
        }
        return page;
    }

    ServiceStoreResult LedgerStore::burnDeletedAccounts( IServiceStoreConnection& connection, int64 timeMs, int32 maxCount, int32& outBurnedCount )
    {
        outBurnedCount = 0;
        if ( maxCount <= 0 )
            return ServiceStoreResult::Ok;
        ServiceStoreResult       burnResult = ServiceStoreResult::Ok;
        const ServiceStoreResult visited    = ServiceRecordReader::visitAll( connection, getDeletionQueueTable(), "", maxCount, [&]( const ServiceRecord& queued ) -> bool
        {
            const optional<LedgerHolder> holder = LedgerHolder::tryParseKey( queued._key );
            if ( holder.has_value() == false || holder->_type != LedgerHolderType::Account )
            {
                SW_LOG_WARNING_ID( "Ledger.DeletionQueueKeyMalformed", "Ledger deletion queue key '%#' is malformed", queued._key.c_str() );
                return true;
            }
            const ServiceStoreResult burned = LedgerStoreInternal::burnAccount( connection, holder->_accountID, timeMs );
            if ( burned == ServiceStoreResult::Unavailable )
            {
                burnResult = burned;
                return false;
            }
            outBurnedCount += burned == ServiceStoreResult::Ok ? 1 : 0; // 충돌 · 거절은 대기에 남아 다음 회차가 다시 본다
            return outBurnedCount < maxCount;
        } );
        return visited != ServiceStoreResult::Ok ? visited : burnResult;
    }

    ServiceTTLRule LedgerStore::makeJournalTTLRule( Duration retention )
    {
        ServiceTTLRule rule;
        rule._table           = getJournalTable();
        rule._ttlIndexTable   = LedgerStoreInternal::getJournalExpiryTable();
        rule._expireAfter     = retention;
        rule._pfnReadTime     = &LedgerStoreInternal::readJournalTimeMs;
        rule._pfnStageErase   = &LedgerStoreInternal::stageJournalRemoval;
        rule._pBackfillSource = ServiceTTLRule::makeRecordBackfillSource<&LedgerStoreInternal::readJournalTimeMs>();
        rule._backfillVersion = 0;
        return rule;
    }

    void LedgerStore::addSupply( const LedgerJournalEntry& entry, map<LedgerAssetID, LedgerSupplyStats>& inoutMapSupply )
    {
        for ( const LedgerPosting& posting : entry._listPosting )
        {
            const bool bIssued = posting._from._type == LedgerHolderType::Mint;
            const bool bBurned = posting._to._type == LedgerHolderType::Sink;
            if ( bIssued == false && bBurned == false )
                continue;
            LedgerSupplyStats& supply = inoutMapSupply[posting._assetID];
            supply._assetID           = posting._assetID;
            if ( bIssued )
                supply._issued += posting._amount;
            if ( bBurned )
                supply._burned += posting._amount;
        }
    }

    ServiceStoreResult LedgerStore::addCarriedSupply( IServiceStoreConnection& connection, map<LedgerAssetID, LedgerSupplyStats>& inoutMapSupply, int32& outUnreadableCount )
    {
        outUnreadableCount = 0;
        return ServiceRecordReader::visitAll( connection, getCarryTable(), "", LedgerStoreInternal::kListPageSize, [&]( const ServiceRecord& record ) -> bool
        {
            const optional<LedgerAssetID> carriedAssetID = LedgerAssetID::tryParse( record._key );
            LedgerSupplyStats             carried{ carriedAssetID.value_or( LedgerAssetID{} ) };
            if ( carriedAssetID.has_value() == false || LedgerStoreInternal::decodeCarry( record, carried ) == false )
            {
                ++outUnreadableCount;
                return true;
            }
            LedgerSupplyStats& supply = inoutMapSupply[carried._assetID];
            supply._assetID           = carried._assetID;
            supply._issued += carried._issued;
            supply._burned += carried._burned;
            return true;
        } );
    }

    const ServiceIndexTable& LedgerStore::getHistoryTable()
    {
        static const ServiceIndexTable s_table{ "ledger_history" };
        return s_table;
    }

    LedgerResult LedgerStore::stageTransfer( IServiceStoreConnection& connection, const LedgerTransferRequest& request, ServiceTransaction& inoutTransaction,
                                             LedgerTransferResult& outResult )
    {
        return LedgerStoreInternal::stageTransfer( connection, request, LedgerStoreInternal::TombstoneRule::Refuse, inoutTransaction, outResult );
    }

    LedgerResult LedgerStore::stageReturnOrBurn( IServiceStoreConnection& connection, string_view burnReason, LedgerTransferRequest& inoutRequest, ServiceTransaction& inoutTransaction,
                                                 LedgerTransferResult& outResult, bool& outbBurned )
    {
        outbBurned                = false;
        const LedgerResult staged = stageTransfer( connection, inoutRequest, inoutTransaction, outResult );
        if ( staged != LedgerResult::AccountDeleted )
            return staged;
        inoutRequest._reason = string( burnReason );
        for ( LedgerPosting& posting : inoutRequest._listPosting )
        {
            posting._to = LedgerHolder::makeSink();
        }
        outbBurned = true;
        return stageTransfer( connection, inoutRequest, inoutTransaction, outResult );
    }

    LedgerResult LedgerStore::resolveConflict( IServiceStoreConnection& connection, const LedgerTransferRequest& request, LedgerTransferResult& outResult )
    {
        ServiceRecord            journalRecord;
        const ServiceStoreResult journalRead = connection.readRecord( getJournalTable(), request._journalKey, journalRecord );
        if ( journalRead == ServiceStoreResult::Ok )
        {
            outResult._listHolderBalance.clear();
            return LedgerStoreInternal::replayJournal( journalRecord, request, outResult );
        }
        if ( journalRead == ServiceStoreResult::NotFound )
            return LedgerStoreInternal::finish( outResult, LedgerResult::Conflict );
        return LedgerStoreInternal::finish( outResult, LedgerResult::Unavailable );
    }

    LedgerResult LedgerStore::commitTransfer( ServiceCommitAttempt& attempt, const ServiceTransaction& transaction, const LedgerTransferRequest& request, LedgerTransferResult& outResult )
    {
        ServiceCommitResult      info;
        const ServiceStoreResult committed = ServiceCommitRunner::commitOnce( attempt, transaction, &info );
        if ( committed == ServiceStoreResult::Ok )
        {
            LedgerStoreInternal::applyCommitVersion( outResult, info._commitVersion );
            return LedgerResult::Ok;
        }
        if ( committed == ServiceStoreResult::Invalid )
            return LedgerStoreInternal::finish( outResult, LedgerResult::Invalid );
        const LedgerResult resolved = resolveConflict( attempt, request, outResult );
        if ( resolved != LedgerResult::Conflict )
            return resolved;
        return LedgerStoreInternal::finish( outResult, committed == ServiceStoreResult::Unavailable ? LedgerResult::Unavailable : LedgerResult::Conflict ); // 분개가 없어도 커밋이 늦게 닿을 수 있다 — 같은 키로 나중에
    }

    LedgerResult LedgerStore::executeTransfer( IServiceStoreConnection& connection, const LedgerTransferRequest& request, LedgerTransferResult& outResult )
    {
        const LedgerResult moved = ServiceCommitRunner::runStatus<LedgerResult>( connection, "Ledger.Transfer", [&]( ServiceCommitAttempt& attempt ) -> LedgerResult
        {
            ServiceTransaction transaction;
            const LedgerResult staged = stageTransfer( attempt, request, transaction, outResult );
            if ( staged != LedgerResult::Ok || outResult._bReplayed == SW_TRUE )
                return staged;
            return commitTransfer( attempt, transaction, request, outResult );
        } );
        return LedgerStoreInternal::finish( outResult, moved );
    }

    ServiceStoreResult LedgerStore::listBalances( IServiceStoreConnection& connection, const LedgerHolder& holder, vector<LedgerBalance>& outListBalance )
    {
        optional<LedgerAssetID> afterAssetID;
        while ( true )
        {
            const size_t             sizeBefore = outListBalance.size();
            const ServiceStoreResult listed     = listBalancePage( connection, holder, afterAssetID, LedgerStoreInternal::kListPageSize, outListBalance );
            if ( listed != ServiceStoreResult::Ok )
                return listed;
            if ( outListBalance.size() - sizeBefore < static_cast<size_t>( LedgerStoreInternal::kListPageSize ) )
                return ServiceStoreResult::Ok;
            afterAssetID = outListBalance.back()._assetID;
        }
    }

    bool LedgerStore::hasRoomForAsset( const vector<LedgerBalance>& listBalance, const LedgerAssetID& assetID, int32 maxTypeCount )
    {
        return listBalance.size() < static_cast<size_t>( maxTypeCount ) || VectorUtil::containsBy<&LedgerBalance::_assetID>( listBalance, assetID );
    }

    ServiceStoreResult LedgerStore::burnEscrow( IServiceStoreConnection& connection, const LedgerHolder& holder, string_view journalPrefix, UnixMilliseconds now )
    {
        bool       bDone    = false;
        const auto burnStep = [&]( ServiceCommitAttempt& attempt ) -> ServiceStoreResult
        {
            vector<LedgerBalance> listBalance;
            if ( listBalances( attempt, holder, listBalance ) != ServiceStoreResult::Ok )
                return ServiceStoreResult::Unavailable;
            bDone = listBalance.empty();
            if ( bDone )
                return ServiceStoreResult::Ok;
            LedgerTransferRequest                    request = LedgerTransferRequest::makeWithoutPolicy(); // 맡김을 소각만 한다
            StringBuilder<constant::buffer::kMax128> journalKey;
            journalKey.appendFormat( "%#%#", journalPrefix, listBalance.front()._assetID.getText() );
            request._journalKey     = journalKey.toString();
            request._reason         = "account.delete";
            request._time           = now;
            request._instigatorType = LedgerInstigatorType::System;
            const size_t count      = listBalance.size() < static_cast<size_t>( LedgerConstant::kMaxPostingCount ) ? listBalance.size()
                                                                                                                   : static_cast<size_t>( LedgerConstant::kMaxPostingCount );
            for ( size_t index = 0; index < count; ++index )
            {
                request.addPosting( holder, LedgerHolder::makeSink(), listBalance[index]._assetID, listBalance[index]._amount );
            }
            ServiceTransaction   transaction;
            LedgerTransferResult result;
            LedgerResult         moved = stageTransfer( attempt, request, transaction, result );
            if ( moved == LedgerResult::Ok && result._bReplayed == SW_FALSE )
                moved = commitTransfer( attempt, transaction, request, result );
            if ( moved == LedgerResult::Unavailable )
                return ServiceStoreResult::Unavailable;
            if ( moved != LedgerResult::Ok || result._bReplayed == SW_TRUE )
                return ServiceStoreResult::Conflict; // 그사이 바뀌었거나 같은 키가 이미 쓰였다 — 다시 읽는다
            return ServiceStoreResult::Ok;
        };
        while ( true )
        {
            const ServiceStoreResult burned = ServiceCommitRunner::runStatus<ServiceStoreResult>( connection, "Ledger.BurnEscrow", burnStep );
            if ( burned != ServiceStoreResult::Ok || bDone )
                return burned;
        }
    }

    ServiceStoreResult LedgerStore::listBalancePage( IServiceStoreConnection& connection, const LedgerHolder& holder, const optional<LedgerAssetID>& afterAssetID, int32 maxCount,
                                                     vector<LedgerBalance>& outListBalance )
    {
        const bool bInvalidPageQuery = holder.isValid() == false || holder.isSystem() || maxCount <= 0;
        if ( bInvalidPageQuery )
            return ServiceStoreResult::Invalid;
        const optional<string> holderKey = holder.tryMakeKey();
        const optional<string> prefix    = holderKey.has_value() ? LedgerBalanceKey::tryMakePrefix( *holderKey ) : nullopt;
        if ( prefix.has_value() == false )
            return ServiceStoreResult::Invalid;
        string cursor;
        if ( afterAssetID.has_value() )
        {
            const optional<LedgerBalanceKey> afterKey = LedgerBalanceKey::tryMake( *holderKey, afterAssetID->getText() );
            if ( afterKey.has_value() == false )
                return ServiceStoreResult::Invalid;
            cursor = afterKey->str();
        }
        vector<ServiceRecord>    listRecord;
        const ServiceStoreResult listed = ServiceRecordReader::readPage( connection, getBalanceTable(), *prefix, cursor, maxCount, SortOrder::Ascending, listRecord )._result;
        if ( listed != ServiceStoreResult::Ok )
            return listed;
        for ( ServiceRecord& record : listRecord )
        {
            string_view             storedHolderKey;
            string_view             assetText;
            optional<LedgerAssetID> assetID;
            if ( LedgerBalanceKey::tryParse( record._key, storedHolderKey, assetText ) )
                assetID = LedgerAssetID::tryParse( assetText );
            if ( assetID.has_value() == false )
                return ServiceStoreResult::Unavailable; // 저장된 잔액 키가 키 모양이나 자산 id 규칙 밖이다
            LedgerBalance& balance = outListBalance.emplace_back();
            balance._assetID       = std::move( *assetID );
            balance._version       = record._version;
            if ( decodeBalanceRecord( record, balance._amount ) == false )
                return ServiceStoreResult::Unavailable; // 표가 오류 로그를 남겼다
        }
        return ServiceStoreResult::Ok;
    }

    ServiceStoreResult LedgerStore::readBalance( IServiceStoreConnection& connection, const LedgerHolder& holder, const LedgerAssetID& assetID, LedgerBalance& outBalance )
    {
        outBalance                      = LedgerBalance{};
        outBalance._assetID             = assetID;
        const bool bInvalidBalanceQuery = holder.isValid() == false || holder.isSystem();
        if ( bInvalidBalanceQuery )
            return ServiceStoreResult::Invalid;
        const optional<string>           holderKey  = holder.tryMakeKey();
        const optional<LedgerBalanceKey> balanceKey = holderKey.has_value() ? LedgerBalanceKey::tryMake( *holderKey, assetID.getText() ) : nullopt;
        if ( balanceKey.has_value() == false )
            return ServiceStoreResult::Invalid;
        ServiceRecord            record;
        const ServiceStoreResult read = connection.readRecord( getBalanceTable(), balanceKey->view(), record );
        if ( read == ServiceStoreResult::NotFound )
            return ServiceStoreResult::Ok;
        if ( read != ServiceStoreResult::Ok )
            return read;
        outBalance._version = record._version;
        return decodeBalanceRecord( record, outBalance._amount ) ? ServiceStoreResult::Ok : ServiceStoreResult::Unavailable;
    }

    ServiceStoreResult LedgerStore::listHistory( IServiceStoreConnection& connection, const LedgerHolder& holder, string_view cursor, int32 maxCount,
                                                 vector<LedgerJournalEntry>& outListEntry, string& outNextCursor )
    {
        outNextCursor.clear();
        const bool bInvalidHistoryQuery = holder.isValid() == false || holder.isSystem() || maxCount <= 0;
        if ( bInvalidHistoryQuery )
            return ServiceStoreResult::Invalid;
        const optional<string> holderKey = holder.tryMakeKey();
        const optional<string> prefix    = holderKey.has_value() ? LedgerHistoryKey::tryMakePrefix( *holderKey ) : nullopt;
        if ( prefix.has_value() == false )
            return ServiceStoreResult::Invalid;
        vector<ServiceRecord>    listRecord;
        const ServiceStoreResult listed = ServiceRecordReader::readPage( connection, getHistoryTable(), *prefix, cursor, maxCount, SortOrder::Descending, listRecord )._result;
        if ( listed != ServiceStoreResult::Ok )
            return listed;
        for ( const ServiceRecord& record : listRecord )
        {
            string_view      storedHolderKey;
            UnixMilliseconds movedTime{};
            string_view      journalKey;
            if ( LedgerHistoryKey::tryParse( record._key, storedHolderKey, movedTime, journalKey ) == false )
                continue;
            LedgerJournalEntry&      entry = outListEntry.emplace_back();
            const ServiceStoreResult found = findJournal( connection, journalKey, entry );
            if ( found != ServiceStoreResult::Ok )
            {
                outListEntry.pop_back();
                if ( found != ServiceStoreResult::NotFound )
                    return found;
                SW_LOG_WARNING_ID( "Ledger.LedgerHistoryPointsMissing", "Ledger history '%#' points at a missing journal", record._key.c_str() );
            }
        }
        if ( static_cast<int32>( listRecord.size() ) == maxCount )
            outNextCursor = listRecord.back()._key;
        return ServiceStoreResult::Ok;
    }

    ServiceStoreResult LedgerStore::findJournal( IServiceStoreConnection& connection, string_view journalKey, LedgerJournalEntry& outEntry,
                                                 vector<LedgerTransferResult::HolderBalance>* pOutListHolderBalance )
    {
        outEntry = LedgerJournalEntry{};
        if ( LedgerJournalKey::isValid( journalKey ) == false )
            return ServiceStoreResult::Invalid;
        ServiceRecord            record;
        const ServiceStoreResult read = connection.readRecord( getJournalTable(), journalKey, record );
        if ( read != ServiceStoreResult::Ok )
            return read;
        outEntry._journalKey = string( journalKey ); // 읽기는 키를 채우지 않는다(`listRecords` 만) - 빈 키면 되돌림 키가 분개마다 같아진다
        return LedgerStoreInternal::decodeJournal( record, outEntry, pOutListHolderBalance ) ? ServiceStoreResult::Ok : ServiceStoreResult::Unavailable;
    }

    bool LedgerStore::decodeJournalRecord( const ServiceRecord& raw, LedgerJournalEntry& outEntry )
    {
        outEntry             = LedgerJournalEntry{};
        outEntry._journalKey = raw._key;
        return LedgerStoreInternal::decodeJournal( raw, outEntry, nullptr );
    }

    optional<string> LedgerStore::tryMakeHistoryCursor( const LedgerHolder& holder, UnixMilliseconds before )
    {
        const optional<string> holderKey = holder.tryMakeKey();
        optional<string>       cursor    = holderKey.has_value() ? LedgerHistoryKey::tryMakePrefix( *holderKey ) : nullopt;
        if ( cursor.has_value() )
            ServiceKeyUtil::appendHex64( *cursor, static_cast<uint64>( before.count() < 0 ? 0 : before.count() ) ); // 내역 키의 시각 칸과 같은 글 — 그 시각의 줄은 이 글보다 뒤라 빠진다
        return cursor;
    }

    LedgerRevertBlockReason LedgerStore::findRevertBlock( const LedgerJournalEntry& entry )
    {
        if ( entry._reason == kRevertReason )
            return LedgerRevertBlockReason::Rollback;
        if ( entry._reason == "account.delete" )
            return LedgerRevertBlockReason::AccountDeletion;
        if ( StringUtil::startsWith( entry._reason, kWorkshopReasonPrefix ) )
            return LedgerRevertBlockReason::ItemInstance;
        for ( const LedgerPosting& posting : entry._listPosting )
        {
            if ( posting._from._type == LedgerHolderType::Escrow || posting._to._type == LedgerHolderType::Escrow )
                return LedgerRevertBlockReason::Escrow;
            if ( posting._assetID.getType() == LedgerAssetType::ItemInstance )
                return LedgerRevertBlockReason::ItemInstance;
        }
        return LedgerRevertBlockReason::None;
    }

    string LedgerStore::makeRevertKey( string_view journalKey )
    {
        string key{ "rollback/" };
        ServiceKeyUtil::appendHex64( key, Hash::compute( journalKey, TextCase::Exact ) );
        return key;
    }

    void LedgerStore::addReversePosting( const LedgerJournalEntry& entry, LedgerTransferRequest& outRequest )
    {
        for ( const LedgerPosting& posting : entry._listPosting )
        {
            const LedgerHolder from = posting._to._type == LedgerHolderType::Sink ? LedgerHolder::makeMint() : posting._to;
            const LedgerHolder to   = posting._from._type == LedgerHolderType::Mint ? LedgerHolder::makeSink() : posting._from;
            outRequest.addPosting( from, to, posting._assetID, posting._amount );
        }
    }

    bool LedgerStore::decodeBalanceRecord( const ServiceRecord& raw, int64& outAmount )
    {
        LedgerBalanceRecord record;
        if ( getBalanceTable().decode( raw, record ) == false )
            return false;
        outAmount = record._amount;
        return true;
    }

    bool LedgerStore::parseBalanceKey( string_view key, LedgerHolder& outHolder, LedgerAssetID& outAssetID )
    {
        string_view holderKey;
        string_view assetText;
        if ( LedgerBalanceKey::tryParse( key, holderKey, assetText ) == false )
            return false;
        optional<LedgerHolder>  holder  = LedgerHolder::tryParseKey( holderKey );
        optional<LedgerAssetID> assetID = LedgerAssetID::tryParse( assetText );
        if ( holder.has_value() == false || assetID.has_value() == false )
            return false;
        outHolder  = std::move( *holder );
        outAssetID = std::move( *assetID );
        return true;
    }
} // namespace sw

#include "LedgerStore.cpp.gen.inl"
