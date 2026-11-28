#include "pch.h"

#include "GameFramework/Runtime/Foundation/Random/GameRandom.h"

#include "Core/Math/SecureRandom.h"

#include "Engine/Object/Component/Component.h"
#include "Engine/Object/GameObject/Subsystem/SceneNetLinkSubsystem.h"

#include "GameFramework/Runtime/Character/Replay/ReplaySubsystem.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"

namespace sw
{
    WorldSeed WorldSeed::makeForWorld( const Component& component, uint32 fixedSeed )
    {
        const NetLinkValue* const pLink = SceneNetLinkSubsystem::findBoundFor( component );
        if ( pLink == nullptr || pLink->_role != NetPeerRole::Server )
            return WorldSeed{ fixedSeed };
        const uint32 drawn = static_cast<uint32>( SecureRandom::nextUint64() ); // 운영체제 난수
        const uint32 seed  = drawn != 0 ? drawn : 1u;                           // 난수 열은 0 을 받지 않는다(`DeterministicRandom32`)
        // 재생은 다시 뽑지 않고 기록한 값을 받아야 같은 판이다. 기록이 이 값을 알 길은 여기 하나다.
        if ( ReplaySubsystem* const pReplay = game::findSubsystem<ReplaySubsystem>() )
            pReplay->recordSeed( seed );
        return WorldSeed{ seed };
    }
} // namespace sw
