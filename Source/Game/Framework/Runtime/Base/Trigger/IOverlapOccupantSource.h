/**
 * @file IOverlapOccupantSource.h
 * @brief 같은 오브젝트의 트리거에 지금 겹쳐 있는 오브젝트 목록을 내는 리플렉션 인터페이스입니다.
 * @details 겹친 것을 세는 쪽(기믹 트리거, Gameplay 층)과 그 목록만 읽는 쪽(이동기가 묻는 오르기 구역, 캐릭터 층)을 가른다. 읽는 쪽은 층이 낮아 기믹을 include 하지 못한다.
 */
#pragma once
#include "Core/Container/vector.h"

#include "Game/Framework/GameFrameworkExports.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class IOverlapOccupantSource
     * @brief 겹친 것 목록 읽기 계약입니다(`REFLECT_INTERFACE( IOverlapOccupantSource, _occupantSourcePort )`). 찾기는 `GameObject::findTickSafeInterface` 다.
     */
    REFLECT( Interface, Category = "Trigger", DisplayName = "Overlap Occupant Source", Tooltip = "Contract of the component that lists the objects overlapping its object's trigger" )
    struct SW_GAME_API IOverlapOccupantSource
    {
        REFLECT_BODY();

        /** @brief 병렬 틱 중 남이 읽어도 됩니다. 구현은 목록을 게임 스레드의 겹침 사건에서만 바꿉니다. */
        static constexpr bool kTickReadSafe = true;

        virtual ~IOverlapOccupantSource() = default;

        /** @brief 지금 겹쳐 있는 오브젝트들입니다. */
        virtual const vector<GameObjectHandle>& getOccupants() const = 0;
    };
} // namespace sw
