#include "pch.h"

#include "Game/Framework/Runtime/Character/Control/Controller/PlayerStateComponent.h"

#include "Core/Log/Logger.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Gameplay/Behavior/FlagRegistry.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        /** @brief 플레이어마다의 진행 플래그를 모든 게임의 상태 스냅샷에 싣습니다(게임마다 올리지 않는다). */
        const StatefulComponentRegistrar<PlayerStateComponent> s_playerStateComponentStateRegistration{ "PlayerStateComponent" };
    } // namespace

    PlayerStateComponent::PlayerStateComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    optional<int32> PlayerStateComponent::findProgressFlag( string_view flag ) const
    {
        const optional<FlagName> name = FlagRegistry::find( flag );
        if ( name.has_value() == false )
            return nullopt;
        return _progressFlags.getFlag( *name );
    }

    void PlayerStateComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
        io.end();
    }
} // namespace sw
