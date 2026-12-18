#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Chat/Client/ChatScreen.h"

#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/String/fixed_string.h"

#include "Engine/Localization/LocalizedText.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/UI/Widgets/ListViewWidget.h"
#include "Engine/UI/Widgets/TextInputWidget.h"
#include "Engine/UI/Widgets/TextWidget.h"

namespace sw
{
    namespace
    {
        struct ChatScreenInternal
        {
            static constexpr const utf8* kLinesName   = "Lines";
            static constexpr const utf8* kInputName   = "Input";
            static constexpr const utf8* kSendCommand = "Send";

            static unique_ptr<Widget> makeRow()
            {
                unique_ptr<TextWidget> row = make_unique<TextWidget>();
                row->setLocalized( false ); // 플레이어가 친 글이다 — 키로 풀지 않는다
                return row;
            }
        };
    } // namespace

    ChatScreen::ChatScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : UIModelScreen{ desc, std::move( root ) }
        , _channelID{}
        , _model{}
        , _listRowText{}
    {
    }

    UIScreenHandle ChatScreen::open( UISubsystem& ui, string_view documentPath, ChatLog& model, string_view channelID )
    {
        const UIScreenHandle handle  = ui.openScreen<ChatScreen>( documentPath );
        UIScreen*            pScreen = ui.findScreen( handle );
        if ( pScreen == nullptr )
            return kInvalidUIScreenHandle;
        ChatScreen& screen = static_cast<ChatScreen&>( *pScreen );
        screen._model      = WeakRef<ChatLog>{ model };
        screen._channelID  = string( channelID );
        screen.rebuild();
        return handle;
    }

    string ChatScreen::makeStatusText( const ChatServiceResult& result, Duration retryAfter )
    {
        switch ( result._errorCode )
        {
            case OnlineError::kOk:
            {
                break;
            }
            case OnlineError::kInvalidRequest:
            {
                return SW_LOCKEYREF( "Chat", "InvalidMessage" );
            }
            case OnlineError::kUnauthenticated:
            {
                return SW_LOCKEYREF( "Chat", "SignIn" );
            }
            case OnlineError::kVersionMismatch:
            case OnlineError::kUpdateRequired:
            {
                return SW_LOCKEYREF( "Chat", "UpdateGame" );
            }
            case OnlineError::kRateLimited:
            {
                return SW_LOCKEYREF( "Chat", "TooFast" );
            }
            case OnlineError::kNotFound:
            {
                return SW_LOCKEYREF( "Chat", "MessageNotFound" ); // 신고한 메시지가 기록에 없다(아직 쓰이지 않았거나 보존 기간이 지났다)
            }
            default:
            {
                return SW_LOCKEYREF( "Chat", "Unavailable" );
            }
        }
        if ( result._result == ChatResult::Ok )
            return "";
        // 글이 쓰지 않는 인자는 무시된다(`ChatResult` 의 DisplayName 이 고른다). 와이어에서 온 모르는 값은 공통 키 `Enum.Unknown` 이다
        return LocalizedMessage( LocalizedText::makeEnumKey( result._result ) ).addInteger( "seconds", retryAfter.toMilliseconds() / constant::time::kMillisecondsPerSecond ).addInteger( "milliseconds", retryAfter.toMilliseconds() ).str();
    }

    bool ChatScreen::onCommand( const hashed_string& command, Widget& source )
    {
        using Internal        = ChatScreenInternal;
        ChatLog* const pModel = _model.get();
        if ( command == hashed_string( Internal::kSendCommand ) && pModel != nullptr )
        {
            TextInputWidget* pInput = getTree().findWidget<TextInputWidget>( hashed_string( Internal::kInputName ) );
            if ( pInput == nullptr )
            {
                SW_LOG_ERROR_ID( "ChatScreen.ChatDocumentNeedsText", "Chat document %# needs a '%#' text input", getDocumentPath().c_str(), Internal::kInputName );
                return false;
            }
            const string text = pInput->getText(); // 모델이 입력 줄을 건드리는 길은 없지만 복사해 두고 비운다
            if ( pModel->send( _channelID, text ) )
                pInput->setText( "" );
            return true;
        }
        return UIModelScreen::onCommand( command, source );
    }

    optional<uint64> ChatScreen::findModelRevision() const
    {
        const ChatLog* const pModel = _model.get();
        return pModel != nullptr ? optional<uint64>{ pModel->getRevision() } : nullopt;
    }

    void ChatScreen::updateModel()
    {
        if ( ChatLog* const pModel = _model.get() )
            pModel->update();
    }

    void ChatScreen::rebuild()
    {
        using Internal              = ChatScreenInternal;
        const ChatLog* const pModel = _model.get();
        if ( pModel == nullptr )
            return;
        ListViewWidget* pLines = getTree().findWidget<ListViewWidget>( hashed_string( Internal::kLinesName ) );
        if ( pLines == nullptr )
        {
            SW_LOG_ERROR_ID( "ChatScreen.ChatDocumentNeedsPanel", "Chat document %# needs a '%#' list view", getDocumentPath().c_str(), Internal::kLinesName );
            markShown( pModel->getRevision() ); // 문서가 틀렸다. 판이 바뀔 때까지 같은 오류를 되풀이하지 않는다
            return;
        }
        // 줄 글은 판마다 이 채널 줄로 다시 만든다. 줄 위젯은 목록이 보이는 만큼만 있고 글은 묶을 때 넣는다(기록은 ChatLog::kMaxLines 줄까지다).
        _listRowText.clear();
        for ( const ChatMessage& line : pModel->getLines() )
        {
            if ( line._channelID != _channelID )
                continue;
            // 보낸 이름(32 바이트)과 본문(ChatLimit::kMaxTextSize = 512 바이트)이 다 들어가는 크기다.
            fixed_string<constant::buffer::kMax1024> rowText;
            rowText.assignFormatTruncated( "[%#] %#", line._senderName, line._text );
            _listRowText.emplace_back( rowText.view() );
        }
        pLines->setRowFactory( SW_DELEGATE_LAMBDA( ListViewWidget::RowFactoryDelegate, []()
        { return Internal::makeRow(); } ) );
        pLines->setRowBinder( SW_DELEGATE_LAMBDA( ListViewWidget::RowBinderDelegate, [this]( Widget& row, uint32 itemIndex )
        { static_cast<TextWidget&>( row ).setText( _listRowText[itemIndex] ); } ) );
        const uint32 lineCount = static_cast<uint32>( _listRowText.size() );
        pLines->setItemCount( lineCount );
        if ( lineCount > 0 )
            pLines->scrollToItem( lineCount - 1 ); // 새 줄이 보이게 맨 아래로 내린다
        getStatusViewModel().setStatus( makeStatusText( pModel->getLastResult(), pModel->getRetryAfter() ) );
        markShown( pModel->getRevision() );
    }
} // namespace sw
