#include "pch.h"

#include "Game/Framework/Runtime/Character/Control/Controller/PlayerStateComponent.h"

#include "Core/Log/Logger.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/Foundation/Save/StatefulComponentRegistrar.h"

namespace sw
{
    namespace
    {
        /** @brief 플레이어마다의 진행 플래그를 모든 게임의 상태 스냅샷에 싣습니다(게임마다 올리지 않는다). */
        const StatefulComponentRegistrar<PlayerStateComponent> s_playerStateComponentStateRegistration{ "PlayerStateComponent" };
    } // namespace

    PlayerStateComponent::PlayerStateComponent()
        : _progressFlags{}
    {
    }

    void PlayerStateComponent::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        if ( io.isOk() == false )
            return;
        _progressFlags.serializeState( io );
    }
} // namespace sw
