#include "pch.h"

#include "GameFramework/Kits/Feature/Online/Economy/Server/Receipt/IReceiptValidator.h"

#include "GameFramework/Runtime/Online/Ledger/LedgerTypes.h"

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
        , _nextTicket{ 1 }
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

    bool ReceiptValidatorRegistry::requiresExternalLinks() const
    {
        for ( const IReceiptValidator* pValidator : _listValidator )
        {
            if ( pValidator->getBuyerRule()._binding == ReceiptBuyerBinding::LinkedLogin )
                return true;
        }
        return false;
    }

    uint64 ReceiptValidatorRegistry::submitValidation( string_view storeName, string_view payload, uint64 accountID, UnixMilliseconds now )
    {
        IReceiptValidator* pValidator = findValidator( storeName );
        if ( pValidator == nullptr )
            return 0;
        ReceiptValidationRequest request;
        request._storeName = string( storeName );
        request._payload   = string( payload );
        request._accountID = accountID;
        request._ticket    = _nextTicket++;
        pValidator->submitValidation( request, now );
        return request._ticket;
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
        for ( IReceiptValidator* pValidator : _listValidator )
        {
            pValidator->pollCompletions( outListResult );
        }
    }

    void ReceiptValidatorRegistry::pollRefunds( vector<ReceiptRefundNotification>& outListNotification )
    {
        for ( IReceiptValidator* pValidator : _listValidator )
        {
            pValidator->pollRefunds( outListNotification );
        }
    }

    void ReceiptValidatorRegistry::removeRefund( const ReceiptRefundNotification& notification )
    {
        IReceiptValidator* pValidator = findValidator( notification._storeName );
        if ( pValidator != nullptr )
            pValidator->removeRefund( notification._transactionID );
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

    bool ReceiptValidatorRegistry::confirmDelivery( const ReceiptDeliveryTask& task, UnixMilliseconds now )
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
