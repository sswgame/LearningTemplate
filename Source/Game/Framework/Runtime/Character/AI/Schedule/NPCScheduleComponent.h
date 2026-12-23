/**
 * @file NPCScheduleComponent.h
 * @brief 오브젝트가 하루 일정(`ScheduleSimulation`)의 어느 NPC 인지 드는 정체 칸입니다.
 * @details 일정 NPC 와 씬 오브젝트를 이름으로 맞추지 않는다 — 이름은 사람이 읽는 값이라 바뀌고 겹친다. 디버그 HUD(`npc` 절) · 상호작용 끼어들기가 이 칸을 읽는다.
 *          언리얼 Mass 엔티티 핸들을 액터 컴포넌트가 드는 것, 유니티 ECS 의 엔티티 참조 컴포넌트와 같은 자리다. 스폰하는 게임 모드가 `setNPCID` 로 채운다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct NPCScheduleDef;
    class GameObject;
    class ScheduleSimulation;

    /**
     * @class NPCScheduleComponent
     * @brief 일정 NPC id 하나를 듭니다(파일 머리말 참고).
     */
    REFLECT( Category = "AI", DisplayName = "Schedule NPC", Tooltip = "Which daily schedule NPC this object is (debug HUD and interaction interruptions read it)" )
    class SW_GAME_API NPCScheduleComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit NPCScheduleComponent( GameObject& owner )
            : Component{ owner }
        {
        }
        ~NPCScheduleComponent() override = default;

        const hashed_string& getNPCID() const { return _npcID.key(); }
        void                 setNPCID( const hashed_string& npcID ) { _npcID = CatalogKey<NPCScheduleDef>( npcID ); }

        /** @brief @p object 가 @p schedule 의 몇 번째 NPC 인지 이 컴포넌트로 찾습니다. 컴포넌트가 없거나 그 일정에 없는 id 면 비어 있습니다(이름으로 맞추지 않는다). */
        [[nodiscard]] static optional<int32> findNPCIndex( const ScheduleSimulation& schedule, const GameObject& object );

    private:
        PROPERTY( Required, Category = "AI", DisplayName = "NPC ID", Tooltip = "NPC id in the schedule catalog" )
        CatalogKey<NPCScheduleDef> _npcID{};
    };
} // namespace sw
