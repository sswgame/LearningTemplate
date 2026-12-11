#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Mailbox/Runtime/MailboxClient.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Runtime/Online/Service/OnlineClientFactory.h"

namespace sw
{
    MailboxClient::MailboxClient()
        : _listMail{}
        , _newMailConsumerLock{}
        , _newMailBuffer{}
        , _revision{ 0 }
    {
    }

    void MailboxClient::onPush( MailboxMethod::NewMail, const MailboxNewMail& body )
    {
        MailboxNewMail newMail = body;
        _newMailBuffer.push( std::move( newMail ) );
    }

    int32 MailboxClient::countUnread() const
    {
        int32 unreadCount = 0;
        for ( const MailView& mail : _listMail )
        {
            unreadCount += mail._state == ServiceMailState::Unread ? 1 : 0;
        }
        return unreadCount;
    }

    optional<int32> MailboxClient::findMailIndex( const string& mailKey ) const
    {
        return VectorUtil::findIndexBy<&MailView::_mailKey, int32>( _listMail, mailKey );
    }

    void MailboxClient::onCallSucceeded( MailboxMethod::List, const MailboxListRequest& request, const MailboxListReply& reply )
    {
        if ( request._cursor.empty() == false )
            return;
        _listMail = reply._listMail;
        ++_revision;
    }

    void MailboxClient::onCallSucceeded( MailboxMethod::MarkRead, const MailboxMailRequest& request, const MailboxResultReply& reply )
    {
        (void)reply;
        const optional<int32> mailIndex = findMailIndex( request._mailKey );
        if ( mailIndex.has_value() == false )
            return;
        MailView& mail = _listMail[static_cast<size_t>( *mailIndex )];
        if ( mail._state == ServiceMailState::Unread )
            mail._state = ServiceMailState::Read;
        ++_revision;
    }

    void MailboxClient::onCallSucceeded( MailboxMethod::Claim, const MailboxMailRequest& request, const MailboxClaimReply& reply )
    {
        (void)reply;
        const optional<int32> mailIndex = findMailIndex( request._mailKey );
        if ( mailIndex.has_value() == false )
            return;
        MailView& mail = _listMail[static_cast<size_t>( *mailIndex )];
        if ( mail._kind == MailboxMailKind::Campaign )
            _listMail.erase( _listMail.begin() + static_cast<ptrdiff_t>( *mailIndex ) ); // 받은 캠페인은 목록에서 뺀다
        else
            mail._state = ServiceMailState::Claimed;
        ++_revision;
    }

    void MailboxClient::onCallSucceeded( MailboxMethod::Delete, const MailboxMailRequest& request, const MailboxResultReply& reply )
    {
        (void)reply;
        const optional<int32> mailIndex = findMailIndex( request._mailKey );
        if ( mailIndex.has_value() == false )
            return;
        _listMail.erase( _listMail.begin() + static_cast<ptrdiff_t>( *mailIndex ) );
        ++_revision;
    }
} // namespace sw

namespace sw
{
    SW_REGISTER_ONLINE_CLIENT( MailboxClient );
} // namespace sw
