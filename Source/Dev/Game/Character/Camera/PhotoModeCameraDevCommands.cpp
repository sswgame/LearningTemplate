/**
 * @file PhotoModeCameraDevCommands.cpp
 * @brief `PhotoModeCamera` 의 개발 명령입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"
#include "Game/Framework/Runtime/Character/Camera/PhotoModeCamera.h"

namespace sw
{
    namespace
    {
        struct PhotoModeDevCommandsInternalDev
        {
            /** @brief 활성 씬의 오브젝트 매니저입니다. 없으면 nullptr 입니다. */
            static GameObjectManager* findActiveManager()
            {
                if ( game::findSubsystem<SceneSubsystem>() == nullptr )
                    return nullptr;
                SceneSubsystem* pSceneManager = game::findSubsystem<SceneSubsystem>();
                if ( pSceneManager == nullptr )
                    return nullptr;
                Scene* pScene = pSceneManager->getActiveScene();
                return pScene != nullptr ? pScene->getObjectManager() : nullptr;
            }

            /**
             * @brief 화면 시점을 모는 디렉터(`CameraDirectorComponent::findViewDirector` — 씬에 하나)입니다. @p bInPhotoMode 이면 포토 모드가 켜져 있을 때만 냅니다.
             * @details 매니저가 있는 게임(사격장 · 서부 평원)은 디렉터가 뷰 타깃에 있고 매니저가 그 포즈를 화면 카메라로 옮긴다(언리얼 PlayerCameraManager 의 뷰 타깃).
             */
            static CameraDirectorComponent* findDirector( bool bInPhotoMode )
            {
                const GameObjectManager* pManager  = findActiveManager();
                CameraDirectorComponent* pDirector = pManager != nullptr ? CameraDirectorComponent::findViewDirector( *pManager ) : nullptr;
                if ( pDirector == nullptr )
                    return nullptr;
                const bool bWrongMode = bInPhotoMode && pDirector->isInPhotoMode() == false;
                return bWrongMode ? nullptr : pDirector;
            }

            static DevCommandResult runOn( const vector<string>& listArgument )
            {
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                CameraDirectorComponent* pDirector = findDirector( false );
                // 켜졌는지는 감시 값 `PhotoMode.Active` 가 낸다.
                if ( pDirector == nullptr )
                    return DevCommandFailure::make( "photo mode: no game camera director in the active scene" );
                if ( pDirector->isInPhotoMode() )
                    return DevCommandReply::ok( "photo mode: already on" );
                if ( pDirector->enterPhotoMode() == false )
                    return DevCommandFailure::make( "photo mode: not entered - no pose yet or the photo mode input map did not load (see the log)" );
                return DevCommandReply::ok( "photo mode: on (game paused)" );
            }

            static DevCommandResult runOff( const vector<string>& listArgument )
            {
                if ( listArgument.empty() == false )
                    return DevCommandFailure::invalidArguments();
                CameraDirectorComponent* pDirector = findDirector( true );
                if ( pDirector == nullptr )
                    return DevCommandReply::ok( "photo mode: already off" );
                pDirector->exitPhotoMode();
                return DevCommandReply::ok( "photo mode: off" );
            }

            static DevCommandResult runShot( const vector<string>& listArgument )
            {
                if ( listArgument.size() > 1 )
                    return DevCommandFailure::invalidArguments();
                const DevCommandRegistration* pScreenshot = game::getSubsystem<DevCommandRegistrySubsystem>().findCommand( "screenshot" );
                if ( pScreenshot == nullptr )
                    return DevCommandFailure::make( "photo mode: the screenshot command is not registered" );
                return DevCommandRegistrySubsystem::run( *pScreenshot, listArgument );
            }
        };
    } // namespace

    SW_DEV_COMMAND( PhotoOn, "photo.on", "photo.on", "Pause the game and fly a free camera from the current view (photo mode)", &PhotoModeDevCommandsInternalDev::runOn );
    SW_DEV_COMMAND( PhotoOff, "photo.off", "photo.off", "Leave photo mode and restore the game camera and time", &PhotoModeDevCommandsInternalDev::runOff );
    SW_DEV_COMMAND( PhotoShot, "photo.shot", "photo.shot [file]", "Save the next frame as PNG (same as screenshot)", &PhotoModeDevCommandsInternalDev::runShot );
} // namespace sw
