/**
 * @file KartItemCatalogTestAccess.h
 * @brief 테스트가 `KartItemCatalog` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Kits/Genre/Casual/KartRacing/KartItemCatalog.h"

#if defined( SW_SHIPPING )
    #error "KartItemCatalogTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct KartItemCatalogTestAccess @brief `KartItemCatalog` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct KartItemCatalogTestAccess
    {
        static expected<int32>      addRankTable( KartItemCatalog& self, int32 fromPlace, int32 toPlace, const vector<LootEntry>& listEntry ) { return self.addRankTable( fromPlace, toPlace, listEntry ); }
        static const KartRankTable* findRankTable( const KartItemCatalog& self, int32 place, int32 racerCount ) { return self.findRankTable( place, racerCount ); }
    };
} // namespace sw
