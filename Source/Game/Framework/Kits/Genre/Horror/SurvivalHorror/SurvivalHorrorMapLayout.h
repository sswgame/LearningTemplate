/**
 * @file SurvivalHorrorMapLayout.h
 * @brief 생존 공포 한 채의 배치(데이터)입니다. 시작 · 목표 방, 어두운 구역, 줍기 · 문서 · 퍼즐 · 타자기 · 아이템 상자 · 괴물의 자리를 정합니다.
 * @details 자리는 절대 자리(월드 원점 0 기준)의 XZ 평면이고 방은 방 그래프(`AreaGraph`)의 것이다. 무엇을 하는지는 카탈로그 id 와 종류가 정한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AreaGraph;
    struct AreaDef;
    class ItemCatalog;
    class SurvivalHorrorCatalog;
    struct ItemDef;

    /** @brief 쓸 수 있는 자리의 종류입니다. */
    ENUM()
    enum class SurvivalHorrorInteractionPointType : uint8
    {
        Pickup = 0,   ///< 아이템 `_item` 을 `_count` 개 줍는다
        Document,     ///< 문서 `_id` 를 읽는다
        SequenceStep, ///< 순서 퍼즐 `_id` 의 걸음 `_answer` 를 누른다
        DialLock,     ///< 다이얼 자물쇠 `_id` — 단서 `_clue` 가 있어야 번호를 안다
        Deduction,    ///< 추리 `_id` 를 `_answer` 로 낸다(가진 단서는 이어 준다)
        SavePoint,    ///< 세이브한다
        ItemBox,      ///< 가방의 물건을 모두 넣고, 넣을 것이 없으면 모두 꺼낸다
        Monster,      ///< 괴물 `_id` — 방에 들면 목격하고 쓰면 싸운다
        Count,
    };

    /** @brief 쓸 수 있는 자리 하나입니다. */
    REFLECT()
    struct SW_KIT_API SurvivalHorrorInteractionPoint
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{}; ///< 줍기 밖의 종류가 가리키는 카탈로그 id(문서 · 퍼즐 · 자물쇠 · 추리 · 괴물)
        PROPERTY()
        CatalogKey<ItemDef> _item{}; ///< 줍는 아이템(`Pickup`). 아이템만 쿠커 · 키 검사가 형식으로 알도록 `_id` 와 칸을 나눴다
        PROPERTY()
        hashed_string _area{};
        PROPERTY()
        hashed_string _answer{}; ///< 순서 퍼즐의 걸음 · 추리의 답
        PROPERTY()
        hashed_string _clue{}; ///< 다이얼 번호를 아는 단서(비면 늘 안다)
        PROPERTY( Units = m )
        float2 _position{ 0.0f, 0.0f };
        PROPERTY( Min = 1 )
        int32 _count{ 1 };
        PROPERTY()
        SurvivalHorrorInteractionPointType _type{ SurvivalHorrorInteractionPointType::Pickup };
    };

    /** @brief 집 한 채입니다. */
    REFLECT()
    struct SW_KIT_API SurvivalHorrorMapLayout
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _startArea{};
        PROPERTY()
        hashed_string _goalArea{}; ///< 이 방에 들면 빠져나간 것이다
        PROPERTY()
        hashed_string _darkRegion{}; ///< 방 그래프에서 어두운 지역(`Area region`)
        PROPERTY()
        vector<SurvivalHorrorInteractionPoint> _listSpot{};

        /** @brief 자리가 가리키는 id 가 카탈로그에 있는지 보는 함수입니다(자리 종류별 규칙은 게임 모드의 `SpotOps` 표가 든다). */
        using SpotCheckFunction = bool ( * )( const SurvivalHorrorCatalog& catalog, const ItemCatalog& items, const SurvivalHorrorInteractionPoint& spot );
        /** @brief 방과 자리의 카탈로그 id(@p pHasSpotID, 줍는 아이템은 @p items)가 모두 있는지 봅니다. 틀린 것을 모두 알리고 하나라도 있으면 false 입니다. */
        [[nodiscard]] bool validate( const SurvivalHorrorCatalog& catalog, const ItemCatalog& items, const AreaGraph& graph, SpotCheckFunction pHasSpotID ) const;
        /** @brief 방 @p area 가 어두운 지역인지입니다. 어두운 지역을 적지 않은 집에는 어두운 방이 없다(지역을 적지 않은 방과 같아지지 않게). 규칙과 화면이 이 판정 하나를 쓴다. */
        bool isDarkArea( const AreaDef& area ) const;
    };
} // namespace sw
