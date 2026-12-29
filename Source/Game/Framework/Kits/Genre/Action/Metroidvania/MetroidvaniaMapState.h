/**
 * @file MetroidvaniaMapState.h
 * @brief 메트로배니아 지도를 다룹니다. 방 단위 탐색률(기반 `AreaGraph`), 지역 지도를 사야 그 지역이 지도에 그려지는 규칙, 아직 가 보지 않은 방의 아이템 표시,
 *        세이브 지점과 빠른 이동 지점(열어야 쓸 수 있음), 줍기와 수집률을 관리합니다.
 * @details 할로우 나이트처럼 지도가 없으면 지나온 방도 그려지지 않고, 지도를 사면 그 지역의 방이 모두 드러난다(`AreaGraph::discoverRegion`).
 *          규칙 `mapVisitedOnRest` 를 켠 판은 지도를 사도 드러나지 않고, 쉴 때까지 방문한 방만 적힌다(`recordVisitedAreas`).
 *          아이템 표시는 "지도에 그려진 방", "아직 방문하지 않은 방", "아직 줍지 않은 것"을 모두 만족할 때만 나온다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct MetroidvaniaPickupDef;

    class Archive;
    class AreaGraph;
    class MetroidvaniaCatalog;
    class Wallet;

    /** @brief 지도 사기 결과입니다. */
    ENUM()
    enum class MetroidvaniaMapPurchase : uint8
    {
        Bought = 0,
        AlreadyOwned,
        NotEnoughCurrency,
        UnknownRegion,
    };

    /**
     * @class MetroidvaniaMapState
     * @brief 지도와 수집 상태입니다. 방 그래프(`AreaGraph`)는 빌려 씁니다. 방문과 발견은 그래프가, 산 지도, 연 정거장, 주운 것은 이 클래스가 가집니다.
     * @details `Abstract`: 카탈로그 · 방 그래프를 빌려야 서므로 리플렉션이 만들지 않는다(`$ctor` 를 내지 않는다 — 비const 참조 인자는 생성기가 못 넘긴다).
     */
    REFLECT( Abstract )
    class SW_KIT_API MetroidvaniaMapState
    {
    public:
        REFLECT_BODY();

        /**
         * @brief 카탈로그와 방 그래프를 빌려 상태를 만듭니다. 둘 다 이 상태보다 오래 살아야 합니다.
         * @details 기본 생성자가 없다: 카탈로그 없는 상태를 형식으로 만들 수 없으므로 메서드가 널을 검사하지 않는다(상태 읽기가 복사 · 이동 대입을 하므로 참조가 아닌 포인터로 든다).
         */
        MetroidvaniaMapState( const MetroidvaniaCatalog& catalog, AreaGraph& graph );

        /** @brief 방에 들어갑니다(그래프의 방문과 이웃 발견). 처음 방문이면 true 를 반환합니다. */
        bool enterArea( const hashed_string& areaID );
        /**
         * @brief 지역 지도를 삽니다. 값만큼 @p inoutCurrency 를 줄이고 그 지역의 방을 모두 드러냅니다(규칙 `mapVisitedOnRest` 면 드러내지 않습니다).
         * @details 실패하면 통화는 그대로다.
         */
        MetroidvaniaMapPurchase buyRegionMap( const hashed_string& region, Wallet& inoutWallet, const hashed_string& currency );
        bool                    hasRegionMap( const hashed_string& region ) const;
        /** @brief 지금까지 방문한 방을 지도에 적습니다(쉴 때 부른다). 규칙 `mapVisitedOnRest` 가 꺼져 있으면 할 일이 없습니다. */
        void recordVisitedAreas();
        /** @brief 방이 지도에 그려지는지 반환합니다. 그 지역 지도를 가졌고 방이 발견되었으면(규칙 `mapVisitedOnRest` 면 적혔으면) true 입니다. */
        bool isShownOnMap( const hashed_string& areaID ) const;
        /** @brief 지도에 그려지는 방 수입니다. */
        int32 computeShownAreaCount() const;

        /** @brief 줍습니다. 처음이면 정의를 반환하고, 이미 주웠거나 모르는 것이면 nullptr 을 반환합니다(능력과 부적을 주는 일은 호출하는 쪽이 합니다). */
        const MetroidvaniaPickupDef* collectPickup( const hashed_string& pickupID );
        bool                         isCollected( const hashed_string& pickupID ) const;
        /** @brief 지도에 찍을 아이템을 카탈로그 순서로 반환합니다. 그려진 방에 있고, 아직 방문하지 않은 방이며, 아직 줍지 않은 것이어야 합니다. */
        void collectItemMarkers( vector<const MetroidvaniaPickupDef*>& outListPickup ) const;

        /** @brief 지점을 엽니다. 그 방을 방문한 적이 있어야 하며, 새로 열었으면 true 를 반환합니다. */
        bool activateSite( const hashed_string& siteID );
        /** @brief 빠른 이동을 합니다. 두 지점 모두 빠른 이동 정거장이고 열려 있어야 하며, 서로 달라야 합니다. */
        bool canFastTravel( const hashed_string& fromSiteID, const hashed_string& toSiteID ) const;

        /** @brief 방문한 방의 비율(방문한 방 / 모든 방, 0..1)입니다. */
        float32 computeExplorationRatio() const;
        /** @brief 주운 것의 비율(주운 것 / 모든 줍는 것, 0..1)입니다. 줍는 것이 없으면 1 입니다. */
        float32 computeCollectionRatio() const;
        /** @brief 완료율(%)입니다. 방과 줍는 것을 같은 무게로 센 값입니다(0..100). */
        float32 computeCompletionPercent() const;

        /**
         * @brief 산 지도, 연 지점, 주운 것, 지도에 적은 방을 씁니다. 방문과 발견은 빌려 온 `AreaGraph` 의 것이고 카탈로그는 생성 때 받은 것이라 싣지 않습니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다(지도를 산 지역은 그래프에 다시 드러냅니다). 카탈로그에 없는 id 이거나 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        friend struct MetroidvaniaMapStateTestAccess; ///< 테스트만 비공개 멤버를 본다

        bool isSiteActive( const hashed_string& siteID ) const;

    private:
        const MetroidvaniaCatalog* _pCatalog;
        AreaGraph*                 _pGraph;
        PROPERTY( RuntimeState )
        vector<hashed_string> _listRegionMap{}; ///< 산 지역 지도
        PROPERTY( RuntimeState )
        vector<hashed_string> _listSite{}; ///< 연 지점
        PROPERTY( RuntimeState )
        vector<hashed_string> _listPickup{}; ///< 주운 것
        PROPERTY( RuntimeState )
        vector<hashed_string> _listMapArea{}; ///< 지도에 적은 방(규칙 `mapVisitedOnRest`)
    };
} // namespace sw
