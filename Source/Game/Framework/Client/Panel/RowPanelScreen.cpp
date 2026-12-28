#include "pch.h"

#include "Game/Framework/Client/Panel/RowPanelScreen.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/UI/Interface/WidgetVisibility.h"
#include "Engine/UI/Layout/BoxPanel.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/Widget/ButtonWidget.h"
#include "Engine/UI/Widget/ImageWidget.h"
#include "Engine/UI/Widget/ListViewWidget.h"
#include "Engine/UI/Widget/TextInputWidget.h"
#include "Engine/UI/Widget/TextWidget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/FunctionInfo.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        struct RowPanelScreenInternal
        {
            static constexpr float32 kIconSize    = 32.0f;
            static constexpr float32 kIconSpacing = 8.0f;

            static unique_ptr<Widget> makeRow()
            {
                unique_ptr<ButtonWidget> button = make_unique<ButtonWidget>();
                button->setCommand( hashed_string( "ClickRow" ) );  // 명령 함수 `RowPanelScreen::clickRow`
                unique_ptr<BoxPanel> box = make_unique<BoxPanel>(); // 그림 · 글 순서(가로)
                box->setSpacing( kIconSpacing );
                unique_ptr<ImageWidget> image = make_unique<ImageWidget>();
                image->setImageSize( float2{ kIconSize, kIconSize } );
                (void)box->addChild( std::move( image ) );
                (void)box->addChild( make_unique<TextWidget>() );
                (void)button->addChild( std::move( box ) );
                return button;
            }

            /** @brief @p type 이 내장 타입 @p T 이면 true 입니다. */
            template <typename T>
            static bool isBuiltin( const ReflectTypeOps* pType )
            {
                return pType != nullptr && pType->_builtinIndex == ReflectBuiltinOf<T>::kIndex;
            }

            /** @brief @p function 이 줄 명령의 꼴(`bool ( hashed_string, int32 )`)이면 true 입니다. 꼴이 다른 반사 함수는 인자를 잘못 읽으므로 부르지 않는다. */
            static bool isRowCommand( const FunctionInfo& function )
            {
                const bool bTwoArguments = function._invoker.isBound() && function.getParameterCount() == 2;
                return bTwoArguments && isBuiltin<bool>( function._pReturnType ) && isBuiltin<hashed_string>( function._parameterList[0]._pType ) && isBuiltin<int32>( function._parameterList[1]._pType );
            }
        };
    } // namespace

    RowPanelScreen::RowPanelScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : UIScreen{ desc, std::move( root ) }
        , _source{}
        , _action{}
        , _revision{}
        , _rows{}
        , _shownRevision{ 0 }
    {
    }

    RowPanelScreen::~RowPanelScreen() = default;

    bool RowPanelScreen::pressRow( Component& owner, const vector<PanelRow>& rows, int32 row )
    {
        if ( VectorUtil::isValidIndex( rows, row ) == false )
            return false;
        // NOLINTNEXTLINE(performance-unnecessary-copy-initialization): 사본이어야 한다 — 명령이 줄을 다시 만들 수 있다
        const PanelRow pressed = rows[static_cast<size_t>( row )];
        return pressed._command.empty() == false && pressed._bEnabled && runCommand( owner, pressed._command, pressed._id, pressed._argument );
    }

    optional<int32> RowPanelScreen::findNthRow( const vector<PanelRow>& rows, const hashed_string& command, int32 nth )
    {
        int32 seen = 0;
        if ( command.empty() )
            return nullopt; // 빈 이름은 머리 줄과 같다
        for ( int32 row = 0; row < static_cast<int32>( rows.size() ); ++row )
        {
            if ( rows[static_cast<size_t>( row )]._command == command && seen++ == nth )
                return row;
        }
        return nullopt;
    }

    bool RowPanelScreen::runCommand( Component& owner, const hashed_string& command, const hashed_string& id, int32 argument )
    {
        const TypeInfo* const     pType     = owner.getCachedTypeInfo();
        const FunctionInfo* const pFunction = pType != nullptr && command.empty() == false ? pType->findMethod( command ) : nullptr;
        if ( pFunction == nullptr || RowPanelScreenInternal::isRowCommand( *pFunction ) == false )
        {
            SW_LOG_ERROR_ID( "RowPanel.CommandUnknown", "'%#' 에 줄 명령 '%#' 이 없습니다 — `FUNCTION() bool 이름( const hashed_string& id, int32 argument )` 꼴의 함수만 줄 명령입니다", owner.getOwnerName().c_str(),
                             command.c_str() );
            return false;
        }
        // 컴포넌트는 기반이 하나라 기반 주소가 객체 주소다(반사 호출기는 `void*` 를 그 형식으로 읽는다).
        const TaskValue   result = pFunction->_invoker( &owner, TaskArgs{ id, argument } );
        const bool* const pDone  = result.getPointer<bool>();
        return pDone != nullptr && *pDone;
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
            if ( itemIndex >= _rows.size() )
                return;
            const PanelRow& panelRow = _rows[itemIndex];
            ButtonWidget&   button   = static_cast<ButtonWidget&>( row );
            button.setEnabled( panelRow._bEnabled && panelRow._command.empty() == false );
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
        _rows.clear();
        if ( _revision.isBound() )
            _shownRevision = _revision();
        if ( _source.isBound() )
            _source( _rows );
        ListViewWidget* const pRows = findListView( kRowsName );
        if ( pRows != nullptr )
            pRows->setItemCount( static_cast<uint32>( _rows.size() ) ); // 줄 위젯은 그대로 두고 다시 잇는다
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

    void RowPanelScreen::clickRow()
    {
        const Widget* const    pSource = getCommandSource();
        const ListViewWidget*  pRows   = getTree().findWidget<ListViewWidget>( hashed_string( kRowsName ) );
        const optional<uint32> index   = pRows != nullptr && pSource != nullptr ? pRows->findItemIndex( *pSource ) : nullopt;
        if ( index.has_value() == false )
        {
            refuseCommand(); // 목록의 줄이 아닌 단추가 냈다
            return;
        }
        if ( _action.isBound() )
            _action( static_cast<int32>( *index ) );
        refresh();
    }
} // namespace sw
