#include "pch.h"

#include "Game/Framework/Client/Panel/RowPanelScreen.h"

#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/UI/Widgets/ButtonWidget.h"
#include "Engine/UI/Widgets/ListViewWidget.h"
#include "Engine/UI/Widgets/TextWidget.h"

namespace sw
{
    namespace
    {
        struct RowPanelScreenInternal
        {
            static constexpr const utf8* kRowCommand   = "Row";
            static constexpr const utf8* kCloseCommand = "Close";

            static unique_ptr<Widget> makeRow()
            {
                unique_ptr<ButtonWidget> button = make_unique<ButtonWidget>();
                button->setCommand( hashed_string( kRowCommand ) );
                (void)button->addChild( make_unique<TextWidget>() );
                return button;
            }
        };
    } // namespace

    RowPanelScreen::RowPanelScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : UIScreen{ desc, std::move( root ) }
        , _source{}
        , _action{}
        , _revision{}
        , _listRow{}
        , _shownRevision{ 0 }
    {
    }

    RowPanelScreen::~RowPanelScreen() = default;

    UIScreenHandle RowPanelScreen::open( UISubsystem& ui, string_view documentPath, const RowSource& source, const RowAction& action )
    {
        return open( ui, documentPath, source, action, RowRevision{} );
    }

    UIScreenHandle RowPanelScreen::open( UISubsystem& ui, string_view documentPath, const RowSource& source, const RowAction& action, const RowRevision& revision )
    {
        return ui.openScreen<RowPanelScreen>( documentPath, [&source, &action, &revision]( RowPanelScreen& screen )
        {
            screen._source   = source;
            screen._action   = action;
            screen._revision = revision;
            return screen.buildList();
        } );
    }

    void RowPanelScreen::onTick( float32 deltaSeconds )
    {
        UIScreen::onTick( deltaSeconds );
        if ( _revision.isBound() && _revision() != _shownRevision )
            refresh();
    }

    bool RowPanelScreen::buildList()
    {
        ListViewWidget* const pRows = findListView( kRowsName );
        if ( pRows == nullptr )
            return false;
        pRows->setRowFactory( SW_DELEGATE_LAMBDA( ListViewWidget::RowFactoryDelegate, []()
        { return RowPanelScreenInternal::makeRow(); } ) );
        pRows->setRowBinder( SW_DELEGATE_LAMBDA( ListViewWidget::RowBinderDelegate, [this]( Widget& row, uint32 itemIndex )
        {
            if ( itemIndex >= _listRow.size() )
                return;
            const PanelRow& panelRow = _listRow[itemIndex];
            ButtonWidget&   button   = static_cast<ButtonWidget&>( row );
            button.setEnabled( panelRow._bEnabled && panelRow._verb != 0 );
            static_cast<TextWidget*>( button.getChild( 0 ) )->setText( panelRow._label );
        } ) );
        refresh();
        return true;
    }

    void RowPanelScreen::refresh()
    {
        _listRow.clear();
        if ( _revision.isBound() )
            _shownRevision = _revision();
        if ( _source.isBound() )
            _source( _listRow );
        ListViewWidget* const pRows = findListView( kRowsName );
        if ( pRows != nullptr )
            pRows->setItemCount( static_cast<uint32>( _listRow.size() ) ); // 줄 위젯은 그대로 두고 다시 잇는다
    }

    bool RowPanelScreen::onCommand( const hashed_string& command, Widget& source )
    {
        if ( command == hashed_string( RowPanelScreenInternal::kCloseCommand ) )
        {
            close();
            return true;
        }
        if ( command != hashed_string( RowPanelScreenInternal::kRowCommand ) )
            return UIScreen::onCommand( command, source );
        const ListViewWidget*  pRows = getTree().findWidget<ListViewWidget>( hashed_string( kRowsName ) );
        const optional<uint32> index = pRows != nullptr ? pRows->findItemIndex( source ) : nullopt;
        if ( index.has_value() == false )
            return false;
        if ( _action.isBound() )
            _action( static_cast<int32>( *index ) );
        refresh();
        return true;
    }
} // namespace sw
