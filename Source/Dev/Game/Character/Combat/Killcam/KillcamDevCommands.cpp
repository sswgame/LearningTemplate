/**
 * @file KillcamDevCommands.cpp
 * @brief 킬캠의 개발 명령 `killcam.play` 입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationWatchComponent.h"
#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Character/Combat/Killcam/KillcamComponent.h"

namespace sw
{
    namespace
    {
        struct KillcamDevCommandsInternal
        {
            /** @brief `killcam.play` — 활성 씬의 킬캠마다 마지막으로 쓰러뜨린 발을 재생합니다(시나리오 · 손 확인). */
            static DevCommandResult runPlay( const vector<string>& /*listArgument*/ )
            {
                GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                    return DevCommandFailure::noActiveScene();
                uint32 playedCount  = 0;
                uint32 killcamCount = 0;
                for ( KillcamComponent* pKillcam : pManager->getComponentRegistry().getAll<KillcamComponent>() )
                {
                    ++killcamCount;
                    playedCount += pKillcam->playLastKill() ? 1u : 0u;
                }
                return DevCommandReply::okFormat( "killcam.play played %# of %# killcam(s)", playedCount, killcamCount );
            }
        };
    } // namespace

    SW_DEV_COMMAND( KillcamPlay, "killcam.play", "killcam.play", "Replay the last killing shot on every killcam of the active scene", &KillcamDevCommandsInternal::runPlay );
} // namespace sw
