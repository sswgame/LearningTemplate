#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/Schedule/NPCScheduleComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleSimulation.h"

namespace sw
{
    optional<int32> NPCScheduleComponent::findNPCIndex( const ScheduleSimulation& schedule, const GameObject& object )
    {
        const NPCScheduleComponent* const pNPC = object.getComponent<NPCScheduleComponent>();
        if ( pNPC == nullptr || pNPC->_npcID.empty() )
            return nullopt;
        return schedule.findNPCIndex( pNPC->_npcID.key() );
    }
} // namespace sw
