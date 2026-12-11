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

#include "Dev/Engine/Automation/AutomationStepRegistry.h"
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
            /** @brief 블렌드 가중치를 정착 진척(정수)으로 옮길 배율입니다. 프레임마다 바뀌는 작은 가중치 차이도 진척으로 남게 백만분율로 센다. */
            static constexpr float32 kBlendProgressScale = 1.0e6f;

            static const CameraDirectorComponent* findDirector( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                return query.findTargetComponent<CameraDirectorComponent>( "camera director", outValue );
            }

            [[nodiscard]] static bool tryGetActivePreset( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const CameraDirectorComponent* pDirector = findDirector( query, outValue );
                if ( pDirector == nullptr )
                    return false;
                outValue.setText( pDirector->getActivePresetID().empty() ? "none" : pDirector->getActivePresetID().c_str() );
                return true;
            }

            [[nodiscard]] static bool tryGetSelectedPreset( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const CameraDirectorComponent* pDirector = findDirector( query, outValue );
                if ( pDirector == nullptr )
                    return false;
                outValue.setText( pDirector->getSelectedPresetID().empty() ? "none" : pDirector->getSelectedPresetID().c_str() );
                return true;
            }

            [[nodiscard]] static bool tryGetBlendWeight( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const CameraDirectorComponent* pDirector = findDirector( query, outValue );
                if ( pDirector == nullptr )
                    return false;
                outValue.setNumber( static_cast<float64>( pDirector->getBlendWeight() ) );
                return true;
            }

            [[nodiscard]] static bool tryGetFieldOfView( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const CameraDirectorComponent* pDirector = findDirector( query, outValue );
                if ( pDirector == nullptr )
                    return false;
                outValue.setNumber( static_cast<float64>( MathUtil::toDegree( pDirector->getPose()._fieldOfViewY ) ) );
                return true;
            }

            /** @brief 포즈 자리에서 대상 오브젝트 자리까지의 거리(m)입니다. 1인칭은 0 에 가깝고 3인칭은 암 길이다. 대상이 없으면 까닭을 적고 false 입니다. */
            [[nodiscard]] static bool tryGetTargetDistance( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const CameraDirectorComponent* pDirector = findDirector( query, outValue );
                if ( pDirector == nullptr )
                    return false;
                const GameObject*     pTarget = query._pManager->resolveGameObject( pDirector->getTarget() );
                const SceneComponent* pScene  = pTarget != nullptr ? pTarget->getComponent<SceneComponent>() : nullptr;
                if ( pScene == nullptr )
                {
                    outValue.setText( "the camera director has no target with a scene component" );
                    return false;
                }
                outValue.setNumber( static_cast<float64>( ( pDirector->getPose()._position - pScene->getWorldMatrix().getTranslation() ).getLength() ) );
                return true;
            }

            /** @brief 지금 흐린(불투명도 1 미만) 가린 물체 수입니다. 자식 계층은 세지 않는다(질의에 닿은 물체만). */
            [[nodiscard]] static bool readOccluderCount( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const CameraDirectorComponent* pDirector = findDirector( query, outValue );
                if ( pDirector == nullptr )
                    return false;
                uint32 count = 0;
                for ( const CameraOccluder& occluder : pDirector->getOcclusionFader().getOccluders() )
                {
                    count += occluder._opacity < 1.0f ? 1u : 0u;
                }
                outValue.setNumber( static_cast<float64>( count ) );
                return true;
            }

            /** @brief 가린 물체 중 가장 낮은 불투명도입니다. 흐린 물체가 없으면 1 입니다. */
            [[nodiscard]] static bool readOccluderOpacity( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const CameraDirectorComponent* pDirector = findDirector( query, outValue );
                if ( pDirector == nullptr )
                    return false;
                float32 opacity = 1.0f;
                for ( const CameraOccluder& occluder : pDirector->getOcclusionFader().getOccluders() )
                {
                    opacity = MathUtil::min( opacity, occluder._opacity );
                }
                outValue.setNumber( static_cast<float64>( opacity ) );
                return true;
            }

            /** @brief 디렉터 카메라에 건 가림 구멍의 반지름(화면 높이 비율)입니다. 구멍이 없으면 0 이다. */
            [[nodiscard]] static bool readOcclusionHoleRadius( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const CameraDirectorComponent* pDirector = findDirector( query, outValue );
                if ( pDirector == nullptr )
                    return false;
                const CameraComponent* pCamera = pDirector->getOwner() != nullptr ? pDirector->getOwner()->getComponent<CameraComponent>() : nullptr;
                if ( pCamera == nullptr )
                {
                    outValue.setText( "the camera director has no camera component" );
                    return false;
                }
                outValue.setNumber( static_cast<float64>( pCamera->getOcclusionHole()._z ) );
                return true;
            }

            /** @brief 감시 값 `PhotoMode.Active` 입니다. 화면 시점을 모는 디렉터(`findViewDirector`)가 포토 모드면 1, 아니면 0 입니다. 장면이나 디렉터가 없으면 값이 없습니다. */
            [[nodiscard]] static bool readPhotoModeActive( const GameObjectManager* pManager, float64& outValue )
            {
                const CameraDirectorComponent* pDirector = pManager != nullptr ? CameraDirectorComponent::findViewDirector( *pManager ) : nullptr;
                if ( pDirector == nullptr )
                    return false;
                outValue = pDirector->isInPhotoMode() ? 1.0 : 0.0;
                return true;
            }

            /**
             * @brief 정착 조건 `CameraBlend` 입니다. 씬의 디렉터 · 매니저가 블렌드 중이면 진행 중이고, 진척은 가장 낮은 가중치(백만분율)입니다.
             * @details 렌더 정착은 이 조건이 풀릴 때까지 게임 시간을 멈추지 않는다. 멈춘 시간에는 블렌드가 서서 섞인 화면이 찍히거나, 회전이 반올림 차이로 흔들려
             *          TAA 정지 프레임이 쌓이지 않았다(e8c98690eb). 언리얼 스크린샷 기능 테스트도 뷰 타깃을 정한 뒤 게임 시간으로 지연을 흘리고 찍는다.
             */
            static AutomationReadiness readCameraBlend()
            {
                const GameObjectManager* pManager = engine::findActiveObjectManager();
                if ( pManager == nullptr )
                    return AutomationReadiness::notApplicable();
                const optional<float32> weight = CameraSystem::findLowestBlendWeight( *pManager );
                if ( weight.has_value() == false )
                    return AutomationReadiness::ready();
                return AutomationReadiness::waiting( static_cast<uint64>( MathUtil::saturate( *weight ) * kBlendProgressScale ), "a camera blend is still running" );
            }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( cameraDirectorActivePreset, "CameraDirector.ActivePreset", "Preset the target's camera director shows (selected preset with contexts applied); none without one",
                               &CameraDirectorWatchDevInternal::tryGetActivePreset, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( cameraDirectorSelectedPreset, "CameraDirector.SelectedPreset", "Preset the player or code chose on the target's camera director (before contexts); none without one",
                               &CameraDirectorWatchDevInternal::tryGetSelectedPreset, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( cameraDirectorBlendWeight, "CameraDirector.BlendWeight", "Blend weight of the target's camera director toward its active preset (1 when not blending)",
                               &CameraDirectorWatchDevInternal::tryGetBlendWeight, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( cameraDirectorFieldOfView, "CameraDirector.FieldOfView", "Vertical field of view of the target's camera director pose in degrees (blended)",
                               &CameraDirectorWatchDevInternal::tryGetFieldOfView, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( cameraDirectorTargetDistance, "CameraDirector.TargetDistance", "Distance in m from the target's camera director pose to the object it follows (0 in first person, the arm in third person)",
                               &CameraDirectorWatchDevInternal::tryGetTargetDistance, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( cameraDirectorOccluderCount, "CameraDirector.OccluderCount", "Objects the target's camera director fades because they hide its target (opacity below 1)",
                               &CameraDirectorWatchDevInternal::readOccluderCount, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( cameraDirectorOccluderOpacity, "CameraDirector.OccluderOpacity", "Lowest opacity among the objects the target's camera director fades (1 when none)",
                               &CameraDirectorWatchDevInternal::readOccluderOpacity, true, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( cameraDirectorOcclusionHoleRadius, "CameraDirector.OcclusionHoleRadius", "Radius of the occlusion hole on the target's camera as a fraction of the screen height (0 when none)",
                               &CameraDirectorWatchDevInternal::readOcclusionHoleRadius, true, false, Simulation );
    SW_AUTOMATION_WATCH( photoModeActive, "PhotoMode.Active", "1 while the camera director that drives the view is in photo mode, else 0", &CameraDirectorWatchDevInternal::readPhotoModeActive, Simulation );
    SW_AUTOMATION_BLOCKER( cameraBlend, "CameraBlend", &CameraDirectorWatchDevInternal::readCameraBlend, RenderStableTimed );
} // namespace sw
