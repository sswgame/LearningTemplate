#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyStoreLogic.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Network/HTTP/HTTPMessageParser.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/CurrencyCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/OfferCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/ReceiptBuyerToken.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyDeliveryRecord.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyMarketLogic.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServiceIdempotency.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Online/Identity/Server/IAccountBlockList.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"
#include "Game/Framework/Runtime/Online/Mail/Server/ServiceMailStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

namespace sw
{
    namespace
    {
        /** @brief 계정별 구매 수(`econ_purchase`) 키 `<계정 16진>/<상품 id>` 입니다. */
        constexpr utf8 kEconomyPurchaseCountKeyLayout[] = "%x/%s";
        using EconomyPurchaseCountKey                   = ServiceKey<kEconomyPurchaseCountKeyLayout>;

        struct EconomyStoreLogicInternal
        {
            using ReceiptState = EconomyReceiptState;

            /** @brief 읽은 영수증 레코드와 그 버전입니다. 쓰기는 이 버전을 커밋 조건으로 건다. */
            struct ReceiptRecord
            {
                uint64               _version{ ServiceRecord::kAbsentVersion };
                EconomyReceiptRecord _value{}; ///< 레코드가 없으면 상태가 `None` 이다
            };

            [[nodiscard]] static bool isRefunded( ReceiptState state )
            {
                return state == ReceiptState::RefundedFirst || state == ReceiptState::Revoked || state == ReceiptState::Withdrawn;
            }

            static EconomyReceiptRecord makeReceipt( ReceiptState state )
            {
                EconomyReceiptRecord record;
                record._state = state;
                return record;
            }

            /** @brief 상태에 맞는 줄이 있으면 true 입니다. 지급한 줄은 산 수가 1 이상이고 돌려준 수가 그 안이며, 지급 전 부분 환불의 줄은 돌려준 수만 있다. 줄이 준 양은 모두 1 이상이다. */
            [[nodiscard]] static bool hasValidLines( const EconomyReceiptRecord& record )
            {
                const bool bPending    = record._state == ReceiptState::PartialRefundFirst;
                const bool bNeedsLines = record._state == ReceiptState::Redeemed || bPending;
                if ( bNeedsLines && record._listLine.empty() )
                    return false;
                for ( const EconomyReceiptLine& line : record._listLine )
                {
                    const bool bLineOk = bPending ? line._quantity == 0 && line._refundedQuantity >= 1 : line._quantity >= 1 && line._refundedQuantity <= line._quantity;
                    if ( bLineOk == false || ContainerUtil::containsIf( line._listGrant, []( const LedgerAssetAmount& grant )
                    { return grant._amount < 1; } ) )
                        return false;
                }
                return true;
            }

            /**
             * @brief 영수증 레코드를 읽습니다. 레코드가 없으면 `Ok` 와 `None` 입니다. 값이 깨졌거나 상태와 줄이 맞지 않으면 `Invalid` 입니다(지급 · 환불 · 철회는 고칠 때까지 기다린다).
             * @details 줄 없는 `Redeemed`(줄을 적기 전의 레코드)도 여기서 거절한다. 판 번호 0 이고 운영 데이터가 없어 옮기는 길을 두지 않는다.
             */
            [[nodiscard]] static ServiceStoreResult readReceipt( IServiceStoreConnection& connection, string_view redeemKey, ReceiptRecord& outRecord )
            {
                outRecord                     = ReceiptRecord{};
                const ServiceStoreResult read = EconomyStoreLogic::getReceiptTable().read( connection, redeemKey, outRecord._value, &outRecord._version );
                if ( read == ServiceStoreResult::NotFound )
                {
                    outRecord = ReceiptRecord{};
                    return ServiceStoreResult::Ok;
                }
                if ( read != ServiceStoreResult::Ok )
                    return read == ServiceStoreResult::Corrupt ? ServiceStoreResult::Invalid : read;
                if ( outRecord._value._state == ReceiptState::None || hasValidLines( outRecord._value ) == false )
                {
                    SW_LOG_ERROR_ID( "EconomyStoreLogic.ReceiptRecordShape", "The receipt record '%#' has a state that does not match its lines - grants and refunds of it wait until it is fixed", redeemKey );
                    return ServiceStoreResult::Invalid; // 없음은 저장하지 않는다
                }
                return ServiceStoreResult::Ok;
            }

            [[nodiscard]] static bool hasRefundMark( const EconomyReceiptRecord& record, string_view refundID )
            {
                return VectorUtil::containsBy<&EconomyReceiptRefundMark::_refundID>( record._listRefund, refundID );
            }

            /** @brief @p productID 의 줄을 찾습니다. 비어 있으면 줄이 하나일 때만 그 줄입니다(구글 취소 목록은 상품을 말하지 않는다). */
            static EconomyReceiptLine* findLine( EconomyReceiptRecord& record, string_view productID )
            {
                if ( productID.empty() )
                    return record._listLine.size() == 1 ? &record._listLine.front() : nullptr;
                return VectorUtil::findBy<&EconomyReceiptLine::_productID>( record._listLine, productID );
            }

            /**
             * @brief 줄마다 @p listDelta 개를 거두는 다리를 자산마다 하나로 모아 @p outListPosting 에 붙입니다(보유자 @p account 에서 소각으로).
             * @return 영수증 줄의 자산 id 가 비었으면(저장된 레코드가 깨졌다) 오류 로그를 남기고 false 입니다. 규칙 밖 글은 레코드 읽기가 이미 거절했다.
             */
            [[nodiscard]] static bool appendRevokeLegs( const EconomyReceiptRecord& record, const vector<int64>& listDelta, const LedgerHolder& account, vector<LedgerPosting>& outListPosting )
            {
                for ( size_t index = 0; index < record._listLine.size(); ++index )
                {
                    for ( const LedgerAssetAmount& grant : record._listLine[index]._listGrant )
                    {
                        const int64 amount = grant._amount * listDelta[index]; // 지급할 때 한 개마다 양 × 산 수가 상한 안인지 봤고, 거두는 수는 산 수 이하다
                        if ( amount <= 0 )
                            continue;
                        if ( grant._assetID.isEmpty() )
                        {
                            SW_LOG_ERROR_ID( "EconomyStoreLogic.ReceiptGrantAssetInvalid", "A stored receipt line grants an empty asset id - nothing is revoked" );
                            return false;
                        }
                        LedgerPosting* pPosting = VectorUtil::findBy<&LedgerPosting::_assetID>( outListPosting, grant._assetID );
                        if ( pPosting == nullptr )
                            outListPosting.push_back( LedgerPosting{ account, LedgerHolder::makeSink(), grant._assetID, amount } );
                        else
                            pPosting->_amount += amount;
                    }
                }
                return true;
            }

            /** @brief 지급 분개의 개체 @p assetID 가 손대지 않은 채 @p account 에 있는지 읽습니다. 환불 · 청약철회가 봅니다. 읽지 못하면 false 입니다. */
            [[nodiscard]] static bool readIsUnused( IServiceStoreConnection& connection, const LedgerHolder& account, const LedgerAssetID& assetID, bool& outbUnused )
            {
                LedgerStore::ItemTrace trace;
                LedgerBalance          balance;
                if ( LedgerStore::readItemTrace( connection, assetID, trace ) != ServiceStoreResult::Ok || LedgerStore::readBalance( connection, account, assetID, balance ) != ServiceStoreResult::Ok )
                    return false;
                outbUnused = balance._amount == 1 && trace._bModified == SW_FALSE;
                return true;
            }

            /**
             * @brief 거둘 다리 @p inoutListPosting 에서 개체로 지급한 장비를 빼내 돌려줍니다(정의 id 와 거둘 수).
             * @details 영수증 줄은 정의로 적지만 계정에는 개체가 있다. 정의로 거두면 없는 수량 잔액이 빚(음수)이 된다. 장비였는지는 카탈로그가 아니라 지급 분개로 안다(카탈로그는 그 뒤 바뀐다).
             */
            static vector<LedgerPosting> takeEquipmentLegs( const LedgerJournalEntry& redeem, vector<LedgerPosting>& inoutListPosting )
            {
                vector<LedgerPosting> listEquipment;
                vector<LedgerPosting> listStack;
                for ( LedgerPosting& posting : inoutListPosting )
                {
                    const bool bIssued = ContainerUtil::containsIf( redeem._listPosting, [&posting]( const LedgerPosting& granted )
                    { return isInstanceOf( granted._assetID, posting._assetID ); } );
                    ( bIssued ? listEquipment : listStack ).push_back( std::move( posting ) );
                }
                inoutListPosting = std::move( listStack );
                return listEquipment;
            }

            [[nodiscard]] static bool isInstanceOf( const LedgerAssetID& assetID, const LedgerAssetID& definitionID )
            {
                return assetID.getType() == LedgerAssetType::ItemInstance && assetID.getDefinitionID() == definitionID;
            }

            /**
             * @brief 지급 분개의 개체를 @p listEquipment 의 수만큼 찾아 소각하는 다리를 붙입니다. 진화한 개체는 지금 형태를, 창고에 넣은 것은 창고에서 거둡니다. 읽지 못하면 false 입니다.
             * @param outMissingCount 부서져 없거나 남에게 넘어가 거두지 못한 수입니다. 개체는 빚으로 둘 수 없다
             */
            [[nodiscard]] static bool appendItemRevokeLegs( IServiceStoreConnection& connection, const LedgerHolder& account, const LedgerJournalEntry& redeem, const vector<LedgerPosting>& listEquipment,
                                                            LedgerTransferRequest& inoutRequest, int64& outMissingCount )
            {
                outMissingCount                = 0;
                const LedgerHolder arrHolder[] = { account, EconomyStoreLogic::makeStashHolder( account._accountID ) };
                for ( const LedgerPosting& equipment : listEquipment )
                {
                    int64 remaining = equipment._amount;
                    for ( const LedgerPosting& granted : redeem._listPosting )
                    {
                        if ( remaining <= 0 )
                            break;
                        if ( isInstanceOf( granted._assetID, equipment._assetID ) == false )
                            continue;
                        LedgerStore::ItemTrace trace;
                        if ( LedgerStore::readItemTrace( connection, granted._assetID, trace ) != ServiceStoreResult::Ok )
                            return false;
                        for ( const LedgerHolder& holder : arrHolder )
                        {
                            LedgerBalance balance;
                            if ( LedgerStore::readBalance( connection, holder, trace._currentID, balance ) != ServiceStoreResult::Ok )
                                return false;
                            if ( balance._amount != 1 )
                                continue;
                            inoutRequest.addPosting( holder, LedgerHolder::makeSink(), trace._currentID, 1 );
                            --remaining;
                            break;
                        }
                    }
                    outMissingCount += remaining;
                }
                return true;
            }

            /**
             * @brief 지급 다리의 장비를 개체 다리로 바꿉니다. 이미 지급한 영수증은 레코드의 난수로 같은 개체를 다시 짜 재전송이 같은 분개가 되게 합니다.
             * @details 현금으로 산 개체는 귀속으로 발행한다 — 남에게 넘긴 뒤 스토어에서 환불받으면 거둘 것이 없다.
             */
            [[nodiscard]] static EconomyServiceResult issueReceiptItems( const ILedgerPolicy& issuer, const EconomyStoreLogic::RedeemInput& input, const EconomyReceiptRecord& stored, LedgerTransferRequest& inoutRequest,
                                                                         EconomyReceiptRecord& inoutRedeemed )
            {
                const bool bEquipment = ContainerUtil::containsIf( inoutRequest._listPosting, [&issuer]( const LedgerPosting& posting )
                { return issuer.needsInstance( posting._assetID.getText() ); } );
                if ( bEquipment == false )
                    return EconomyResult::Ok;
                const bool   bGranted = stored._state == ReceiptState::Redeemed;
                const uint64 drawn    = input._bRandomReady == SW_TRUE ? input._randomRoll : 0;
                const uint64 seed     = bGranted ? stored._issueSeed : drawn;
                if ( seed == 0 )
                    return EconomyServiceResult::fail( OnlineError::kUnavailable ); // 이미 지급한 영수증(수량 아이템이 장비로 바뀐 카탈로그)이면 부르는 쪽이 AlreadyRedeemed 로 답한다
                if ( inoutRequest.issueInstances( issuer, seed ) == false )
                    return EconomyServiceResult::fail( OnlineError::kInvalidRequest ); // 한 분개의 한도를 넘었다 — 부르는 쪽이 알린다
                for ( LedgerItem& item : inoutRequest._listMintItem )
                {
                    item._state._bBound = SW_TRUE;
                }
                inoutRedeemed._issueSeed = seed;
                return EconomyResult::Ok;
            }

            /** @brief 지급의 원장 결과를 업무 결과로 바꿉니다. 분개 키를 다른 내용(다른 계정)으로 쓰려 했으면 이미 받은 거래다. */
            static EconomyServiceResult toRedeemResult( LedgerResult result )
            {
                if ( result == LedgerResult::JournalKeyReused )
                    return EconomyResult::AlreadyRedeemed;
                return LedgerStore::toRequestResult<EconomyResult>( result );
            }

            /** @brief 범위 @p scope · 스토어 @p storeName 의 분개 키 `<범위>/<토큰 16 진>` 입니다. 범위나 토큰이 규칙 밖이면 false 이고 @p outKey 는 빕니다. */
            [[nodiscard]] static bool tryMakeScopedKey( const EconomyJournalScope& scope, string_view storeName, string_view token, string& outKey )
            {
                const optional<string> scopeText = EconomyProtocol::makeJournalScope( scope, storeName );
                if ( scopeText.has_value() == false )
                {
                    outKey.clear();
                    return false;
                }
                return LedgerJournalKey::tryMakeFromToken( *scopeText, token, outKey );
            }

            /** @brief 거래의 지급 분개 키입니다. 환불 표시의 키이기도 하다. */
            [[nodiscard]] static bool tryMakeRedeemKey( string_view storeName, string_view transactionID, string& outKey )
            {
                return tryMakeScopedKey( kEconomyJournalScopes._receipt, storeName, transactionID, outKey );
            }

            /**
             * @brief 스토어 답의 구매자를 지급받을 계정과 대조합니다. 맞으면 Ok, 아니면 NotPurchaser, 연동을 읽지 못하면 Unavailable 입니다.
             * @details 구매자 대조는 여기 한 곳이다. 스토어는 답이 말한 값을 옮겨 적고 규칙은 제공자 설정이 정한다. 답에 구매자가 없으면 거절한다 — 없음을 통과시키면 그 길로 남의 영수증을 받는다.
             *          계정 토큰이 없으면 `BuyerTokenMissing` 으로 까닭을 가른다 — 남의 영수증이 아니라 클라이언트가 토큰을 빠뜨린 구매일 때가 많다.
             */
            static EconomyServiceResult compareBuyer( IServiceStoreConnection& connection, const EconomyStoreLogic::RedeemInput& input )
            {
                const ReceiptValidationResult& receipt = input._receipt;
                switch ( receipt._buyerRule._binding )
                {
                    case ReceiptBuyerBinding::None:
                    {
                        return EconomyResult::Ok;
                    }
                    case ReceiptBuyerBinding::AccountToken:
                    {
                        if ( receipt._storeBuyerID.empty() )
                        {
                            SW_LOG_WARNING_ID( "EconomyStoreLogic.BuyerTokenMissing", "The %# answer for transaction '%#' has no account token - the client purchase did not carry ReceiptBuyerToken (obfuscatedAccountId / appAccountToken, see StorePurchaseFlow), the grant is refused", receipt._storeName.c_str(), receipt._transactionID.c_str() );
                            return EconomyResult::BuyerTokenMissing;
                        }
                        return StringUtil::equals( receipt._storeBuyerID, ReceiptBuyerToken::make( input._accountID ), TextCase::IgnoreCase ) ? EconomyResult::Ok : EconomyResult::NotPurchaser; // UUID 는 대소문자를 가리지 않는다
                    }
                    case ReceiptBuyerBinding::LinkedLogin:
                    {
                        if ( receipt._storeBuyerID.empty() )
                            return EconomyResult::NotPurchaser;
                        if ( input._pExternalLinks == nullptr )
                            return EconomyServiceResult::fail( OnlineError::kUnavailable ); // 서비스가 기동 때 거절한다 — 바로 부른 쪽의 실수이므로 지급하지 않는다
                        bool                     bLinked = false;
                        const ServiceStoreResult read    = input._pExternalLinks->readIsLinked( connection, input._accountID, receipt._buyerRule._loginProvider, receipt._storeBuyerID, bLinked );
                        if ( read != ServiceStoreResult::Ok )
                            return EconomyServiceResult::fail( OnlineError::kUnavailable );
                        return bLinked ? EconomyResult::Ok : EconomyResult::NotPurchaser;
                    }
                    case ReceiptBuyerBinding::Count:
                    {
                        return EconomyResult::ReceiptInvalid;
                    }
                }
                return EconomyResult::ReceiptInvalid;
            }

            /**
             * @brief 주문의 모든 줄을 지급 분개로 짭니다. 하나라도 지급할 수 없으면 아무것도 지급하지 않습니다(주문 하나가 분개 하나라 나머지를 나중에 더 지급할 길이 없다).
             * @details 다시 보내기가 같은 분개 내용이 되도록 줄을 상품 id 순으로 세우고(스토어는 항목 순서를 약속하지 않는다) 같은 자산은 한 다리로 모은다.
             *          한 다리로 모으면 환불 회수도 남은 잔액을 자산마다 한 번만 센다. 줄마다 한 개에 준 것을 @p outRecord 에 적어, 부분 환불이 그 상품의 그 수만 거두게 한다.
             *          @p pending 이 지급 전 부분 환불(`PartialRefundFirst`)이면 그 줄의 돌려준 수를 빼고 지급하고 처리한 환불 id 를 옮겨 적는다. 다 돌려준 주문이면 ReceiptRefunded 다.
             */
            [[nodiscard]] static EconomyServiceResult prepareRedeemRequest( const OfferCatalog& offers, const ReceiptValidationResult& receipt, const LedgerHolder& account,
                                                                            const EconomyReceiptRecord& pending, LedgerTransferRequest& inoutRequest, EconomyReceiptRecord& outRecord )
            {
                vector<ReceiptLineItem> listItem = receipt._listItem;
                if ( listItem.empty() )
                    return EconomyResult::ReceiptInvalid;
                VectorUtil::sort<SortStability::Stable>( listItem, []( const ReceiptLineItem& left, const ReceiptLineItem& right )
                { return left._productID < right._productID; } );
                const bool bPending = pending._state == ReceiptState::PartialRefundFirst;
                outRecord           = makeReceipt( ReceiptState::Redeemed );
                if ( bPending )
                    outRecord._listRefund = pending._listRefund;
                size_t matchedPendingCount = 0;
                bool   bFits               = listItem.size() <= static_cast<size_t>( EconomyReceiptRecord::kMaxLineCount );
                int64  grantedUnitCount    = 0;
                for ( const ReceiptLineItem& item : listItem )
                {
                    if ( item.isValid() == false )
                        return EconomyResult::ReceiptInvalid; // 제공자가 수를 옮기지 않았거나 틀린 수이다 — 하나로 치지 않는다
                    const OfferDef* pOffer = offers.findOfferByProduct( receipt._storeName, item._productID );
                    if ( pOffer == nullptr )
                        return EconomyResult::UnknownProduct;
                    EconomyReceiptLine& line = outRecord._listLine.emplace_back();
                    line._productID          = item._productID;
                    line._quantity           = item._quantity;
                    for ( const EconomyReceiptLine& refunded : pending._listLine )
                    {
                        const bool bWholeOrderLine = refunded._productID.empty() && listItem.size() == 1;
                        const bool bOtherProduct   = refunded._productID != item._productID && bWholeOrderLine == false;
                        if ( bPending == false || bOtherProduct )
                            continue;
                        line._refundedQuantity += refunded._refundedQuantity;
                        ++matchedPendingCount;
                    }
                    line._refundedQuantity      = MathUtil::min( line._refundedQuantity, line._quantity ); // 스토어가 산 수보다 많이 돌려줬다고 했다 — 줄 수 이상은 거두지 않는다
                    const int64 grantedQuantity = line._quantity - line._refundedQuantity;
                    grantedUnitCount += grantedQuantity;
                    for ( const LedgerAssetAmount& grant : pOffer->_listGrant )
                    {
                        if ( grant._amount > LedgerConstant::kMaxAmount / item._quantity )
                        {
                            bFits = false;
                            continue;
                        }
                        line._listGrant.push_back( grant );
                        const int64 amount = grant._amount * grantedQuantity;
                        if ( amount <= 0 )
                            continue;
                        LedgerPosting* pPosting = VectorUtil::findBy<&LedgerPosting::_assetID>( inoutRequest._listPosting, grant._assetID ); // 카탈로그 읽기가 검증한 id 다
                        if ( pPosting == nullptr )
                            inoutRequest.addPosting( LedgerHolder::makeMint(), account, grant._assetID, amount );
                        else if ( pPosting->_amount <= LedgerConstant::kMaxAmount - amount )
                            pPosting->_amount += amount;
                        else
                            bFits = false;
                    }
                    if ( line._listGrant.size() > static_cast<size_t>( LedgerConstant::kMaxPostingCount ) )
                        bFits = false;
                    if ( inoutRequest._memo.empty() == false )
                        inoutRequest._memo.push_back( ',' );
                    inoutRequest._memo.append( item._productID );
                }
                if ( bFits == false || inoutRequest._listPosting.size() > static_cast<size_t>( LedgerConstant::kMaxPostingCount ) )
                    return EconomyServiceResult::fail( OnlineError::kInvalidRequest ); // 한 분개의 한도를 넘었다 — 부르는 쪽이 알린다
                if ( bPending && matchedPendingCount != pending._listLine.size() )
                {
                    // 지급 전에 돌려준 줄이 주문에 없다 — 빼지 못한 채 주면 돌려준 몫까지 지급한다
                    SW_LOG_ERROR_ID( "EconomyStoreLogic.PendingRefundUnmatched", "A partial refund of the %# order '%#' came before its grant and names a line the order does not have - nothing is granted", receipt._storeName, receipt._transactionID );
                    return EconomyResult::ReceiptInvalid;
                }
                if ( grantedUnitCount == 0 )
                    return EconomyResult::ReceiptRefunded; // 지급 전에 모두 돌려줬다
                inoutRequest._memo = inoutRequest._memo.substr( 0, static_cast<size_t>( LedgerConstant::kMaxMemoSize ) );
                return EconomyResult::Ok;
            }

            static EconomyDeliveryRecord makeDeliveryRecord( const ReceiptDeliveryTask& task )
            {
                EconomyDeliveryRecord record;
                record._storeName   = task._storeName;
                record._deliveryKey = task._deliveryKey;
                record._deadline    = task._deadline;
                return record;
            }

            /**
             * @brief 영수증 지급을 커밋합니다. 스토어에 알려야 하는 영수증이면 알림 레코드를 같은 트랜잭션에 넣습니다.
             * @details 영수증 상태 레코드(`econ_receipt`)를 읽고, 새 지급이면 "없어야 함" 조건으로 `Redeemed` 를 넣는다. 환불도 같은 레코드를 읽은 버전 조건으로 쓰므로
             *          읽기와 커밋 사이에 환불이 표시하면 이 커밋이 Conflict 로 지고 다시 읽어 ReceiptRefunded 가 된다(감사 O-1 — PlayFab · Nakama 가 구매 검증과 환불을 같은 행 제약 아래 두는 것과 같다).
             *          분개가 남은 다시 보내기는 같은 결과(`_bReplayed`)이고 알림 레코드도 다시 쓴다(스토어가 아직 확인 전이라고 답했다) — 그 쓰기도 상태 버전을 건다.
             *          분개가 보존 정리로 지워진 뒤의 다시 보내기는 AlreadyRedeemed 다(감사 P0-7).
             */
            [[nodiscard]] static EconomyServiceResult grantReceipt( IServiceStoreConnection& connection, const OfferCatalog& offers, const LedgerTransferRequest& baseRequest, const ILedgerPolicy& issuer,
                                                                    const EconomyStoreLogic::RedeemInput& input, LedgerTransferResult& outServiceResult )
            {
                const ReceiptValidationResult&                  receipt      = input._receipt;
                const LedgerHolder                              account      = LedgerHolder::makeAccount( input._accountID );
                const ServiceRecordTable<EconomyReceiptRecord>& receiptTable = EconomyStoreLogic::getReceiptTable();
                ReceiptDeliveryTask                             task;
                const bool                                      bDelivery      = EconomyStoreLogic::tryMakeDeliveryTask( receipt, task );
                const EconomyDeliveryRecord                     deliveryRecord = makeDeliveryRecord( task );
                return ServiceCommitRunner::run<EconomyServiceResult>( connection, "Economy.CommitRedeem", [&]( ServiceCommitAttempt& attempt ) -> optional<EconomyServiceResult>
                {
                    ReceiptRecord mark;
                    if ( readReceipt( attempt, baseRequest._journalKey, mark ) != ServiceStoreResult::Ok )
                        return EconomyServiceResult::fail( OnlineError::kUnavailable );
                    if ( isRefunded( mark._value._state ) )
                        return EconomyResult::ReceiptRefunded; // 지급 전에 환불이 왔거나 이미 돌려받은 거래이다
                    // 분개는 지급 전 부분 환불을 뺀 수로 짠다. 이미 지급한 거래의 다시 보내기는 뺄 것이 없을 때 처음과 같은 분개가 된다(뺀 지급이었으면 내용이 달라 AlreadyRedeemed 다).
                    LedgerTransferRequest request = baseRequest;
                    EconomyReceiptRecord  redeemed;
                    const bool            bGranted = mark._value._state == ReceiptState::Redeemed;
                    EconomyServiceResult  built    = prepareRedeemRequest( offers, receipt, account, mark._value, request, redeemed );
                    if ( built == EconomyResult::Ok )
                        built = issueReceiptItems( issuer, input, mark._value, request, redeemed );
                    if ( built != EconomyResult::Ok )
                    {
                        if ( bGranted )
                            return EconomyResult::AlreadyRedeemed;            // 지급한 뒤 카탈로그가 바뀌면(상품 빠짐 · 장비로 바뀜 · 양이 늚) 분개를 다시 짤 수 없다. 이미 준 주문이라 환불하라고 알리지 않는다
                        if ( built.hasError( OnlineError::kInvalidRequest ) ) // 두 짜기가 이 오류를 내는 것은 한 분개의 한도를 넘을 때뿐이다
                            SW_LOG_ERROR_ID( "EconomyStoreLogic.ReceiptGrantTooLarge", "%# 주문 '%#' 의 지급이 한 분개에 들어가지 않습니다 - 아무것도 지급하지 않습니다, 주문을 환불하거나 상품을 고치십시오", receipt._storeName, receipt._transactionID );
                        return built;
                    }
                    // 같은 영수증의 동시 재전송은 난수가 달라 내용도 다르다 — 다시 읽으면 먼저 커밋한 쪽이 남긴 난수로 짜 재생이 된다
                    const bool         bFreshSeed = request._listMintItem.empty() == false && bGranted == false;
                    ServiceTransaction transaction;
                    const LedgerResult staged = LedgerStore::stageTransfer( attempt, request, transaction, outServiceResult );
                    if ( staged == LedgerResult::JournalKeyReused && bFreshSeed )
                        return nullopt;
                    const bool bReplayed    = staged == LedgerResult::Ok && outServiceResult._bReplayed == SW_TRUE;
                    const bool bRetryLater  = staged == LedgerResult::Unavailable || staged == LedgerResult::Conflict;
                    const bool bAnsweredNew = bReplayed == false && bRetryLater == false;
                    // 이미 지급했는데 재생이 아니면 분개가 보존 정리로 지워졌거나 내용이 다르다. 원장은 새 지급으로 보고 답하므로(개체 레코드가 있어 Invalid · 상한 · 탈퇴) 그 답은 쓰지 않는다
                    if ( bGranted && bAnsweredNew )
                        return EconomyResult::AlreadyRedeemed;
                    if ( staged != LedgerResult::Ok )
                        return toRedeemResult( staged );
                    if ( bReplayed == false )
                    {
                        transaction.put( receiptTable, request._journalKey, redeemed, mark._version ); // 없거나(지급 전 부분 환불이면) 읽은 버전이어야 한다
                        const int64 paidAmount = computePaidAmount( offers, receipt );
                        if ( paidAmount > 0 && stagePaid( attempt, request._instigatorID, request._time, paidAmount, transaction ) == false )
                            return EconomyServiceResult::fail( OnlineError::kUnavailable );
                    }
                    // 다시 보내기의 확인(분개가 남은 지급)은 상태 레코드를 쓰지 않는다 — 그사이 환불됐으면 저장소 입구의 읽기 집합이 읽은 상태 버전으로 커밋을 지게 한다.
                    if ( bReplayed && bDelivery == false )
                        return EconomyResult::Ok; // 분개가 남은 다시 보내기 — 쓸 것이 없다
                    if ( bDelivery )
                        transaction.put( EconomyStoreLogic::getDeliveryTable(), task._recordKey, deliveryRecord );
                    if ( bReplayed ) // 이동은 이미 들어갔다 — 알림 레코드만 다시 쓴다. 충돌이면 상태가 바뀐 것이라 다시 읽어 환불이면 거절한다
                        return attempt.commitAnswer( transaction, EconomyServiceResult{ EconomyResult::Ok } );
                    const LedgerResult committed = LedgerStore::commitTransfer( attempt, transaction, request, outServiceResult );
                    const bool         bSeedRace = committed == LedgerResult::JournalKeyReused && bFreshSeed;
                    if ( committed == LedgerResult::Conflict || bSeedRace )
                        return nullopt; // 상태(환불) · 잔액이 그사이 바뀌었으므로 다시 읽는다
                    return toRedeemResult( committed );
                } );
            }

            /** @brief 응답에 업무 결과를 적고 결과를 돌려줍니다. 결과 칸이 없는 응답(지갑 · 내역)은 결과만 돌려준다. */
            template <typename TReply>
            static EconomyServiceResult finish( [[maybe_unused]] TReply& outReply, EconomyServiceResult result )
            {
                if constexpr ( OnlineReplyHasResult<TReply>::value )
                    outReply._result = result._result;
                return result;
            }

            /** @brief 구매 분개를 찾는 요청입니다. 키, 사유, 상품만 담습니다. */
            static LedgerTransferRequest makePurchaseRequest( const CurrencyCatalog& currencies, const EconomyStoreLogic::PurchaseInput& input, string_view offerID )
            {
                LedgerTransferRequest probe{ currencies.getLedgerPolicy() };
                probe._journalKey = input._journalKey;
                probe._reason     = "shop.buy";
                probe._memo       = string( offerID );
                return probe;
            }

            /** @brief 가격 항목을 붙입니다. 가상 화폐이면 재원 잔액을 순서대로 씁니다. 모자라거나 재원에 빚이 있으면 `OnlineError::kInsufficientFunds` 입니다. */
            static EconomyServiceResult appendPriceLegs( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const LedgerAssetAmount& price, int64 totalAmount,
                                                         const LedgerHolder& account, LedgerTransferRequest& inoutRequest )
            {
                const CurrencyDef* pCurrency = currencies.findCurrency( price._assetID.getText() );
                if ( pCurrency == nullptr || pCurrency->isVirtual() == false )
                {
                    inoutRequest.addPosting( account, LedgerHolder::makeSink(), price._assetID, totalAmount );
                    return EconomyResult::Ok;
                }
                int64 remaining = totalAmount;
                for ( const LedgerAssetID& fundingAsset : pCurrency->_listFundingAsset )
                {
                    LedgerBalance            balance;
                    const ServiceStoreResult read = LedgerStore::readBalance( connection, account, fundingAsset, balance );
                    if ( read != ServiceStoreResult::Ok )
                        return EconomyServiceResult::fail( OnlineError::kUnavailable );
                    if ( balance.isDebt() )
                        return EconomyServiceResult::fail( OnlineError::kInsufficientFunds ); // 빚이 있는 동안은 그 재원의 가상 화폐를 쓸 수 없다
                    const int64 take = MathUtil::min( balance._amount, remaining );
                    if ( take > 0 )
                    {
                        inoutRequest.addPosting( account, LedgerHolder::makeSink(), fundingAsset, take );
                        remaining -= take;
                    }
                }
                return remaining == 0 ? EconomyServiceResult{ EconomyResult::Ok } : EconomyServiceResult::fail( OnlineError::kInsufficientFunds );
            }

            /** @brief 결제 상품 영수증의 결제 금액(상품 `payAmount` × 수)의 합입니다. 모르는 상품은 지급 쪽이 거절하므로 0 으로 셉니다. */
            static int64 computePaidAmount( const OfferCatalog& offers, const ReceiptValidationResult& receipt )
            {
                int64 total = 0;
                for ( const auto& item : receipt._listItem )
                {
                    const OfferDef* pOffer = offers.findOfferByProduct( receipt._storeName, item._productID );
                    if ( pOffer == nullptr || item._quantity <= 0 )
                        continue;
                    if ( pOffer->_payAmount <= ( LedgerConstant::kMaxAmount - total ) / item._quantity )
                        total += pOffer->_payAmount * item._quantity;
                }
                return total;
            }

            /** @brief 이번 달 결제 합에 @p amount 를 더한 레코드를 @p inoutTransaction 에 붙입니다. 읽지 못하면 false 입니다. */
            [[nodiscard]] static bool stagePaid( IServiceStoreConnection& connection, uint64 accountID, UnixMilliseconds now, int64 amount, ServiceTransaction& inoutTransaction )
            {
                const string               key = string( ServiceKeyUtil::makeHex64( accountID ) );
                EconomyPurchaseCountRecord record;
                uint64                     version = ServiceRecord::kAbsentVersion;
                const ServiceStoreResult   read    = EconomyStoreLogic::getPaidTable().read( connection, key, record, &version );
                if ( ServiceStoreResultInfo::isReadAnswered( read ) == false )
                    return false;
                const int64 month   = OfferDef::computeMonthIndex( now );
                const int64 paid    = read == ServiceStoreResult::Ok && record._periodIndex == month ? record._count : 0;
                record._count       = MathUtil::min( paid + amount, LedgerConstant::kMaxAmount );
                record._periodIndex = month;
                inoutTransaction.put( EconomyStoreLogic::getPaidTable(), key, record, version );
                return true;
            }

            /** @brief 환불 분개의 다리 끝점입니다 — 소각으로 낸 것은 발행에서 돌려주고 발행에서 받은 것은 소각합니다. */
            static LedgerHolder toRefundHolder( const LedgerHolder& holder )
            {
                if ( holder == LedgerHolder::makeSink() )
                    return LedgerHolder::makeMint();
                return holder == LedgerHolder::makeMint() ? LedgerHolder::makeSink() : holder;
            }

            /**
             * @brief 가격 항목과 지급 항목으로 구매 분개 요청을 짭니다.
             * @details 구매를 여기서 끝내야 하면 그 결과를 돌려주고, 이어 가도 되면 빈 값입니다. 가격이 모자라면 같은 키로 이미 산 것인지 먼저 확인합니다.
             *          첫 구매로 잔액이 줄어든 뒤의 재시도가 "부족" 을 받으면 안 되기 때문입니다.
             */
            [[nodiscard]] static optional<EconomyServiceResult> preparePurchaseRequest( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const OfferDef& offer,
                                                                                        const EconomyStoreLogic::PurchaseInput& input, EconomyPurchaseReply& outReply, LedgerTransferRequest& outRequest )
            {
                const LedgerHolder account = LedgerHolder::makeAccount( input._accountID );
                const int64        count   = input._count;
                outRequest                 = makePurchaseRequest( currencies, input, offer._id ); // 키 · 사유 · 메모는 재생 확인(`findReplay`)과 한 곳에서 정한다
                outRequest.setPlayerInstigator( input._accountID, input._now );
                for ( const LedgerAssetAmount& price : offer._listPrice )
                {
                    if ( price._amount > LedgerConstant::kMaxAmount / count )
                        return EconomyServiceResult::fail( OnlineError::kInvalidRequest );
                    const EconomyServiceResult priced = appendPriceLegs( connection, currencies, price, price._amount * count, account, outRequest );
                    if ( priced == EconomyResult::Ok )
                        continue;
                    if ( const optional<EconomyServiceResult> replayed = EconomyStoreLogic::findReplay( connection, outRequest, input._accountID, outReply ) )
                        return replayed;
                    return priced;
                }
                for ( const LedgerAssetAmount& grant : offer._listGrant )
                {
                    if ( grant._amount > LedgerConstant::kMaxAmount / count )
                        return EconomyServiceResult::fail( OnlineError::kInvalidRequest );
                    outRequest.addPosting( LedgerHolder::makeMint(), account, grant._assetID, grant._amount * count );
                }
                if ( offer.isRandom() == false )
                    return nullopt;
                // 뽑힌 항목이 잔액 상한에 걸리면 값이 나가지 않으므로, 상한까지 채운 계정은 원하는 항목이 나올 때까지 공짜로 다시 뽑는다 — 모든 항목의 자리를 먼저 본다
                for ( const OfferDrop& drop : offer._listDrop )
                {
                    LedgerBalance balance;
                    if ( LedgerStore::readBalance( connection, account, drop._assetID, balance ) != ServiceStoreResult::Ok )
                        return EconomyServiceResult::fail( OnlineError::kUnavailable );
                    const int64 cap = currencies.getLedgerPolicy().getBalanceCap( drop._assetID.getText() );
                    if ( cap <= 0 || balance._amount <= cap - drop._amount )
                        continue;
                    if ( const optional<EconomyServiceResult> replayed = EconomyStoreLogic::findReplay( connection, outRequest, input._accountID, outReply ) )
                        return replayed;
                    return EconomyServiceResult::fail( OnlineError::kCapExceeded );
                }
                // 확률 상품은 한 번에 하나다(카탈로그가 maxCount 1 을 강제한다). 같은 멱등 키의 재시도는 저장된 분개로 재생하므로 다시 뽑지 않는다
                const OfferDrop* pDrop = input._bRandomReady == SW_TRUE ? offer.pickDrop( input._randomRoll ) : nullptr;
                if ( pDrop == nullptr )
                    return EconomyServiceResult::fail( OnlineError::kUnavailable );
                LedgerPosting* pSame = VectorUtil::findBy<&LedgerPosting::_assetID>( outRequest._listPosting, pDrop->_assetID );
                if ( pSame != nullptr && pSame->_from == LedgerHolder::makeMint() )
                    pSame->_amount += pDrop->_amount;
                else
                    outRequest.addPosting( LedgerHolder::makeMint(), account, pDrop->_assetID, pDrop->_amount );
                return nullopt;
            }

            /**
             * @brief 계정별 구매 한도가 있는 상품이면 구매 수를 늘려 @p inoutTransaction 에 붙입니다.
             * @details 구매를 여기서 끝내야 하면 그 결과(저장소 오류, 한도 초과)를 돌려주고, 이어 가도 되면 빈 값입니다.
             */
            [[nodiscard]] static optional<EconomyServiceResult> stageAccountLimit( IServiceStoreConnection& connection, const OfferDef& offer, const EconomyStoreLogic::PurchaseInput& input,
                                                                                   ServiceTransaction& inoutTransaction )
            {
                if ( offer._limitPerAccount <= 0 )
                    return nullopt;
                const int64                   count = input._count;
                const EconomyPurchaseCountKey countKey{ input._accountID, offer._id };
                EconomyPurchaseCountRecord    countRecord;
                uint64                        countVersion = ServiceRecord::kAbsentVersion;
                const ServiceStoreResult      read         = EconomyStoreLogic::getPurchaseCountTable().read( connection, countKey.view(), countRecord, &countVersion );
                if ( ServiceStoreResultInfo::isReadAnswered( read ) == false )
                    return EconomyServiceResult::fail( OnlineError::kUnavailable );
                // 깨진 수(Corrupt)는 위에서 거절했다 — 0 으로 읽으면 계정 한도가 다시 열린다. 주기 번호가 다르면 지난 주기의 수다
                const int64 periodIndex = offer.computeLimitPeriodIndex( input._now );
                const bool  bSamePeriod = read == ServiceStoreResult::Ok && countRecord._periodIndex == periodIndex;
                const int64 bought      = bSamePeriod ? countRecord._count : 0;
                if ( bought + count > offer._limitPerAccount )
                    return EconomyResult::LimitReached;
                EconomyPurchaseCountRecord next = countRecord; // 모르는 칸을 지니고 다시 쓴다
                next._count                     = bought + count;
                next._periodIndex               = periodIndex;
                inoutTransaction.put( EconomyStoreLogic::getPurchaseCountTable(), countKey.view(), next, countVersion );
                return nullopt;
            }

            static constexpr const utf8* kStashDomain = "stash";

            /** @brief 창고 레코드를 읽습니다. 없으면 확장 0 · 버전 `kAbsentVersion` 입니다. 읽지 못하거나 깨졌으면 false 입니다. */
            [[nodiscard]] static bool readStashRecord( IServiceStoreConnection& connection, uint64 accountID, EconomyStashRecord& outRecord, uint64& outVersion )
            {
                const ServiceStoreResult read = EconomyStoreLogic::getStashTable().read( connection, ServiceKeyUtil::makeHex64( accountID ), outRecord, &outVersion );
                return ServiceStoreResultInfo::isReadAnswered( read );
            }

            /** @brief 응답에 창고 전체와 칸 수를 채웁니다. */
            static EconomyServiceResult fillStash( IServiceStoreConnection& connection, const EconomyStashSettings& policy, uint64 accountID, EconomyStashReply& outReply )
            {
                EconomyStashRecord record;
                uint64             version = ServiceRecord::kAbsentVersion;
                if ( readStashRecord( connection, accountID, record, version ) == false )
                    return EconomyServiceResult::fail( OnlineError::kUnavailable );
                outReply._expansionCount = record._expansionCount;
                outReply._slotCount      = policy.computeSlotCount( record._expansionCount );
                outReply._listStash.clear();
                if ( LedgerStore::listBalances( connection, EconomyStoreLogic::makeStashHolder( accountID ), outReply._listStash ) != ServiceStoreResult::Ok )
                    return EconomyServiceResult::fail( OnlineError::kUnavailable );
                return EconomyServiceResult{ EconomyResult::Ok };
            }

            /** @brief 지난 결과(@p replayed)가 성공이면 지금의 창고를 함께 담습니다. */
            static EconomyServiceResult finishStashReplay( IServiceStoreConnection& connection, const EconomyStashSettings& policy, uint64 accountID,
                                                           const EconomyServiceResult& replayed, EconomyStashReply& outReply )
            {
                if ( replayed != EconomyResult::Ok )
                    return finish( outReply, replayed );
                return finish( outReply, fillStash( connection, policy, accountID, outReply ) );
            }

            /** @brief 창고 분개를 레코드 버전 조건(@p inoutTransaction)과 함께 커밋합니다. 그사이 바뀌었으면 비어 있어 다시 읽는다. */
            [[nodiscard]] static optional<EconomyServiceResult> commitStash( ServiceCommitAttempt& attempt, ServiceTransaction& inoutTransaction, const LedgerTransferRequest& request,
                                                                             const EconomyStashSettings& policy, uint64 accountID, EconomyStashReply& outReply )
            {
                LedgerTransferResult           serviceResult;
                optional<EconomyServiceResult> committed = EconomyStoreLogic::stageAndCommit( attempt, inoutTransaction, request, serviceResult );
                if ( committed.has_value() == false || *committed != EconomyResult::Ok )
                    return committed;
                EconomyStoreLogic::collectAccountBalances( serviceResult, accountID, outReply._listBalance );
                outReply._bReplayed = serviceResult._bReplayed;
                return fillStash( attempt, policy, accountID, outReply );
            }
        };
    } // namespace

    bool EconomyLedgerPolicy::needsInstance( string_view assetID ) const
    {
        const optional<LedgerAssetID> parsed     = LedgerAssetID::tryParse( assetID );
        const bool                    bItemStack = parsed.has_value() && parsed->getType() == LedgerAssetType::Item;
        if ( _pItemCatalog == nullptr || bItemStack == false )
            return false;
        // 자산 id 는 요청에서 올 수 있다. 카탈로그의 이름은 모두 이름 표에 있으므로 없는 글은 없는 아이템이다
        const ItemDef* const pDef = _pItemCatalog->find( hashed_string::findInterned( parsed->getName() ) );
        return pDef != nullptr && pDef->hasInstanceData();
    }

    optional<LedgerItem> EconomyLedgerPolicy::issueItem( string_view assetID, const uint64 seed ) const
    {
        if ( needsInstance( assetID ) == false )
            return nullopt;
        const LedgerAssetID           definition = LedgerAssetID::parseOrEmpty( assetID ); // 위에서 아이템 정의로 읽힌 글이다
        const ItemDef&                def        = *_pItemCatalog->find( hashed_string( definition.getName() ) );
        const optional<LedgerAssetID> instanceID = LedgerAssetID::makeItemInstance( definition.getName(), seed );
        if ( instanceID.has_value() == false )
            return nullopt;
        DeterministicRandom32 random{ DeterministicRandom32::deriveSeed( static_cast<uint32>( seed ), static_cast<uint32>( seed >> 32 ) ) };
        vector<RolledOption>  listRoll;
        ItemOptionDef::reroll( def._listChoice, def._optionCount, 0, random, listRoll );
        LedgerItem item{ *instanceID, {} };
        item._state._bBound       = def._bBound ? SW_TRUE : SW_FALSE;
        item._state._durability   = def._maxDurability;
        item._state._transferLeft = def._transferLimit;
        for ( const RolledOption& option : listRoll )
        {
            item._state._listRoll.push_back( LedgerItemOption{ string( option._id.c_str() ), option._value } );
        }
        return item;
    }

    const ServiceRecordTable<EconomyPurchaseCountRecord>& EconomyStoreLogic::getPurchaseCountTable()
    {
        static const ServiceRecordTable<EconomyPurchaseCountRecord> s_table{ "econ_purchase" };
        return s_table;
    }

    void EconomyStoreLogic::collectAccountBalances( const LedgerTransferResult& serviceResult, uint64 accountID, vector<LedgerBalance>& outListBalance )
    {
        const LedgerHolder account = LedgerHolder::makeAccount( accountID );
        for ( const LedgerTransferResult::HolderBalance& holderBalance : serviceResult._listHolderBalance )
        {
            if ( holderBalance._holder == account )
                outListBalance.push_back( holderBalance._balance );
        }
    }

    optional<EconomyServiceResult> EconomyStoreLogic::stageAndCommit( ServiceCommitAttempt& attempt, ServiceTransaction& inoutTransaction, const LedgerTransferRequest& request,
                                                                      LedgerTransferResult& outLedger )
    {
        const LedgerResult staged = LedgerStore::stageTransfer( attempt, request, inoutTransaction, outLedger );
        if ( staged != LedgerResult::Ok )
            return LedgerStore::toRequestResult<EconomyResult>( staged );
        if ( outLedger._bReplayed == SW_TRUE )
            return EconomyServiceResult{ EconomyResult::Ok };
        const LedgerResult committed = LedgerStore::commitTransfer( attempt, inoutTransaction, request, outLedger );
        if ( committed == LedgerResult::Conflict )
            return nullopt;
        if ( committed != LedgerResult::Ok )
            return LedgerStore::toRequestResult<EconomyResult>( committed );
        return EconomyServiceResult{ EconomyResult::Ok };
    }

    EconomyServiceResult EconomyStoreLogic::purchase( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const OfferCatalog& offers,
                                                      const PurchaseInput& input, EconomyPurchaseReply& outReply )
    {
        outReply = EconomyPurchaseReply{};
        if ( input._accountID == 0 || LedgerJournalKey::isValid( input._journalKey ) == false )
            return EconomyStoreLogicInternal::finish( outReply, EconomyServiceResult::fail( OnlineError::kInvalidRequest ) );
        // 재시도는 상품 · 판매 기간 · 잔액 · 한도 판정보다 먼저 지난 결과를 확인한다. 응답을 잃은 사이 판매 기간이 끝났거나 카탈로그가 바뀌어 상품이 빠져도
        // 이미 결제한 구매는 Ok 다. 가상 화폐 분개 항목은 지금 잔액으로 짜므로 다시 짜면 처음과 다를 수 있다.
        if ( const optional<EconomyServiceResult> replayed = findReplay( connection, EconomyStoreLogicInternal::makePurchaseRequest( currencies, input, input._offerID ), input._accountID, outReply ) )
            return EconomyStoreLogicInternal::finish( outReply, *replayed );

        const OfferDef* pOffer = offers.findOffer( input._offerID );
        if ( pOffer == nullptr )
            return EconomyStoreLogicInternal::finish( outReply, EconomyResult::UnknownOffer );
        if ( pOffer->isRealMoney() )
            return EconomyStoreLogicInternal::finish( outReply, EconomyResult::NotPurchasable );
        if ( input._count < 1 || pOffer->_maxCountPerPurchase < input._count )
            return EconomyStoreLogicInternal::finish( outReply, EconomyServiceResult::fail( OnlineError::kInvalidRequest ) );
        if ( pOffer->isOnSale( input._now ) == false )
            return EconomyStoreLogicInternal::finish( outReply, EconomyResult::NotOnSale );
        return EconomyStoreLogicInternal::finish( outReply, ServiceCommitRunner::run<EconomyServiceResult>( connection, "Economy.Purchase", [&]( ServiceCommitAttempt& attempt ) -> optional<EconomyServiceResult>
        {
            LedgerTransferRequest request{ currencies.getLedgerPolicy() };
            if ( const optional<EconomyServiceResult> early = EconomyStoreLogicInternal::preparePurchaseRequest( attempt, currencies, *pOffer, input, outReply, request ) )
                return EconomyStoreLogicInternal::finish( outReply, *early );
            // 난수는 커밋 재시도 바깥에서 뽑은 값이라 충돌 재시도가 같은 개체를 짠다. 같은 멱등 키의 다음 요청은 저장된 분개로 재생한다(`findReplay`).
            const EconomyLedgerPolicy issuer{ currencies.getLedgerPolicy(), input._pItemCatalog };
            const bool                bIssued = request.issueInstances( issuer, input._randomRoll );
            const bool                bSeeded = request._listMintItem.empty() || input._bRandomReady == SW_TRUE;
            if ( bIssued == false || bSeeded == false )
                return EconomyStoreLogicInternal::finish( outReply, EconomyServiceResult::fail( OnlineError::kUnavailable ) );

            ServiceTransaction   transaction;
            LedgerTransferResult serviceResult;
            const LedgerResult   staged = LedgerStore::stageTransfer( attempt, request, transaction, serviceResult );
            if ( staged != LedgerResult::Ok )
            {
                // 동시에 온 같은 멱등 키의 확률 구매는 굴림이 달라 내용이 다르다 — 저장된 분개로 재생한다
                if ( staged == LedgerResult::InsufficientFunds || staged == LedgerResult::JournalKeyReused )
                {
                    if ( const optional<EconomyServiceResult> replayed = findReplay( attempt, request, input._accountID, outReply ) )
                        return EconomyStoreLogicInternal::finish( outReply, *replayed );
                }
                return EconomyStoreLogicInternal::finish( outReply, LedgerStore::toRequestResult<EconomyResult>( staged ) );
            }
            if ( serviceResult._bReplayed == SW_TRUE )
            {
                collectAccountBalances( serviceResult, input._accountID, outReply._listBalance );
                outReply._bReplayed = SW_TRUE;
                return EconomyStoreLogicInternal::finish( outReply, EconomyResult::Ok );
            }
            if ( const optional<EconomyServiceResult> early = EconomyStoreLogicInternal::stageAccountLimit( attempt, *pOffer, input, transaction ) )
                return EconomyStoreLogicInternal::finish( outReply, *early );
            const LedgerResult committed = LedgerStore::commitTransfer( attempt, transaction, request, serviceResult );
            if ( committed == LedgerResult::Conflict )
                return nullopt; // 잔액이나 구매 수가 그사이 바뀌었으므로 다시 읽어 다시 짠다
            if ( committed == LedgerResult::JournalKeyReused )
            {
                if ( const optional<EconomyServiceResult> replayed = findReplay( attempt, request, input._accountID, outReply ) )
                    return EconomyStoreLogicInternal::finish( outReply, *replayed );
            }
            if ( committed != LedgerResult::Ok )
                return LedgerStore::toRequestResult<EconomyResult>( committed );
            collectAccountBalances( serviceResult, input._accountID, outReply._listBalance );
            outReply._bReplayed = serviceResult._bReplayed;
            return EconomyServiceResult{ EconomyResult::Ok };
        } ) );
    }

    const ServiceRecordTable<EconomyPurchaseCountRecord>& EconomyStoreLogic::getPaidTable()
    {
        static const ServiceRecordTable<EconomyPurchaseCountRecord> s_table{ "econ_paid" };
        return s_table;
    }

    bool EconomyStoreLogic::readMonthPaid( IServiceStoreConnection& connection, uint64 accountID, UnixMilliseconds now, int64& outAmount )
    {
        outAmount = 0;
        EconomyPurchaseCountRecord record;
        const ServiceStoreResult   read = getPaidTable().read( connection, ServiceKeyUtil::makeHex64( accountID ), record );
        if ( ServiceStoreResultInfo::isReadAnswered( read ) == false )
            return false;
        if ( read == ServiceStoreResult::Ok && record._periodIndex == OfferDef::computeMonthIndex( now ) )
            outAmount = record._count;
        return true;
    }

    bool EconomyStoreLogic::readPurchaseUse( IServiceStoreConnection& connection, const OfferCatalog& offers, uint64 accountID, UnixMilliseconds now, vector<EconomyPurchaseUse>& outListUse )
    {
        outListUse.clear();
        for ( const OfferDef& offer : offers.getOffers() )
        {
            if ( offer._limitPerAccount <= 0 )
                continue;
            EconomyPurchaseCountRecord record;
            const ServiceStoreResult   read = getPurchaseCountTable().read( connection, EconomyPurchaseCountKey{ accountID, offer._id }.view(), record );
            if ( ServiceStoreResultInfo::isReadAnswered( read ) == false )
                return false;
            const bool bCurrent = read == ServiceStoreResult::Ok && record._periodIndex == offer.computeLimitPeriodIndex( now ) && record._count > 0;
            if ( bCurrent )
                outListUse.push_back( EconomyPurchaseUse{ offer._id, record._count } );
        }
        return true;
    }

    EconomyServiceResult EconomyStoreLogic::refundPurchase( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const OfferCatalog& offers,
                                                            const RefundInput& input, EconomyPurchaseReply& outReply )
    {
        using Internal = EconomyStoreLogicInternal;
        outReply       = EconomyPurchaseReply{};
        StringBuilder<constant::buffer::kMax128> ownPrefix;
        ownPrefix.appendFormat( "%#/", LedgerJournalKey::makeAccountScope( input._accountID ) );
        string     refundKey;
        const bool bOwnKey = input._accountID != 0 && StringUtil::startsWith( input._purchaseKey, ownPrefix.view() );
        if ( bOwnKey == false || LedgerJournalKey::tryMakeFromToken( "shop.refund", input._purchaseKey, refundKey ) == false )
            return Internal::finish( outReply, EconomyServiceResult::fail( OnlineError::kInvalidRequest ) );
        LedgerJournalEntry       purchased;
        const ServiceStoreResult found = LedgerStore::findJournal( connection, input._purchaseKey, purchased );
        if ( found != ServiceStoreResult::Ok && found != ServiceStoreResult::NotFound )
            return Internal::finish( outReply, EconomyServiceResult::fail( OnlineError::kUnavailable ) );
        if ( found != ServiceStoreResult::Ok || purchased._reason != "shop.buy" )
            return Internal::finish( outReply, EconomyResult::NotRefundable );

        LedgerTransferRequest probe{ currencies.getLedgerPolicy() };
        probe._journalKey = refundKey;
        probe._reason     = "shop.refund";
        probe._memo       = purchased._memo;
        // 재생은 상품 · 기한 판정보다 먼저다(응답을 잃은 사이 기한이 지나도 이미 환불한 것은 Ok)
        if ( const optional<EconomyServiceResult> replayed = findReplay( connection, probe, input._accountID, outReply ) )
            return Internal::finish( outReply, *replayed );
        const OfferDef* pOffer = offers.findOffer( purchased._memo );
        if ( pOffer == nullptr || pOffer->_refundDays <= 0 )
            return Internal::finish( outReply, EconomyResult::NotRefundable );
        if ( pOffer->isRandom() || pOffer->_listGrant.empty() )
            return Internal::finish( outReply, EconomyResult::NotRefundable );
        if ( input._now - purchased._time > Duration::fromDays( pOffer->_refundDays ) )
            return Internal::finish( outReply, EconomyResult::RefundExpired );

        const LedgerHolder account = LedgerHolder::makeAccount( input._accountID );
        int64              granted = 0; ///< 첫 지급 자산을 받은 양 — 산 수를 되돌린다
        for ( const LedgerPosting& posting : purchased._listPosting )
        {
            if ( posting._to == account && posting._assetID.getDefinitionID() == pOffer->_listGrant[0]._assetID )
                granted += posting._amount;
        }
        const int64 boughtCount = granted / pOffer->_listGrant[0]._amount;
        return Internal::finish( outReply, ServiceCommitRunner::run<EconomyServiceResult>( connection, "Economy.Refund", [&]( ServiceCommitAttempt& attempt ) -> optional<EconomyServiceResult>
        {
            // 동시에 온 같은 환불이 먼저 끝났으면 개체가 이미 없다 — 쓴 장비로 보기 전에 재생을 확인한다
            if ( const optional<EconomyServiceResult> replayed = findReplay( attempt, probe, input._accountID, outReply ) )
                return replayed;
            LedgerTransferRequest request = probe;
            request.setPlayerInstigator( input._accountID, input._now );
            for ( const LedgerPosting& posting : purchased._listPosting )
            {
                bool bUnused = true;
                if ( posting._assetID.getType() == LedgerAssetType::ItemInstance && Internal::readIsUnused( attempt, account, posting._assetID, bUnused ) == false )
                    return EconomyServiceResult::fail( OnlineError::kUnavailable );
                if ( bUnused == false )
                    return EconomyServiceResult{ EconomyResult::ItemUsed };
                request.addPosting( Internal::toRefundHolder( posting._to ), Internal::toRefundHolder( posting._from ), posting._assetID, posting._amount );
            }
            ServiceTransaction   transaction;
            LedgerTransferResult serviceResult;
            const LedgerResult   staged = LedgerStore::stageTransfer( attempt, request, transaction, serviceResult );
            if ( staged != LedgerResult::Ok )
                return LedgerStore::toRequestResult<EconomyResult>( staged );
            if ( serviceResult._bReplayed == SW_FALSE && pOffer->_limitPerAccount > 0 )
            {
                const EconomyPurchaseCountKey countKey{ input._accountID, pOffer->_id };
                EconomyPurchaseCountRecord    count;
                uint64                        version = ServiceRecord::kAbsentVersion;
                const ServiceStoreResult      read    = getPurchaseCountTable().read( attempt, countKey.view(), count, &version );
                if ( ServiceStoreResultInfo::isReadAnswered( read ) == false )
                    return EconomyServiceResult::fail( OnlineError::kUnavailable );
                const int64 period      = pOffer->computeLimitPeriodIndex( input._now );
                const bool  bSamePeriod = count._periodIndex == period && period == pOffer->computeLimitPeriodIndex( purchased._time );
                if ( read == ServiceStoreResult::Ok && bSamePeriod )
                {
                    count._count = MathUtil::max( count._count - boughtCount, int64{ 0 } );
                    transaction.put( getPurchaseCountTable(), countKey.view(), count, version );
                }
            }
            if ( serviceResult._bReplayed == SW_FALSE )
            {
                const LedgerResult committed = LedgerStore::commitTransfer( attempt, transaction, request, serviceResult );
                if ( committed == LedgerResult::Conflict )
                    return nullopt;
                if ( committed != LedgerResult::Ok )
                    return LedgerStore::toRequestResult<EconomyResult>( committed );
            }
            collectAccountBalances( serviceResult, input._accountID, outReply._listBalance );
            outReply._bReplayed = serviceResult._bReplayed;
            return EconomyServiceResult{ EconomyResult::Ok };
        } ) );
    }

    EconomyServiceResult EconomyStoreLogic::giftPurchase( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const OfferCatalog& offers,
                                                          const GiftInput& input, EconomyPurchaseReply& outReply )
    {
        using Internal = EconomyStoreLogicInternal;
        outReply       = EconomyPurchaseReply{};
        if ( input._accountID == 0 || LedgerJournalKey::isValid( input._journalKey ) == false )
            return Internal::finish( outReply, EconomyServiceResult::fail( OnlineError::kInvalidRequest ) );
        LedgerTransferRequest probe{ currencies.getLedgerPolicy() };
        probe._journalKey = input._journalKey;
        probe._reason     = "shop.gift";
        probe._memo       = input._offerID;
        if ( const optional<EconomyServiceResult> replayed = findReplay( connection, probe, input._accountID, outReply ) )
            return Internal::finish( outReply, *replayed );
        const OfferDef* pOffer = offers.findOffer( input._offerID );
        if ( pOffer == nullptr )
            return Internal::finish( outReply, EconomyResult::UnknownOffer );
        if ( pOffer->_bGiftable == false || input._recipientID == input._accountID )
            return Internal::finish( outReply, EconomyResult::NotGiftable );
        if ( input._count < 1 || pOffer->_maxCountPerPurchase < input._count )
            return Internal::finish( outReply, EconomyServiceResult::fail( OnlineError::kInvalidRequest ) );
        if ( pOffer->isOnSale( input._now ) == false )
            return Internal::finish( outReply, EconomyResult::NotOnSale );
        if ( input._recipientID == kInvalidAccountID )
            return Internal::finish( outReply, EconomyResult::RecipientNotFound ); // 아래 차단과 같은 차례(상품 판정 뒤 · 값 계산 앞)라야 두 경우의 답이 갈리지 않는다

        const LedgerHolder account = LedgerHolder::makeAccount( input._accountID );
        const int64        count   = input._count;
        // 우편의 멱등 키는 구매 멱등 키의 16 진(분개 키의 꼬리)이라 재시도가 우편을 둘 만들지 않는다
        const string tail = input._journalKey.substr( input._journalKey.find( '/' ) + 1 );
        return Internal::finish( outReply, ServiceCommitRunner::run<EconomyServiceResult>( connection, "Economy.Gift", [&]( ServiceCommitAttempt& attempt ) -> optional<EconomyServiceResult>
        {
            // 어느 쪽이 막았든 없는 이름과 같은 답이다. 잔액 · 한도보다 먼저 봐야 그 답으로 막음을 알아내지 못한다.
            const AccountContact contact = IAccountBlockList::readContact( attempt, input._pBlockList, input._accountID, input._recipientID );
            if ( contact.isUnknown() )
                return EconomyServiceResult::fail( OnlineError::kUnavailable );
            if ( contact.isAllowed() == false )
                return EconomyServiceResult{ EconomyResult::RecipientNotFound };
            LedgerTransferRequest request = probe;
            request.setPlayerInstigator( input._accountID, input._now );
            StringBuilder<constant::buffer::kMax128> mailID;
            mailID.appendFormat( "gift.%#", tail );
            ServiceMailMessage mail = ServiceMailStore::makeMintMessage( input._recipientID, mailID.toString(), input._now );
            mail._titleKey          = "Shop.GiftMailTitle";
            mail._instigatorID      = input._accountID;
            mail._instigatorType    = LedgerInstigatorType::Player;
            for ( const LedgerAssetAmount& price : pOffer->_listPrice )
            {
                if ( price._amount > LedgerConstant::kMaxAmount / count )
                    return EconomyServiceResult::fail( OnlineError::kInvalidRequest );
                const EconomyServiceResult priced = Internal::appendPriceLegs( attempt, currencies, price, price._amount * count, account, request );
                if ( priced != EconomyResult::Ok )
                    return priced;
            }
            for ( const LedgerAssetAmount& grant : pOffer->_listGrant )
            {
                if ( grant._amount > LedgerConstant::kMaxAmount / count )
                    return EconomyServiceResult::fail( OnlineError::kInvalidRequest );
                mail._listAttachment.push_back( LedgerAssetAmount{ grant._assetID, grant._amount * count } );
            }
            ServiceTransaction   transaction;
            LedgerTransferResult serviceResult;
            const LedgerResult   staged = LedgerStore::stageTransfer( attempt, request, transaction, serviceResult );
            if ( staged != LedgerResult::Ok )
                return LedgerStore::toRequestResult<EconomyResult>( staged );
            if ( serviceResult._bReplayed == SW_FALSE )
            {
                PurchaseInput limitInput;
                limitInput._offerID   = pOffer->_id;
                limitInput._accountID = input._accountID;
                limitInput._now       = input._now;
                limitInput._count     = input._count;
                if ( const optional<EconomyServiceResult> early = Internal::stageAccountLimit( attempt, *pOffer, limitInput, transaction ) )
                    return *early;
                string             mailKey;
                bool               bReplayedMail = false;
                const LedgerResult sent          = ServiceMailStore::stagePlayerSend( attempt, contact, mail, transaction, mailKey, bReplayedMail );
                if ( sent != LedgerResult::Ok )
                    return LedgerStore::toRequestResult<EconomyResult>( sent );
                const LedgerResult committed = LedgerStore::commitTransfer( attempt, transaction, request, serviceResult );
                if ( committed == LedgerResult::Conflict )
                    return nullopt;
                if ( committed != LedgerResult::Ok )
                    return LedgerStore::toRequestResult<EconomyResult>( committed );
            }
            collectAccountBalances( serviceResult, input._accountID, outReply._listBalance );
            outReply._bReplayed = serviceResult._bReplayed;
            return EconomyServiceResult{ EconomyResult::Ok };
        } ) );
    }

    const ServiceRecordTable<EconomyStashRecord>& EconomyStoreLogic::getStashTable()
    {
        static const ServiceRecordTable<EconomyStashRecord> s_table{ "econ_stash" };
        return s_table;
    }

    LedgerHolder EconomyStoreLogic::makeStashHolder( uint64 accountID )
    {
        return LedgerHolder::makeEscrow( EconomyStoreLogicInternal::kStashDomain, ServiceKeyUtil::makeHex64( accountID ) );
    }

    EconomyServiceResult EconomyStoreLogic::readStash( IServiceStoreConnection& connection, const EconomyStashSettings& policy, uint64 accountID, EconomyStashReply& outReply )
    {
        outReply = EconomyStashReply{};
        if ( accountID == 0 )
            return EconomyStoreLogicInternal::finish( outReply, EconomyServiceResult::fail( OnlineError::kInvalidRequest ) );
        return EconomyStoreLogicInternal::finish( outReply, EconomyStoreLogicInternal::fillStash( connection, policy, accountID, outReply ) );
    }

    EconomyServiceResult EconomyStoreLogic::moveStash( IServiceStoreConnection& connection, const ILedgerPolicy& ledgerPolicy, const EconomyStashSettings& policy,
                                                       const StashMoveInput& input, EconomyStashReply& outReply )
    {
        outReply                = EconomyStashReply{};
        const bool bValidOwner  = input._accountID != 0 && LedgerJournalKey::isValid( input._journalKey );
        const bool bValidAmount = input._assetID.isValidAmount( input._amount );
        if ( bValidOwner == false || bValidAmount == false )
            return EconomyStoreLogicInternal::finish( outReply, EconomyServiceResult::fail( OnlineError::kInvalidRequest ) );
        const bool                               bDeposit = input._bDeposit == SW_TRUE;
        StringBuilder<constant::buffer::kMax256> memo;
        memo.appendFormat( "%#:%#", input._assetID.getText(), input._amount );

        LedgerTransferRequest probe{ ledgerPolicy };
        probe._journalKey    = input._journalKey;
        probe._reason        = bDeposit ? "stash.deposit" : "stash.withdraw";
        probe._memo          = memo.toString();
        probe._bOwnerStorage = input._bDeposit; // 귀속 장비도 본인 창고에는 맡긴다
        // 재시도는 칸 · 잔액 판정보다 먼저 지난 결과를 확인한다(첫 시도가 창고를 채웠을 수 있다)
        if ( const optional<EconomyServiceResult> replayed = findReplay( connection, probe, input._accountID, outReply ) )
            return EconomyStoreLogicInternal::finishStashReplay( connection, policy, input._accountID, *replayed, outReply );
        if ( bDeposit && ledgerPolicy.isTransferable( input._assetID.getText() ) == false )
            return EconomyStoreLogicInternal::finish( outReply, EconomyResult::NotTransferable );

        const LedgerHolder account = LedgerHolder::makeAccount( input._accountID );
        const LedgerHolder stash   = makeStashHolder( input._accountID );
        return EconomyStoreLogicInternal::finish( outReply, ServiceCommitRunner::run<EconomyServiceResult>( connection, "Economy.StashMove", [&]( ServiceCommitAttempt& attempt ) -> optional<EconomyServiceResult>
        {
            EconomyStashRecord record;
            uint64             version = ServiceRecord::kAbsentVersion;
            if ( EconomyStoreLogicInternal::readStashRecord( attempt, input._accountID, record, version ) == false )
                return EconomyServiceResult::fail( OnlineError::kUnavailable );
            if ( bDeposit )
            {
                vector<LedgerBalance> listStored;
                if ( LedgerStore::listBalances( attempt, stash, listStored ) != ServiceStoreResult::Ok )
                    return EconomyServiceResult::fail( OnlineError::kUnavailable );
                if ( LedgerStore::hasRoomForAsset( listStored, input._assetID, policy.computeSlotCount( record._expansionCount ) ) == false )
                    return EconomyServiceResult{ EconomyResult::StashFull };
            }
            LedgerTransferRequest request = probe;
            request.setPlayerInstigator( input._accountID, input._now );
            request.addPosting( bDeposit ? account : stash, bDeposit ? stash : account, input._assetID, input._amount );
            ServiceTransaction transaction;
            transaction.put( getStashTable(), ServiceKeyUtil::makeHex64( input._accountID ), record, version );
            return EconomyStoreLogicInternal::commitStash( attempt, transaction, request, policy, input._accountID, outReply );
        } ) );
    }

    EconomyServiceResult EconomyStoreLogic::expandStash( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const EconomyStashSettings& policy,
                                                         const StashExpandInput& input, EconomyStashReply& outReply )
    {
        outReply = EconomyStashReply{};
        if ( input._accountID == 0 || LedgerJournalKey::isValid( input._journalKey ) == false )
            return EconomyStoreLogicInternal::finish( outReply, EconomyServiceResult::fail( OnlineError::kInvalidRequest ) );

        LedgerTransferRequest probe{ currencies.getLedgerPolicy() };
        probe._journalKey = input._journalKey;
        probe._reason     = "stash.expand";
        if ( const optional<EconomyServiceResult> replayed = findReplay( connection, probe, input._accountID, outReply ) )
            return EconomyStoreLogicInternal::finishStashReplay( connection, policy, input._accountID, *replayed, outReply );

        const optional<LedgerAssetID> currency = LedgerAssetID::tryParse( policy._expansionCurrency );
        if ( currency.has_value() == false )
            return EconomyStoreLogicInternal::finish( outReply, EconomyServiceResult::fail( OnlineError::kInvalidRequest ) );
        const LedgerAssetAmount price{ *currency, policy._expansionPrice };
        const LedgerHolder      account = LedgerHolder::makeAccount( input._accountID );
        return EconomyStoreLogicInternal::finish( outReply, ServiceCommitRunner::run<EconomyServiceResult>( connection, "Economy.StashExpand", [&]( ServiceCommitAttempt& attempt ) -> optional<EconomyServiceResult>
        {
            EconomyStashRecord record;
            uint64             version = ServiceRecord::kAbsentVersion;
            if ( EconomyStoreLogicInternal::readStashRecord( attempt, input._accountID, record, version ) == false )
                return EconomyServiceResult::fail( OnlineError::kUnavailable );
            if ( record._expansionCount >= policy._maxExpansionCount )
                return EconomyServiceResult{ EconomyResult::ExpansionLimit };
            LedgerTransferRequest request = probe;
            request.setPlayerInstigator( input._accountID, input._now );
            const EconomyServiceResult priced = EconomyStoreLogicInternal::appendPriceLegs( attempt, currencies, price, price._amount, account, request );
            if ( priced != EconomyResult::Ok )
                return priced;
            ++record._expansionCount;
            ServiceTransaction transaction;
            transaction.put( getStashTable(), ServiceKeyUtil::makeHex64( input._accountID ), record, version );
            return EconomyStoreLogicInternal::commitStash( attempt, transaction, request, policy, input._accountID, outReply );
        } ) );
    }

    EconomyServiceResult EconomyStoreLogic::redeemReceipt( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const OfferCatalog& offers,
                                                           const RedeemInput& input, EconomyRedeemReply& outReply )
    {
        outReply                               = EconomyRedeemReply{};
        const ReceiptValidationResult& receipt = input._receipt;
        outReply._productID                    = receipt._listItem.empty() ? string{} : receipt._listItem.front()._productID;
        switch ( receipt._status )
        {
            case ReceiptStatus::Valid:
                break;
            case ReceiptStatus::Invalid:
                return EconomyStoreLogicInternal::finish( outReply, EconomyResult::ReceiptInvalid );
            case ReceiptStatus::Refunded:
                return EconomyStoreLogicInternal::finish( outReply, EconomyResult::ReceiptRefunded );
            case ReceiptStatus::Retry:
                return EconomyStoreLogicInternal::finish( outReply, EconomyResult::ReceiptPending );
            case ReceiptStatus::Count:
                return EconomyStoreLogicInternal::finish( outReply, EconomyResult::ReceiptInvalid );
        }
        if ( receipt._bSandbox == SW_TRUE && input._bAcceptSandbox == SW_FALSE )
            return EconomyStoreLogicInternal::finish( outReply, EconomyResult::ReceiptInvalid );
        if ( input._accountID == 0 )
            return EconomyStoreLogicInternal::finish( outReply, EconomyServiceResult::fail( OnlineError::kInvalidRequest ) );
        const EconomyServiceResult buyer = EconomyStoreLogicInternal::compareBuyer( connection, input );
        if ( buyer != EconomyResult::Ok )
            return EconomyStoreLogicInternal::finish( outReply, buyer );

        const EconomyLedgerPolicy issuer{ currencies.getLedgerPolicy(), input._pItemCatalog };
        LedgerTransferRequest     request{ issuer };
        if ( EconomyStoreLogicInternal::tryMakeRedeemKey( receipt._storeName, receipt._transactionID, request._journalKey ) == false )
            return EconomyStoreLogicInternal::finish( outReply, EconomyResult::ReceiptInvalid );
        request._reason = "iap.redeem";
        request.setPlayerInstigator( input._accountID, input._now );
        LedgerTransferResult       serviceResult;
        const EconomyServiceResult result = EconomyStoreLogicInternal::grantReceipt( connection, offers, request, issuer, input, serviceResult );
        if ( result != EconomyResult::Ok )
            return EconomyStoreLogicInternal::finish( outReply, result );
        collectAccountBalances( serviceResult, input._accountID, outReply._listBalance );
        outReply._bReplayed = serviceResult._bReplayed;
        return EconomyStoreLogicInternal::finish( outReply, EconomyResult::Ok );
    }

    const ServiceRecordTable<EconomyReceiptRecord>& EconomyStoreLogic::getReceiptTable()
    {
        static const ServiceRecordTable<EconomyReceiptRecord> s_table{ "econ_receipt" };
        return s_table;
    }

    const ServiceRecordTable<EconomyDeliveryRecord>& EconomyStoreLogic::getDeliveryTable()
    {
        static const ServiceRecordTable<EconomyDeliveryRecord> s_table{ "econ_delivery" };
        return s_table;
    }

    bool EconomyStoreLogic::tryMakeDeliveryTask( const ReceiptValidationResult& receipt, ReceiptDeliveryTask& outTask )
    {
        if ( receipt._deliveryKey.empty() || EconomyStoreLogicInternal::tryMakeRedeemKey( receipt._storeName, receipt._transactionID, outTask._recordKey ) == false )
            return false;
        outTask._storeName   = receipt._storeName;
        outTask._deliveryKey = receipt._deliveryKey;
        outTask._deadline    = receipt._deliveryDeadline;
        return true;
    }

    ServiceStoreResult EconomyStoreLogic::listDeliveries( IServiceStoreConnection& connection, string_view afterKey, int32 maxCount, ServiceScanPage<ReceiptDeliveryTask>& outPage )
    {
        outPage = ServiceScanPage<ReceiptDeliveryTask>{};
        vector<ServiceRecord>   listRecord;
        const ServiceRecordPage page = ServiceRecordReader::readPage( connection, getDeliveryTable(), "", afterKey, maxCount, SortOrder::Ascending, listRecord );
        if ( page.isOk() == false )
            return page._result;
        outPage._nextCursor                      = page._nextCursor;
        vector<ReceiptDeliveryTask>& outListTask = outPage._listItem;
        for ( const ServiceRecord& record : listRecord )
        {
            // 읽을 수 없는 레코드는 표가 오류 로그를 남긴다 — 건너뛰면 스토어가 기한 뒤 그 구매를 환불한다
            EconomyDeliveryRecord delivery;
            if ( getDeliveryTable().decode( record, delivery ) == false || delivery._storeName.empty() )
                continue;
            ReceiptDeliveryTask task;
            task._storeName   = std::move( delivery._storeName );
            task._deliveryKey = std::move( delivery._deliveryKey );
            task._deadline    = delivery._deadline;
            task._recordKey   = record._key;
            outListTask.push_back( std::move( task ) );
        }
        return ServiceStoreResult::Ok;
    }

    ServiceStoreResult EconomyStoreLogic::removeDelivery( IServiceStoreConnection& connection, string_view recordKey )
    {
        ServiceTransaction transaction;
        transaction.erase( getDeliveryTable(), recordKey );
        return ServiceCommitRunner::commitOnce( connection, transaction );
    }

    const ServiceRecordTable<EconomyRefundCursorRecord>& EconomyStoreLogic::getRefundCursorTable()
    {
        static const ServiceRecordTable<EconomyRefundCursorRecord> s_table{ "econ_refund_cursor" };
        return s_table;
    }

    ServiceStoreResult EconomyStoreLogic::readRefundCursor( IServiceStoreConnection& connection, string_view storeName, UnixMilliseconds& outLastRead )
    {
        outLastRead = UnixMilliseconds{};
        EconomyRefundCursorRecord record;
        const ServiceStoreResult  read = getRefundCursorTable().read( connection, storeName, record );
        if ( read == ServiceStoreResult::NotFound )
            return ServiceStoreResult::Ok;
        if ( read != ServiceStoreResult::Ok )
            return read == ServiceStoreResult::Corrupt ? ServiceStoreResult::Invalid : read; // 깨졌으면 그 스토어의 환불 조회는 고칠 때까지 기다린다
        if ( record._lastRead < UnixMilliseconds{} )
            return ServiceStoreResult::Invalid; // 깨진 레코드와 같다 — 음수 시각을 기준으로 환불 조회를 하지 않는다
        outLastRead = record._lastRead;
        return ServiceStoreResult::Ok;
    }

    ServiceStoreResult EconomyStoreLogic::writeRefundCursor( IServiceStoreConnection& connection, string_view storeName, UnixMilliseconds lastRead )
    {
        if ( lastRead < UnixMilliseconds{} )
            return ServiceStoreResult::Invalid;
        EconomyRefundCursorRecord record;
        record._lastRead = lastRead;
        ServiceTransaction transaction;
        transaction.put( getRefundCursorTable(), storeName, record );
        return ServiceCommitRunner::commitOnce( connection, transaction );
    }

    EconomyServiceResult EconomyStoreLogic::revokeRefund( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const ReceiptRefundNotification& notification,
                                                          EconomyRefundRecoveryMode recovery, UnixMilliseconds now, vector<LedgerBalanceChange>& outListChange )
    {
        using Internal = EconomyStoreLogicInternal;
        outListChange.clear();
        if ( recovery >= EconomyRefundRecoveryMode::Count )
            return EconomyServiceResult::fail( OnlineError::kInvalidRequest ); // 서비스가 기동 때 거절한다 — 바로 부른 쪽의 실수이므로 회수하지 않는다
        string redeemKey;
        if ( notification.isValid() == false || Internal::tryMakeRedeemKey( notification._storeName, notification._transactionID, redeemKey ) == false )
            return EconomyServiceResult::fail( OnlineError::kInvalidRequest );
        return ServiceCommitRunner::run<EconomyServiceResult>( connection, "Economy.RevokeRefund", [&]( ServiceCommitAttempt& attempt ) -> optional<EconomyServiceResult>
        {
            Internal::ReceiptRecord mark;
            if ( Internal::readReceipt( attempt, redeemKey, mark ) != ServiceStoreResult::Ok )
                return EconomyServiceResult::fail( OnlineError::kUnavailable );
            EconomyReceiptRecord next    = std::move( mark._value ); // 이 시도의 읽기 값이다(버전만 뒤에서 쓴다)
            const bool           bUnits  = notification._extent == ReceiptRefundExtent::Units;
            const bool           bMarked = bUnits && Internal::hasRefundMark( next, notification._refundID );
            if ( Internal::isRefunded( next._state ) || bMarked )
                return EconomyResult::AlreadyRefunded; // 이미 회수했거나, 청약철회로 돌려받았거나, 이 부분 환불을 처리했다
            if ( bUnits && next._listRefund.size() >= static_cast<size_t>( EconomyReceiptRecord::kMaxRefundCount ) )
            {
                SW_LOG_ERROR_ID( "EconomyStoreLogic.TooManyPartialRefunds", "The receipt '%#' has %# partial refunds already - this one is not revoked, handle it by hand", redeemKey, next._listRefund.size() );
                return EconomyServiceResult::fail( OnlineError::kInvalidRequest );
            }
            if ( bUnits )
                next._listRefund.push_back( EconomyReceiptRefundMark{ notification._refundID } );
            ServiceTransaction transaction;
            if ( next._state == Internal::ReceiptState::None || next._state == Internal::ReceiptState::PartialRefundFirst )
            {
                // 지급 전에 환불이 왔다. 상태(부분 환불이면 돌려준 수)만 남겨 뒤에 온 지급을 막거나 그 수를 빼게 한다. 지급도 이 레코드를 읽은 버전으로 쓰므로 먼저 커밋한 쪽이 이기고 다른 쪽은 다시 읽는다
                if ( bUnits == false )
                {
                    next = Internal::makeReceipt( Internal::ReceiptState::RefundedFirst );
                }
                else
                {
                    next._state                   = Internal::ReceiptState::PartialRefundFirst;
                    EconomyReceiptLine* pLine     = Internal::findLine( next, notification._productID );
                    const bool          bSameLine = pLine != nullptr && pLine->_productID == notification._productID;
                    if ( bSameLine == false && next._listLine.size() >= static_cast<size_t>( EconomyReceiptRecord::kMaxLineCount ) )
                    {
                        SW_LOG_ERROR_ID( "EconomyStoreLogic.TooManyPartialRefunds", "The receipt '%#' has refunds of %# products before its grant - this one is not recorded, handle it by hand", redeemKey, next._listLine.size() );
                        return EconomyServiceResult::fail( OnlineError::kInvalidRequest );
                    }
                    EconomyReceiptLine& line = bSameLine ? *pLine : next._listLine.emplace_back();
                    line._productID          = notification._productID;
                    line._refundedQuantity += notification._quantity;
                }
                transaction.put( getReceiptTable(), redeemKey, next, mark._version );
                return attempt.commitAnswer( transaction, EconomyServiceResult{ EconomyResult::Ok } );
            }

            // 지급한 거래: 줄마다 거둘 수를 정한다. 남은 수보다 많이 돌려줬다는 알림도 남은 수까지만 거둔다(같은 몫을 두 번 거두지 않는다).
            vector<int64> listDelta( next._listLine.size(), 0 );
            if ( bUnits )
            {
                EconomyReceiptLine* pLine = Internal::findLine( next, notification._productID );
                if ( pLine == nullptr )
                {
                    SW_LOG_ERROR_ID( "EconomyStoreLogic.RefundUnknownLine", "A partial refund of '%#' names a product the receipt does not have - nothing is revoked, handle it by hand", redeemKey );
                    return EconomyServiceResult::fail( OnlineError::kInvalidRequest );
                }
                const int64 remaining = pLine->_quantity - pLine->_refundedQuantity;
                if ( notification._quantity > remaining )
                    SW_LOG_WARNING_ID( "EconomyStoreLogic.RefundExceedsRemaining", "A partial refund of '%#' returns %# units but only %# remain - only the remaining units are revoked", redeemKey, notification._quantity, remaining );
                listDelta[static_cast<size_t>( pLine - next._listLine.data() )] = MathUtil::min( notification._quantity, remaining );
            }
            else
            {
                for ( size_t index = 0; index < next._listLine.size(); ++index )
                {
                    listDelta[index] = next._listLine[index]._quantity - next._listLine[index]._refundedQuantity;
                }
            }
            bool bAllRefunded = true;
            for ( size_t index = 0; index < next._listLine.size(); ++index )
            {
                next._listLine[index]._refundedQuantity += listDelta[index];
                bAllRefunded = bAllRefunded && next._listLine[index]._refundedQuantity == next._listLine[index]._quantity;
            }
            next._state = bAllRefunded ? Internal::ReceiptState::Revoked : Internal::ReceiptState::Redeemed;
            transaction.put( getReceiptTable(), redeemKey, next, mark._version );
            LedgerJournalEntry       redeem;
            const ServiceStoreResult found         = LedgerStore::findJournal( attempt, redeemKey, redeem );
            const bool               bEmptyJournal = found == ServiceStoreResult::Ok && redeem._listPosting.empty();
            if ( found == ServiceStoreResult::NotFound || bEmptyJournal )
            {
                if ( found == ServiceStoreResult::NotFound )
                    SW_LOG_ERROR_ID( "EconomyStoreLogic.RefundAfterJournalSwept", "The refund of '%#' came after its grant journal was swept - nothing is revoked, only the receipt is marked refunded", redeemKey );
                return attempt.commitAnswer( transaction, EconomyServiceResult{ EconomyResult::Ok } );
            }
            if ( found != ServiceStoreResult::Ok )
                return EconomyServiceResult::fail( OnlineError::kUnavailable );
            // 분개 키: 주문 전체는 거래 id, 부분 환불은 거래 id 뒤에 처리한 순번을 붙인다(레코드 버전 조건 아래에서 순번이 하나씩만 는다).
            StringBuilder<constant::buffer::kMax128> token;
            if ( bUnits )
                token.appendFormat( "%#.%#", notification._transactionID, next._listRefund.size() );
            else
                token.appendFormat( "%#", notification._transactionID );
            LedgerTransferRequest request{ currencies.getLedgerPolicy() };
            if ( Internal::tryMakeScopedKey( kEconomyJournalScopes._refund, notification._storeName, token.view(), request._journalKey ) == false )
                return EconomyServiceResult::fail( OnlineError::kInvalidRequest );
            request._reason               = "refund.revoke";
            request._memo                 = redeem._memo;
            request._time                 = now;
            request._instigatorType       = LedgerInstigatorType::System;
            request._bAllowDebt           = recovery == EconomyRefundRecoveryMode::Debt ? SW_TRUE : SW_FALSE; // 빚은 환불 회수의 Debt 정책만 허용한다
            const LedgerHolder    account = redeem._listPosting.front()._to;                                  // 지급 분개의 다리는 모두 받은 계정으로 간다
            vector<LedgerPosting> listRevoke;
            if ( Internal::appendRevokeLegs( next, listDelta, account, listRevoke ) == false )
                return EconomyServiceResult::fail( OnlineError::kUnavailable );
            const vector<LedgerPosting> listEquipment = Internal::takeEquipmentLegs( redeem, listRevoke );
            int64                       missingCount  = 0;
            if ( Internal::appendItemRevokeLegs( attempt, account, redeem, listEquipment, request, missingCount ) == false )
                return EconomyServiceResult::fail( OnlineError::kUnavailable );
            if ( missingCount > 0 )
            {
                bool bDeleted = false;
                if ( LedgerStore::readIsAccountDeleted( attempt, account._accountID, bDeleted ) != ServiceStoreResult::Ok )
                    return EconomyServiceResult::fail( OnlineError::kUnavailable );
                if ( bDeleted )
                    missingCount = 0; // 탈퇴가 소각한 장비다 — 운영이 따로 거둘 것이 없다
            }
            for ( LedgerPosting& posting : listRevoke )
            {
                if ( recovery == EconomyRefundRecoveryMode::Unspent )
                {
                    LedgerBalance balance;
                    if ( LedgerStore::readBalance( attempt, account, posting._assetID, balance ) != ServiceStoreResult::Ok )
                        return EconomyServiceResult::fail( OnlineError::kUnavailable );
                    posting._amount = MathUtil::min( balance._amount, posting._amount ); // 남은 만큼만 — 이미 쓴 몫은 빚으로 만들지 않는다
                }
                if ( posting._amount > 0 )
                    request.addPosting( posting._from, posting._to, posting._assetID, posting._amount );
            }
            LedgerTransferResult serviceResult;
            if ( request._listPosting.empty() == false )
            {
                const LedgerResult staged = LedgerStore::stageTransfer( attempt, request, transaction, serviceResult );
                if ( staged == LedgerResult::InsufficientFunds && recovery == EconomyRefundRecoveryMode::Unspent )
                    return nullopt; // 잔액을 읽은 뒤 그사이 쓰였다 — 다시 읽어 남은 만큼으로 짠다
                if ( staged == LedgerResult::AccountDeleted )
                {
                    // 받은 계정은 탈퇴로 지워졌고 잔액은 그때 소각됐다 — 거둘 이가 없으므로 상태만 바꾼다(실패한 붙이기는 트랜잭션에 아무것도 남기지 않는다)
                    serviceResult = LedgerTransferResult{};
                }
                else if ( staged != LedgerResult::Ok )
                {
                    return LedgerStore::toRequestResult<EconomyResult>( staged );
                }
            }
            const optional<EconomyServiceResult> answer = attempt.commitAnswer( transaction, EconomyServiceResult{ EconomyResult::Ok } );
            if ( answer.has_value() && *answer == EconomyResult::Ok )
            {
                serviceResult.appendAccountChanges( outListChange );
                if ( missingCount > 0 )
                    SW_LOG_WARNING_ID( "EconomyStoreLogic.EquipmentNotRecovered", "환불된 영수증 '%#' 의 장비 %# 개는 이미 없어 거두지 못했습니다 - 운영이 따로 처리하십시오", redeemKey, missingCount );
            }
            return answer;
        } );
    }

    EconomyServiceResult EconomyStoreLogic::withdrawPurchase( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const WithdrawInput& input,
                                                              EconomyWithdrawReply& outReply )
    {
        using Internal = EconomyStoreLogicInternal;
        outReply       = EconomyWithdrawReply{};
        string redeemKey;
        if ( input._accountID == 0 || Internal::tryMakeRedeemKey( input._storeName, input._transactionID, redeemKey ) == false )
            return Internal::finish( outReply, EconomyServiceResult::fail( OnlineError::kInvalidRequest ) );
        const LedgerHolder account = LedgerHolder::makeAccount( input._accountID );
        return Internal::finish( outReply, ServiceCommitRunner::run<EconomyServiceResult>( connection, "Economy.Withdraw", [&]( ServiceCommitAttempt& attempt ) -> optional<EconomyServiceResult>
        {
            Internal::ReceiptRecord mark;
            if ( Internal::readReceipt( attempt, redeemKey, mark ) != ServiceStoreResult::Ok )
                return Internal::finish( outReply, EconomyServiceResult::fail( OnlineError::kUnavailable ) );
            if ( Internal::isRefunded( mark._value._state ) )
                return Internal::finish( outReply, EconomyResult::AlreadyRefunded );
            if ( mark._value._state != Internal::ReceiptState::Redeemed )
                return Internal::finish( outReply, EconomyResult::NotPurchaser ); // 받은 계정은 아래에서 분개의 다리로 대조한다
            LedgerJournalEntry       redeem;
            const ServiceStoreResult found = LedgerStore::findJournal( attempt, redeemKey, redeem );
            if ( found == ServiceStoreResult::NotFound )
                return Internal::finish( outReply, EconomyResult::WithdrawalExpired ); // 분개 보존 기간은 철회 기한보다 훨씬 길다
            if ( found != ServiceStoreResult::Ok )
                return Internal::finish( outReply, EconomyServiceResult::fail( OnlineError::kUnavailable ) );
            if ( input._now - redeem._time > input._window )
                return Internal::finish( outReply, EconomyResult::WithdrawalExpired );
            LedgerTransferRequest request{ currencies.getLedgerPolicy() };
            if ( Internal::tryMakeScopedKey( kEconomyJournalScopes._withdraw, input._storeName, input._transactionID, request._journalKey ) == false )
                return Internal::finish( outReply, EconomyServiceResult::fail( OnlineError::kInvalidRequest ) );
            request._reason = "iap.withdraw";
            request._memo   = redeem._memo;
            request.setPlayerInstigator( input._accountID, input._now );
            outReply._listWithdrawn.clear();
            const bool bOtherPurchaser = ContainerUtil::containsIf( redeem._listPosting, [&account]( const LedgerPosting& posting )
            { return posting._to != account; } );
            if ( bOtherPurchaser )
                return Internal::finish( outReply, EconomyResult::NotPurchaser );
            // 부분 환불로 이미 거둔 줄은 빼고 남은 수의 몫만 돌려받는다.
            EconomyReceiptRecord next = mark._value;
            vector<int64>        listRemaining( next._listLine.size(), 0 );
            for ( size_t index = 0; index < next._listLine.size(); ++index )
            {
                listRemaining[index]                    = next._listLine[index]._quantity - next._listLine[index]._refundedQuantity;
                next._listLine[index]._refundedQuantity = next._listLine[index]._quantity;
            }
            next._state = Internal::ReceiptState::Withdrawn;
            vector<LedgerPosting> listRemainingLeg;
            if ( Internal::appendRevokeLegs( mark._value, listRemaining, account, listRemainingLeg ) == false )
                return Internal::finish( outReply, EconomyServiceResult::fail( OnlineError::kUnavailable ) );
            for ( const LedgerPosting& equipment : Internal::takeEquipmentLegs( redeem, listRemainingLeg ) )
            {
                int64 remaining = equipment._amount;
                for ( const LedgerPosting& granted : redeem._listPosting )
                {
                    if ( remaining <= 0 )
                        break;
                    if ( Internal::isInstanceOf( granted._assetID, equipment._assetID ) == false )
                        continue;
                    bool bUnused = false;
                    if ( Internal::readIsUnused( attempt, account, granted._assetID, bUnused ) == false )
                        return Internal::finish( outReply, EconomyServiceResult::fail( OnlineError::kUnavailable ) );
                    if ( bUnused == false )
                        continue;
                    request.addPosting( account, LedgerHolder::makeSink(), granted._assetID, 1 );
                    outReply._listWithdrawn.push_back( LedgerBalance{ granted._assetID, 1 } );
                    --remaining;
                }
            }
            for ( const LedgerPosting& remainingLeg : listRemainingLeg )
            {
                LedgerBalance balance;
                if ( LedgerStore::readBalance( attempt, account, remainingLeg._assetID, balance ) != ServiceStoreResult::Ok )
                    return Internal::finish( outReply, EconomyServiceResult::fail( OnlineError::kUnavailable ) );
                const int64 unused = MathUtil::min( balance._amount, remainingLeg._amount ); // 쓰지 않은 만큼만 돌려받는다
                if ( unused <= 0 )
                    continue;
                request.addPosting( account, LedgerHolder::makeSink(), remainingLeg._assetID, unused );
                outReply._listWithdrawn.push_back( LedgerBalance{ remainingLeg._assetID, unused } );
            }
            if ( request._listPosting.empty() )
                return Internal::finish( outReply, EconomyResult::NothingToWithdraw );
            ServiceTransaction transaction;
            transaction.put( getReceiptTable(), redeemKey, next, mark._version ); // 그사이 온 환불과 같은 레코드를 다툰다
            LedgerTransferResult serviceResult;
            const LedgerResult   staged = LedgerStore::stageTransfer( attempt, request, transaction, serviceResult );
            if ( staged != LedgerResult::Ok )
                return Internal::finish( outReply, LedgerStore::toRequestResult<EconomyResult>( staged ) );
            const optional<EconomyServiceResult> answer = attempt.commitAnswer( transaction, EconomyServiceResult{ EconomyResult::Ok } );
            if ( answer.has_value() == false )
                return nullopt;
            if ( *answer == EconomyResult::Ok )
                collectAccountBalances( serviceResult, input._accountID, outReply._listBalance );
            return Internal::finish( outReply, *answer );
        } ) );
    }

    ServiceStoreResult EconomyStoreLogic::deleteAccount( IServiceStoreConnection& connection, AccountID accountID, UnixMilliseconds now )
    {
        const ServiceStoreResult counts = ServiceCommitRunner::erasePrefix( connection, getPurchaseCountTable(), EconomyPurchaseCountKey::makePrefix( accountID ) );
        if ( counts != ServiceStoreResult::Ok )
            return counts;
        StringBuilder<constant::buffer::kMax128> journalPrefix;
        journalPrefix.appendFormat( "%#/stash.", LedgerJournalKey::makeAccountScope( accountID ) );
        const ServiceStoreResult burned = LedgerStore::burnEscrow( connection, makeStashHolder( accountID ), journalPrefix.toString(), now );
        if ( burned != ServiceStoreResult::Ok )
            return burned;
        const ServiceStoreResult listings = EconomyMarketLogic::deleteAccount( connection, accountID, now );
        if ( listings != ServiceStoreResult::Ok )
            return listings;
        const ServiceStoreResult replies = ServiceIdempotency::deleteAccount( connection, accountID ); // 작업장(`EconomyWorkshopJob`)의 응답 기록
        if ( replies != ServiceStoreResult::Ok )
            return replies;
        ServiceTransaction transaction;
        transaction.erase( getStashTable(), ServiceKeyUtil::makeHex64( accountID ) );
        transaction.erase( getPaidTable(), ServiceKeyUtil::makeHex64( accountID ) );
        return ServiceCommitRunner::commitRemaining( connection, transaction );
    }

    EconomyServiceResult EconomyStoreLogic::readWallet( IServiceStoreConnection& connection, uint64 accountID, const EconomyWalletRequest& request, EconomyWalletReply& outReply )
    {
        outReply = EconomyWalletReply{};
        optional<LedgerAssetID> afterAssetID;
        if ( request._afterAssetID.isEmpty() == false )
            afterAssetID = request._afterAssetID;
        const ServiceStoreResult read = LedgerStore::listBalancePage( connection, LedgerHolder::makeAccount( accountID ), afterAssetID, EconomyWalletRequest::kMaxPageCount, outReply._listBalance );
        if ( read != ServiceStoreResult::Ok )
            return EconomyStoreLogicInternal::finish( outReply, EconomyServiceResult::fail( OnlineError::kUnavailable ) );
        if ( outReply._listBalance.size() == static_cast<size_t>( EconomyWalletRequest::kMaxPageCount ) )
            outReply._nextAssetID = outReply._listBalance.back()._assetID;
        // 가진 장비 개체의 상태를 함께 싣는다 — 거래로 받은 쪽이 무엇을 받았는지 본다
        for ( const LedgerBalance& balance : outReply._listBalance )
        {
            if ( balance._assetID.getType() != LedgerAssetType::ItemInstance || balance._amount <= 0 )
                continue;
            LedgerItem               item{ balance._assetID, {} };
            const ServiceStoreResult itemRead = LedgerStore::readItem( connection, balance._assetID, item._state );
            if ( itemRead != ServiceStoreResult::Ok )
                return EconomyStoreLogicInternal::finish( outReply, EconomyServiceResult::fail( OnlineError::kUnavailable ) ); // 잔액이 있는 개체는 레코드가 있다
            outReply._listItem.push_back( std::move( item ) );
        }
        return EconomyStoreLogicInternal::finish( outReply, EconomyResult::Ok );
    }

    EconomyServiceResult EconomyStoreLogic::readHistory( IServiceStoreConnection& connection, uint64 accountID, const EconomyHistoryRequest& request, EconomyHistoryReply& outReply )
    {
        outReply                           = EconomyHistoryReply{};
        const LedgerHolder         account = LedgerHolder::makeAccount( accountID );
        vector<LedgerJournalEntry> listEntry;
        const ServiceStoreResult   read = LedgerStore::listHistory( connection, account, request._cursor, request._maxCount, listEntry, outReply._nextCursor );
        if ( read != ServiceStoreResult::Ok )
            return EconomyStoreLogicInternal::finish( outReply, read == ServiceStoreResult::Invalid ? EconomyServiceResult::fail( OnlineError::kInvalidRequest ) : EconomyServiceResult::fail( OnlineError::kUnavailable ) );
        for ( LedgerJournalEntry& entry : listEntry )
        {
            EconomyHistoryEntry& historyEntry = outReply._listHistory.emplace_back();
            if ( entry._reason == "shop.buy" )
                historyEntry._purchaseKey = entry._journalKey;
            historyEntry._reason = std::move( entry._reason );
            historyEntry._memo   = std::move( entry._memo );
            historyEntry._time   = entry._time;
            entry.collectChanges( account, historyEntry._listChange );
        }
        return EconomyStoreLogicInternal::finish( outReply, EconomyResult::Ok );
    }
} // namespace sw
