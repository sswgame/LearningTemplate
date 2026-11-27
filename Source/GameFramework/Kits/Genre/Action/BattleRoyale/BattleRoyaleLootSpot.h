/**
 * @file BattleRoyaleLootSpot.h
 * @brief 루팅을 다룹니다. 건물과 지점 종류마다의 전리품 테이블(기반 `LootCatalog`)로 맵 전체의 아이템 배치를 시드로 만들고, 보급 상자의 내용물을 굴립니다.
 */
#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Reflection/ReflectionMacros.h"

#include "GameFramework/GameFrameworkExports.h"

namespace sw
{
    class BattleRoyaleCatalog;
    class GameRandom;
    class LootCatalog;

    /** @brief 맵의 전리품 지점 하나(건물 방, 창고 선반)입니다. */
    struct BattleRoyaleLootSpot
    {
        float2        _position{};
        hashed_string _kind{}; ///< `BattleRoyaleLootSpotDef` id
    };
} // namespace sw

namespace sw
{
    /** @brief 바닥에 놓인 아이템 한 무더기입니다. */
    REFLECT()
    struct SW_KIT_API BattleRoyaleGroundItem
    {
        REFLECT_BODY();

        PROPERTY()
        float2 _position{};
        PROPERTY()
        hashed_string _itemID{};
        PROPERTY( Min = 1 )
        int32 _count{ 0 };
        PROPERTY()
        int32 _spotIndex{ constant::invalid_index::kInt32 }; ///< 나온 지점(보급 상자면 −1)

        // 배치를 만드는 규칙입니다. 지점마다 난수를 (지점 번호, 시드) 해시로 따로 만들므로, 목록 끝에 지점을 더해도 앞 지점의 아이템은 그대로입니다(중간을 빼면 뒤 지점의 번호가 바뀌어 달라집니다).
        // 지점의 확률(`_chance`)을 넘으면 `_minRolls`..`_maxRolls` 번 테이블을 굴리고, 같은 아이템은 합쳐서 id 사전순으로 놓는다(결정적이다).
        /** @brief 맵 전체 배치를 @p outListItem 에 채웁니다(앞의 내용은 지웁니다). 모르는 지점 종류는 건너뛰며, 놓은 무더기 수를 반환합니다. */
        static int32 placeMapLoot( const BattleRoyaleCatalog& catalog, const LootCatalog& lootCatalog, const vector<BattleRoyaleLootSpot>& listSpot, uint32 seed,
                                   vector<BattleRoyaleGroundItem>& outListItem );
        /** @brief 테이블 하나를 굴려 @p position 에 놓을 무더기를 @p outListItem 뒤에 붙입니다(보급 상자). 붙인 수를 반환합니다. */
        static int32 rollTableAt( const LootCatalog& lootCatalog, const hashed_string& tableID, const float2& position, int32 spotIndex, int32 rollCount,
                                  GameRandom& random, vector<BattleRoyaleGroundItem>& outListItem );
    };
} // namespace sw
