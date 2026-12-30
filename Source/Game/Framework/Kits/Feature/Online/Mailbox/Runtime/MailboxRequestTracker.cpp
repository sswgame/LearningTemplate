#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Mailbox/Runtime/MailboxRequestTracker.h"

#include "Core/Log/Logger.h"

#include "Game/Framework/Kits/Feature/Online/Mailbox/Runtime/MailboxClient.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"

namespace sw
{
    MailboxRequestTracker::MailboxRequestTracker()
        : _listPolled{}
        , _consumerToken{}
        , _revision{ 0 }
        , _parcelSentCount{ 0 }
        , _parcelClaimedCount{ 0 }
        , _parcelReturnedCount{ 0 }
        , _parcelRefusedCount{ 0 }
    {
    }

    void MailboxRequestTracker::update( OnlineSessionSubsystem& session )
    {
        MailboxClient* const pMailbox = session.find<MailboxClient>();
        if ( pMailbox == nullptr || pMailbox->makeNewMailPoller().claim( _consumerToken ) == false )
            return;
        _listPolled.clear();
        pMailbox->makeNewMailPoller().takeAll( _consumerToken, _listPolled );
        if ( _listPolled.empty() == false )
            requestMailList( session );
    }

    void MailboxRequestTracker::requestMailList( OnlineSessionSubsystem& session )
    {
        (void)session.get<MailboxClient>().call<MailboxListMethod>( MailboxListRequest{}, SW_DELEGATE_METHOD( OnlineReplyDelegate<MailboxListReply>, &MailboxRequestTracker::onMailList, this ) );
    }

    void MailboxRequestTracker::onMailList( const OnlineResult<MailboxListReply>& result )
    {
        ++_revision;
        if ( result.isOk() )
            SW_LOG_INFO_ID( "MailboxRequestTracker.MailList", "mail list: %# mails", result._reply._listMail.size() );
        else if ( result._bConnectionLost == SW_FALSE ) // 새 우편마다 스스로 다시 읽는 목록이다. 로그아웃이 날아가던 읽기를 끊는 것은 정상이다
            SW_LOG_WARNING_ID( "MailboxRequestTracker.MailListFailed", "mail list failed (error %#)", result._errorCode );
    }

    void MailboxRequestTracker::requestClaimAll( OnlineSessionSubsystem& session )
    {
        (void)session.get<MailboxClient>().call<MailboxClaimAllMethod>( SW_DELEGATE_METHOD( OnlineReplyDelegate<MailboxClaimReply>, &MailboxRequestTracker::onClaimAll, this ) );
    }

    void MailboxRequestTracker::onClaimAll( const OnlineResult<MailboxClaimReply>& result )
    {
        if ( result.isOk() == false )
            SW_LOG_WARNING_ID( "MailboxRequestTracker.ClaimAllFailed", "claiming all mail failed (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
    }

    void MailboxRequestTracker::requestSendParcel( OnlineSessionSubsystem& session, string_view recipientName, const LedgerAssetAmount& attachment, bool bCashOnDelivery )
    {
        MailboxParcelRequest request;
        request._recipientName = string( recipientName );
        request._listAttachment.push_back( attachment );
        request._bCashOnDelivery = bCashOnDelivery ? SW_TRUE : SW_FALSE;
        (void)session.get<MailboxClient>().call<MailboxSendParcelMethod>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<MailboxParcelReply>, &MailboxRequestTracker::onParcelSent, this ) );
    }

    void MailboxRequestTracker::onParcelSent( const OnlineResult<MailboxParcelReply>& result )
    {
        ++_revision;
        if ( result.isOk() )
        {
            ++_parcelSentCount;
            return;
        }
        ++_parcelRefusedCount;
        SW_LOG_INFO_ID( "MailboxRequestTracker.ParcelRefused", "parcel refused (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
    }

    const MailView* MailboxRequestTracker::findFirstParcel( const OnlineSessionSubsystem& session )
    {
        for ( const MailView& mail : session.get<MailboxClient>().getMails() )
        {
            if ( mail._titleKey == MailboxProtocol::kParcelTitleKey && mail._state != ServiceMailState::Claimed )
                return &mail;
        }
        ++_revision;
        ++_parcelRefusedCount;
        SW_LOG_INFO_ID( "MailboxRequestTracker.ParcelMissing", "the mail list has no unclaimed parcel" );
        return nullptr;
    }

    void MailboxRequestTracker::requestClaimFirstParcel( OnlineSessionSubsystem& session )
    {
        if ( const MailView* const pParcel = findFirstParcel( session ) )
            requestClaimParcel( session, pParcel->_mailKey, pParcel->_type );
    }

    void MailboxRequestTracker::requestClaimParcel( OnlineSessionSubsystem& session, const string& mailKey, MailboxMailType type )
    {
        (void)session.get<MailboxClient>().call<MailboxClaimMethod>( MailboxMailRequest{ mailKey, type },
                                                                     SW_DELEGATE_METHOD( OnlineReplyDelegate<MailboxClaimReply>, &MailboxRequestTracker::onParcelClaimed, this ) );
    }

    void MailboxRequestTracker::onParcelClaimed( const OnlineResult<MailboxClaimReply>& result )
    {
        ++_revision;
        if ( result.isOk() )
        {
            ++_parcelClaimedCount;
            return;
        }
        ++_parcelRefusedCount;
        SW_LOG_INFO_ID( "MailboxRequestTracker.ParcelClaimRefused", "parcel claim refused (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
    }

    void MailboxRequestTracker::requestReturnFirstParcel( OnlineSessionSubsystem& session )
    {
        if ( const MailView* const pParcel = findFirstParcel( session ) )
            requestReturnParcel( session, pParcel->_mailKey, pParcel->_type );
    }

    void MailboxRequestTracker::requestReturnParcel( OnlineSessionSubsystem& session, const string& mailKey, MailboxMailType type )
    {
        (void)session.get<MailboxClient>().call<MailboxReturnParcelMethod>( MailboxMailRequest{ mailKey, type },
                                                                            SW_DELEGATE_METHOD( OnlineReplyDelegate<MailboxResultReply>, &MailboxRequestTracker::onParcelReturned, this ) );
    }

    void MailboxRequestTracker::onParcelReturned( const OnlineResult<MailboxResultReply>& result )
    {
        ++_revision;
        if ( result.isOk() )
        {
            ++_parcelReturnedCount;
            // 반송은 클라이언트 목록 캐시를 고치지 않는다 — 다시 읽어 화면에서 뺀다
            if ( OnlineSessionSubsystem* const pSession = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>() )
                requestMailList( *pSession );
            return;
        }
        ++_parcelRefusedCount;
        SW_LOG_INFO_ID( "MailboxRequestTracker.ParcelReturnRefused", "parcel return refused (error %#, result %#)", result._errorCode, static_cast<int32>( result._reply._result ) );
    }
} // namespace sw
