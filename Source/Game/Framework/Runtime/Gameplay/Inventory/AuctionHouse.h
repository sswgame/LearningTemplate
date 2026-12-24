/**
 * @file AuctionHouse.h
 * @brief 거래소입니다(WoW 경매장 · 검은사막 거래소, 싱글 · 로컬). 등록 · 입찰 · 즉시 구매 · 만료 반송 · 보증금 · 수수료 · 시세 이력.
 * @details 물건과 입찰 대금은 거래소가 맡아 두고(에스크로), 결과는 모두 주인별 우편으로 보낸 뒤 `claim` 으로 받습니다. 그래서 상대가 자리에 없어도 정산이 끝나고 한 조작이 지갑 둘을 건드리지 않습니다.
 *          온라인 거래소는 서버 원장이 정본이라 여기서 다루지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ItemCatalog;
    class Wallet;

    /** @brief 거래소 조작의 결과입니다. */
    ENUM()
    enum class AuctionResult : uint8
    {
        Ok = 0,
        NotOwned,
        Bound, ///< 귀속 아이템이다
        InvalidPrice,
        Full, ///< 한 사람이 올릴 수 있는 수를 다 썼다
        UnknownListing,
        OwnListing, ///< 자기 물건에는 입찰하지 않는다
        BidTooLow,
        NotEnoughMoney,
        HasBids, ///< 입찰이 붙은 물건은 거두지 못한다
        NotSeller,
        NoRoom,
        Nothing, ///< 받을 우편이 없다
        Count
    };

    /** @brief 거래소의 규칙입니다. */
    struct AuctionRules
    {
        hashed_string _currency{};
        int32         _maxListingsPerSeller{ 1 };
        int32         _durationDays{ 1 };
        int32         _depositPercent{ 0 };    ///< 시작가에 대한 보증금(0..100). 팔리면 돌려주고 유찰 · 취소면 가진다
        int32         _commissionPercent{ 0 }; ///< 낙찰가에서 떼는 수수료(0..100)
        int32         _minRaisePercent{ 5 };   ///< 다음 입찰이 지금 입찰보다 높아야 하는 비율
        int32         _historyLimit{ 0 };      ///< 남기는 체결 기록 수
    };

    /** @brief 올린 물건 하나입니다. */
    struct AuctionListing
    {
        InventorySlot _piece{};
        hashed_string _seller{};
        hashed_string _bidder{}; ///< 비면 아직 입찰이 없다
        int64         _startPrice{ 0 };
        int64         _buyoutPrice{ 0 }; ///< 0 이면 즉시 구매가 없다
        int64         _bid{ 0 };
        int64         _deposit{ 0 };
        int32         _id{ 0 };
        int32         _daysLeft{ 0 };
    };

    /** @brief 거래소가 주인에게 보낸 돈 · 물건 하나입니다. */
    struct AuctionMail
    {
        InventorySlot _piece{}; ///< 비면 돈만 있다
        hashed_string _owner{};
        int64         _money{ 0 };
    };

    /** @brief 체결 기록 하나입니다(시세). */
    struct AuctionSale
    {
        hashed_string _itemID{};
        int64         _unitPrice{ 0 };
    };

    /**
     * @class AuctionHouse
     * @brief 거래소 하나입니다. 카탈로그는 빌립니다.
     */
    class SW_GAME_API AuctionHouse
    {
    public:
        static constexpr FormatDesc kStateFormat{ "AUCT", 3 }; ///< 3: 가방 슬롯에 부옵션 · 강화 실패 누적. 옛 판은 읽지 않는다
        /** @brief 값의 상한입니다(비율 셈이 int64 를 넘지 않게). */
        static constexpr int64 kMaxPrice = 1000000000000;

        AuctionHouse( const ItemCatalog& catalog, const AuctionRules& rules );

        /** @brief 가방의 물건을 올립니다. 보증금은 @p wallet 에서 냅니다. */
        AuctionResult list( const hashed_string& seller, Inventory& bag, Wallet& wallet, int32 bagSlot, int32 count, int64 startPrice, int64 buyoutPrice, int32* pOutListingID = nullptr );
        /** @brief 입찰합니다. 즉시 구매가 이상이면 그 값에 바로 체결합니다. 밀린 입찰금은 우편으로 돌려줍니다. */
        AuctionResult bid( const hashed_string& bidder, Wallet& wallet, int32 listingID, int64 amount );
        /** @brief 입찰이 없는 자기 물건을 거둡니다. 보증금은 돌려주지 않습니다. */
        AuctionResult cancel( const hashed_string& seller, int32 listingID );
        /** @brief 하루를 넘깁니다. 기한이 다 된 것은 최고 입찰자에게 체결하고, 입찰이 없으면 판매자에게 돌려보냅니다. */
        void advanceDay();
        /** @brief @p owner 의 우편을 받습니다. 가방에 안 들어가는 우편부터는 남기고 `NoRoom` 입니다. */
        AuctionResult claim( const hashed_string& owner, Wallet& wallet, Inventory& bag );

        const vector<AuctionListing>& getListings() const { return _listListing; }
        const vector<AuctionSale>&    getHistory() const { return _listSale; }
        int32                         countMail( const hashed_string& owner ) const;
        /** @brief 그 아이템의 가장 싼 즉시 구매가입니다. 없으면 0 입니다(검색 · 시세 비교). */
        int64 findCheapestBuyout( const hashed_string& itemID ) const;
        /** @brief 체결 기록의 평균 단가입니다. 기록이 없으면 0 입니다. */
        int64 computeAveragePrice( const hashed_string& itemID ) const;
        /** @brief 다음 입찰의 하한입니다. */
        int64 computeMinBid( const AuctionListing& listing ) const;

        SW_DECLARE_STATE_IO();

    private:
        void settle( const AuctionListing& listing );
        void addMoneyMail( const hashed_string& owner, int64 money );
        void addItemMail( const hashed_string& owner, const InventorySlot& piece );

    private:
        vector<AuctionListing> _listListing;
        vector<AuctionMail>    _listMail;
        vector<AuctionSale>    _listSale;
        AuctionRules           _rules;
        const ItemCatalog*     _pCatalog;
        int32                  _nextID;
    };
} // namespace sw
