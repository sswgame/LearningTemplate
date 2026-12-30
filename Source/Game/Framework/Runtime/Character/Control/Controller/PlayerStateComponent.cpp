#include "pch.h"

#include "Game/Framework/Runtime/Character/Control/Controller/PlayerStateComponent.h"

#include "Core/Log/Logger.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    /** @brief 플레이어마다의 진행 플래그를 모든 게임의 상태 스냅샷에 싣습니다(게임마다 올리지 않는다). */
    SW_COMPONENT_STATE_CODEC( PlayerStateComponent )

    PlayerStateComponent::PlayerStateComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void PlayerStateComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
        io.end();
    }
} // namespace sw
