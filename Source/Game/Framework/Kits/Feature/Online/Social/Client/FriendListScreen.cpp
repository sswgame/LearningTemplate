#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Social/Client/FriendListScreen.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Localization/LocalizedText.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/UI/Widgets/ListViewWidget.h"
#include "Engine/UI/Widgets/TextWidget.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct FriendListScreenInternal
        {
            static constexpr const utf8* kFriendsName    = "Friends";
            static constexpr const utf8* kRefreshCommand = "Refresh";
            static constexpr const utf8* kCloseCommand   = "Close";

            static string makeRowText( const SocialPresence& entry )
            {
                LocalizedMessage row = entry._activity.empty() ? SW_LOCALIZED_MESSAGE( "FriendList", "Row" ) : SW_LOCALIZED_MESSAGE( "FriendList", "RowActivity" );
                (void)row.addText( "account", to_string( entry._accountID ) ).addKey( "presence", LocalizedText::makeEnumKey( entry._status ) );
                if ( entry._activity.empty() == false )
                    (void)row.addText( "activity", entry._activity );
                return row.str();
            }
        };
    } // namespace

    FriendListScreen::FriendListScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : UIScreen{ desc, std::move( root ) }
        , _model{}
        , _viewModel{}
    {
        setViewModel( &_viewModel );
    }

    FriendListScreen::~FriendListScreen()
    {
        setViewModel( nullptr );
    }

    UIScreenHandle FriendListScreen::open( UISubsystem& ui, string_view documentPath, FriendList& model )
    {
        return ui.openScreen<FriendListScreen>( documentPath, [&model]( FriendListScreen& screen )
        {
            screen._model.bind( model );
            if ( model.getState() == AsyncLoadState::Idle )
                (void)model.refresh(); // 실패는 모델이 Failed 로 보이고 rebuild 가 상태 글로 적는다
            screen.rebuild();
            return true;
        } );
    }

    unique_ptr<Widget> FriendListScreen::makeRow()
    {
        return make_unique<TextWidget>();
    }

    void FriendListScreen::bindRow( Widget& row, const SocialPresence& entry )
    {
        static_cast<TextWidget&>( row ).setText( FriendListScreenInternal::makeRowText( entry ) );
    }

    bool FriendListScreen::onCommand( const hashed_string& command, Widget& source )
    {
        using Internal = FriendListScreenInternal;
        if ( command == hashed_string( Internal::kCloseCommand ) )
        {
            close();
            return true;
        }
        if ( command == hashed_string( Internal::kRefreshCommand ) )
        {
            if ( FriendList* const pModel = _model.get() )
                (void)pModel->refresh(); // 묻는 중이면 보내지 않는다 — 상태 글이 이미 받는 중이다
            return true;
        }
        return UIScreen::onCommand( command, source );
    }

    void FriendListScreen::onTick( float32 deltaSeconds )
    {
        UIScreen::onTick( deltaSeconds );
        FriendList* const pModel = _model.findOrClose( *this );
        if ( pModel == nullptr )
            return;
        pModel->update();
        if ( _model.isStale() )
            rebuild();
    }

    void FriendListScreen::rebuild()
    {
        using Internal                 = FriendListScreenInternal;
        const FriendList* const pModel = _model.get();
        if ( pModel == nullptr )
            return;
        WidgetTree&     tree     = getTree();
        ListViewWidget* pFriends = tree.findWidget<ListViewWidget>( hashed_string( Internal::kFriendsName ) );
        if ( pFriends == nullptr )
        {
            SW_LOG_ERROR_ID( "FriendListScreen.FriendListDocumentNeeds", "Friend list document %# needs a '%#' list view", getDocumentPath().c_str(), Internal::kFriendsName );
            _model.markShown(); // 문서가 틀렸다 — 프레임마다 같은 오류를 되풀이하지 않는다
            return;
        }
        // 줄은 목록이 보이는 만큼만 만들고 다시 쓴다(친구 수와 무관하다). 항목 수를 다시 넣으면 모든 줄을 다시 잇는다.
        pFriends->setRowFactory( SW_DELEGATE_LAMBDA( ListViewWidget::RowFactoryDelegate, []()
        { return makeRow(); } ) );
        pFriends->setRowBinder( SW_DELEGATE_LAMBDA( ListViewWidget::RowBinderDelegate, [this]( Widget& row, uint32 itemIndex )
        {
            if ( const FriendList* const pBound = _model.get() ) // 줄은 다음 배치에서 이어진다 — 그 사이 모델이 사라졌을 수 있다
                bindRow( row, pBound->getEntries()[itemIndex] );
        } ) );
        const vector<SocialPresence>& listEntry = pModel->getEntries();
        pFriends->setItemCount( static_cast<uint32>( listEntry.size() ) );
        string statusText;
        switch ( pModel->getState() )
        {
            case AsyncLoadState::Idle:
            {
                statusText = SW_LOCKEYREF( "FriendList", "Idle" );
                break;
            }
            case AsyncLoadState::Pending:
            {
                statusText = SW_LOCKEYREF( "FriendList", "Loading" );
                break;
            }
            case AsyncLoadState::Ready:
            {
                statusText = listEntry.empty() ? SW_LOCKEYREF( "FriendList", "None" ) : SW_LOCKEYREF( "FriendList", "Title" );
                if ( pModel->getPendingRequestCount() > 0 )
                    statusText = SW_LOCALIZED_MESSAGE( "FriendList", "PendingRequests" ).addKey( "title", statusText ).addInteger( "count", static_cast<int64>( pModel->getPendingRequestCount() ) ).str();
                break;
            }
            case AsyncLoadState::Failed:
            {
                statusText = SW_LOCALIZED_MESSAGE( "FriendList", "LoadFailed" ).addInteger( "error", static_cast<int64>( pModel->getErrorCode() ) ).str();
                break;
            }
        }
        _viewModel.setStatus( statusText );
        _model.markShown();
    }
} // namespace sw
