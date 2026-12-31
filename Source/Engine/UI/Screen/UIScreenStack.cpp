#include "pch.h"

#include "Engine/UI/Screen/UIScreenStack.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Base/Subsystem/GameTimeScaleSubsystem.h"
#include "Engine/UI/Input/UIInputRouter.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        struct UIScreenStackInternal
        {
            /** @brief @p pType 이 @p moduleName 의 타입이면 true 입니다. */
            static bool isTypeOfModule( const TypeInfo* pType, string_view moduleName )
            {
                return pType != nullptr && string_view( pType->_moduleName.c_str() ) == moduleName;
            }

            /** @brief 화면 클래스나 그 트리의 위젯 가운데 @p moduleName 의 타입이 있으면 true 입니다. */
            static bool usesTypeOfModule( const UIScreen& screen, string_view moduleName )
            {
                if ( isTypeOfModule( screen.getTypeInfo(), moduleName ) )
                    return true;
                vector<Widget*> listWidget;
                screen.getTree().collectWidgetsInDocumentOrder( listWidget );
                return ContainerUtil::containsIf( listWidget, [moduleName]( const Widget* pWidget )
                { return isTypeOfModule( pWidget->getTypeInfo(), moduleName ); } );
            }
        };
    } // namespace

    UIScreenStack::UIScreenStack( UISubsystem& ui )
        : _ui{ ui }
        , _listScreen{}
        , _listTickScratch{}
        , _listReopenDocument{}
        , _handleAllocator{}
        , _activeScreen{ kInvalidUIScreenHandle }
        , _arrLayerHideCount{}
        , _hiddenLayers{ UILayerMask::None }
        , _bPendingClose{ SW_FALSE }
        , _pauseRequest{}
        , _screenCloseTarget{ SW_DELEGATE_METHOD( Subscription::Target<uint64>::ReleaseFunction, &UIScreenStack::releaseOwnedScreen, this ) }
        , _layerHideTarget{ SW_DELEGATE_METHOD( Subscription::Target<uint64>::ReleaseFunction, &UIScreenStack::releaseLayerHideRequest, this ) }
    {
    }

    UIScreenStack::~UIScreenStack() = default;

    UIScreen* UIScreenStack::findScreen( UIScreenHandle handle ) const
    {
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            if ( screen->getHandle() == handle )
                return screen.get();
        }
        return nullptr;
    }

    UIScreen* UIScreenStack::findOpenScreen( UIScreenHandle handle ) const
    {
        UIScreen* const pScreen = findScreen( handle );
        return pScreen != nullptr && pScreen->isClosing() == false ? pScreen : nullptr;
    }

    const UIScreen* UIScreenStack::findTopOpenScreen( const TypeInfo& type ) const
    {
        for ( auto iter = _listScreen.rbegin(); iter != _listScreen.rend(); ++iter )
        {
            const UIScreen* const pScreen = iter->get();
            if ( pScreen->isClosing() == false && TypeCastUtil::isTypeDerivedFrom( pScreen->getTypeInfo(), &type ) )
                return pScreen;
        }
        return nullptr;
    }

    uint32 UIScreenStack::getMenuStackDepth() const
    {
        uint32 count = 0;
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            count += screen->isClosing() == false && screen->canTakeFocus() ? 1u : 0u;
        }
        return count;
    }

    bool UIScreenStack::isLoadingScreenShown() const
    {
        return ContainerUtil::containsIf( _listScreen, []( const unique_ptr<UIScreen>& screen )
        { return screen->isClosing() == false && screen->getDesc()._layer == UILayer::Loading; } );
    }

    bool UIScreenStack::isGameInputBlocked() const
    {
        return ContainerUtil::containsIf( _listScreen, []( const unique_ptr<UIScreen>& screen )
        { return screen->isClosing() == false && screen->shouldBlockLowerInput(); } );
    }

    bool UIScreenStack::needsCursor() const
    {
        const UIScreen* const pActive = getActiveScreen();
        return pActive != nullptr && pActive->getDesc()._bShowCursor;
    }

    uint32 UIScreenStack::getInputBarrierIndex( const vector<unique_ptr<UIScreen>>& listScreen )
    {
        for ( uint32 index = static_cast<uint32>( listScreen.size() ); index > 0; --index )
        {
            const UIScreen& screen = *listScreen[index - 1];
            if ( screen.receivesInput() && screen.shouldBlockLowerInput() )
                return index - 1;
        }
        return 0;
    }

    Subscription UIScreenStack::addLayerHideRequest( UILayerMask layers )
    {
        if ( layers == UILayerMask::None )
            return Subscription{};
        for ( uint32 layerIndex = 0; layerIndex < kUILayerCount; ++layerIndex )
        {
            if ( IUILayerVisibility::hasUILayer( layers, static_cast<UILayer>( layerIndex ) ) )
                ++_arrLayerHideCount[layerIndex];
        }
        rebuildHiddenLayers();
        return _layerHideTarget.makeSubscription( static_cast<uint64>( layers ) );
    }

    void UIScreenStack::releaseLayerHideRequest( uint64 layers )
    {
        for ( uint32 layerIndex = 0; layerIndex < kUILayerCount; ++layerIndex )
        {
            if ( IUILayerVisibility::hasUILayer( static_cast<UILayerMask>( layers ), static_cast<UILayer>( layerIndex ) ) == false )
                continue;
            SW_ASSERT( _arrLayerHideCount[layerIndex] > 0 ); // 구독 하나가 건 만큼만 내린다
            --_arrLayerHideCount[layerIndex];
        }
        rebuildHiddenLayers();
    }

    void UIScreenStack::rebuildHiddenLayers()
    {
        UILayerMask hidden = UILayerMask::None;
        for ( uint32 layerIndex = 0; layerIndex < kUILayerCount; ++layerIndex )
        {
            if ( _arrLayerHideCount[layerIndex] > 0 )
                hidden = EnumUtil::setFlag( hidden, IUILayerVisibility::toUILayerMask( static_cast<UILayer>( layerIndex ) ) );
        }
        _hiddenLayers = hidden;
    }

    UIScreenHandle UIScreenStack::push( unique_ptr<UIScreen> screen )
    {
        SW_ASSERT( screen != nullptr && screen->_pScreenStack == nullptr );
        _ui.completePaint(); // 그리기가 화면 목록을 돈다
        const UIScreenHandle handle = allocateHandle();
        screen->_pScreenStack       = this;
        screen->_handle             = handle;
        screen->_bClosing           = SW_FALSE;
        if ( screen->_animationPlayer.findAnimation( hashed_string( UIAnimation::kOpenName ) ) != nullptr )
            (void)screen->_animationPlayer.play( hashed_string( UIAnimation::kOpenName ) );
        // 같은 레이어의 끝(그 레이어에서 맨 위)에 끼운다.
        const UILayer layer = screen->getDesc()._layer;
        size_t        at    = _listScreen.size();
        while ( at > 0 && layer < _listScreen[at - 1]->getDesc()._layer )
        {
            --at;
        }
        _listScreen.insert( _listScreen.begin() + static_cast<ptrdiff_t>( at ), std::move( screen ) );
        refreshActiveScreen();
        return handle;
    }

    void UIScreenStack::closeScreen( UIScreenHandle handle )
    {
        _ui.completePaint(); // 닫기는 트리의 애니메이션과 화면의 닫힘 콜백을 돌린다
        UIScreen* const pScreen = findOpenScreen( handle );
        if ( pScreen == nullptr )
            return;
        pScreen->markClosing();
        _bPendingClose = SW_TRUE;
        // 닫기 애니메이션은 끝날 때까지 지우지 않는다(`applyPendingCloses`). 여는 애니메이션은 멈춘다.
        UIAnimationPlayer& player = pScreen->_animationPlayer;
        if ( player.findAnimation( hashed_string( UIAnimation::kCloseName ) ) != nullptr )
        {
            player.stop( hashed_string( UIAnimation::kOpenName ) );
            (void)player.play( hashed_string( UIAnimation::kCloseName ) );
        }
    }

    Subscription UIScreenStack::ownScreen( UIScreenHandle handle )
    {
        return _screenCloseTarget.makeSubscription( handle.getValue() );
    }

    void UIScreenStack::releaseOwnedScreen( uint64 handle )
    {
        closeScreen( UIScreenHandle{ static_cast<uint32>( handle ) } );
    }

    void UIScreenStack::applyPendingCloses()
    {
        if ( _bPendingClose == SW_FALSE )
            return;
        _bPendingClose = SW_FALSE;
        for ( uint32 index = static_cast<uint32>( _listScreen.size() ); index > 0; --index )
        {
            const UIScreen& screen = *_listScreen[index - 1];
            if ( screen.isClosing() == false )
                continue;
            // 닫기 애니메이션이 도는 화면은 끝날 때까지 남긴다(다음에 다시 본다).
            if ( screen._animationPlayer.isPlaying( hashed_string( UIAnimation::kCloseName ) ) )
            {
                _bPendingClose = SW_TRUE;
                continue;
            }
            destroyScreenAt( index - 1 );
        }
        refreshActiveScreen();
    }

    void UIScreenStack::updateScreens( float32 deltaSeconds )
    {
        // 틱이 화면을 올리고 닫을 수 있으므로(확인 창, 키 바인딩 창) 번호로 돌며 매번 다시 찾는다.
        _listTickScratch.clear();
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            if ( screen->isClosing() == false )
                _listTickScratch.push_back( screen->getHandle() );
        }
        for ( const UIScreenHandle handle : _listTickScratch )
        {
            UIScreen* const pScreen = findOpenScreen( handle );
            if ( pScreen != nullptr )
                pScreen->onTick( deltaSeconds );
        }
    }

    void UIScreenStack::reopenClosedScreens()
    {
        if ( _listReopenDocument.empty() )
            return;
        vector<string> listDocument;
        listDocument.swap( _listReopenDocument );
        for ( const string& documentPath : listDocument )
        {
            if ( _ui.openScreen<UIScreen>( documentPath ) == kInvalidUIScreenHandle )
                SW_LOG_ERROR_ID( "UISubsystem.ScreenDocumentCouldNot", "[UI] Screen document could not be reopened after module reload: %#", documentPath );
        }
    }

    void UIScreenStack::closeScreensOfModule( string_view moduleName )
    {
        _ui.getScreenDocuments().restartBuilds(); // 짓던 트리에 그 모듈의 위젯이 있을 수 있다 — 소멸자 코드가 있는 지금 지운다
        bool bClosed = false;
        for ( uint32 index = static_cast<uint32>( _listScreen.size() ); index > 0; --index )
        {
            const UIScreen& screen = *_listScreen[index - 1];
            if ( UIScreenStackInternal::usesTypeOfModule( screen, moduleName ) == false )
                continue;
            SW_LOG_WARNING_ID( "UI.ScreenClosedForModuleReload", "[UI] Screen %# closed for module reload - it holds types of module %#", screen.getHandle().getValue(), moduleName );
            // 문서로 연 기본 화면은 문서 경로로 다시 연다(새 이미지의 위젯 타입으로). 화면 클래스가 모듈의 것이면 다시 열 수 없다.
            const bool bScreenClassInModule = UIScreenStackInternal::isTypeOfModule( screen.getTypeInfo(), moduleName );
            if ( screen.getDocumentPath().empty() == false && bScreenClassInModule == false )
                _listReopenDocument.push_back( screen.getDocumentPath() );
            destroyScreenAt( index - 1 );
            bClosed = true;
        }
        if ( bClosed )
            refreshActiveScreen();
    }

    void UIScreenStack::closeGameScreens()
    {
        _ui.completePaint();
        // 겹치기 · 로딩 층은 든 쪽(알림 · 자막 · 로딩 화면 · 화면 전환)이 닫는다 — 타이틀 복귀는 지금 로딩 화면을 띄우는 중이다. 이미 닫히는 화면은 층과 무관하게 애니메이션을 끊는다.
        // 위젯 이벤트 안에서도 불리므로 지우지 않고 표시만 한다 — 다음 그리기 앞(`applyPendingCloses`)에 사라진다.
        for ( const unique_ptr<UIScreen>& screen : _listScreen )
        {
            const UILayer layer      = screen->getDesc()._layer;
            const bool    bGameOwned = layer != UILayer::Overlay && layer != UILayer::Loading;
            if ( bGameOwned == false && screen->isClosing() == false )
                continue;
            screen->markClosing();
            screen->_animationPlayer.stopAll();
            _bPendingClose = SW_TRUE;
        }
        _listReopenDocument.clear();
        syncPauseRequest();
    }

    void UIScreenStack::clear()
    {
        while ( _listScreen.empty() == false )
        {
            destroyScreenAt( static_cast<uint32>( _listScreen.size() ) - 1 );
        }
        _bPendingClose = SW_FALSE;
        _listReopenDocument.clear();
        refreshActiveScreen();
    }

    void UIScreenStack::destroyScreenAt( uint32 index )
    {
        _ui.completePaint(); // 그리기가 읽는 트리를 지우지 않는다
        const unique_ptr<UIScreen> screen = std::move( _listScreen[index] );
        VectorUtil::removeAt( _listScreen, static_cast<size_t>( index ) );
        screen->markClosing();                        // 닫기를 거치지 않고 지우는 길(`clear` · 모듈 내림)
        _ui.getInputRouter().removeScreen( *screen ); // 포인터와 포커스가 트리를 놓는다(트리가 지워질 때 포커스 매니저에게 알릴 일이 없다)
        screen->_pScreenStack = nullptr;
    }

    void UIScreenStack::refreshActiveScreen()
    {
        // 활성 화면은 맨 위에서 포커스를 받는 화면이다. 입력을 막는 화면(모달, 로딩)을 지나 내려가지 않는다.
        UIScreen* pNewActive = nullptr;
        for ( uint32 index = static_cast<uint32>( _listScreen.size() ); index > 0; --index )
        {
            UIScreen* const pScreen = _listScreen[index - 1].get();
            if ( pScreen->isClosing() )
                continue;
            if ( pScreen->canTakeFocus() )
            {
                pNewActive = pScreen;
                break;
            }
            if ( pScreen->shouldBlockLowerInput() )
                break;
        }

        UIInputRouter&  input      = _ui.getInputRouter();
        UIScreen* const pOldActive = getActiveScreen();
        if ( pNewActive != pOldActive )
        {
            UIFocusManager& focus = input.getFocusManager();
            if ( pOldActive != nullptr && focus.findFocusedTree() == &pOldActive->getTree() )
            {
                pOldActive->_lastFocused = focus.getFocusedWidget();
                focus.clearFocus();
            }
            _activeScreen = pNewActive != nullptr ? pNewActive->getHandle() : kInvalidUIScreenHandle;
            if ( pNewActive != nullptr )
                input.restoreFocus( *pNewActive );
        }

        // UI 액션은 활성 화면이 있을 때만 받는다. HUD 만 있으면 패드 A 는 게임의 것이다(UI 맵이 없으면 아무것도 하지 않는다).
        input.syncInputLayers( pNewActive, _ui.hasPauseMenu() );
        syncPauseRequest();
    }

    void UIScreenStack::syncPauseRequest()
    {
        const bool bPause = ContainerUtil::containsIf( _listScreen, []( const unique_ptr<UIScreen>& screen )
        { return screen->isClosing() == false && screen->getDesc()._bPausesGame; } );
        if ( bPause == false )
            _pauseRequest.reset();
        else if ( _pauseRequest.isActive() == false )
            _pauseRequest = engine::EngineScopeUtil::getSubsystem<GameTimeScaleSubsystem>().addPauseRequest( GamePauseReason::Player );
    }
} // namespace sw
