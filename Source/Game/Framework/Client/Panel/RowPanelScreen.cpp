#include "pch.h"

#include "Game/Framework/Client/Panel/RowPanelScreen.h"

#include "Engine/UI/Interface/WidgetVisibility.h"
#include "Engine/UI/Layout/BoxPanel.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/UI/Widgets/ButtonWidget.h"
#include "Engine/UI/Widgets/ImageWidget.h"
#include "Engine/UI/Widgets/ListViewWidget.h"
#include "Engine/UI/Widgets/TextInputWidget.h"
#include "Engine/UI/Widgets/TextWidget.h"

namespace sw
{
    namespace
    {
        struct RowPanelScreenInternal
        {
            static constexpr const utf8* kRowCommand   = "Row";
            static constexpr const utf8* kCloseCommand = "Close";
            static constexpr float32     kIconSize     = 32.0f;
            static constexpr float32     kIconSpacing  = 8.0f;

            static unique_ptr<Widget> makeRow()
            {
                unique_ptr<ButtonWidget> button = make_unique<ButtonWidget>();
                button->setCommand( hashed_string( kRowCommand ) );
                unique_ptr<BoxPanel> box = make_unique<BoxPanel>(); // 그림 · 글 순서(가로)
                box->setSpacing( kIconSpacing );
                unique_ptr<ImageWidget> image = make_unique<ImageWidget>();
                image->setImageSize( float2{ kIconSize, kIconSize } );
                (void)box->addChild( std::move( image ) );
                (void)box->addChild( make_unique<TextWidget>() );
                (void)button->addChild( std::move( box ) );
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

    optional<int32> RowPanelScreen::findNthRow( const vector<PanelRow>& listRow, int32 verb, int32 nth )
    {
        int32 seen = 0;
        for ( int32 row = 0; row < static_cast<int32>( listRow.size() ); ++row )
        {
            if ( listRow[static_cast<size_t>( row )]._command == verb && seen++ == nth )
                return row;
        }
        return nullopt;
    }

    UIScreenHandle RowPanelScreen::open( UISubsystem& ui, string_view documentPath, const FillRowsDelegate& source, const RowClickedDelegate& action )
    {
        return open( ui, documentPath, source, action, RowRevisionDelegate{} );
    }

    UIScreenHandle RowPanelScreen::open( UISubsystem& ui, string_view documentPath, const FillRowsDelegate& source, const RowClickedDelegate& action, const RowRevisionDelegate& revision )
    {
        return ui.openScreen<RowPanelScreen>( documentPath, [&source, &action, &revision]( RowPanelScreen& screen )
        {
            screen._source   = source;
            screen._action   = action;
            screen._revision = revision;
            return screen.populateList();
        } );
    }

    void RowPanelScreen::onTick( float32 deltaSeconds )
    {
        UIScreen::onTick( deltaSeconds );
        if ( _revision.isBound() && _revision() != _shownRevision )
            refresh();
    }

    bool RowPanelScreen::populateList()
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
            button.setEnabled( panelRow._bEnabled && panelRow._command != 0 );
            BoxPanel&    box   = static_cast<BoxPanel&>( *button.getChild( 0 ) );
            ImageWidget& image = static_cast<ImageWidget&>( *box.getChild( 0 ) );
            image.setImagePath( panelRow._iconPath );
            image.setVisibility( panelRow._iconPath.empty() ? WidgetVisibility::Collapsed : WidgetVisibility::Visible );
            static_cast<TextWidget*>( box.getChild( 1 ) )->setText( panelRow._label );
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

    string RowPanelScreen::getInputText() const
    {
        const TextInputWidget* const pInput = getTree().findWidget<TextInputWidget>( hashed_string( kInputName ) );
        return pInput != nullptr ? pInput->getText() : string{};
    }

    bool RowPanelScreen::setInputText( string_view text )
    {
        TextInputWidget* const pInput = getTree().findWidget<TextInputWidget>( hashed_string( kInputName ) );
        if ( pInput == nullptr )
            return false;
        pInput->setText( text );
        return true;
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
