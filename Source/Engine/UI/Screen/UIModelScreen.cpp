#include "pch.h"

#include "Engine/UI/Screen/UIModelScreen.h"

#include "Core/Log/Logger.h"

#include "Engine/Localization/LocalizedText.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/UI/Widgets/ListViewWidget.h"

namespace sw
{
    namespace
    {
        struct UIModelScreenInternal
        {
            static constexpr const utf8* kCloseCommand   = "Close";
            static constexpr const utf8* kRefreshCommand = "Refresh";
        };
    } // namespace

    UIModelScreen::UIModelScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : UIScreen{ desc, std::move( root ) }
        , _shownRevision{ 0 }
        , _bBuilt{ SW_FALSE }
        , _viewModel{}
    {
        setViewModel( &_viewModel );
    }

    UIModelScreen::~UIModelScreen()
    {
        setViewModel( nullptr );
    }

    bool UIModelScreen::onCommand( const hashed_string& command, Widget& source )
    {
        using Internal = UIModelScreenInternal;
        if ( command == hashed_string( Internal::kCloseCommand ) )
        {
            close();
            return true;
        }
        if ( command == hashed_string( Internal::kRefreshCommand ) && refreshModel() )
            return true;
        return UIScreen::onCommand( command, source );
    }

    void UIModelScreen::onTick( float32 deltaSeconds )
    {
        UIScreen::onTick( deltaSeconds );
        if ( findModelRevision().has_value() == false )
        {
            close(); // 모델을 소유한 쪽(게임 인스턴스)이 먼저 내려갔다 — 화면도 함께 닫는다
            return;
        }
        updateModel();
        const optional<uint64> revision = findModelRevision();
        if ( revision.has_value() == false )
            return;
        if ( _bBuilt == false || *revision != _shownRevision )
            rebuild();
    }

    void UIModelScreen::markShown( uint64 revision )
    {
        _shownRevision = revision;
        _bBuilt        = SW_TRUE;
    }

    ListViewWidget* UIModelScreen::findListView( const utf8* pName, uint64 revision )
    {
        ListViewWidget* pList = getTree().findWidget<ListViewWidget>( hashed_string( pName ) );
        if ( pList == nullptr )
        {
            SW_LOG_ERROR_ID( "UIModelScreen.DocumentNeedsListView", "Model screen document %# needs a '%#' list view", getDocumentPath().c_str(), pName );
            markShown( revision );
        }
        return pList;
    }

    string UIModelScreen::makeListStatus( AsyncLoadState state, bool bEmpty, int64 errorCode, const UIListStatusKeys& keys )
    {
        switch ( state )
        {
            case AsyncLoadState::Idle:
            {
                return string( keys._pIdle );
            }
            case AsyncLoadState::Pending:
            {
                return string( keys._pLoading );
            }
            case AsyncLoadState::Ready:
            {
                return string( bEmpty ? keys._pEmpty : keys._pReady );
            }
            case AsyncLoadState::Failed:
            {
                return LocalizedMessage( keys._pLoadFailed ).addInteger( "error", errorCode ).str();
            }
        }
        return string{}; // 열거자를 모두 다뤘다 — 범위 밖 값은 글이 없다
    }
} // namespace sw
