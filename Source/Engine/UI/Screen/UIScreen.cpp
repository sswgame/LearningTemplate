#include "pch.h"

#include "Engine/UI/Screen/UIScreen.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ScopedRollback.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/UI/Binding/UIBindingManager.h"
#include "Engine/UI/Input/UIInputRouter.h"
#include "Engine/UI/Screen/UIGlobalCommandRegistrySubsystem.h"
#include "Engine/UI/Screen/UIScreenDocuments.h"
#include "Engine/UI/Screen/UIScreenStack.h"
#include "Engine/UI/Style/UIStyleResolver.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/Widget/ListViewWidget.h"
#include "Engine/UI/WidgetTree/UIFocusManager.h"
#include "Engine/UI/WidgetTree/Widget.h"

#include "Foundation/Reflection/FunctionInfo.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    UIScreen::UIScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : _tree{}
        , _desc{ desc }
        , _documentPath{}
        , _assetTagOverride{}
        , _themeOverride{}
        , _listBinding{}
        , _listStyleSheet{}
        , _styleResolver{}
        , _bindingManager{}
        , _animationPlayer{ _tree }
        , _pScreenStack{ nullptr }
        , _pCommandSource{ nullptr }
        , _handle{ kInvalidUIScreenHandle }
        , _bClosing{ SW_FALSE }
        , _bCommandRefused{ SW_FALSE }
        , _lastFocused{ kInvalidWidgetID }
    {
        _tree._pScreen = this;
        _tree.setRoot( std::move( root ) );
        _bindingManager = make_unique<UIBindingManager>( *this );
    }

    UIScreen::~UIScreen() = default;

    const TypeInfo* UIScreen::getTypeInfo() const
    {
        return StaticType();
    }

    UISubsystem* UIScreen::getUISubsystem() const
    {
        return _pScreenStack != nullptr ? &_pScreenStack->getUISubsystem() : nullptr;
    }

    bool UIScreen::isHiddenByLayer() const
    {
        return _pScreenStack != nullptr && IUILayerVisibility::hasUILayer( _pScreenStack->getHiddenLayers(), _desc._layer );
    }

    bool UIScreen::canTakeFocus() const
    {
        return _desc._bTakesFocus && _desc._layer != UILayer::HUD && _desc._layer != UILayer::Overlay;
    }

    const Widget* UIScreen::findFocusedWidget() const
    {
        if ( _pScreenStack == nullptr )
            return nullptr;
        const UIFocusManager& focus = _pScreenStack->getUISubsystem().getInputRouter().getFocusManager();
        return focus.findFocusedTree() == &_tree ? _tree.findWidgetByID( focus.getFocusedWidget() ) : nullptr;
    }

    void UIScreen::close()
    {
        if ( _pScreenStack != nullptr )
            _pScreenStack->closeScreen( _handle );
        else
            markClosing();
    }

    void UIScreen::markClosing()
    {
        if ( _bClosing == SW_TRUE )
            return;
        _bClosing = SW_TRUE;
        onClosing();
    }

    void UIScreen::onClosing()
    {
    }

    void UIScreen::assignContent( UIScreenContent&& content )
    {
        _documentPath     = std::move( content._documentPath );
        _assetTagOverride = std::move( content._assetTagOverride );
        _listBinding      = std::move( content._listBinding );
        _listStyleSheet   = std::move( content._listStyleSheet );
        _bindingManager->markRebind();
        _animationPlayer.stopAll(); // 트윈과 재생 중인 것은 옛 트리의 위젯 번호를 가리킨다
        _animationPlayer.setAnimations( std::move( content._listAnimation ) );
    }

    void UIScreen::rebuildTree( UIScreenContent&& content )
    {
        _tree.setRoot( std::move( content._root ) );
        _lastFocused = kInvalidWidgetID; // 옛 트리의 번호다
        assignContent( std::move( content ) );
        onTreeRebuilt();
    }

    void UIScreen::setStyleSheets( vector<shared_ptr<const UIStyleSheetAsset>> listSheet )
    {
        if ( _styleResolver == nullptr )
            _styleResolver = make_unique<UIStyleResolver>();
        _styleResolver->setSheets( std::move( listSheet ) );
        // 트리 전체를 다시 맞춘다. 루트의 Style 은 계산이 바뀐 만큼 자손으로 내려가며, 규칙이 바뀌었으므로 자손도 모두 표시한다.
        vector<Widget*> listWidget;
        _tree.collectWidgetsInDocumentOrder( listWidget );
        for ( Widget* const pWidget : listWidget )
        {
            pWidget->invalidate( WidgetDirty::Style );
        }
    }

    void UIScreen::addBinding( const UIBindingDef& binding )
    {
        _listBinding.push_back( binding );
        _bindingManager->markRebind();
    }

    void UIScreen::removeOrphanBindings()
    {
        const size_t removeCount = VectorUtil::removeIf( _listBinding, [this]( const UIBindingDef& binding )
        { return _tree.findWidgetByID( binding._widget ) == nullptr; } );
        if ( removeCount == 0 )
            return;
        _bindingManager->markRebind();
    }

    void UIScreen::setViewModel( UIViewModel* pViewModel )
    {
        _bindingManager->setViewModel( pViewModel );
    }

    ListViewWidget* UIScreen::findListView( const utf8* pName )
    {
        ListViewWidget* pList = _tree.findWidget<ListViewWidget>( hashed_string( pName ) );
        if ( pList == nullptr )
            SW_LOG_ERROR_ID( "UIScreen.DocumentNeedsListView", "Screen document %# needs a '%#' list view", getDocumentPath().c_str(), pName );
        return pList;
    }

    optional<uint32> UIScreen::findCommandRow( const utf8* pListName ) const
    {
        const ListViewWidget* const pList = _tree.findWidget<ListViewWidget>( hashed_string( pListName ) );
        return pList != nullptr && _pCommandSource != nullptr ? pList->findItemIndex( *_pCommandSource ) : nullopt;
    }

    void UIScreen::onWidgetValueEdited( Widget& widget, const hashed_string& propertyName )
    {
        _bindingManager->onWidgetValueEdited( widget, propertyName );
    }

    bool UIScreen::onBack()
    {
        close();
        return true;
    }

    bool UIScreen::onUnhandledAction( const hashed_string& /*action*/ )
    {
        return false;
    }

    void UIScreen::onTick( float32 /*deltaSeconds*/ )
    {
    }

    void UIScreen::onTreeRebuilt()
    {
    }

    Subscription UIScreen::registerCommand( const hashed_string& command, const UICommandDelegate& handler )
    {
        return _commandRegistry.addOverride( make_unique<UICommandDelegate>( handler ), "UI screen command", command.view() );
    }

    bool UIScreen::onCommand( const hashed_string& command, Widget& source )
    {
        if ( UIGlobalCommandRegistrySubsystem::tryExecuteFrom( _commandRegistry, command, source ) )
            return true;
        // 화면 클래스는 기반이 하나라 기반 주소가 객체 주소다(반사 호출기는 `void*` 를 그 형식으로 읽는다).
        const TypeInfo* const pType = getTypeInfo();
        if ( pType == nullptr )
            return false;
        // 명령 함수가 다른 명령을 내도(겹친 호출) 끝나면 바깥 호출의 위젯 · 거절 표시로 돌아온다.
        const ScopedRollback<Widget*> sourceScope{ _pCommandSource, &source };
        const ScopedRollback<uint8>   refusedScope{ _bCommandRefused, SW_FALSE };
        return runCommand( *pType, this, command ) && _bCommandRefused == SW_FALSE;
    }

    bool UIScreen::runCommand( const TypeInfo& type, void* pTarget, const hashed_string& command )
    {
        const FunctionInfo* const pFunction = type.findMethod( command );
        // 꼴이 다른 반사 함수는 문서의 글로 부르지 않는다 — 생성자는 살아 있는 객체 위에 새로 짓고, 인자를 받는 함수는 빈 인자를 잘못 읽는다.
        const bool bCallable = pFunction != nullptr && pFunction->_invoker.isBound();
        if ( bCallable == false || pFunction->_metadata->hasFlag( FunctionMetadataFlag::Constructor ) )
            return false;
        if ( pFunction->getParameterCount() != 0 || pFunction->_pReturnType != nullptr )
            return false;
        (void)pFunction->_invoker( pTarget, TaskArgs{} );
        return true;
    }

    void UIScreen::dispatchCommand( const hashed_string& command, Widget& source )
    {
        if ( command.empty() )
            return;
        const bool bHandled = onCommand( command, source ) || ( _pScreenStack != nullptr && engine::EngineScopeUtil::getSubsystem<UIGlobalCommandRegistrySubsystem>().tryExecute( command, source ) );
        if ( bHandled )
            return;
        const utf8* pOrigin = _documentPath.empty() ? "built in code" : _documentPath.c_str();
        if ( _pScreenStack != nullptr ) // 스택 밖 화면(미리보기 · 개발 화면)은 명령을 받을 게임 코드가 없다
            SW_LOG_WARNING_ID( "UIScreen.CommandWidgetNotHandled", "[UI] Command '%#' from widget '%#' is not handled by screen %# (%#)", command.c_str(), source.getName().c_str(), _handle.getValue(), pOrigin );
        else
            SW_LOG_INFO_ID( "UI.CommandNotWired", "[UI] Command '%#' from widget '%#' is not wired in this preview (%#)", command.c_str(), source.getName().c_str(), pOrigin );
    }
} // namespace sw
