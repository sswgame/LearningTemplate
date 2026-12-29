/**
 * @file ShopScreen.h
 * @brief 상점 화면입니다. 구매 공급자(`IShopPurchaseProvider` — 오프라인 · 온라인)의 상품 목록을 줄마다 단추로 보이고, 고르면 확인 대화 상자 → 구매 → 결과 글을 보입니다.
 * @details 문서(`.ui.xml`)는 호출하는 게임이 경로를 준다. 갖출 위젯: 상품 줄을 담을 가상 목록 `Offers`(`ListViewWidget`), 잔액 글 `Balance`, 상태 글 `Status`, 명령 `Close` 단추
 *          (견본: `Content/common/resource/ui/shop/shop.ui.xml`). 화면 스택 · 확인 대화 상자 · 패드 포커스는 엔진 런타임 UI 의 것을 그대로 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/Menu/ConfirmDialogScreen.h"
#include "Engine/UI/Screen/UIScreen.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/IShopPurchaseProvider.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @class ShopViewModel @brief 상점 문서가 `{bind:_balance}` · `{bind:_status}` 로 읽는 값입니다. */
    REFLECT()
    class SW_GAME_API ShopViewModel : public UIViewModel
    {
    public:
        REFLECT_BODY( Override );

        void setBalance( const string& text ) { (void)set( _balance, text ); }
        void setStatus( const string& text ) { (void)set( _status, text ); }

    private:
        PROPERTY( DisplayName = "Balance" )
        string _balance{};
        PROPERTY( DisplayName = "Status" )
        string _status{};
    };

    class UISubsystem;

    /**
     * @class ShopScreen
     * @brief 상점 목록 → 구매 확인 → 결과 화면입니다(상용 상점의 목록 · 상세 · 확인 · 결과 · 재화 표시 흐름).
     * @details - 구매 확인 · 답을 기다리는 동안 새 고르기를 버린다(중복 누름). 공급자도 기다리는 구매가 있으면 `Busy` 로 답한다 — 두 겹이다.
     *          - 잔액이 모자라면 확인 창을 띄우지 않고 상태 글로 알린다(공급자 잔액 기준 — 온라인이면 서버 원장의 사본). 그래도 공급자 · 서버가 정본이라 그 답을 그대로 보인다.
     *          - 실패해도 화면은 재화를 되돌리지 않는다(온라인은 서버가 정본). 잔액은 공급자의 갱신 번호가 바뀔 때마다 다시 읽는다.
     *          - 답은 화면 핸들로 찾는다 — 답이 오기 전에 화면이 닫혔으면 결과를 로그로만 남긴다.
     *          - 공급자는 화면보다 오래 살아야 합니다(빌려 쓴다).
     */
    REFLECT( Abstract )
    class SW_GAME_API ShopScreen : public UIScreen
    {
    public:
        REFLECT_BODY( Override );

        static constexpr const utf8* kOffersName = "Offers";

        ShopScreen( const UIScreenDef& desc, unique_ptr<Widget> root );
        ~ShopScreen() override;

        /** @brief 문서 @p documentPath 로 화면을 열고 공급자 @p provider 를 겁니다. 문서를 열지 못하면 무효 핸들입니다. */
        [[nodiscard]] static UIScreenHandle open( UISubsystem& ui, string_view documentPath, IShopPurchaseProvider& provider );

        /** @brief 화면 명령(`UIScreen::runCommand`)입니다. 누른 상품 줄(`getCommandSource`)의 구매 확인 창을 엽니다. 줄 단추는 `rebuild` 가 단다. */
        FUNCTION( Category = "Shop Command", Tooltip = "Ask to confirm buying the pressed offer row" )
        void pick();
        /** @brief 공급자의 갱신 번호가 바뀌었으면 줄과 잔액을 다시 만듭니다. */
        void onTick( float32 deltaSeconds ) override;

        /** @brief 끝난 구매 수입니다(감시 값 `Shop.PurchaseCount` — 성공 · 실패 모두). */
        uint32 getFinishedCount() const { return _finishedCount; }
        /** @brief 마지막 구매 결과입니다(아직 없으면 상태가 `Rejected` 인 빈 영수증). */
        const ShopPurchaseReceipt& getLastReceipt() const { return _lastReceipt; }
        /** @brief 구매 확인 · 답을 기다리는 중이면 true 입니다. */
        bool isBusy() const { return _bBusy == SW_TRUE; }

    private:
        friend struct ShopScreenTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 확인 대화 상자의 답입니다. 확인이면 확인 창이 보인 상품(@p confirmed)이 그대로 있을 때만 공급자에 구매를 맡깁니다. */
        static void onConfirmed( UISubsystem& ui, UIScreenHandle shop, const ShopOffer& confirmed, ConfirmDialogResult result );
        /** @brief 공급자의 구매 답입니다. 화면이 남아 있으면 결과를 보입니다. */
        static void onPurchased( UISubsystem& ui, UIScreenHandle shop, const ShopPurchaseReceipt& receipt );
        /** @brief 공급자가 먼저 사라졌습니다(`IShopPurchaseProvider::registerScreen`) — 공급자를 놓고 화면을 닫습니다. */
        void          onProviderReleased();
        void          applyReceipt( const ShopPurchaseReceipt& receipt );
        void          rebuild();
        void          setStatus( const string& text );
        static string makeRowText( const ShopOffer& offer );
        /**
         * @brief 확인 창이 보인 상품 @p confirmed 를 지금 목록 @p listOffer 에서 찾습니다. 같은 id 가 없거나 단가 · 재화가 바뀌었으면 nullptr 입니다.
         * @details 확인 창이 떠 있는 동안 목록이 다시 만들어질 수 있다(잠금 풀림 · 재고 · 서버 목록). 줄 번호로 찾으면 사용자가 확인하지 않은 상품이나 값으로 산다.
         */
        static const ShopOffer* findConfirmedOffer( const vector<ShopOffer>& listOffer, const ShopOffer& confirmed );

    private:
        vector<ShopOffer>      _listOffer;
        ShopPurchaseReceipt    _lastReceipt;
        IShopPurchaseProvider* _pProvider;
        uint32                 _shownRevision;
        uint32                 _finishedCount;
        uint8                  _bBuilt;
        uint8                  _bBusy;     ///< 확인 창이 떠 있거나 구매 답을 기다린다 — 새 고르기를 버린다
        ShopViewModel          _viewModel; ///< 문서가 바인딩으로 읽는 글(`{bind:…}`) — 화면이 위젯 이름으로 찾아 쓰지 않는다
    };
} // namespace sw
