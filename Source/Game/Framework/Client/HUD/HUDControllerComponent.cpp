#include "pch.h"

#include "Game/Framework/Client/HUD/HUDControllerComponent.h"

#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/Screen/UIScreenDocuments.h"
#include "Engine/UI/Screen/UIScreenStack.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    HUDControllerComponent::HUDControllerComponent( GameObject& owner )
        : Component{ owner }
        , _pUISubsystem{ nullptr }
        , _screen{}
        , _pScreenBuild{}
        , _pViewModel{ nullptr }
        , _viewModelWatch{}
        , _viewModelSubscription{}
    {
        _viewModelWatch._pOwner = this;
    }

    HUDControllerComponent::~HUDControllerComponent()
    {
        linkUISystem( nullptr );
    }

    void HUDControllerComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        UISubsystem* pUI = GameInstanceSubsystem::findSubsystem<UISubsystem>();
        linkUISystem( pUI != nullptr && pUI->isInitialized() ? pUI : nullptr );
    }

    void HUDControllerComponent::onEndPlay()
    {
        linkUISystem( nullptr );
        Component::onEndPlay();
    }

    void HUDControllerComponent::linkUISystem( UISubsystem* pUISystem )
    {
        if ( _pUISubsystem == pUISystem )
            return;
        closeScreen();
        _pUISubsystem = pUISystem;
        beginScreenBuild();
    }

    UIScreen* HUDControllerComponent::getScreen() const
    {
        return _screen.find();
    }

    Widget* HUDControllerComponent::findWidget( const hashed_string& name ) const
    {
        const UIScreen* pScreen = getScreen();
        return pScreen != nullptr ? pScreen->getTree().findWidgetByName( name ) : nullptr;
    }

    void HUDControllerComponent::beginScreenBuild()
    {
        const bool bCannotOpenScreen = _pUISubsystem == nullptr || _documentPath.empty() || getScreen() != nullptr;
        if ( bCannotOpenScreen )
            return;
        _pScreenBuild = make_unique<UIScreenBuild>( _pUISubsystem->getScreenDocuments(), _documentPath, AssetTagSet{} );
    }

    bool HUDControllerComponent::continueBeginPlay()
    {
        if ( _pScreenBuild == nullptr )
            return true;
        if ( _pScreenBuild->step() )
            return false;
        optional<UIScreenContent> content = _pScreenBuild->takeContent();
        _pScreenBuild.reset();
        if ( content.has_value() == false )
            return true; // 짓기가 까닭을 남겼다
        _screen           = UIOwnedScreen( *_pUISubsystem, _pUISubsystem->openScreen<UIScreen>( std::move( *content ) ) );
        UIScreen* pScreen = getScreen();
        if ( pScreen != nullptr )
            pScreen->setViewModel( _pViewModel );
        if ( pScreen != nullptr && pScreen->getDesc()._layer != UILayer::HUD )
            SW_LOG_WARNING_ID( "HUDController.HUDDocumentNotHUD", "HUD document '%#' is not on the HUD layer - it takes focus and may block game input", _documentPath.c_str() );
        return true;
    }

    void HUDControllerComponent::closeScreen()
    {
        _pScreenBuild.reset();
        // 닫기는 지연이라(닫기 애니메이션 · 다음 update) 그동안 뷰모델이 먼저 지워질 수 있다 — 지금 뗀다.
        UIScreen* pScreen = _pUISubsystem != nullptr ? _pUISubsystem->getScreenStack().findScreen( _screen.getHandle() ) : nullptr; // 사람이 먼저 닫아 닫히는 중이어도 뗀다
        if ( pScreen != nullptr )
            pScreen->setViewModel( nullptr );
        _screen.reset();
    }

    bool HUDControllerComponent::attachViewModel( UIViewModel* pViewModel )
    {
        if ( _pViewModel == pViewModel )
            return true;
        if ( _pViewModel != nullptr && pViewModel != nullptr )
        {
            const TypeInfo* pHeldType      = _pViewModel->getTypeInfo();
            const TypeInfo* pRequestedType = pViewModel->getTypeInfo();
            SW_LOG_ERROR_ID( "HUDController.HUDAlreadyHoldsView", "HUD '%#' already holds view model %# - %# was attached; one HUD serves one game view model", _documentPath.c_str(),
                             pHeldType != nullptr ? pHeldType->_name.c_str() : "<unreflected>", pRequestedType != nullptr ? pRequestedType->_name.c_str() : "<unreflected>" );
            return false;
        }
        _viewModelSubscription.reset();
        _pViewModel = pViewModel;
        if ( _pViewModel != nullptr )
            _viewModelSubscription = _pViewModel->subscribeListener( _viewModelWatch );
        applyViewModelToScreen();
        return true;
    }

    void HUDControllerComponent::applyViewModelToScreen()
    {
        UIScreen* pScreen = getScreen();
        if ( pScreen != nullptr )
            pScreen->setViewModel( _pViewModel );
    }

    void HUDControllerComponent::ViewModelWatch::onViewModelDestroyed( UIViewModel& viewModel )
    {
        // 게임이 뷰모델을 먼저 지웠다 — 화면의 바인딩은 스스로 풀리고, 여기서는 빌린 주소를 버린다.
        if ( _pOwner == nullptr || _pOwner->_pViewModel != &viewModel )
            return;
        _pOwner->_viewModelSubscription.reset();
        _pOwner->_pViewModel = nullptr;
        _pOwner->applyViewModelToScreen();
    }
} // namespace sw
