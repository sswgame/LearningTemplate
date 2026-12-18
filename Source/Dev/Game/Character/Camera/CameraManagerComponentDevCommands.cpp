/**
 * @file CameraManagerComponentDevCommands.cpp
 * @brief 카메라 매니저(`CameraManagerComponent`)의 개발 명령 `camera.shake` 입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Dev/Engine/Automation/AutomationWatchComponent.h"
#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Animation/Scene/AnimationSubsystem.h"
#include "Engine/Input/InputSubsystem.h"
#include "Engine/Input/Map/InputMap.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/GameObject/Tick/TickContext.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/Visual/MeshLODSubsystem.h"

namespace sw
{
    namespace
    {
        struct CameraManagerComponentDevCommandsInternal
        {
            /** @brief `camera.shake <x> <y> <z> <amplitude> <duration> [radius]` — 활성 씬의 흔들림 채널(알림의 `CameraShake` 처리기와 같은 길)에 충격 하나를 냅니다. */
            static DevCommandResult runShake( const vector<string>& listArgument )
            {
                CameraShakeRequest request;
                float32            seconds = 0.0f;
                bool               bParsed = DevCommandRegistrySubsystem::readFloat3Argument( listArgument, 0, request._origin ) &&
                               DevCommandRegistrySubsystem::readFloatArgument( listArgument[3], 0.0f, MathUtil::kMaxFloat, request._amplitude ) &&
                               DevCommandRegistrySubsystem::readFloatArgument( listArgument[4], 0.0f, MathUtil::kMaxFloat, seconds );
                request._duration = Duration::fromSeconds( seconds );
                if ( listArgument.size() == 6 )
                    bParsed = bParsed && DevCommandRegistrySubsystem::readFloatArgument( listArgument[5], 0.0f, MathUtil::kMaxFloat, request._falloffRadius );
                if ( bParsed == false )
                    return DevCommandFailure::invalidArguments();
                GameObjectManager* pManager = engine::findActiveObjectManager();
                if ( pManager == nullptr )
                    return DevCommandFailure::make( "no active scene" );
                pManager->getCameraRegistry().getShakeChannel().broadcast( request );
                return DevCommandReply::ok( "camera shake requested" );
            }
        };
    } // namespace

    SW_DEV_COMMAND( CameraShakeCommand, "camera.shake", "camera.shake <x> <y> <z> <amplitude> <duration> [radius]", "Request a camera shake at a world point of the active scene",
                    &CameraManagerComponentDevCommandsInternal::runShake );
} // namespace sw
