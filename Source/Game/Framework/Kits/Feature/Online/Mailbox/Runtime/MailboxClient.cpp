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
        , _newMailBuffer{}
    {
    }

    int32 MailboxClient::countUnread() const
    {
        return VectorUtil::countBy<&MailView::_state>( _listMail, ServiceMailState::Unread );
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
    }

    void MailboxClient::onCallSucceeded( MailboxMethod::MarkRead, const MailboxMailRequest& request, const MailboxResultReply& /*reply*/ )
    {
        const optional<int32> mailIndex = findMailIndex( request._mailKey );
        if ( mailIndex.has_value() == false )
            return;
        MailView& mail = _listMail[static_cast<size_t>( *mailIndex )];
        if ( mail._state == ServiceMailState::Unread )
            mail._state = ServiceMailState::Read;
    }

    void MailboxClient::onCallSucceeded( MailboxMethod::Claim, const MailboxMailRequest& request, const MailboxClaimReply& /*reply*/ )
    {
        const optional<int32> mailIndex = findMailIndex( request._mailKey );
        if ( mailIndex.has_value() == false )
            return;
        MailView& mail = _listMail[static_cast<size_t>( *mailIndex )];
        if ( mail._kind == MailboxMailKind::Campaign )
            VectorUtil::removeAt( _listMail, static_cast<size_t>( *mailIndex ) ); // 받은 캠페인은 목록에서 뺀다
        else
            mail._state = ServiceMailState::Claimed;
    }

    void MailboxClient::onCallSucceeded( MailboxMethod::Delete, const MailboxMailRequest& request, const MailboxResultReply& /*reply*/ )
    {
        const optional<int32> mailIndex = findMailIndex( request._mailKey );
        if ( mailIndex.has_value() == false )
            return;
        VectorUtil::removeAt( _listMail, static_cast<size_t>( *mailIndex ) );
    }

    void MailboxClient::onCallSucceeded( MailboxMethod::ReturnParcel, const MailboxMailRequest& request, const MailboxResultReply& /*reply*/ )
    {
        const optional<int32> mailIndex = findMailIndex( request._mailKey );
        if ( mailIndex.has_value() )
            VectorUtil::removeAt( _listMail, static_cast<size_t>( *mailIndex ) ); // 돌려보낸 소포는 우편함에 없다
    }
} // namespace sw

namespace sw
{
    SW_REGISTER_ONLINE_CLIENT( MailboxClient );
} // namespace sw
