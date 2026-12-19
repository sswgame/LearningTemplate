#include "pch.h"

#include "Engine/UI/Menu/QuantityDialogScreen.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/UI/Widgets/SliderWidget.h"

namespace sw
{
    QuantityDialogViewModel::QuantityDialogViewModel()
        : UIViewModel{}
    {
    }

    QuantityDialogViewModel::~QuantityDialogViewModel() = default;

    const TypeInfo* QuantityDialogViewModel::getTypeInfo() const
    {
        return StaticType();
    }

    void QuantityDialogViewModel::setTitle( const string& title )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _title, title );
    }

    void QuantityDialogViewModel::setCount( int32 count )
    {
        (void)SW_SET_VIEW_MODEL_FIELD( _count, count );
    }

    QuantityDialogScreen::QuantityDialogScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : AnswerDialogScreen{ desc, std::move( root ) }
        , _viewModel{}
        , _onResult{}
        , _maxCount{ 1 }
        , _initialCount{ 1 }
    {
        setViewModel( &_viewModel );
    }

    QuantityDialogScreen::~QuantityDialogScreen()
    {
        setViewModel( nullptr );
    }

    UIScreenHandle QuantityDialogScreen::open( UISubsystem& ui, const string& title, int32 maxCount, int32 initialCount, const ResultDelegate& onResult )
    {
        const bool bArgumentsValid = maxCount >= 1 && title.empty() == false && onResult.isBound();
        if ( bArgumentsValid == false )
        {
            SW_LOG_ERROR_ID( "QuantityDialogScreen.QuantityDialogNeedsTitle", "Quantity dialog needs a title, a maximum of at least 1 and a result handler - '%#' (max %#) was not opened",
                             title.c_str(), maxCount );
            return kInvalidUIScreenHandle;
        }
        QuantityDialogScreen* const pScreen = ui.openScreenAs<QuantityDialogScreen>( ui.getEngineDefaultAssets()._uiQuantityDialog.get() );
        if ( pScreen == nullptr )
            return kInvalidUIScreenHandle; // 문서를 열지 못했다 — openScreen 이 까닭을 남겼다
        pScreen->present( title, maxCount, initialCount, onResult );
        return pScreen->getHandle();
    }

    void QuantityDialogScreen::present( const string& title, int32 maxCount, int32 initialCount, const ResultDelegate& onResult )
    {
        if ( hasFinished() )
            return;
        _maxCount     = MathUtil::max( maxCount, 1 );
        _initialCount = MathUtil::clamp( initialCount, 1, _maxCount );
        _onResult     = onResult;
        _viewModel.setTitle( title );
        _viewModel.setCount( _initialCount );
        SliderWidget* pAmount = getTree().findWidget<SliderWidget>( hashed_string( kAmountName ) );
        if ( pAmount != nullptr )
        {
            pAmount->setRange( 1.0f, static_cast<float32>( _maxCount ), 1.0f );
            pAmount->setValue( static_cast<float32>( _initialCount ) );
        }
    }

    int32 QuantityDialogScreen::getCount() const
    {
        const SliderWidget* pAmount = getTree().findWidget<SliderWidget>( hashed_string( kAmountName ) );
        // 슬라이더가 없는 문서는 처음 값 그대로다(고를 수 없는 창 — 문서 오류는 열 때 문서 생성 단계가 알린다).
        const int32 count = pAmount != nullptr ? MathUtil::roundToInt<int32>( pAmount->getValue() ) : _initialCount;
        return MathUtil::clamp( count, 1, _maxCount );
    }

    void QuantityDialogScreen::onTick( float32 deltaSeconds )
    {
        AnswerDialogScreen::onTick( deltaSeconds );
        _viewModel.setCount( getCount() );
    }

    void QuantityDialogScreen::answer( ConfirmDialogResult result )
    {
        const int32 count = result == ConfirmDialogResult::Accepted ? getCount() : 0; // 닫기 전에 슬라이더를 읽는다
        close();
        invokeOnce( _onResult, result, count );
    }
} // namespace sw
