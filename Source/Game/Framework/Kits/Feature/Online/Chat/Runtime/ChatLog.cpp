#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Chat/Runtime/ChatLog.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRatingSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct ChatLogInternal
        {
            static bool isChatAllowed()
            {
                static const hashed_string s_chatRule( "social.chat" );
                return ContentRatingSubsystem::isAllowed( s_chatRule );
            }
        };
    } // namespace

    ChatLog::ChatLog()
        : _listLine{}
        , _listPolled{}
        , _pClient{ nullptr }
        , _accountRevision{ 0 }
        , _revision{ 0 }
        , _retryAfter{}
        , _lastResult{ ChatResult::Ok }
    {
    }

    bool ChatLog::initialize( ChatClient* pClient )
    {
        _consumerLease.release();
        _pClient = nullptr;
        if ( pClient != nullptr && pClient->acquireMessagePoller().claim( _consumerLease ) == false )
            return false;
        _pClient         = pClient;
        _accountRevision = pClient != nullptr ? pClient->getAccountRevision() : 0;
        return true;
    }

    void ChatLog::update()
    {
        if ( _pClient == nullptr )
            return;
        if ( _accountRevision != _pClient->getAccountRevision() ) // 앞 계정의 귓속말 · 채널 줄을 새 계정에 보이지 않는다
        {
            _accountRevision = _pClient->getAccountRevision();
            _listLine.clear();
            _lastResult = ChatServiceResult{ ChatResult::Ok };
            _retryAfter = Duration::zero();
            ++_revision;
        }
        _listPolled.clear();
        _pClient->acquireMessagePoller().moveAllTo( _consumerLease, _listPolled );
        if ( ChatLogInternal::isChatAllowed() == false )
            return; // 꺼내고 버린다 — 채팅이 막힌 기기는 받은 글도 보지 않는다
        ContentRatingSubsystem* const pRating = game::findSubsystem<ContentRatingSubsystem>();
        for ( ChatMessage& message : _listPolled )
        {
            if ( pRating != nullptr )
                (void)pRating->maskProfanity( message._text );
            appendMessage( std::move( message ) ); // 본문(최대 512 바이트)을 복사하지 않고 줄 목록으로 옮긴다
        }
    }

    bool ChatLog::send( string_view channelID, string_view text )
    {
        _retryAfter = Duration::zero();
        if ( text.empty() )
        {
            _lastResult = ChatServiceResult::fail( OnlineError::kInvalidRequest );
            ++_revision;
            return false;
        }
        if ( ChatLogInternal::isChatAllowed() == false )
        {
            _lastResult = ChatServiceResult::fail( OnlineError::kForbidden );
            ++_revision;
            return false;
        }
        if ( _pClient == nullptr )
        {
            _lastResult = ChatServiceResult::fail( OnlineError::kUnavailable );
            ++_revision;
            return false;
        }
        // 준비되지 않은 클라이언트는 이 호출 안에서 바로 onSendReply(오류)로 끝난다.
        ChatSendRequest request;
        request._channelID = string( channelID );
        request._text      = string( text );
        (void)_pClient->call<ChatMethod::Send>( request, SW_DELEGATE_METHOD( OnlineReplyDelegate<ChatMethod::Send>, &ChatLog::onSendReply, this ) );
        return true;
    }

    void ChatLog::appendMessage( ChatMessage&& message )
    {
        _listLine.push_back( std::move( message ) );
        if ( _listLine.size() > kMaxLines )
            _listLine.pop_front();
        ++_revision;
    }

    void ChatLog::onSendReply( const OnlineResult<ChatSendReply>& reply )
    {
        _lastResult = reply._errorCode != OnlineError::kOk ? ChatServiceResult::fail( reply._errorCode ) : ChatServiceResult{ reply._reply._result };
        _retryAfter = reply._reply._retryAfter;
        ++_revision;
    }
} // namespace sw
