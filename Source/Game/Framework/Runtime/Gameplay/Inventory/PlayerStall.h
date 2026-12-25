/**
 * @file PlayerStall.h
 * @brief 플레이어 노점 · 위탁 판매입니다(검은사막 거래 · The Sims 3 의 위탁 판매, 싱글 · 로컬).
 * @details 가방의 물건에 값을 매겨 올리면 하루마다 손님(결정적 난수)이 삽니다. 시세(`ItemDef::_value`) 이하면 반드시 팔리고, 두 배 이상이면 안 팔립니다. 판 돈은 수수료를 뺀 채 쌓아 두었다가
 *          `collect` 로 받습니다(자리를 비운 사이의 판매). 안 팔리고 기한이 지난 것은 돌려받을 목록으로 갑니다. 플레이어끼리의 거래소는 서버 원장이 정본이라 여기서 다루지 않는다.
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

    /** @brief 노점 조작의 결과입니다. */
    ENUM()
    enum class StallResult : uint8
    {
        Ok = 0,
        NotOwned,
        InvalidPrice,
        Full, ///< 올릴 칸이 없다
        UnknownListing,
        NoRoom,
        Nothing, ///< 받을 돈 · 물건이 없다
        Bound,   ///< 귀속 아이템이다
        Count
    };

    /** @brief 노점의 규칙입니다. */
    struct StallRules
    {
        hashed_string _currency{};
        int32         _maxListings{ 1 };
        int32         _commissionPercent{ 0 }; ///< 판 값에서 떼는 수수료(0..100)
        int32         _expiryDays{ 1 };
        uint32        _seed{ 1 };
    };

    /** @brief 올린 물건 하나입니다. */
    struct StallListing
    {
        InventorySlot _piece{};
        int64         _askPrice{ 0 }; ///< 묶음 전체의 값
        int32         _id{ 0 };
        int32         _daysListed{ 0 };
    };

    /**
     * @class PlayerStall
     * @brief 노점 하나입니다. 카탈로그는 빌립니다.
     */
    class SW_GAME_API PlayerStall
    {
    public:
        static constexpr FormatDesc kStateFormat{ "STAL", 3 }; ///< 3: 가방 슬롯에 부옵션 · 강화 실패 누적. 옛 판은 읽지 않는다
        /** @brief 올릴 수 있는 값의 상한입니다(수수료 셈이 int64 를 넘지 않게). */
        static constexpr int64 kMaxAskPrice = 1000000000000;

        PlayerStall( const ItemCatalog& catalog, const StallRules& desc );

        StallResult list( Inventory& bag, int32 bagSlot, int32 count, int64 askPrice, int32* pOutListingID = nullptr );
        /** @brief 올린 것을 가방으로 되돌립니다. */
        StallResult cancel( int32 listingID, Inventory& bag );
        /** @brief 쌓인 판매금을 지갑에 받습니다. */
        StallResult collect( Wallet& wallet );
        /** @brief 기한이 지난 물건을 가방으로 돌려받습니다. 전부 들어가지 않으면 아무것도 옮기지 않습니다. */
        StallResult reclaim( Inventory& bag );
        /** @brief 하루를 넘깁니다. 손님이 사고, 기한이 지난 것은 돌려받을 목록으로 옮깁니다. */
        void advanceDay();

        const vector<StallListing>&  getListings() const { return _listListing; }
        const vector<InventorySlot>& getExpired() const { return _listExpired; }
        int64                        getEarnings() const { return _earnings; }
        int32                        getSoldCount() const { return _soldCount; }

        SW_DECLARE_STATE_IO();

    private:
        /** @brief 값 @p askPrice 에 묶음이 하루에 팔릴 확률(0..1)입니다. */
        float32 computeSaleChance( const InventorySlot& piece, int64 askPrice ) const;

    private:
        vector<StallListing>  _listListing;
        vector<InventorySlot> _listExpired;
        StallRules            _desc;
        const ItemCatalog*    _pCatalog;
        int64                 _earnings;
        int32                 _soldCount;
        int32                 _day;
        int32                 _nextID;
    };
} // namespace sw
