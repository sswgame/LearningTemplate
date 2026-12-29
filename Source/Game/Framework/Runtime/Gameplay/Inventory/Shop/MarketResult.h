/**
 * @file MarketResult.h
 * @brief 물건을 올려 파는 곳(노점 `PlayerStall` · 거래소 `AuctionHouse`)의 조작 결과입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 올리기 · 입찰 · 거두기 · 받기의 결과입니다. */
    ENUM()
    enum class MarketResult : uint8
    {
        Ok = 0,
        NotOwned,
        Bound, ///< 귀속 아이템이다
        InvalidPrice,
        Full, ///< 한 사람이 올릴 수 있는 수를 다 썼다
        UnknownListing,
        NoRoom,
        Nothing,    ///< 받을 돈 · 물건이 없다
        OwnListing, ///< 자기 물건에는 입찰하지 않는다
        BidTooLow,
        NotEnoughMoney,
        HasBids, ///< 입찰이 붙은 물건은 거두지 못한다
        NotSeller,
    };
} // namespace sw
