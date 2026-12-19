#include "pch.h"

#include "Engine/UI/Screen/UIOwnedScreen.h"

#include "Core/Log/Logger.h"

#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/UISubsystem.h"

namespace sw
{
    UIOwnedScreen::UIOwnedScreen() noexcept
        : _closeSubscription{}
        , _pUISystem{ nullptr }
        , _handle{ kInvalidUIScreenHandle }
    {
    }

    UIOwnedScreen::UIOwnedScreen( UISubsystem& ui, UIScreenHandle handle )
        : UIOwnedScreen{}
    {
        if ( handle == kInvalidUIScreenHandle )
            return;
        _closeSubscription = ui.ownScreen( handle );
        _pUISystem         = &ui;
        _handle            = handle;
    }

    UIOwnedScreen::~UIOwnedScreen() = default;

    UIOwnedScreen::UIOwnedScreen( UIOwnedScreen&& other ) noexcept
        : _closeSubscription{ std::move( other._closeSubscription ) }
        , _pUISystem{ other._pUISystem }
        , _handle{ other._handle }
    {
        other._handle = kInvalidUIScreenHandle;
    }

    UIOwnedScreen& UIOwnedScreen::operator=( UIOwnedScreen&& other ) noexcept
    {
        if ( this != &other )
        {
            _closeSubscription = std::move( other._closeSubscription ); // 지금 화면을 닫는다
            _pUISystem         = other._pUISystem;
            _handle            = other._handle;
            other._handle      = kInvalidUIScreenHandle;
        }
        return *this;
    }

    void UIOwnedScreen::reset() noexcept
    {
        _closeSubscription.reset();
        _handle = kInvalidUIScreenHandle;
    }

    UIScreen* UIOwnedScreen::find() const
    {
        UIScreen* const pScreen = _closeSubscription.isActive() ? _pUISystem->findScreen( _handle ) : nullptr;
        return pScreen != nullptr && pScreen->isClosing() == false ? pScreen : nullptr;
    }

    UIOverlayScreen::UIOverlayScreen() noexcept
        : _screen{}
        , _bFailed{ SW_FALSE }
    {
    }

    UIScreen* UIOverlayScreen::acquire( UISubsystem& ui, string_view documentPath )
    {
        UIScreen* pScreen = _screen.find();
        if ( pScreen != nullptr || _bFailed )
            return pScreen;
        _screen = UIOwnedScreen( ui, ui.openScreen( documentPath ) ); // 남이 닫은 화면이면 그 핸들을 놓고 다시 연다
        pScreen = _screen.find();
        if ( pScreen == nullptr )
        {
            SW_LOG_ERROR_ID( "UIOverlayScreen.CouldNotOpen", "[UI] Overlay screen '%#' could not be opened - it is not shown", documentPath );
            markFailed();
        }
        return pScreen;
    }

    void UIOverlayScreen::markFailed() noexcept
    {
        _screen.reset();
        _bFailed = SW_TRUE;
    }
} // namespace sw
