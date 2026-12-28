#include "pch.h"

#include "Engine/UI/Menu/ConfirmDialogScreen.h"

#include "Core/Log/Logger.h"

#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/UI/UISubsystem.h"

namespace sw
{
    void ConfirmDialogViewModel::apply( const ConfirmDialogDesc& desc )
    {
        (void)set( _title, desc._title );
        (void)set( _message, desc._message );
        (void)set( _acceptText, desc._acceptText );
        (void)set( _cancelText, desc._cancelText );
    }

    ModalDialogScreen::ModalDialogScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : UIScreen{ desc, std::move( root ) }
        , _bFinished{ SW_FALSE }
    {
    }

    ModalDialogScreen::~ModalDialogScreen() = default;

    void ModalDialogScreen::accept()
    {
        finish( ConfirmDialogResult::Accepted );
    }

    void ModalDialogScreen::cancel()
    {
        finish( ConfirmDialogResult::Cancelled );
    }

    bool ModalDialogScreen::onBack()
    {
        cancel();
        return true;
    }

    void ModalDialogScreen::finish( ConfirmDialogResult result )
    {
        if ( _bFinished == SW_TRUE )
            return; // 답은 한 번 — 닫기 애니메이션 중 다시 누른 것 · 같은 프레임의 두 번째 단추
        _bFinished = SW_TRUE;
        answer( result );
    }

    ConfirmDialogScreen::ConfirmDialogScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : ModalDialogScreen{ desc, std::move( root ) }
        , _viewModel{}
        , _onResult{}
    {
        setViewModel( &_viewModel );
    }

    ConfirmDialogScreen::~ConfirmDialogScreen()
    {
        setViewModel( nullptr );
    }

    UIScreenHandle ConfirmDialogScreen::open( UISubsystem& ui, const ConfirmDialogDesc& desc, const ResultDelegate& onResult )
    {
        const bool bMissingText = desc._title.empty() || desc._message.empty() || desc._acceptText.empty() || desc._cancelText.empty();
        if ( bMissingText || onResult.isBound() == false )
        {
            SW_LOG_ERROR_ID( "ConfirmDialogScreen.ConfirmDialogNeedsTitle", "Confirm dialog needs a title, a message, both button texts and a result handler - '%#' was not opened",
                             desc._message.c_str() );
            return kInvalidUIScreenHandle;
        }
        // 문서를 열지 못하면 무효 핸들이다 — openScreen 이 까닭을 남겼다
        return ui.openScreen<ConfirmDialogScreen>( ui.getEngineDefaultAssets()._uiConfirmDialog.get(), [&desc, &onResult]( ConfirmDialogScreen& screen )
        {
            screen.present( desc, onResult );
            return true;
        } );
    }

    void ConfirmDialogScreen::present( const ConfirmDialogDesc& desc, const ResultDelegate& onResult )
    {
        if ( hasFinished() )
            return;
        _viewModel.apply( desc );
        _onResult = onResult;
        if ( desc._bFocusCancel )
            setDefaultFocus( hashed_string( kCancelCommand ) ); // 단추 이름이 명령 글과 같다
    }

    void ConfirmDialogScreen::answer( ConfirmDialogResult result )
    {
        close();
        invokeOnce( _onResult, result );
    }
} // namespace sw
