#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyMarketLogic.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/CurrencyCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyDeliveryRecord.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyKitConfig.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyStoreLogic.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"
#include "Game/Framework/Runtime/Online/Sanction/Server/ServiceSanctionStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"

namespace sw
{
    namespace
    {
        /** @brief 거래소 등록 `<판매처 키>/<등록 id>` 입니다. */
        constexpr utf8 kEconomyListingKeyLayout[] = "%s/%s";
        using EconomyListingKey                   = ServiceKey<kEconomyListingKeyLayout>;

        struct EconomyMarketLogicInternal
        {
            static constexpr const utf8* kEscrowDomain     = "market";
            static constexpr int32       kMaxScopeNameSize = 24;

            /** @brief 응답에 업무 결과를 적습니다. */
            template <typename TReply>
            static EconomyServiceResult finish( TReply& outReply, EconomyServiceResult result )
            {
                outReply._result = result._result;
                return result;
            }

            /** @brief 판매처 이름입니다. `-` 는 구분자라 받지 않는다(`a-b` + `c` 와 `a` + `b-c` 가 같은 범위가 된다). */
            [[nodiscard]] static bool isScopeName( string_view name ) { return StringUtil::isTokenText( name, kMaxScopeNameSize, "_" ); }

            [[nodiscard]] static bool readSeller( IServiceStoreConnection& connection, uint64 accountID, EconomySellerRecord& outRecord, uint64& outVersion )
            {
                const ServiceStoreResult read = EconomyMarketLogic::getSellerTable().read( connection, ServiceKeyUtil::makeHex64( accountID ), outRecord, &outVersion );
                return ServiceStoreResultInfo::isReadAnswered( read );
            }

            static LedgerTransferRequest makeRequest( const CurrencyCatalog& currencies, const EconomyMarketLogic::Input& input, const utf8* pReason, string_view memo )
            {
                LedgerTransferRequest request{ currencies.getLedgerPolicy() };
                request._journalKey = input._journalKey;
                request._reason     = pReason;
                request._memo       = string( memo );
                request.setPlayerInstigator( input._accountID, input._now );
                return request;
            }

            /**
             * @brief 커밋 시도가 끝난 답입니다. 거절이면 같은 키의 분개를 한 번 더 찾아 있으면 그 답을 돌려줍니다.
             * @details 겹쳐 온 재전송은 앞 요청이 커밋하기 전에 첫 재생 확인을 지나, 앞 요청이 바꾼 상태(사라진 등록 · 찬 자리)를 보고 거절한다. 거절 자리마다 적지 않고 여기서 한 번 본다.
             */
            static EconomyServiceResult finishCommit( IServiceStoreConnection& connection, const LedgerTransferRequest& request, uint64 accountID, EconomyServiceResult result, EconomyPurchaseReply& outReply )
            {
                if ( result == EconomyResult::Ok )
                    return finish( outReply, result );
                const optional<EconomyServiceResult> replayed = EconomyStoreLogic::findReplay( connection, request, accountID, outReply );
                return finish( outReply, replayed.has_value() ? *replayed : result );
            }

            /** @brief 등록을 지우는 쓰기(등록 · 만료 색인 · 판 사람 목록)를 붙입니다. 팔림 · 거두기 · 만료가 같은 셋을 지운다. */
            static void stageListingRemoval( const string& listingKey, const EconomyListingRecord& listing, uint64 listingVersion, EconomySellerRecord& inoutSeller, uint64 sellerVersion,
                                             ServiceTransaction& inoutTransaction )
            {
                VectorUtil::removeValue( inoutSeller._listKey, listingKey );
                inoutTransaction.erase( EconomyMarketLogic::getListingTable(), listingKey, listingVersion );
                inoutTransaction.erase( EconomyMarketLogic::getExpiryTable(), ServiceTTLRule::makeTTLIndexKey( listing._expires, listingKey ) );
                if ( sellerVersion != ServiceRecord::kAbsentVersion ) // 탈퇴 정리가 먼저 지운 판 사람 레코드를 다시 만들지 않는다
                    inoutTransaction.put( EconomyMarketLogic::getSellerTable(), ServiceKeyUtil::makeHex64( listing._sellerID ), inoutSeller, sellerVersion );
            }

            /**
             * @brief 끝난 등록 하나를 판 사람에게 돌려줍니다. 이미 팔렸거나 거둔 등록이면 색인 줄만 지웁니다. 실패하면 색인이 남아 다음 정리가 다시 합니다.
             * @details 분개 키에 만료 시각이 들어, 같은 id 로 다시 올린 등록은 앞 등록의 반환을 재생하지 않고 따로 돌려받는다.
             */
            [[nodiscard]] static bool returnExpired( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const string& indexKey, const string& listingKey, UnixMilliseconds now,
                                                     EconomyMarketSweepStats& inoutStats )
            {
                const EconomyServiceResult result = ServiceCommitRunner::run<EconomyServiceResult>( connection, "Economy.ReturnListing", [&]( ServiceCommitAttempt& attempt ) -> optional<EconomyServiceResult>
                {
                    EconomyListingRecord     listing;
                    uint64                   listingVersion = ServiceRecord::kAbsentVersion;
                    ServiceTransaction       transaction;
                    const ServiceStoreResult read = EconomyMarketLogic::getListingTable().read( attempt, listingKey, listing, &listingVersion );
                    if ( ServiceStoreResultInfo::isReadAnswered( read ) == false )
                        return EconomyServiceResult::fail( OnlineError::kUnavailable );
                    if ( read == ServiceStoreResult::NotFound || now < listing._expires )
                    {
                        transaction.erase( EconomyMarketLogic::getExpiryTable(), indexKey ); // 등록이 없거나, 같은 id 로 다시 올라 자기 색인 줄을 따로 가진다
                        return attempt.commitAnswer( transaction, EconomyServiceResult{ EconomyResult::Ok } );
                    }
                    string_view           keyScope;
                    string_view           listingID;
                    LedgerTransferRequest request{ currencies.getLedgerPolicy() };
                    const bool            bKeyOk = EconomyListingKey::tryParse( listingKey, keyScope, listingID ) &&
                                                   LedgerJournalKey::tryMakeFromToken( "market.expire", ServiceTTLRule::makeTTLIndexKey( listing._expires, listingID ), request._journalKey );
                    if ( bKeyOk == false )
                        return EconomyServiceResult::fail( OnlineError::kInvalidRequest );
                    EconomySellerRecord seller;
                    uint64              sellerVersion = ServiceRecord::kAbsentVersion;
                    if ( readSeller( attempt, listing._sellerID, seller, sellerVersion ) == false )
                        return EconomyServiceResult::fail( OnlineError::kUnavailable );
                    stageListingRemoval( listingKey, listing, listingVersion, seller, sellerVersion, transaction );
                    request._reason         = "market.expire";
                    request._memo           = string( listingID );
                    request._time           = now;
                    request._instigatorType = LedgerInstigatorType::System;
                    request.addPosting( EconomyMarketLogic::makeEscrowHolder( listingID ), LedgerHolder::makeAccount( listing._sellerID ), listing._assetID, listing._amount );
                    LedgerTransferResult ledger;
                    bool                 bBurned = false;
                    LedgerResult         moved   = LedgerStore::stageReturnOrBurn( attempt, "market.burn", request, transaction, ledger, bBurned );
                    if ( moved == LedgerResult::Ok && ledger._bReplayed == SW_FALSE )
                        moved = LedgerStore::commitTransfer( attempt, transaction, request, ledger );
                    if ( moved == LedgerResult::Conflict || ledger._bReplayed == SW_TRUE )
                        return nullopt; // 다른 서버가 먼저 돌려줬다. 이번에 돌려준 것으로 세지 않고 등록을 다시 읽는다 - 사라졌으면 색인만 지운다
                    if ( moved != LedgerResult::Ok )
                        return LedgerStore::toRequestResult<EconomyResult>( moved );
                    if ( bBurned == false )
                    {
                        ledger.appendAccountChanges( inoutStats._listChange );
                        ++inoutStats._returnedCount;
                    }
                    return EconomyServiceResult{ EconomyResult::Ok };
                } );
                return result == EconomyResult::Ok;
            }
        };
    } // namespace

    optional<ServiceKeySegment> EconomyMarketSettings::makeScopeKey() const
    {
        const bool bPrices   = _minPrice >= 1 && _maxPrice >= _minPrice;
        const bool bLimits   = _maxListingCount >= 1 && _listingDuration > Duration::zero();
        const bool bSweep    = _expirySweepInterval > Duration::zero() && _expirySweepMaxCount >= 1;
        const bool bRequests = _requestLimit >= 1 && _requestSpan > Duration::zero();
        const bool bPeriodic = bSweep && bRequests;
        const bool bValues   = bPrices && bLimits && bPeriodic;
        if ( isEnabled() == false || bValues == false )
            return nullopt;
        switch ( _scope )
        {
            case EconomyMarketScope::Global:
            {
                return ServiceKeySegment::tryMake( "g" );
            }
            case EconomyMarketScope::Server:
            {
                if ( EconomyMarketLogicInternal::isScopeName( _worldName ) == false )
                    return nullopt;
                return ServiceKeySegment::tryMake( string{ "s-" }.append( _worldName ) );
            }
            case EconomyMarketScope::Channel:
            {
                const bool bNames = EconomyMarketLogicInternal::isScopeName( _worldName ) && EconomyMarketLogicInternal::isScopeName( _channelName );
                if ( bNames == false )
                    return nullopt;
                return ServiceKeySegment::tryMake( string{ "c-" }.append( _worldName ).append( "-" ).append( _channelName ) );
            }
        }
        return nullopt;
    }

    const ServiceRecordTable<EconomyListingRecord>& EconomyMarketLogic::getListingTable()
    {
        static const ServiceRecordTable<EconomyListingRecord> s_table{ "econ_listing" };
        return s_table;
    }

    const ServiceRecordTable<EconomySellerRecord>& EconomyMarketLogic::getSellerTable()
    {
        static const ServiceRecordTable<EconomySellerRecord> s_table{ "econ_seller" };
        return s_table;
    }

    const ServiceIndexTable& EconomyMarketLogic::getExpiryTable()
    {
        static const ServiceIndexTable s_table{ "econ_listing_expiry" };
        return s_table;
    }

    LedgerHolder EconomyMarketLogic::makeEscrowHolder( string_view listingID )
    {
        return LedgerHolder::makeEscrow( EconomyMarketLogicInternal::kEscrowDomain, listingID );
    }

    EconomyServiceResult EconomyMarketLogic::sell( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const EconomyMarketSettings& policy,
                                                   const Input& input, EconomyPurchaseReply& outReply )
    {
        using Internal                             = EconomyMarketLogicInternal;
        outReply                                   = EconomyPurchaseReply{};
        const optional<ServiceKeySegment> scopeKey = policy.makeScopeKey();
        if ( scopeKey.has_value() == false )
            return Internal::finish( outReply, EconomyResult::MarketClosed );
        const bool bValidKey = input._accountID != 0 && LedgerJournalKey::isValid( input._journalKey ) && LedgerHolder::isValidEscrowToken( input._listingID );
        if ( bValidKey == false || input._assetID.isValidAmount( input._amount ) == false )
            return Internal::finish( outReply, EconomyServiceResult::fail( OnlineError::kInvalidRequest ) );
        StringBuilder<constant::buffer::kMax256> memo;
        memo.appendFormat( "%#:%#:%#", input._assetID.getText(), input._amount, input._price );
        const string memoText = memo.toString();
        if ( const optional<EconomyServiceResult> replayed = EconomyStoreLogic::findReplay( connection, Internal::makeRequest( currencies, input, "market.sell", memoText ), input._accountID, outReply ) )
            return Internal::finish( outReply, *replayed );
        // 화폐끼리의 판매는 현금 거래 창구가 되고, 양도 불가 자산(유료 재화)은 계정 사이로 옮길 수 없다
        const bool bCurrency = input._assetID.getType() == LedgerAssetType::Currency;
        if ( bCurrency || currencies.getLedgerPolicy().isTransferable( input._assetID.getText() ) == false )
            return Internal::finish( outReply, EconomyResult::NotListable );
        if ( input._price < policy._minPrice || policy._maxPrice < input._price )
            return Internal::finish( outReply, EconomyResult::PriceOutOfRange );
        const optional<LedgerAssetID> currency = LedgerAssetID::tryParse( policy._priceCurrency );
        if ( currency.has_value() == false )
            return Internal::finish( outReply, EconomyResult::MarketClosed );

        const string               listingKey = EconomyListingKey{ *scopeKey, input._listingID }.str();
        const EconomyServiceResult result     = ServiceCommitRunner::run<EconomyServiceResult>( connection, "Economy.Sell", [&]( ServiceCommitAttempt& attempt ) -> optional<EconomyServiceResult>
        {
            outReply._listBalance.clear();
            // 시도 안에서 읽어 커밋 조건이 된다 — 확인과 커밋 사이에 걸린 제재도 막는다
            const uint16 allowed = ServiceSanctionStore::validateAllowed( attempt, input._accountID, ServiceSanctionType::TradeBan, input._now );
            if ( allowed != OnlineError::kOk )
                return EconomyServiceResult::fail( allowed );
            EconomySellerRecord seller;
            uint64              sellerVersion = ServiceRecord::kAbsentVersion;
            if ( Internal::readSeller( attempt, input._accountID, seller, sellerVersion ) == false )
                return EconomyServiceResult::fail( OnlineError::kUnavailable );
            if ( static_cast<int32>( seller._listKey.size() ) >= policy._maxListingCount )
                return EconomyServiceResult{ EconomyResult::ListingLimit };
            LedgerTransferRequest request = Internal::makeRequest( currencies, input, "market.sell", memoText );
            request.addPosting( LedgerHolder::makeAccount( input._accountID ), makeEscrowHolder( input._listingID ), input._assetID, input._amount );
            EconomyListingRecord listing;
            listing._sellerID   = input._accountID;
            listing._assetID    = input._assetID;
            listing._currencyID = *currency;
            listing._amount     = input._amount;
            listing._price      = input._price;
            listing._expires    = input._now + policy._listingDuration;
            seller._listKey.push_back( listingKey );
            ServiceTransaction transaction;
            transaction.put( getListingTable(), listingKey, listing, ServiceRecord::kAbsentVersion );
            transaction.put( getExpiryTable(), ServiceTTLRule::makeTTLIndexKey( listing._expires, listingKey ), ServiceRecord::kAbsentVersion );
            transaction.put( getSellerTable(), ServiceKeyUtil::makeHex64( input._accountID ), seller, sellerVersion );
            LedgerTransferResult                 ledger;
            const optional<EconomyServiceResult> done = EconomyStoreLogic::stageAndCommit( attempt, transaction, request, ledger );
            if ( done.has_value() && *done == EconomyResult::Ok )
                EconomyStoreLogic::collectAccountBalances( ledger, input._accountID, outReply._listBalance );
            return done;
        } );
        return Internal::finishCommit( connection, Internal::makeRequest( currencies, input, "market.sell", memoText ), input._accountID, result, outReply );
    }

    EconomyServiceResult EconomyMarketLogic::buy( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const EconomyMarketSettings& policy,
                                                  const Input& input, EconomyPurchaseReply& outReply, uint64& outSellerID, vector<LedgerBalance>& outListSellerChange )
    {
        using Internal = EconomyMarketLogicInternal;
        outReply       = EconomyPurchaseReply{};
        outSellerID    = 0;
        outListSellerChange.clear();
        const optional<ServiceKeySegment> scopeKey = policy.makeScopeKey();
        if ( scopeKey.has_value() == false )
            return Internal::finish( outReply, EconomyResult::MarketClosed );
        const bool bValidKey = input._accountID != 0 && LedgerJournalKey::isValid( input._journalKey ) && LedgerHolder::isValidEscrowToken( input._listingID );
        if ( bValidKey == false )
            return Internal::finish( outReply, EconomyServiceResult::fail( OnlineError::kInvalidRequest ) );
        if ( const optional<EconomyServiceResult> replayed = EconomyStoreLogic::findReplay( connection, Internal::makeRequest( currencies, input, "market.buy", input._listingID ), input._accountID, outReply ) )
            return Internal::finish( outReply, *replayed );

        const string               listingKey = EconomyListingKey{ *scopeKey, input._listingID }.str();
        const EconomyServiceResult result     = ServiceCommitRunner::run<EconomyServiceResult>( connection, "Economy.Buy", [&]( ServiceCommitAttempt& attempt ) -> optional<EconomyServiceResult>
        {
            outReply._listBalance.clear();
            outListSellerChange.clear();
            const uint16 allowed = ServiceSanctionStore::validateAllowed( attempt, input._accountID, ServiceSanctionType::TradeBan, input._now );
            if ( allowed != OnlineError::kOk )
                return EconomyServiceResult::fail( allowed );
            EconomyListingRecord     listing;
            uint64                   listingVersion = ServiceRecord::kAbsentVersion;
            const ServiceStoreResult read           = getListingTable().read( attempt, listingKey, listing, &listingVersion );
            if ( read == ServiceStoreResult::NotFound )
                return EconomyServiceResult{ EconomyResult::ListingGone };
            if ( read != ServiceStoreResult::Ok )
                return EconomyServiceResult::fail( OnlineError::kUnavailable );
            if ( listing._sellerID == input._accountID )
                return EconomyServiceResult{ EconomyResult::OwnListing };
            if ( input._now >= listing._expires )
                return EconomyServiceResult{ EconomyResult::ListingExpired };
            EconomySellerRecord seller;
            uint64              sellerVersion = ServiceRecord::kAbsentVersion;
            if ( Internal::readSeller( attempt, listing._sellerID, seller, sellerVersion ) == false )
                return EconomyServiceResult::fail( OnlineError::kUnavailable );

            const LedgerHolder    buyer   = LedgerHolder::makeAccount( input._accountID );
            const int64           fee     = policy.computeFee( listing._price );
            LedgerTransferRequest request = Internal::makeRequest( currencies, input, "market.buy", input._listingID );
            if ( listing._price > fee )
                request.addPosting( buyer, LedgerHolder::makeAccount( listing._sellerID ), listing._currencyID, listing._price - fee );
            if ( fee > 0 )
                request.addPosting( buyer, LedgerHolder::makeSink(), listing._currencyID, fee );
            request.addPosting( makeEscrowHolder( input._listingID ), buyer, listing._assetID, listing._amount );
            ServiceTransaction transaction;
            Internal::stageListingRemoval( listingKey, listing, listingVersion, seller, sellerVersion, transaction );
            LedgerTransferResult                 ledger;
            const optional<EconomyServiceResult> done = EconomyStoreLogic::stageAndCommit( attempt, transaction, request, ledger );
            if ( done.has_value() && *done == EconomyResult::Ok )
            {
                outSellerID = listing._sellerID;
                EconomyStoreLogic::collectAccountBalances( ledger, input._accountID, outReply._listBalance );
                EconomyStoreLogic::collectAccountBalances( ledger, listing._sellerID, outListSellerChange );
            }
            return done;
        } );
        return Internal::finishCommit( connection, Internal::makeRequest( currencies, input, "market.buy", input._listingID ), input._accountID, result, outReply );
    }

    EconomyServiceResult EconomyMarketLogic::cancel( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const EconomyMarketSettings& policy,
                                                     const Input& input, EconomyPurchaseReply& outReply )
    {
        using Internal                             = EconomyMarketLogicInternal;
        outReply                                   = EconomyPurchaseReply{};
        const optional<ServiceKeySegment> scopeKey = policy.makeScopeKey();
        if ( scopeKey.has_value() == false )
            return Internal::finish( outReply, EconomyResult::MarketClosed );
        const bool bValidKey = input._accountID != 0 && LedgerJournalKey::isValid( input._journalKey ) && LedgerHolder::isValidEscrowToken( input._listingID );
        if ( bValidKey == false )
            return Internal::finish( outReply, EconomyServiceResult::fail( OnlineError::kInvalidRequest ) );
        if ( const optional<EconomyServiceResult> replayed = EconomyStoreLogic::findReplay( connection, Internal::makeRequest( currencies, input, "market.cancel", input._listingID ), input._accountID, outReply ) )
            return Internal::finish( outReply, *replayed );

        const string               listingKey = EconomyListingKey{ *scopeKey, input._listingID }.str();
        const EconomyServiceResult result     = ServiceCommitRunner::run<EconomyServiceResult>( connection, "Economy.CancelListing", [&]( ServiceCommitAttempt& attempt ) -> optional<EconomyServiceResult>
        {
            outReply._listBalance.clear();
            EconomyListingRecord     listing;
            uint64                   listingVersion = ServiceRecord::kAbsentVersion;
            const ServiceStoreResult read           = getListingTable().read( attempt, listingKey, listing, &listingVersion );
            if ( ServiceStoreResultInfo::isReadAnswered( read ) == false )
                return EconomyServiceResult::fail( OnlineError::kUnavailable );
            if ( read == ServiceStoreResult::NotFound || listing._sellerID != input._accountID )
                return EconomyServiceResult{ EconomyResult::ListingGone }; // 남의 등록은 있다고도 말하지 않는다
            EconomySellerRecord seller;
            uint64              sellerVersion = ServiceRecord::kAbsentVersion;
            if ( Internal::readSeller( attempt, input._accountID, seller, sellerVersion ) == false )
                return EconomyServiceResult::fail( OnlineError::kUnavailable );
            LedgerTransferRequest request = Internal::makeRequest( currencies, input, "market.cancel", input._listingID );
            request.addPosting( makeEscrowHolder( input._listingID ), LedgerHolder::makeAccount( input._accountID ), listing._assetID, listing._amount );
            ServiceTransaction transaction;
            Internal::stageListingRemoval( listingKey, listing, listingVersion, seller, sellerVersion, transaction );
            LedgerTransferResult                 ledger;
            const optional<EconomyServiceResult> done = EconomyStoreLogic::stageAndCommit( attempt, transaction, request, ledger );
            if ( done.has_value() && *done == EconomyResult::Ok )
                EconomyStoreLogic::collectAccountBalances( ledger, input._accountID, outReply._listBalance );
            return done;
        } );
        return Internal::finishCommit( connection, Internal::makeRequest( currencies, input, "market.cancel", input._listingID ), input._accountID, result, outReply );
    }

    EconomyServiceResult EconomyMarketLogic::browse( IServiceStoreConnection& connection, const EconomyMarketSettings& policy, uint64 accountID, const EconomyMarketRequest& request,
                                                     UnixMilliseconds now, EconomyMarketReply& outReply )
    {
        using Internal                             = EconomyMarketLogicInternal;
        outReply                                   = EconomyMarketReply{};
        const optional<ServiceKeySegment> scopeKey = policy.makeScopeKey();
        if ( scopeKey.has_value() == false )
            return Internal::finish( outReply, EconomyResult::MarketClosed );

        const auto append = [&outReply, accountID]( string_view listingID, const EconomyListingRecord& listing )
        {
            EconomyListingView& view = outReply._listListing.emplace_back();
            view._listingID          = string( listingID );
            view._assetID            = listing._assetID;
            view._currencyID         = listing._currencyID;
            view._amount             = listing._amount;
            view._price              = listing._price;
            view._expires            = listing._expires;
            view._bMine              = listing._sellerID == accountID ? SW_TRUE : SW_FALSE;
        };

        if ( request._bMineOnly == SW_TRUE )
        {
            EconomySellerRecord seller;
            uint64              version = ServiceRecord::kAbsentVersion;
            if ( Internal::readSeller( connection, accountID, seller, version ) == false )
                return Internal::finish( outReply, EconomyServiceResult::fail( OnlineError::kUnavailable ) );
            for ( const string& key : seller._listKey )
            {
                // 다른 판매처에 올린 것은 그 판매처에서 거둔다. 읽기는 계정당 등록 상한(`_maxListingCount`)만큼이다
                string_view keyScope;
                string_view listingID;
                const bool  bHere = EconomyListingKey::tryParse( key, keyScope, listingID ) && keyScope == scopeKey->view();
                if ( bHere == false )
                    continue;
                EconomyListingRecord     listing;
                const ServiceStoreResult read = getListingTable().read( connection, key, listing );
                if ( ServiceStoreResultInfo::isReadAnswered( read ) == false )
                {
                    outReply._listListing.clear(); // 읽지 못한 등록을 빼고 Ok 로 답하면 맡긴 자산이 사라진 것으로 보인다
                    return Internal::finish( outReply, EconomyServiceResult::fail( OnlineError::kUnavailable ) );
                }
                if ( read == ServiceStoreResult::Ok ) // 목록을 읽은 뒤 팔린 등록은 뺀다
                    append( listingID, listing );
            }
            return Internal::finish( outReply, EconomyResult::Ok );
        }

        // 기간이 끝난 등록은 다음 정리(`_expirySweepInterval`)까지만 남으므로 쪽이 덜 차는 것도 그동안이다
        const int32             maxCount = MathUtil::clamp( request._maxCount, 1, EconomyMarketRequest::kMaxPageCount );
        vector<ServiceRecord>   listRecord;
        const ServiceRecordPage page = ServiceRecordReader::readPage( connection, getListingTable(), EconomyListingKey::makePrefix( *scopeKey ), request._cursor, maxCount, SortOrder::Ascending, listRecord );
        if ( page.isOk() == false )
            return Internal::finish( outReply, EconomyServiceResult::fail( OnlineError::kUnavailable ) );
        for ( const ServiceRecord& record : listRecord )
        {
            string_view          keyScope;
            string_view          listingID;
            EconomyListingRecord listing;
            const bool           bRead = EconomyListingKey::tryParse( record._key, keyScope, listingID ) && getListingTable().decode( record, listing );
            if ( bRead && now < listing._expires )
                append( listingID, listing );
        }
        outReply._nextCursor = page._nextCursor;
        return Internal::finish( outReply, EconomyResult::Ok );
    }

    void EconomyMarketLogic::sweepExpired( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, UnixMilliseconds now, int32 maxCount, const ServiceTTLDuePass& pass,
                                           EconomyMarketSweepStats& outStats )
    {
        outStats       = EconomyMarketSweepStats{};
        outStats._pass = pass;
        ServiceTTLRule::visitDue( connection, getExpiryTable(), now, maxCount, outStats._pass, [&]( const ServiceRecord& index, string_view listingKey )
        { return EconomyMarketLogicInternal::returnExpired( connection, currencies, index._key, string( listingKey ), now, outStats ); } );
    }

    ServiceStoreResult EconomyMarketLogic::deleteAccount( IServiceStoreConnection& connection, uint64 accountID, UnixMilliseconds now )
    {
        using Internal = EconomyMarketLogicInternal;
        EconomySellerRecord seller;
        uint64              version = ServiceRecord::kAbsentVersion;
        if ( Internal::readSeller( connection, accountID, seller, version ) == false )
            return ServiceStoreResult::Unavailable;
        for ( const string& key : seller._listKey )
        {
            string_view keyScope;
            string_view listingID;
            if ( EconomyListingKey::tryParse( key, keyScope, listingID ) == false )
            {
                // 맡긴 자산을 가리킬 수 없다. 판 사람 레코드를 남겨 탈퇴 정리가 끝난 것으로 치지 않는다
                SW_LOG_ERROR_ID( "EconomyMarketLogic.ListingKeyMalformed", "market listing key '%#' is malformed", key.c_str() );
                return ServiceStoreResult::Corrupt;
            }
            EconomyListingRecord     listing;
            const ServiceStoreResult read = getListingTable().read( connection, key, listing );
            if ( read == ServiceStoreResult::Unavailable )
                return read;
            StringBuilder<constant::buffer::kMax128> journalPrefix;
            journalPrefix.appendFormat( "%#/market.%#.", LedgerJournalKey::makeAccountScope( accountID ), listingID );
            const ServiceStoreResult burned = LedgerStore::burnEscrow( connection, makeEscrowHolder( listingID ), journalPrefix.toString(), now );
            if ( burned != ServiceStoreResult::Ok )
                return burned;
            ServiceTransaction removal;
            removal.erase( getListingTable(), key );
            if ( read == ServiceStoreResult::Ok ) // 만료를 읽지 못한 등록의 색인 줄은 만료 정리가 지운다
                removal.erase( getExpiryTable(), ServiceTTLRule::makeTTLIndexKey( listing._expires, key ) );
            const ServiceStoreResult erased = ServiceCommitRunner::commitRemaining( connection, removal );
            if ( erased != ServiceStoreResult::Ok )
                return erased;
        }
        ServiceTransaction transaction;
        transaction.erase( getSellerTable(), ServiceKeyUtil::makeHex64( accountID ) );
        return ServiceCommitRunner::commitRemaining( connection, transaction );
    }
} // namespace sw
