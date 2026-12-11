/**
 * @file CameraDirectorComponentWatches.cpp
 * @brief `CameraDirectorComponent` 의 자동화 감시 값입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Ray.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Automation/AutomationWatchComponent.h"
#include "Dev/Engine/Automation/AutomationWatchRegistry.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Base/GameTimeScaleSubsystem.h"
#include "Engine/Base/WorldOrigin.h"
#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Input/InputSubsystem.h"
#include "Engine/Input/Map/GameInputView.h"
#include "Engine/Input/Map/InputMap.h"
#include "Engine/Object/Component/CameraComponent.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/CameraRegistry.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"
#include "Game/Framework/Runtime/Character/Camera/CameraManagerComponent.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPose.h"
#include "Game/Framework/Runtime/Character/Camera/CameraSystem.h"
#include "Game/Framework/Runtime/Character/Camera/ICameraCollisionProbe.h"

namespace sw
{
    namespace
    {
        struct CameraDirectorWatchDevInternal
        {

            /** @brief 감시 값 `PhotoMode.Active` 입니다. 화면 시점을 모는 디렉터(`findViewDirector`)가 포토 모드면 1, 아니면 0 입니다. 장면이나 디렉터가 없으면 값이 없습니다. */
            [[nodiscard]] static bool readPhotoModeActive( const GameObjectManager* pManager, float64& outValue )
            {
                const CameraDirectorComponent* pDirector = pManager != nullptr ? CameraDirectorComponent::findViewDirector( *pManager ) : nullptr;
                if ( pDirector == nullptr )
                    return false;
                outValue = pDirector->isInPhotoMode() ? 1.0 : 0.0;
                return true;
            }
        };
    } // namespace

    // PhotoMode.Active 는 대상 없이 화면 시점을 모는 디렉터(`findViewDirector`)를 읽어 "가장 작은 번호의 컴포넌트" 규칙과 다르다. 디렉터 감시 값은 CameraDirectorComponent.h 에 있다.
    SW_AUTOMATION_WATCH( photoModeActive, "PhotoMode.Active", "1 while the camera director that drives the view is in photo mode, else 0", &CameraDirectorWatchDevInternal::readPhotoModeActive, Simulation );
} // namespace sw
