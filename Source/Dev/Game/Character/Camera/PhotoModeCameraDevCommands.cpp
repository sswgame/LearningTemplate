/**
 * @file PhotoModeCameraDevCommands.cpp
 * @brief `PhotoModeCamera` 의 개발 명령 · 감시 값입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"

namespace sw
{
    namespace
    {
        struct PhotoModeCameraDevCommandsInternal
        {
            /**
             * @brief 인자(없으면 0 번)의 플레이어 화면 시점을 모는 디렉터(`CameraDirectorComponent::findViewDirector`)입니다. @p bInPhotoMode 이면 포토 모드가 켜져 있을 때만 냅니다.
             * @details 매니저가 있는 게임(사격장 · 서부 평원)은 디렉터가 뷰 타깃에 있고 매니저가 그 포즈를 화면 카메라로 옮긴다(언리얼 PlayerCameraManager 의 뷰 타깃).
             */
            static CameraDirectorComponent* findDirector( uint32 playerIndex, bool bInPhotoMode )
            {
                const GameObjectManager* pManager  = engine::ActiveSceneUtil::findActiveObjectManager();
                CameraDirectorComponent* pDirector = pManager != nullptr ? CameraDirectorComponent::findViewDirector( *pManager, playerIndex ) : nullptr;
                if ( pDirector == nullptr )
                    return nullptr;
                const bool bWrongMode = bInPhotoMode && pDirector->photoMode().isActive() == false;
                return bWrongMode ? nullptr : pDirector;
            }

            /** @brief 선택 인자 `[playerIndex]` 를 읽습니다. 없으면 0, 읽지 못하면 값이 없습니다. */
            static optional<uint32> readPlayerIndex( const vector<string>& listArgument )
            {
                int32      playerIndex = 0;
                const bool bInvalid    = listArgument.empty() == false && DevCommandRegistrySubsystem::readIntArgument( listArgument[0], 0, MathUtil::kMaxInt32, playerIndex ) == false;
                if ( bInvalid )
                    return nullopt;
                return static_cast<uint32>( playerIndex );
            }

            static DevCommandResult runOn( const vector<string>& listArgument )
            {
                const optional<uint32> playerIndex = readPlayerIndex( listArgument );
                if ( playerIndex.has_value() == false )
                    return DevCommandFailure::invalidArguments();
                CameraDirectorComponent* pDirector = findDirector( *playerIndex, false );
                // 켜졌는지는 감시 값 `PhotoMode.Active` 가 낸다.
                if ( pDirector == nullptr )
                    return DevCommandFailure::make( "photo mode: no game camera director in the active scene" );
                if ( pDirector->photoMode().isActive() )
                    return DevCommandReply::ok( "photo mode: already on" );
                if ( pDirector->enterPhotoMode() == false )
                    return DevCommandFailure::make( "photo mode: not entered - no pose yet or the photo mode input map did not load (see the log)" );
                return DevCommandReply::ok( "photo mode: on (game paused)" );
            }

            static DevCommandResult runOff( const vector<string>& listArgument )
            {
                const optional<uint32> playerIndex = readPlayerIndex( listArgument );
                if ( playerIndex.has_value() == false )
                    return DevCommandFailure::invalidArguments();
                CameraDirectorComponent* pDirector = findDirector( *playerIndex, true );
                if ( pDirector == nullptr )
                    return DevCommandReply::ok( "photo mode: already off" );
                pDirector->exitPhotoMode();
                return DevCommandReply::ok( "photo mode: off" );
            }

            /** @brief 화면 시점을 모는 디렉터(`findViewDirector`)가 포토 모드면 1, 아니면 0 입니다. 씬이나 그 디렉터가 없으면 값이 없다. */
            static bool tryGetPhotoModeActive( const GameObjectManager* pManager, float64& outValue )
            {
                const CameraDirectorComponent* const pDirector = pManager != nullptr ? CameraDirectorComponent::findViewDirector( *pManager ) : nullptr;
                if ( pDirector == nullptr )
                    return false;
                outValue = pDirector->photoMode().isActive() ? 1.0 : 0.0;
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( photoModeActive, "PhotoMode.Active", "1 while the camera director that drives the view is in photo mode, else 0", &PhotoModeCameraDevCommandsInternal::tryGetPhotoModeActive, Simulation );
    SW_DEV_COMMAND( PhotoOn, "photo.on", "photo.on [playerIndex]", "Pause the game and fly a free camera from the player's current view (photo mode)", &PhotoModeCameraDevCommandsInternal::runOn );
    SW_DEV_COMMAND( PhotoOff, "photo.off", "photo.off [playerIndex]", "Leave photo mode and restore the game camera and time", &PhotoModeCameraDevCommandsInternal::runOff );
} // namespace sw
