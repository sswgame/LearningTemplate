#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyMarketLogic.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/CurrencyCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyDeliveryRecord.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/Ledger.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordReader.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

namespace sw
{
    namespace
    {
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

            /** @brief 판매처 이름입니다. `.` 은 구분자라 받지 않는다(`a.b` + `c` 와 `a` + `b.c` 가 같은 범위가 된다). */
            [[nodiscard]] static bool isScopeName( string_view name ) { return StringUtil::isTokenText( name, kMaxScopeNameSize, "_" ); }

            /** @brief 같은 분개 키가 이미 있으면 재시도다 — 같은 내용이면 Ok, 다른 내용에 쓴 키면 `kInvalidRequest` 다. */
            [[nodiscard]] static optional<EconomyServiceResult> findReplay( IServiceStoreConnection& connection, string_view journalKey, string_view reason, string_view memo,
                                                                            EconomyPurchaseReply& outReply )
            {
                LedgerJournalEntry       entry;
                const ServiceStoreResult read = Ledger::findJournal( connection, journalKey, entry );
                if ( read == ServiceStoreResult::NotFound )
                    return nullopt;
                if ( read != ServiceStoreResult::Ok )
                    return EconomyServiceResult::fail( OnlineError::kUnavailable );
                if ( entry._reason != reason || entry._memo != memo )
                    return EconomyServiceResult::fail( OnlineError::kInvalidRequest );
                outReply._bReplayed = SW_TRUE;
                return EconomyServiceResult{ EconomyResult::Ok };
            }

            static string makeListingKey( string_view scopeKey, string_view listingID )
            {
                string key{ scopeKey };
                key.push_back( '/' );
                key.append( listingID );
                return key;
            }

            static string getListingID( const string& listingKey ) { return listingKey.substr( listingKey.rfind( '/' ) + 1 ); }

            [[nodiscard]] static bool readSeller( IServiceStoreConnection& connection, uint64 accountID, EconomySellerRecord& outRecord, uint64& outVersion )
            {
                const ServiceStoreResult read = EconomyMarketLogic::getSellerTable().read( connection, ServiceKeyUtil::makeHex64( accountID ), outRecord, &outVersion );
                return ServiceStoreResultInfo::isReadAnswered( read );
            }

            static LedgerTransferRequest makeRequest( const CurrencyCatalog& currencies, const EconomyMarketInput& input, const utf8* pReason, string_view memo )
            {
                LedgerTransferRequest request{ currencies.getLedgerPolicy() };
                request._journalKey     = input._journalKey;
                request._reason         = pReason;
                request._memo           = string( memo );
                request._time           = input._now;
                request._instigatorID   = input._accountID;
                request._instigatorKind = LedgerInstigatorKind::Player;
                return request;
            }

            /** @brief 이동 @p request 와 레코드 쓰기 @p inoutTransaction 을 커밋합니다. 그사이 바뀌었으면 비어 있어 다시 읽는다. */
            [[nodiscard]] static optional<EconomyServiceResult> commit( ServiceCommitAttempt& attempt, ServiceTransaction& inoutTransaction, const LedgerTransferRequest& request,
                                                                        LedgerTransferResult& outLedger )
            {
                const LedgerResult staged = Ledger::stageTransfer( attempt, request, inoutTransaction, outLedger );
                if ( staged != LedgerResult::Ok )
                    return Ledger::toRequestResult<EconomyResult>( staged );
                if ( outLedger._bReplayed == SW_TRUE )
                    return EconomyServiceResult{ EconomyResult::Ok }; // 같은 요청이 먼저 끝났다. 레코드를 다시 쓰지 않는다
                const LedgerResult committed = Ledger::commitTransfer( attempt, inoutTransaction, request, outLedger );
                if ( committed == LedgerResult::Conflict )
                    return nullopt;
                if ( committed != LedgerResult::Ok )
                    return Ledger::toRequestResult<EconomyResult>( committed );
                return EconomyServiceResult{ EconomyResult::Ok };
            }

            static void collectBalances( const LedgerTransferResult& ledger, uint64 accountID, vector<LedgerBalance>& outListBalance )
            {
                const LedgerHolder account = LedgerHolder::makeAccount( accountID );
                for ( const LedgerTransferResult::HolderBalance& holderBalance : ledger._listHolderBalance )
                {
                    if ( holderBalance._holder == account )
                        outListBalance.push_back( holderBalance._balance );
                }
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    optional<string> EconomyMarketPolicy::makeScopeKey() const
    {
        const bool bPrices = _minPrice >= 1 && _maxPrice >= _minPrice;
        const bool bLimits = _maxListingCount >= 1 && _listingDuration > Duration::zero();
        const bool bValues = bPrices && bLimits;
        if ( isEnabled() == false || bValues == false )
            return nullopt;
        switch ( _scope )
        {
            case EconomyMarketScope::Global:
            {
                return string{ "g" };
            }
            case EconomyMarketScope::Server:
            {
                if ( EconomyMarketLogicInternal::isScopeName( _worldName ) == false )
                    return nullopt;
                return string{ "s." }.append( _worldName );
            }
            case EconomyMarketScope::Channel:
            {
                const bool bNames = EconomyMarketLogicInternal::isScopeName( _worldName ) && EconomyMarketLogicInternal::isScopeName( _channelName );
                if ( bNames == false )
                    return nullopt;
                return string{ "c." }.append( _worldName ).append( "." ).append( _channelName );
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

    LedgerHolder EconomyMarketLogic::makeEscrowHolder( string_view listingID )
    {
        return LedgerHolder::makeEscrow( EconomyMarketLogicInternal::kEscrowDomain, listingID );
    }

    EconomyServiceResult EconomyMarketLogic::sell( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const EconomyMarketPolicy& policy,
                                                   const EconomyMarketInput& input, EconomyPurchaseReply& outReply )
    {
        using Internal                  = EconomyMarketLogicInternal;
        outReply                        = EconomyPurchaseReply{};
        const optional<string> scopeKey = policy.makeScopeKey();
        if ( scopeKey.has_value() == false )
            return Internal::finish( outReply, EconomyResult::MarketClosed );
        const bool bValidKey = input._accountID != 0 && LedgerJournalKey::isValid( input._journalKey ) && LedgerHolder::isValidEscrowToken( input._listingID );
        if ( bValidKey == false || input._assetID.isValidAmount( input._amount ) == false )
            return Internal::finish( outReply, EconomyServiceResult::fail( OnlineError::kInvalidRequest ) );
        StringBuilder<constant::buffer::kMax256> memo;
        memo.appendFormat( "%#:%#:%#", input._assetID.getText(), input._amount, input._price );
        const string memoText = memo.toString();
        if ( const optional<EconomyServiceResult> replayed = Internal::findReplay( connection, input._journalKey, "market.sell", memoText, outReply ) )
            return Internal::finish( outReply, *replayed );
        // 화폐끼리의 판매는 현금 거래 창구가 되고, 양도 불가 자산(유료 재화)은 계정 사이로 옮길 수 없다
        const bool bCurrency = input._assetID.getKind() == LedgerAssetKind::Currency;
        if ( bCurrency || currencies.getLedgerPolicy().isTransferable( input._assetID.getText() ) == false )
            return Internal::finish( outReply, EconomyResult::NotListable );
        if ( input._price < policy._minPrice || policy._maxPrice < input._price )
            return Internal::finish( outReply, EconomyResult::PriceOutOfRange );
        const optional<LedgerAssetID> currency = LedgerAssetID::tryParse( policy._priceCurrency );
        if ( currency.has_value() == false )
            return Internal::finish( outReply, EconomyResult::MarketClosed );

        const string               listingKey = Internal::makeListingKey( *scopeKey, input._listingID );
        const EconomyServiceResult result     = ServiceCommitRunner::run<EconomyServiceResult>( connection, "Economy.Sell", [&]( ServiceCommitAttempt& attempt ) -> optional<EconomyServiceResult>
            {
            outReply._listBalance.clear();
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
            transaction.put( getSellerTable(), ServiceKeyUtil::makeHex64( input._accountID ), seller, sellerVersion );
            LedgerTransferResult                 ledger;
            const optional<EconomyServiceResult> done = Internal::commit( attempt, transaction, request, ledger );
            if ( done.has_value() && *done == EconomyResult::Ok )
                Internal::collectBalances( ledger, input._accountID, outReply._listBalance );
            return done;
        } );
        return Internal::finish( outReply, result );
    }

    EconomyServiceResult EconomyMarketLogic::buy( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const EconomyMarketPolicy& policy,
                                                  const EconomyMarketInput& input, EconomyPurchaseReply& outReply, uint64& outSellerID, vector<LedgerBalance>& outListSellerChange )
    {
        using Internal = EconomyMarketLogicInternal;
        outReply       = EconomyPurchaseReply{};
        outSellerID    = 0;
        outListSellerChange.clear();
        const optional<string> scopeKey = policy.makeScopeKey();
        if ( scopeKey.has_value() == false )
            return Internal::finish( outReply, EconomyResult::MarketClosed );
        const bool bValidKey = input._accountID != 0 && LedgerJournalKey::isValid( input._journalKey ) && LedgerHolder::isValidEscrowToken( input._listingID );
        if ( bValidKey == false )
            return Internal::finish( outReply, EconomyServiceResult::fail( OnlineError::kInvalidRequest ) );
        if ( const optional<EconomyServiceResult> replayed = Internal::findReplay( connection, input._journalKey, "market.buy", input._listingID, outReply ) )
            return Internal::finish( outReply, *replayed );

        const string               listingKey = Internal::makeListingKey( *scopeKey, input._listingID );
        const EconomyServiceResult result     = ServiceCommitRunner::run<EconomyServiceResult>( connection, "Economy.Buy", [&]( ServiceCommitAttempt& attempt ) -> optional<EconomyServiceResult>
            {
            outReply._listBalance.clear();
            outListSellerChange.clear();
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
            VectorUtil::removeIf( seller._listKey, [&listingKey]( const string& key )
                { return key == listingKey; } );
            ServiceTransaction transaction;
            transaction.erase( getListingTable(), listingKey, listingVersion );
            transaction.put( getSellerTable(), ServiceKeyUtil::makeHex64( listing._sellerID ), seller, sellerVersion );
            LedgerTransferResult                 ledger;
            const optional<EconomyServiceResult> done = Internal::commit( attempt, transaction, request, ledger );
            if ( done.has_value() && *done == EconomyResult::Ok )
            {
                outSellerID = listing._sellerID;
                Internal::collectBalances( ledger, input._accountID, outReply._listBalance );
                Internal::collectBalances( ledger, listing._sellerID, outListSellerChange );
            }
            return done;
        } );
        return Internal::finish( outReply, result );
    }

    EconomyServiceResult EconomyMarketLogic::cancel( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const EconomyMarketPolicy& policy,
                                                     const EconomyMarketInput& input, EconomyPurchaseReply& outReply )
    {
        using Internal                  = EconomyMarketLogicInternal;
        outReply                        = EconomyPurchaseReply{};
        const optional<string> scopeKey = policy.makeScopeKey();
        if ( scopeKey.has_value() == false )
            return Internal::finish( outReply, EconomyResult::MarketClosed );
        const bool bValidKey = input._accountID != 0 && LedgerJournalKey::isValid( input._journalKey ) && LedgerHolder::isValidEscrowToken( input._listingID );
        if ( bValidKey == false )
            return Internal::finish( outReply, EconomyServiceResult::fail( OnlineError::kInvalidRequest ) );
        if ( const optional<EconomyServiceResult> replayed = Internal::findReplay( connection, input._journalKey, "market.cancel", input._listingID, outReply ) )
            return Internal::finish( outReply, *replayed );

        const string               listingKey = Internal::makeListingKey( *scopeKey, input._listingID );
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
            VectorUtil::removeIf( seller._listKey, [&listingKey]( const string& key )
                { return key == listingKey; } );
            ServiceTransaction transaction;
            transaction.erase( getListingTable(), listingKey, listingVersion );
            transaction.put( getSellerTable(), ServiceKeyUtil::makeHex64( input._accountID ), seller, sellerVersion );
            LedgerTransferResult                 ledger;
            const optional<EconomyServiceResult> done = Internal::commit( attempt, transaction, request, ledger );
            if ( done.has_value() && *done == EconomyResult::Ok )
                Internal::collectBalances( ledger, input._accountID, outReply._listBalance );
            return done;
        } );
        return Internal::finish( outReply, result );
    }

    EconomyServiceResult EconomyMarketLogic::browse( IServiceStoreConnection& connection, const EconomyMarketPolicy& policy, uint64 accountID, const EconomyMarketRequest& request,
                                                     UnixMilliseconds now, EconomyMarketReply& outReply )
    {
        using Internal                  = EconomyMarketLogicInternal;
        outReply                        = EconomyMarketReply{};
        const optional<string> scopeKey = policy.makeScopeKey();
        if ( scopeKey.has_value() == false )
            return Internal::finish( outReply, EconomyResult::MarketClosed );
        const string prefix = Internal::makeListingKey( *scopeKey, "" );

        const auto append = [&outReply, accountID]( const string& key, const EconomyListingRecord& listing )
        {
            EconomyListingView& view = outReply._listListing.emplace_back();
            view._listingID          = Internal::getListingID( key );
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
                // 다른 판매처에 올린 것은 그 판매처에서 거둔다
                EconomyListingRecord listing;
                if ( StringUtil::startsWith( key, prefix ) && getListingTable().read( connection, key, listing ) == ServiceStoreResult::Ok )
                    append( key, listing );
            }
            return Internal::finish( outReply, EconomyResult::Ok );
        }

        // shortcut: 기간이 끝난 남의 등록도 쪽에 세어 쪽이 덜 찰 수 있다. 만료 등록이 쌓이면 만료 색인(ServiceTTLRule)으로 판 사람에게 우편으로 돌려보낸다
        const int32             maxCount = MathUtil::clamp( request._maxCount, 1, EconomyListingLimit::kMaxPageCount );
        vector<ServiceRecord>   listRecord;
        const ServiceRecordPage page = ServiceRecordReader::readPage( connection, getListingTable(), prefix, request._cursor, maxCount, SortOrder::Ascending, listRecord );
        if ( page.isOk() == false )
            return Internal::finish( outReply, EconomyServiceResult::fail( OnlineError::kUnavailable ) );
        for ( const ServiceRecord& record : listRecord )
        {
            EconomyListingRecord listing;
            if ( getListingTable().decode( record, listing ) && now < listing._expires )
                append( record._key, listing );
        }
        outReply._nextCursor = page._nextCursor;
        return Internal::finish( outReply, EconomyResult::Ok );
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
            const string                             listingID = Internal::getListingID( key );
            StringBuilder<constant::buffer::kMax128> journalPrefix;
            journalPrefix.appendFormat( "%#/market.%#.", LedgerJournalKey::makeAccountScope( accountID ), listingID );
            const ServiceStoreResult burned = Ledger::burnEscrow( connection, makeEscrowHolder( listingID ), journalPrefix.toString(), now );
            if ( burned != ServiceStoreResult::Ok )
                return burned;
            ServiceTransaction erase;
            erase.erase( getListingTable(), key );
            const ServiceStoreResult erased = ServiceCommitRunner::commitRemaining( connection, erase );
            if ( erased != ServiceStoreResult::Ok )
                return erased;
        }
        ServiceTransaction transaction;
        transaction.erase( getSellerTable(), ServiceKeyUtil::makeHex64( accountID ) );
        return ServiceCommitRunner::commitRemaining( connection, transaction );
    }
} // namespace sw
