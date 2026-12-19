#include "pch.h"

#include "Engine/UI/Screen/UIScreen.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/UI/Binding/UIBindingManager.h"
#include "Engine/UI/Input/UIInputRouter.h"
#include "Engine/UI/Screen/UIGlobalCommandRegistrySubsystem.h"
#include "Engine/UI/Style/UIStyleResolver.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/UIFocusManager.h"
#include "Engine/UI/WidgetTree/Widget.h"

namespace sw
{
    UIScreen::UIScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : _tree{}
        , _desc{ desc }
        , _documentPath{}
        , _assetTagOverride{}
        , _listBinding{}
        , _listStyleSheet{}
        , _styleResolver{}
        , _bindingManager{}
        , _animationPlayer{ _tree }
        , _mapCommandToHandler{}
        , _commandIDAllocator{}
        , _pUISystem{ nullptr }
        , _handle{ kInvalidUIScreenHandle }
        , _lastFocused{ kInvalidWidgetID }
        , _pushOrder{ 0 }
        , _bClosing{ SW_FALSE }
        , _bHiddenByLayer{ SW_FALSE }
        , _bReportsUnhandledCommands{ SW_TRUE }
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

    bool UIScreen::canTakeFocus() const
    {
        return _desc._bTakesFocus && _desc._layer != UILayer::HUD && _desc._layer != UILayer::Overlay;
    }

    const Widget* UIScreen::findFocusedWidget() const
    {
        if ( _pUISystem == nullptr )
            return nullptr;
        const UIFocusManager& focus = _pUISystem->getInputRouter().getFocusManager();
        return focus.getFocusedTree() == &_tree ? _tree.findWidgetByID( focus.getFocusedWidget() ) : nullptr;
    }

    void UIScreen::close()
    {
        if ( _pUISystem != nullptr )
            _pUISystem->closeScreen( _handle );
        else
            _bClosing = SW_TRUE;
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

    UIViewModel* UIScreen::getViewModel() const
    {
        return _bindingManager->getViewModel();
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

    bool UIScreen::onUnhandledAction( const hashed_string& action )
    {
        (void)action;
        return false;
    }

    void UIScreen::onTick( float32 deltaSeconds )
    {
        (void)deltaSeconds;
    }

    void UIScreen::onTreeRebuilt()
    {
    }

    Subscription UIScreen::registerCommand( const hashed_string& command, const UICommandDelegate& handler )
    {
        const uint64 id               = _commandIDAllocator.allocate();
        _mapCommandToHandler[command] = CommandEntry{ handler, id };
        return _subscriptions.issue( id );
    }

    void UIScreen::releaseSubscription( uint64 id )
    {
        // 명령은 화면마다 몇 개뿐이다. 교체된 옛 구독이면 같은 번호가 없어 할 일이 없다.
        for ( auto iter = _mapCommandToHandler.begin(); iter != _mapCommandToHandler.end(); ++iter )
        {
            if ( iter->second._id != id )
                continue;
            _mapCommandToHandler.erase( iter );
            return;
        }
    }

    bool UIScreen::onCommand( const hashed_string& command, Widget& source )
    {
        const auto iter = _mapCommandToHandler.find( command );
        if ( iter == _mapCommandToHandler.end() || iter->second._handler.isBound() == false )
            return false;
        // 처리 함수가 이 표를 고쳐도(명령 안에서 등록 · 해제) 돌고 있는 함수가 사라지지 않게 사본을 부른다(UIGlobalCommandRegistrySubsystem 와 같다).
        const UICommandDelegate handler = iter->second._handler;
        handler( command, source );
        return true;
    }

    void UIScreen::dispatchCommand( const hashed_string& command, Widget& source )
    {
        if ( command.empty() )
            return;
        const bool bHandled = onCommand( command, source ) || ( _pUISystem != nullptr && engine::getSubsystem<UIGlobalCommandRegistrySubsystem>().tryExecute( command, source ) );
        if ( bHandled )
            return;
        const utf8* pOrigin = _documentPath.empty() ? "built in code" : _documentPath.c_str();
        if ( _bReportsUnhandledCommands == SW_TRUE )
            SW_LOG_WARNING_ID( "UIScreen.CommandWidgetNotHandled", "[UI] Command '%#' from widget '%#' is not handled by screen %# (%#)", command.c_str(), source.getName().c_str(), _handle.getValue(), pOrigin );
        else
            SW_LOG_INFO_ID( "UI.CommandNotWired", "[UI] Command '%#' from widget '%#' is not wired in this preview (%#)", command.c_str(), source.getName().c_str(), pOrigin );
    }
} // namespace sw
