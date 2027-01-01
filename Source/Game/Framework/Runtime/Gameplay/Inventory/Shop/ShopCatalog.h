/**
 * @file ShopCatalog.h
 * @brief 지갑과 가게입니다. 통화를 여러 개 가진 지갑, XML 가게 카탈로그(재고, 가격, 배율, 재입고, 잠금 조건), 사기와 팔기, 시세를 다룹니다. 시세는 많이 팔면 값이 떨어지고 날마다 회복됩니다.
 * @details 식당 경영(재료 사기, 요리 팔기), JRPG 상점, 리썰 컴퍼니 터미널(매입률), 생활 게임(출하 시세)이 같은 규칙을 쓴다.
 *          아이템은 기존 `Inventory` 와 `ItemCatalog` 를 그대로 쓴다. 가격이 적혀 있지 않은 재고는 `ItemDef::_value` 를 가격으로 쓴다.
 *          이 파일은 오프라인과 로컬 상점을 위한 것이다. 온라인(서버 권위) 게임의 상점은 원장 위에 만든 Game_Economy 이고, 이때 지갑은 원장의 읽기 전용 사본(`EconomyBalanceSyncUtil`)이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/XML/XMLElementReadResult.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/Gameplay/Behavior/GameplayContext.h"

#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/IShopPurchaseProvider.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;
    class ItemCatalog;
    struct ItemDef;
    class Wallet;
    class XMLNode;

    /** @brief 가게 진열 항목 하나입니다. */
    REFLECT()
    struct SW_GAME_API ShopStockDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "item", Required, InheritKey )
        CatalogKey<ItemDef> _itemID{};
        PROPERTY( Name = "requires" )
        string        _requirement{}; ///< 잠금 조건 식입니다(공통 조건 · 동작, `ConditionExpr`). 비어 있으면 항상 열려 있습니다
        ConditionExpr _condition{};   ///< 읽을 때 `_requirement` 를 컴파일한 식
        /** @brief `_price` 가 이 값이면 아이템 정의의 값(`ItemDef::_value`)을 단가로 쓴다(적지 않음). */
        static constexpr int32 kUseItemValue = -1;
        /** @brief `_count` · 가게의 남은 재고가 이 값이면 재고가 무한이다. */
        static constexpr int32 kUnlimitedStock = -1;

        PROPERTY( Min = -1 )
        int32 _price{ kUseItemValue }; ///< 단가(`kUseItemValue` 이면 `ItemDef::_value`)
        PROPERTY( Min = -1 )
        int32 _count{ kUnlimitedStock }; ///< 처음 재고이자 최대 재고(`kUnlimitedStock` 이면 무한)
        PROPERTY( Min = 0 )
        int32 _restock{ 0 }; ///< 재입고할 때 더하는 수(최대 재고까지)
        /** @brief 값과 함께 치르는 재료(`<Cost item count/>`, 한 개를 살 때의 수)입니다. 비면 돈만 받는다. 물물 교환은 `price="0"` 과 함께 적는다(검은사막 · 몬스터 헌터의 재료 지불). */
        PROPERTY( Name = "Cost" )
        ItemStackList _cost{};

        /** @brief 단가를 적었는지입니다(아니면 아이템 값). */
        bool hasFixedPrice() const { return _price != kUseItemValue; }
        /** @brief 재고에 끝이 있는지입니다. */
        bool hasFiniteStock() const { return _count != kUnlimitedStock; }
        /** @brief 남은 재고 수 @p stockCount 가 끝이 있는 재고인지입니다(무한 재고는 `kUnlimitedStock` 로 든다). */
        static bool isFiniteStock( int32 stockCount ) { return stockCount != kUnlimitedStock; }
    };

    /** @brief 가게의 조건부 할인 하나입니다(`<Discount requires="reputationTier(npc.merchant) >= 1" multiplier="0.9"/>`). 단골 · 호감 단계의 값 할인에 씁니다. */
    REFLECT()
    struct SW_GAME_API ShopDiscountDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "requires", Required )
        string        _requirement{};
        ConditionExpr _condition{}; ///< 읽을 때 `_requirement` 를 컴파일한 식
        PROPERTY( Required, Min = 0.0, Max = 1.0, Units = ratio )
        float32 _multiplier{ 1.0f }; ///< 사는 값에 곱한다
    };

    /** @brief 가게 하나입니다. */
    REFLECT()
    struct SW_GAME_API ShopDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required )
        hashed_string _currency{}; ///< 이 가게가 받고 주는 통화
        PROPERTY( XMLForm = Repeated, Name = "Stock" )
        vector<ShopStockDef> _listStock{}; ///< 진열 순서
        PROPERTY( XMLForm = Repeated, Name = "Discount" )
        vector<ShopDiscountDef> _listDiscount{}; ///< 조건이 맞는 것 가운데 가장 싼 하나만 걸린다(겹쳐 곱하지 않는다)
        PROPERTY( Name = "refuses" )
        vector<hashed_string> _listRefusedCategory{}; ///< 사들이지 않는 분류("Quest", "Key" — `refuses` 목록은 손으로 푼다)
        PROPERTY( Min = 0.0 )
        float32 _buyMultiplier{ 1.0f }; ///< 손님이 살 때 값에 곱한다
        PROPERTY( Min = 0.0 )
        float32 _sellMultiplier{ 0.5f }; ///< 손님이 팔 때 값에 곱한다
        PROPERTY( Min = 0.0 )
        float32 _saturation{ 0.0f }; ///< 한 개 팔릴 때마다 그 아이템의 매입 시세가 떨어지는 양(0 이면 시세 없음)
        PROPERTY( Min = 0.0, Max = 1.0, Units = ratio )
        float32 _minSellFactor{ 0.2f }; ///< 시세의 하한
        PROPERTY( Name = "recovery", Min = 0.0 )
        float32 _recoveryPerDay{ 0.1f }; ///< 하루마다 시세가 1 로 돌아오는 양
        PROPERTY( Min = 0 )
        int32 _restockDays{ 1 }; ///< 재입고 주기(일). 0 이면 재입고하지 않는다
        PROPERTY( Min = 0, Required )
        int32 _buybackLimit{ 0 }; ///< 되사기 목록에 남기는 판매 수(넘치면 오래된 것부터 버린다). 필수 — 0 이면 판 아이템은 사라진다(WoW 상인은 12)
        PROPERTY( Min = 0 )
        int32 _rotationSize{ 0 }; ///< 한 번에 진열하는 항목 수(교체 진열). 0 이면 모두 진열한다
        PROPERTY( Min = 1 )
        int32 _rotationDays{ 1 }; ///< 진열을 바꾸는 주기(일)

        bool isRefusedCategory( const hashed_string& category ) const;
    };

    /**
     * @class ShopCatalog
     * @brief `<ShopCatalog><Shop id="general" currency="Gold" buyMultiplier="1" sellMultiplier="0.5" restockDays="1" saturation="0.05"
     *        minSellFactor="0.3" recovery="0.1" refuses="Quest,Key"><Stock item="potion" price="20" count="10" restock="10" requires="flagExpr"/>
     *        </Shop></ShopCatalog>` 를 읽습니다.
     */
    class SW_GAME_API ShopCatalog : public GameCatalog<ShopDef, XMLCatalog<ShopCatalog>>
    {
        friend class XMLCatalog<ShopCatalog>;

    public:
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). 타입 있는 참조 `AssetRef<ShopCatalog>` 가 접미사로 가른다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".shops.xml", AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `ShopCatalog.cpp` 의 줄이 로더를 더한다). */
        static constexpr AssetTypeDesc kAssetType{ "ShopCatalog", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };

    private:
        static constexpr const utf8* kXMLRootName = "ShopCatalog"; ///< 루트 원소(`XMLCatalog`)
        XMLElementReadResult         loadRoot( const XMLCatalogRoot& root, ValidationContext& context );
        [[nodiscard]] bool           loadShop( const XMLNode& node, ValidationContext& context );
    };

    /** @brief 공유 캐시는 이 카탈로그의 .cpp 가 인스턴스화합니다. 쓰는 쪽은 사본을 읽지 않고 `SharedAssetCache<ShopCatalog>::load` 로 한 벌을 받습니다. */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_GAME_API_EXTERN_TEMPLATE, ShopCatalog );

    /** @brief 사기와 팔기의 결과입니다. */
    ENUM( Data = "ShopPurchaseStatus" )
    enum class ShopResult : uint8
    {
        Ok              ENUMERATOR( Data = ShopPurchaseStatus::Succeeded ) = 0,
        UnknownShop     ENUMERATOR( Data = ShopPurchaseStatus::Rejected ),
        UnknownItem     ENUMERATOR( Data = ShopPurchaseStatus::Rejected ), ///< 가게가 팔지 않는 아이템(사기), 또는 카탈로그에 없는 아이템(팔기)
        InvalidCount    ENUMERATOR( Data = ShopPurchaseStatus::Rejected ),
        Locked          ENUMERATOR( Data = ShopPurchaseStatus::Rejected ), ///< 진열 항목의 조건이 맞지 않는다
        OutOfStock      ENUMERATOR( Data = ShopPurchaseStatus::OutOfStock ),
        NotEnoughMoney  ENUMERATOR( Data = ShopPurchaseStatus::NotEnoughMoney ),
        NoRoom          ENUMERATOR( Data = ShopPurchaseStatus::NoRoom ),         ///< 인벤토리에 공간(슬롯과 무게)이 없다
        Refused         ENUMERATOR( Data = ShopPurchaseStatus::Rejected ),       ///< 가게가 그 분류를 사들이지 않는다
        NotOwned        ENUMERATOR( Data = ShopPurchaseStatus::Rejected ),       ///< 팔 만큼 가지고 있지 않다
        WalletFull      ENUMERATOR( Data = ShopPurchaseStatus::Rejected ),       ///< 판 돈을 더하면 잔액이 int64 를 넘는다
        NotOnDisplay    ENUMERATOR( Data = ShopPurchaseStatus::OutOfStock ),     ///< 이번 교체 회차에 진열하지 않는다
        MissingMaterial ENUMERATOR( Data = ShopPurchaseStatus::NotEnoughMoney ), ///< 값으로 치를 재료가 모자라다
        Count,
    };

    /**
     * @class ShopManager
     * @brief 모든 가게의 재고, 시세, 가격 배율을 관리합니다. 카탈로그 두 개는 소유하지 않고 참조만 하므로 이 객체보다 오래 살아 있어야 합니다.
     * @details 사기 단가는 round( 값 × 가게 `buyMultiplier` × 사기 배율 × 조건이 맞는 할인 ) 이다. 팔기는 한 개씩 round( `ItemDef::_value` × `sellMultiplier` × 팔기 배율 × 시세 ) 를 더하고,
     *          한 개를 팔 때마다 시세가 `saturation` 만큼 떨어진다(하한은 `minSellFactor`). `advanceDay` 가 시세를 되돌리고 `restockDays` 마다 재입고한다.
     *          사기와 팔기는 전부 성공하거나 아무것도 바뀌지 않는다.
     */
    REFLECT( DevReflect )
    class SW_GAME_API ShopManager
    {
    public:
        /** @brief 가게에서 일어난 일 하나입니다. */
        struct Event
        {
            ENUM()
            enum class Type : uint8
            {
                Bought = 0, ///< 손님이 샀다
                Sold,       ///< 손님이 팔았다
                BoughtBack, ///< 손님이 판 것을 되샀다(`buyBack`, WoW `BuybackItem`)
                Restocked,  ///< 재입고(아이템마다 하나씩)
            };
            hashed_string _shopID{};
            hashed_string _itemID{};
            int64         _money{ 0 }; ///< 낸 돈이나 받은 돈
            int32         _count{ 0 };
            Type          _type{ Type::Bought };
        };

        /** @brief 가게 하나의 현재 상태입니다. */
        struct State
        {
            /**
             * @brief 되사기 목록의 판매 하나입니다. 판 조각을 개체 상태(내구도 · 꾸미기 · 뗀 부품)째 들고, 되사면 받은 돈 그대로 돌려받고 조각을 그대로 돌려준다.
             * @details id 로 다시 넣으면 닳은 장비가 새것이 된다 — 제작 대기열의 꺼낸 재료(`Crafter::Job::_listUnitInput`)와 같은 모양이다(WoW 의 Buyback 탭, Lyra 는 아이템 인스턴스를 옮긴다).
             */
            struct BuybackEntry
            {
                vector<InventorySlot> _listPiece{}; ///< 판 조각(`Inventory::takeItem` 이 꺼낸 그대로)
                hashed_string         _itemID{};
                int64                 _price{ 0 }; ///< 팔 때 받은 돈이자 되살 때 내는 돈
            };

            /** @brief 시세가 떨어진 아이템 하나입니다. */
            struct SellFactor
            {
                hashed_string _itemID{};
                float32       _factor{ 1.0f }; ///< 1 이면 보통
            };

            vector<BuybackEntry>  _listBuyback{}; ///< 되살 수 있는 판매(오래된 것이 앞). 길이는 `ShopDef::_buybackLimit` 까지
            hashed_string         _shopID{};
            vector<int32>         _listStockCount{};   ///< `ShopDef::_listStock` 과 같은 순서의 재고(-1 이면 무한)
            vector<SellFactor>    _listSellFactor{};   ///< 시세가 떨어진 아이템
            vector<hashed_string> _listExtraRefused{}; ///< 실행 중에 추가한 "사들이지 않는 분류"
            float32               _buyModifier{ 1.0f };
            float32               _sellModifier{ 1.0f };
            int32                 _daysSinceRestock{ 0 };
            int32                 _dayCount{ 0 }; ///< 지난 날 수. 교체 진열의 회차가 여기서 나온다
        };

        REFLECT_BODY( DevReflect );
        static constexpr StateFormatDesc kStateFormat{ "SHOP" };

        /**
         * @brief 가게 · 아이템 카탈로그를 빌려 모든 가게를 처음 재고로 엽니다. 가게가 없는 판은 줄 없는 가게 카탈로그를 준다.
         * @details 되파는 값보다 싸게 파는 진열이 있는 가게는 오류를 남기고 열지 않는다(사고 되팔기만으로 돈이 는다).
         *          카탈로그 없는 가게 관리자가 형식으로 없으므로 메서드가 널을 검사하지 않는다. 상태 읽기가 복사 · 이동 대입을 하므로 카탈로그는 포인터 칸이다.
         */
        ShopManager( const ShopCatalog& shopCatalog, const ItemCatalog& itemCatalog );
        /** @brief 잠금 조건을 평가할 문맥입니다(플래그 · 태그 칸). 빌려 씁니다. 없으면 조건이 있는 항목은 항상 잠겨 있습니다. */
        void setConditionContext( const GameplayContext* pContext ) { _pConditionContext = pContext; }
        /**
         * @brief 가격 배율입니다. 평판, 할인, 그날의 매입률(리썰 컴퍼니)에 씁니다. 사기와 팔기를 따로 정합니다.
         * @details 음수이거나 없는 가게이거나, 그 배율이면 어느 진열을 되파는 값보다 싸게 팔게 되면 false 입니다(오류를 남기고 0 으로 자르지 않습니다).
         */
        [[nodiscard]] bool setPriceModifier( const hashed_string& shopID, float32 buyModifier, float32 sellModifier );

        ShopResult evaluateBuy( const hashed_string& shopID, const hashed_string& itemID, int32 count, const Wallet& wallet, const Inventory& inventory ) const;
        /**
         * @brief 장바구니를 한 번에 삽니다. 전부 되거나 아무것도 바뀌지 않습니다(재고 · 재료 · 돈 · 가방). 빈 장바구니는 `InvalidCount` 입니다.
         * @details 재료(`ShopStockDef::_cost`)를 먼저 빼고 산 것을 넣으므로, 재료가 비운 칸에 산 것이 들어갈 수 있다. 같은 아이템의 줄은 합쳐 재고를 본다.
         */
        ShopResult buyCart( const hashed_string& shopID, const vector<ItemStack>& listLine, Wallet& wallet, Inventory& inventory, int64* pOutPaid = nullptr );
        /** @brief 값을 받지 않고 재고만 뺍니다(계산하지 않고 들고 나간 물건). 모르는 가게 · 진열에 없음 · 재고 부족이면 아무것도 바꾸지 않고 false 입니다. */
        [[nodiscard]] bool takeStock( const hashed_string& shopID, const ItemStackList& items );
        /** @brief 교체 진열에서 지금 진열 중인지입니다. 가게 id · 회차만으로 정해지므로 저장한 판을 읽어도 같습니다. */
        bool isOnDisplay( const hashed_string& shopID, const hashed_string& itemID ) const;
        /** @brief 삽니다. @p pOutPaid 가 있으면 실제로 낸 금액을 기록합니다. 성공했을 때만 기록합니다. */
        ShopResult buy( const hashed_string& shopID, const hashed_string& itemID, int32 count, Wallet& wallet, Inventory& inventory, int64* pOutPaid = nullptr );
        /** @brief 팝니다. @p pOutReceived 가 있으면 실제로 받은 금액을 기록합니다. 성공했을 때만 기록합니다. 가게의 `_buybackLimit` 가 있으면 판 조각을 개체 상태째 되사기 목록에 남깁니다. */
        ShopResult sell( const hashed_string& shopID, const hashed_string& itemID, int32 count, Wallet& wallet, Inventory& inventory, int64* pOutReceived = nullptr );
        /**
         * @brief 인벤토리 슬롯 @p slot 에서 @p count 개를 팝니다. 같은 id 가 여럿일 때 어느 개체(닳은 칼)를 팔지 손님이 고른다. 나머지는 id 판 `sell` 과 같습니다.
         * @details 슬롯이 비었거나 범위 밖이거나 그 슬롯에 @p count 개가 없으면 `NotOwned` 이다(Lyra 는 아이템 인스턴스를 고르고, 이 인벤토리의 인스턴스는 슬롯이다 — `Inventory::takeFromSlot`).
         */
        ShopResult sell( const hashed_string& shopID, int32 slot, int32 count, Wallet& wallet, Inventory& inventory, int64* pOutReceived = nullptr );
        /**
         * @brief 되사기 목록의 @p buybackIndex 번째 판매를 팔 때 받은 돈으로 되삽니다. 조각은 내구도 · 꾸미기 · 뗀 부품째 돌아옵니다. @p pOutPaid 는 성공했을 때만 기록합니다.
         * @details 없는 번호는 `InvalidCount`, 돈이 모자라면 `NotEnoughMoney`, 조각이 다 들어가지 않으면 `NoRoom` 이며 그때는 아무것도 바뀌지 않는다. 시세 · 재고는 되돌리지 않는다.
         */
        ShopResult buyBack( const hashed_string& shopID, int32 buybackIndex, Wallet& wallet, Inventory& inventory, int64* pOutPaid = nullptr );
        /** @brief 하루를 넘깁니다. 시세를 회복하고, 재입고할 때가 되면 재입고합니다. */
        void advanceDay();
        void pollEvents( vector<Event>& outListEvent );

        /** @brief 사는 단가입니다. 가게가 팔지 않는 아이템이면 없음입니다. */
        optional<int32> computeBuyPrice( const hashed_string& shopID, const hashed_string& itemID ) const;
        /** @brief 남은 재고입니다. 무한이면 -1 이고, 진열에 없으면 0 입니다. */
        int32 getStockCount( const hashed_string& shopID, const hashed_string& itemID ) const;
        /** @brief 진열 항목이 열려 있으면 true 입니다. 조건이 없거나 조건 평가가 참일 때 열립니다. */
        bool          isUnlocked( const ShopStockDef& stock ) const;
        hashed_string getCurrency( const hashed_string& shopID ) const;
        const State*  findRuntime( const hashed_string& shopID ) const;

        /**
         * @brief 가게마다 런타임 상태(가게 id, 재고, 시세, 사들이지 않는 분류, 가격 배율, 재입고 후 지난 날, 지난 날 수, 되사기 목록)를 씁니다. 카탈로그는 생성자가 받은 것이므로 저장하지 않습니다.
         *        `writeState` 가 쓴 바이트로 상태를 복원합니다. 데이터가 깨졌으면 false 를 반환하고 상태는 바뀌지 않습니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        /** @brief 쓰기용 상태입니다. 공개 `findRuntime` 과 이름을 나눈다 — 같은 이름의 private 비 const 판은 비 const 객체에서 부른 공개 호출을 가로채 clang 이 접근 오류를 냈다. */
        State*                        findRuntimeMutable( const hashed_string& shopID );
        [[nodiscard]] optional<int32> findStockIndex( const ShopDef& shop, const hashed_string& itemID ) const;
        /** @brief 꺼낸 조각의 값을 치르고 되사기 목록 · 시세 · 이벤트를 남깁니다. 두 `sell` 의 뒷부분입니다. */
        void settleSale( const hashed_string& shopID, const hashed_string& itemID, int32 count, int64 total, vector<InventorySlot>&& listPiece, Wallet& wallet, int64* pOutReceived );
        /** @brief `buyCart` 의 몸통입니다. 돈은 쓰지 않고 @p inoutBag 에서 재료를 빼고 산 것을 넣습니다. 실패하면 @p inoutBag 은 부르는 쪽이 버리거나 되돌린다. */
        ShopResult applyCart( const hashed_string& shopID, const vector<ItemStack>& listLine, const Wallet& wallet, Inventory& inoutBag, int64& outTotal ) const;
        bool       isStockOnDisplay( const ShopDef& shop, const State& runtime, int32 stockIndex ) const;
        /** @brief 지금 조건 문맥에서 걸리는 할인 배율입니다(없으면 1). */
        float32 findDiscount( const ShopDef& shop ) const;
        int32   computeBasePrice( const ShopStockDef& stock ) const;
        bool    isRefused( const ShopDef& shop, const State& runtime, const hashed_string& itemID ) const;
        /**
         * @brief 이 배율로 사는 값이 같은 가게에 되파는 값(시세 1)보다 싼 첫 진열입니다. 없으면 nullptr 입니다.
         * @details 카탈로그 읽기는 배율 비만 본다. 진열 고정 단가(`<Stock price>`)와 실행 중 배율은 아이템 값을 아는 여기서만 견줄 수 있다.
         */
        const ShopStockDef* findArbitrageStock( const ShopDef& shop, float32 buyModifier, float32 sellModifier ) const;
        ShopResult          evaluateCart( const hashed_string& shopID, const vector<ItemStack>& listLine, const Wallet& wallet, const Inventory& inventory ) const;
        ShopResult          evaluateSell( const hashed_string& shopID, const hashed_string& itemID, int32 count, const Inventory& inventory ) const;
        /** @brief 그 아이템의 매입 시세입니다. 1 이면 보통입니다. */
        float32 getSellFactor( const hashed_string& shopID, const hashed_string& itemID ) const;
        /** @brief @p count 개를 지금 팔면 받는 돈입니다. 시세 하락을 반영합니다. */
        FUNCTION( TestCallable )
        int64 computeSellTotal( const hashed_string& shopID, const hashed_string& itemID, int32 count ) const;

    private:
        vector<State>             _listRuntime;
        NotificationBuffer<Event> _eventBuffer;
        const ShopCatalog*        _pShopCatalog;
        const ItemCatalog*        _pItemCatalog;
        const GameplayContext*    _pConditionContext;
    };
} // namespace sw
