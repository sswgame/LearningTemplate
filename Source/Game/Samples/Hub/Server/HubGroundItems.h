/**
 * @file HubGroundItems.h
 * @brief 허브 서버가 바닥에 놓인 아이템(버린 것 · 떨어진 전리품)을 저장 레코드로 뜨고 다시 세우는 곳입니다.
 * @details 저장소의 레코드가 정본이다. 서버는 서거나 교환 저장(`HubProfileStore::requestExchange`)이 지면 씬의 것을 모두 거두고 레코드를 다시 읽어 세운다 —
 *          씬에 남은 것과 레코드가 겹쳐 아이템이 둘이 되지 않는다. 씬에 손으로 둔 픽업(`PickupComponent::getSpawnPrefab` 이 빈 것)은 다루지 않는다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Time/TimePoint.h"

#include "Game/Framework/Runtime/Online/Store/ServiceRecordUnknownFields.h"
#include "Game/Samples/Hub/Simulation/HubSimulation.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Duration;
    class GameObject;
    class GameObjectManager;
    class PickupComponent;
    struct AbsolutePosition;
    struct ItemStack;

    /** @brief 바닥에 놓인 아이템 하나의 저장 칸입니다. */
    REFLECT()
    struct HubGroundItem
    {
        REFLECT_BODY();

        PROPERTY( Min = -100000, Max = 100000 )
        float3 _position{}; ///< 절대 자리. 범위는 NaN · 무한대를 거절하는 경계다
        PROPERTY()
        string _prefabPath{}; ///< 세운 프리팹(`PickupComponent::getSpawnPrefab`)
        PROPERTY( MaxCount = HubProfile::kMaxBagBytes, Min = 0, Max = 255 )
        vector<uint8> _state{}; ///< 든 조각(`PickupComponent` 의 상태 바이트 — 내구도 · 꾸미기째)
        PROPERTY( Name = "droppedMs" )
        UnixMilliseconds _dropped{};
    };

    /** @brief 서버 하나의 바닥입니다(`HubProfileStore::getGroundTable` 의 레코드). 한 레코드라 버리기 · 줍기가 진행과 한 트랜잭션에 들고, 판 하나로 견준다. */
    REFLECT()
    struct HubGroundRecord
    {
        REFLECT_BODY();

        PROPERTY( MaxCount = HubRules::kMaxGroundItem )
        vector<HubGroundItem> _listItem{};

        PROPERTY( NoSave )
        ServiceRecordUnknownFields _unknownProperties{}; ///< 새 빌드가 쓴 칸을 들고 다시 쓴다
    };

    /**
     * @class HubGroundItems
     * @brief 씬의 떨군 픽업과 바닥 레코드를 맞춥니다. 게임 스레드에서 씁니다.
     */
    class HubGroundItems final
    {
    public:
        HubGroundItems();

        /** @brief 볼 씬을 정합니다. @p manager 는 이 객체보다 오래 살아야 합니다. */
        void linkScene( GameObjectManager& manager ) { _pManager = &manager; }
        /** @brief 씬의 떨군 픽업을 모두 거두고 목록을 비웁니다. 병렬 틱에서 부르면 틱이 끝난 뒤 거둔다. */
        void removeAll();
        /** @brief 읽은 레코드의 아이템을 세웁니다. 틱 밖에서 부릅니다. 세우지 못한 것은 오류를 남기고 레코드에는 수명까지 남긴다(잃지 않는다). */
        void spawnAll( const HubGroundRecord& record );
        /** @brief 새 아이템 @p item 을 절대 자리 @p position 에 놓습니다. 틱 밖에서 부릅니다. 세우지 못하면 오류를 남긴다(`PickupComponent::spawn`). 저장은 다음 `collectChanges` 가 싣는다. */
        void drop( string_view prefabPath, const ItemStack& item, const AbsolutePosition& position );
        /** @brief @p lifetime 이 지난 것과, @p maxCount 개를 넘으면 오래된 것부터 거둡니다. 틱 밖에서 부릅니다. */
        void removeExpired( UnixMilliseconds now, Duration lifetime, int32 maxCount );
        /** @brief 씬과 맞춥니다 — 새로 놓인 것을 @p now 에 놓인 것으로 적고 사라진 것을 뺍니다. 지난 호출 뒤에 목록이 바뀌었으면 true 입니다. */
        [[nodiscard]] bool collectChanges( UnixMilliseconds now );
        /** @brief 지금 목록의 레코드입니다. */
        HubGroundRecord makeRecord() const;

    private:
        struct Entry
        {
            HubGroundItem _item{};
            uint64        _objectID{ 0 }; ///< 0 이면 세우지 못했다(레코드에만 있다)
        };

        /** @brief 놓인 것 하나를 세웁니다. 세우지 못했거나 조각을 되살리지 못했으면 nullptr 입니다. */
        GameObject* spawnItem( const HubGroundItem& item ) const;
        /** @brief 떨군 픽업이고 아직 바닥에 있는지 봅니다. */
        static bool isOnGround( const PickupComponent& pickup );

    private:
        vector<Entry>      _listEntry; ///< 놓인 차례
        GameObjectManager* _pManager;
        uint8              _bChanged; ///< `collectChanges` 밖에서 목록이 바뀌었다(수명 · 상한)
    };
} // namespace sw
