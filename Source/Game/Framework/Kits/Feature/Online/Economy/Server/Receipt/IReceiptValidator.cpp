#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Server/Receipt/IReceiptValidator.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Game/Framework/Runtime/Online/Ledger/LedgerTypes.h"

namespace sw
{
    namespace
    {
        struct ReceiptValidatorInternal
        {
            static constexpr const utf8* kScopePrefix = "rcpt.";

            /** @brief 스토어 이름이 `[0-9a-z_]` 형식이고 분개 범위 `rcpt.<이름>` 이 범위 규칙을 만족하면 true 입니다. */
            static bool isValidStoreName( string_view storeName )
            {
                if ( storeName.empty() || storeName.find( '.' ) != string_view::npos )
                    return false;
                StringBuilder<constant::buffer::kMax64> scope;
                scope.appendFormat( "%#%#", kScopePrefix, storeName );
                return LedgerJournalKey::isValidScope( scope.view() );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    ReceiptValidatorRegistry::ReceiptValidatorRegistry()
        : _listValidator{}
        , _listPending{}
        , _ticketAllocator{}
    {
    }

    bool ReceiptValidatorRegistry::registerValidator( IReceiptValidator* pValidator )
    {
        if ( pValidator == nullptr )
            return false;
        const string_view storeName = pValidator->getStoreName();
        if ( ReceiptValidatorInternal::isValidStoreName( storeName ) == false || findValidator( storeName ) != nullptr )
        {
            SW_LOG_ERROR_ID( "ReceiptValidator.ReceiptValidatorInvalidDuplicate", "Receipt validator '%#' has an invalid or duplicate store name", storeName );
            return false;
        }
        _listValidator.push_back( pValidator );
        return true;
    }

    IReceiptValidator* ReceiptValidatorRegistry::findValidator( string_view storeName ) const
    {
        for ( IReceiptValidator* pValidator : _listValidator )
        {
            if ( storeName == pValidator->getStoreName() )
                return pValidator;
        }
        return nullptr;
    }

    bool ReceiptValidatorRegistry::hasDevelopmentValidator() const
    {
        for ( const IReceiptValidator* pValidator : _listValidator )
        {
            if ( pValidator->isDevelopmentOnly() )
                return true;
        }
        return false;
    }

    bool ReceiptValidatorRegistry::needsExternalLinks() const
    {
        for ( const IReceiptValidator* pValidator : _listValidator )
        {
            if ( pValidator->getBuyerRule()._binding == ReceiptBuyerBinding::LinkedLogin )
                return true;
        }
        return false;
    }

    ReceiptSubmitStatus ReceiptValidatorRegistry::submitValidation( string_view storeName, string_view payload, uint64 accountID, UnixMilliseconds now, uint64& outTicket )
    {
        outTicket                     = 0;
        IReceiptValidator* pValidator = findValidator( storeName );
        if ( pValidator == nullptr )
            return ReceiptSubmitStatus::UnknownStore;
        int32 accountPending = 0;
        for ( const PendingTicket& pending : _listPending )
        {
            accountPending += pending._accountID == accountID ? 1 : 0;
        }
        if ( accountPending >= kMaxPendingPerAccount || static_cast<int32>( _listPending.size() ) >= kMaxPending )
            return ReceiptSubmitStatus::Busy;
        ReceiptValidationRequest request;
        request._storeName = string( storeName );
        request._payload   = string( payload );
        request._accountID = accountID;
        request._ticket    = _ticketAllocator.allocate();
        _listPending.push_back( PendingTicket{ request._ticket, accountID } ); // 제공자가 결과를 바로 쌓을 수 있어 맡기기 전에 센다
        pValidator->submitValidation( request, now );
        outTicket = request._ticket;
        return ReceiptSubmitStatus::Submitted;
    }

    void ReceiptValidatorRegistry::update( UnixMilliseconds now )
    {
        for ( IReceiptValidator* pValidator : _listValidator )
        {
            pValidator->update( now );
        }
    }

    void ReceiptValidatorRegistry::pollCompletions( vector<ReceiptValidationResult>& outListResult )
    {
        const size_t firstNew = outListResult.size();
        for ( IReceiptValidator* pValidator : _listValidator )
        {
            pValidator->pollCompletions( outListResult );
        }
        for ( size_t index = firstNew; index < outListResult.size(); ++index )
        {
            const uint64 ticket = outListResult[index]._ticket;
            (void)VectorUtil::removeIf( _listPending, [ticket]( const PendingTicket& pending )
            { return pending._ticket == ticket; } );
        }
    }

    void ReceiptValidatorRegistry::pollRefunds( vector<ReceiptRefundNotification>& outListNotification )
    {
        for ( IReceiptValidator* pValidator : _listValidator )
        {
            pValidator->pollRefunds( outListNotification );
        }
    }

    void ReceiptValidatorRegistry::removeRefund( const ReceiptRefundNotification& notification ) const
    {
        IReceiptValidator* pValidator = findValidator( notification._storeName );
        if ( pValidator != nullptr )
            pValidator->removeRefund( notification );
    }

    ReceiptRefundNotification ReceiptRefundNotification::makeWholeOrder( string_view storeName, string_view transactionID, UnixMilliseconds refunded )
    {
        ReceiptRefundNotification notification;
        notification._storeName     = string( storeName );
        notification._transactionID = string( transactionID );
        notification._refunded      = refunded;
        notification._extent        = ReceiptRefundExtent::WholeOrder;
        return notification;
    }

    ReceiptRefundNotification ReceiptRefundNotification::makeUnits( string_view storeName, string_view transactionID, string_view refundID, string_view productID, int64 quantity,
                                                                    UnixMilliseconds refunded )
    {
        ReceiptRefundNotification notification = makeWholeOrder( storeName, transactionID, refunded );
        notification._refundID                 = string( refundID );
        notification._productID                = string( productID );
        notification._quantity                 = quantity;
        notification._extent                   = ReceiptRefundExtent::Units;
        return notification;
    }

    bool ReceiptRefundNotification::isValid() const
    {
        if ( _transactionID.empty() )
            return false;
        switch ( _extent )
        {
            case ReceiptRefundExtent::WholeOrder:
                return true;
            case ReceiptRefundExtent::Units:
                return _refundID.empty() == false && _refundID.size() <= static_cast<size_t>( kMaxRefundIDSize ) && _quantity >= 1;
            case ReceiptRefundExtent::Count:
                return false;
        }
        return false;
    }

    bool ReceiptValidatorRegistry::usesDeliveryConfirmation() const
    {
        for ( const IReceiptValidator* pValidator : _listValidator )
        {
            if ( pValidator->usesDeliveryConfirmation() )
                return true;
        }
        return false;
    }

    bool ReceiptValidatorRegistry::confirmDelivery( const ReceiptDeliveryTask& task, UnixMilliseconds now ) const
    {
        IReceiptValidator* pValidator = findValidator( task._storeName );
        if ( pValidator == nullptr )
            return false;
        pValidator->confirmDelivery( task, now );
        return true;
    }

    void ReceiptValidatorRegistry::pollDeliveryResults( vector<ReceiptDeliveryResult>& outListServiceResult )
    {
        for ( IReceiptValidator* pValidator : _listValidator )
        {
            pValidator->pollDeliveryResults( outListServiceResult );
        }
    }

    void ReceiptValidatorRegistry::shutdown()
    {
        for ( IReceiptValidator* pValidator : _listValidator )
        {
            pValidator->shutdown();
        }
    }
} // namespace sw
