/**
 * @file KartItemCatalogTestAccess.h
 * @brief 테스트가 `KartItemCatalog` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Game/Framework/Kits/Genre/Casual/KartRacing/KartItemCatalog.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "KartItemCatalogTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct KartItemCatalogTestAccess @brief `KartItemCatalog` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct KartItemCatalogTestAccess
    {
        static constexpr const utf8* kAddRankTable = "addRankTable";
        static constexpr const utf8* kFindRankTable = "findRankTable";

        static expected<int32>      addRankTable( KartItemCatalog& self, int32 fromPlace, int32 toPlace, const vector<LootEntry>& listEntry ) { return test::ReflectedMethod<expected<int32>( int32, int32, const vector<LootEntry>& )>::call( self, kAddRankTable, fromPlace, toPlace, listEntry ); }
        static const KartRankTable* findRankTable( const KartItemCatalog& self, int32 place, int32 racerCount ) { return test::ReflectedMethod<const KartRankTable*( int32, int32 )>::call( self, kFindRankTable, place, racerCount ); }
    };
} // namespace sw
