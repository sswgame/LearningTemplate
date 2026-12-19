#include "pch.h"

#include "Engine/UI/Menu/ConfirmDialogScreen.h"

#include "Core/Log/Logger.h"

#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/UI/UISubsystem.h"

namespace sw
{
    ConfirmDialogViewModel::ConfirmDialogViewModel()
        : UIViewModel{}
    {
    }

    ConfirmDialogViewModel::~ConfirmDialogViewModel() = default;

    const TypeInfo* ConfirmDialogViewModel::getTypeInfo() const
    {
        return StaticType();
    }

    void ConfirmDialogViewModel::apply( const ConfirmDialogDesc& desc )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _title, desc._title );
        (void)SW_SET_VIEW_MODEL_FIELD( _message, desc._message );
        (void)SW_SET_VIEW_MODEL_FIELD( _acceptText, desc._acceptText );
        (void)SW_SET_VIEW_MODEL_FIELD( _cancelText, desc._cancelText );
    }

    AnswerDialogScreen::AnswerDialogScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : UIScreen{ desc, std::move( root ) }
        , _bFinished{ SW_FALSE }
    {
    }

    AnswerDialogScreen::~AnswerDialogScreen() = default;

    bool AnswerDialogScreen::onCommand( const hashed_string& command, Widget& source )
    {
        if ( command == hashed_string( kAcceptCommand ) )
        {
            finish( ConfirmDialogResult::Accepted );
            return true;
        }
        if ( command == hashed_string( kCancelCommand ) )
        {
            finish( ConfirmDialogResult::Cancelled );
            return true;
        }
        return UIScreen::onCommand( command, source );
    }

    bool AnswerDialogScreen::onBack()
    {
        finish( ConfirmDialogResult::Cancelled );
        return true;
    }

    void AnswerDialogScreen::finish( ConfirmDialogResult result )
    {
        if ( _bFinished == SW_TRUE )
            return; // 답은 한 번 — 닫기 애니메이션 중 다시 누른 것 · 같은 프레임의 두 번째 단추
        _bFinished = SW_TRUE;
        answer( result );
    }

    ConfirmDialogScreen::ConfirmDialogScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : AnswerDialogScreen{ desc, std::move( root ) }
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
        ConfirmDialogScreen* const pScreen = ui.openScreenAs<ConfirmDialogScreen>( ui.getEngineDefaultAssets()._uiConfirmDialog.get() );
        if ( pScreen == nullptr )
            return kInvalidUIScreenHandle; // 문서를 열지 못했다 — openScreen 이 까닭을 남겼다
        pScreen->present( desc, onResult );
        return pScreen->getHandle();
    }

    void ConfirmDialogScreen::present( const ConfirmDialogDesc& desc, const ResultDelegate& onResult )
    {
        if ( hasFinished() )
            return;
        _viewModel.apply( desc );
        _onResult = onResult;
    }

    void ConfirmDialogScreen::answer( ConfirmDialogResult result )
    {
        close();
        invokeOnce( _onResult, result );
    }
} // namespace sw
