#include "pch.h"

#include "Game/Framework/Client/Shop/ShopScreen.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/UI/Widgets/ButtonWidget.h"
#include "Engine/UI/Widgets/ListViewWidget.h"
#include "Engine/UI/Widgets/TextWidget.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Wallet.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    ShopScreen::ShopScreen( const UIScreenDef& desc, unique_ptr<Widget> root )
        : UIScreen{ desc, std::move( root ) }
        , _listOffer{}
        , _lastReceipt{}
        , _pProvider{ nullptr }
        , _shownRevision{ 0 }
        , _finishedCount{ 0 }
        , _bBuilt{ SW_FALSE }
        , _bBusy{ SW_FALSE }
        , _viewModel{}
    {
        setViewModel( &_viewModel );
    }

    ShopScreen::~ShopScreen()
    {
        setViewModel( nullptr );
        if ( _pProvider != nullptr )
            _pProvider->unregisterScreen();
    }

    void ShopScreen::onProviderReleased()
    {
        _pProvider = nullptr;
        close();
    }

    UIScreenHandle ShopScreen::open( UISubsystem& ui, string_view documentPath, IShopPurchaseProvider& provider )
    {
        return ui.openScreen<ShopScreen>( documentPath, [&provider]( ShopScreen& screen )
        {
            screen._pProvider = &provider;
            provider.registerScreen( SW_DELEGATE_LAMBDA( Delegate<void()>, [pScreen = &screen]()
            { pScreen->onProviderReleased(); } ) );
            screen.rebuild();
            return true;
        } );
    }

    string ShopScreen::makeRowText( const ShopOffer& offer )
    {
        const string row = SW_LOCALIZED_MESSAGE( "Shop", "OfferRow" ).addKey( "item", offer._displayName ).addInteger( "price", offer._unitPrice ).addKey( "currency", offer._currency.c_str() ).str();
        if ( offer._stock == ShopOffer::kUnlimitedStock )
            return row;
        return SW_LOCALIZED_MESSAGE( "Shop", "OfferRowStock" ).addKey( "offer", row ).addInteger( "stock", offer._stock ).str();
    }

    bool ShopScreen::onCommand( const hashed_string& command, Widget& source )
    {
        if ( command == hashed_string( kCloseCommand ) )
        {
            close();
            return true;
        }
        if ( command != hashed_string( kPickCommand ) )
            return UIScreen::onCommand( command, source );
        UISubsystem* pUI = getUISystem();
        if ( pUI == nullptr || _pProvider == nullptr )
            return false;
        if ( _bBusy == SW_TRUE || _pProvider->isPurchasePending() )
            return true; // 확인 · 답을 기다리는 중의 누름은 버린다(중복 누름)
        const ListViewWidget*  pOffers = getTree().findWidget<ListViewWidget>( hashed_string( kOffersName ) );
        const optional<uint32> index   = pOffers != nullptr ? pOffers->findItemIndex( source ) : nullopt;
        if ( index.has_value() == false || *index >= _listOffer.size() )
            return false;
        const ShopOffer& offer = _listOffer[*index];
        int64            total = 0;
        if ( offer.computeTotal( 1, total ) == false )
        {
            setStatus( LocalizedText::makeEnumKey( ShopPurchaseStatus::Rejected ) );
            return true;
        }
        // 잔액은 공급자의 것(온라인이면 서버 원장의 사본)이다 — 모자라면 확인 창 없이 알린다. 정본 판정은 그래도 공급자가 한다.
        if ( Wallet::isCovered( _pProvider->getBalance( offer._currency ), total ) == false )
        {
            setStatus( LocalizedText::makeEnumKey( ShopPurchaseStatus::NotEnoughMoney ) );
            SW_LOG_INFO_ID( "ShopScreen.NotEnoughMoney", "Shop: not enough %# for '%#' (price %#)", offer._currency.c_str(), offer._offerID.c_str(), total );
            return true;
        }
        ConfirmDialogDesc desc{};
        desc._title   = SW_LOCKEYREF( "Shop", "ConfirmTitle" );
        desc._message = SW_LOCALIZED_MESSAGE( "Shop", "ConfirmMessage" ).addKey( "item", offer._displayName ).addInteger( "price", total ).addKey( "currency", offer._currency.c_str() ).str();
        if ( offer._oddsText.empty() == false )
        {
            desc._message = LocalizedMessage::join( "\n", vector<string>{ desc._message, offer._oddsText } );
            SW_LOG_INFO_ID( "ShopScreen.OddsDisclosed", "Shop: '%#' shows its odds before purchase: %#", offer._offerID.c_str(), offer._oddsText.c_str() );
        }
        desc._acceptText          = SW_LOCKEYREF( "Shop", "ConfirmAccept" );
        desc._cancelText          = SW_LOCKEYREF( "Shop", "ConfirmCancel" );
        const UIScreenHandle shop = getHandle();
        // 상품(글을 든다)을 값으로 캡처하면 인라인 버퍼(40 B)를 넘어 공유 사본으로 넘긴다.
        const shared_ptr<const ShopOffer> pConfirmed = make_shared<const ShopOffer>( offer );
        const UIScreenHandle              dialog     = ConfirmDialogScreen::open( *pUI, desc, SW_DELEGATE_LAMBDA( ConfirmDialogScreen::ResultDelegate, [pUI, shop, pConfirmed]( ConfirmDialogResult result )
                         { onConfirmed( *pUI, shop, *pConfirmed, result ); } ) );
        if ( dialog != kInvalidUIScreenHandle )
            _bBusy = SW_TRUE;
        return true;
    }

    const ShopOffer* ShopScreen::findConfirmedOffer( const vector<ShopOffer>& listOffer, const ShopOffer& confirmed )
    {
        for ( const ShopOffer& offer : listOffer )
        {
            if ( offer._offerID == confirmed._offerID )
                return offer._unitPrice == confirmed._unitPrice && offer._currency == confirmed._currency ? &offer : nullptr;
        }
        return nullptr;
    }

    void ShopScreen::onConfirmed( UISubsystem& ui, UIScreenHandle shop, const ShopOffer& confirmed, ConfirmDialogResult result )
    {
        ShopScreen* const pScreen = ui.findOpenScreen<ShopScreen>( shop );
        if ( pScreen == nullptr )
            return;
        ShopScreen& screen = *pScreen;
        screen._bBusy      = SW_FALSE;
        screen.rebuild(); // 확인 창이 떠 있던 동안의 공급자 목록으로 맞춘다
        if ( result != ConfirmDialogResult::Accepted || screen._pProvider == nullptr )
            return;
        const ShopOffer* pOffer = findConfirmedOffer( screen._listOffer, confirmed );
        if ( pOffer == nullptr )
        {
            screen.setStatus( LocalizedText::makeEnumKey( ShopPurchaseStatus::Rejected ) ); // 확인한 상품 · 값이 목록에서 바뀌었다. 다시 고르게 한다
            return;
        }
        // 재생 중 거절은 공급자 입구(`IShopPurchaseProvider::beginPurchase`)가 한다.
        screen._bBusy = SW_TRUE;
        screen.setStatus( SW_LOCKEYREF( "Shop", "Purchasing" ) );
        const ShopOffer offer = *pOffer; // 공급자가 바로 답해(오프라인) 목록을 다시 만들어도 안전하게 복사한다
        UISubsystem*    pUI   = &ui;
        screen._pProvider->beginPurchase( offer, 1, SW_DELEGATE_LAMBDA( ShopPurchaseDelegate, [pUI, shop]( const ShopPurchaseReceipt& receipt )
        { onPurchased( *pUI, shop, receipt ); } ) );
    }

    void ShopScreen::onPurchased( UISubsystem& ui, UIScreenHandle shop, const ShopPurchaseReceipt& receipt )
    {
        SW_LOG_INFO_ID( "ShopScreen.PurchaseFinished", "Shop: purchase of '%#' x%# finished: %# (paid %#, receipt %#)", receipt._offerID.c_str(), receipt._count,
                        getEnumName( receipt._status ), receipt._paid, receipt._receiptID.c_str() );
        ShopScreen* const pScreen = ui.findOpenScreen<ShopScreen>( shop );
        if ( pScreen == nullptr )
            return; // 답이 오기 전에 화면을 닫았다 — 정본은 공급자다
        pScreen->applyReceipt( receipt );
    }

    void ShopScreen::applyReceipt( const ShopPurchaseReceipt& receipt )
    {
        _lastReceipt = receipt;
        ++_finishedCount;
        _bBusy = SW_FALSE;
        setStatus( LocalizedText::makeEnumKey( receipt._status ) );
        rebuild();
    }

    void ShopScreen::onTick( float32 deltaSeconds )
    {
        UIScreen::onTick( deltaSeconds );
        if ( _pProvider == nullptr )
            return;
        if ( _bBuilt == SW_FALSE || _pProvider->getRevision() != _shownRevision )
            rebuild();
    }

    void ShopScreen::setStatus( const string& text )
    {
        _viewModel.setStatus( text );
    }

    void ShopScreen::rebuild()
    {
        if ( _pProvider == nullptr )
            return;
        ListViewWidget* pOffers = findListView( kOffersName );
        if ( pOffers == nullptr )
        {
            // 문서가 틀렸다. 본 판도 적는다. 적지 않으면 판이 0 이 아닌 공급자에서 `onTick` 이 판이 다르다고 보고 프레임마다 다시 지어 같은 오류를 낸다.
            _shownRevision = _pProvider->getRevision();
            _bBuilt        = SW_TRUE;
            return;
        }
        _pProvider->collectOffers( _listOffer );
        pOffers->setRowFactory( SW_DELEGATE_LAMBDA( ListViewWidget::RowFactoryDelegate, []()
        {
            unique_ptr<ButtonWidget> button = make_unique<ButtonWidget>();
            button->setCommand( hashed_string( kPickCommand ) );
            (void)button->addChild( make_unique<TextWidget>() );
            return unique_ptr<Widget>( std::move( button ) );
        } ) );
        pOffers->setRowBinder( SW_DELEGATE_LAMBDA( ListViewWidget::RowBinderDelegate, [this]( Widget& row, uint32 itemIndex )
        {
            ButtonWidget&    button = static_cast<ButtonWidget&>( row );
            const ShopOffer& offer  = _listOffer[itemIndex];
            // 구매 중에도 줄은 켜 둔다 — 고르기는 `_bBusy` 가 버리고, 끄면 확인 창이 닫힐 때 덮였던 줄로 포커스가 돌아오지 못한다(패드 사용자가 자리를 잃는다).
            button.setEnabled( offer._stock != 0 );
            // 줄 이름은 상품 순번이다(`Offer0` …) — 가상 목록이 줄을 다시 써도 포커스 · 시나리오가 상품으로 가리킨다.
            StringBuilder<constant::buffer::kMax32> nameBuilder;
            nameBuilder.appendFormat( "Offer%#", itemIndex );
            button.setName( hashed_string( nameBuilder.view() ) );
            static_cast<TextWidget*>( button.getChild( 0 ) )->setText( makeRowText( offer ) );
        } ) );
        pOffers->setItemCount( static_cast<uint32>( _listOffer.size() ) );
        // 잔액은 상품이 쓰는 재화마다 한 번(진열 순서).
        vector<string>        listBalance;
        vector<hashed_string> listShown;
        for ( const ShopOffer& offer : _listOffer )
        {
            if ( VectorUtil::addUnique( listShown, offer._currency ) == false )
                continue;
            listBalance.push_back( SW_LOCALIZED_MESSAGE( "Shop", "BalanceLine" ).addInteger( "amount", _pProvider->getBalance( offer._currency ) ).addKey( "currency", offer._currency.c_str() ).str() );
        }
        _viewModel.setBalance( LocalizedMessage::join( "  ", listBalance ) );
        _shownRevision = _pProvider->getRevision();
        _bBuilt        = SW_TRUE;
    }
} // namespace sw
