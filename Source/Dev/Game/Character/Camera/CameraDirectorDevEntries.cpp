#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"

#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"

#include "Foundation/Reflection/ReflectedMethod.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kCameraDirectorField{};
        template <>
        constexpr PrivateField<&CameraDirectorComponent::_director> kCameraDirectorField<struct Director>{};

        /** @brief 감시 값에 보일 프리셋 id 입니다. 비었으면 "none" 입니다. */
        string describePresetID( const hashed_string& id )
        { return id.empty() ? string( "none" ) : string( id.c_str() ); }
    } // namespace

    /**
     * @struct CameraDirectorDevEntries
     * @brief `CameraDirectorComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct CameraDirectorDevEntries final : DevEntryExtension<CameraDirectorDevEntries, CameraDirectorComponent>
    {
        REFLECT_BODY();

        /** @brief 보이는 프리셋 id 의 글입니다(없으면 `none`). */
        FUNCTION( Watch = "CameraDirector.ActivePreset", Tooltip = "Preset the target's camera director shows (selected preset with contexts applied); none without one" )
        string describeActivePreset() const { return describePresetID( getTarget().getActivePresetID() ); }
        /** @brief 고른 프리셋 id 의 글입니다(없으면 `none`). */
        FUNCTION( Watch = "CameraDirector.SelectedPreset", Tooltip = "Preset the player or code chose on the target's camera director (before contexts); none without one" )
        string describeSelectedPreset() const { return describePresetID( getTarget().getSelectedPresetID() ); }
        /** @brief 맨 위 층(보이는 프리셋)의 블렌드 가중치입니다(`CameraDirector::getBlendWeight`). 블렌드 중이 아니면 1 입니다. */
        FUNCTION( Watch = "CameraDirector.BlendWeight", Tooltip = "Blend weight of the target's camera director toward its active preset (1 when not blending)" )
        float32 getBlendWeight() const { return kCameraDirectorField<Director>.read( getTarget() ).getBlendWeight(); }
        /** @brief 지금 포즈(블렌드 중이면 섞인 포즈)의 세로 시야각(도)입니다. */
        FUNCTION( Watch = "CameraDirector.FieldOfView", Tooltip = "Vertical field of view of the target's camera director pose in degrees (blended)" )
        float32 getFieldOfViewDegrees() const { return MathUtil::toDegree( ReflectedMethod<const CameraPose&()>::call( getTarget(), "getPose" )._fieldOfViewY ); }
        /** @brief 지금 흐린(불투명도 1 미만) 가린 물체 수입니다. 자식 계층은 세지 않는다(가림 질의에 닿은 물체만). */
        FUNCTION( Watch = "CameraDirector.OccluderCount", Tooltip = "Objects the target's camera director fades because they hide its target (opacity below 1)" )
        uint32 countFadedOccluders() const
        {
            return static_cast<uint32>( ContainerUtil::countIf( getTarget().occlusion().getFader().getOccluders(), []( const CameraOcclusionFader::Occluder& occluder )
            { return occluder._opacity < 1.0f; } ) );
        }
        /** @brief 가린 물체 중 가장 낮은 불투명도입니다. 흐린 물체가 없으면 1 입니다. */
        FUNCTION( Watch = "CameraDirector.OccluderOpacity", Tooltip = "Lowest opacity among the objects the target's camera director fades (1 when none)" )
        float32 findLowestOccluderOpacity() const
        {
            float32 opacity = 1.0f;
            for ( const CameraOcclusionFader::Occluder& occluder : getTarget().occlusion().getFader().getOccluders() )
            {
                opacity = MathUtil::min( opacity, occluder._opacity );
            }
            return opacity;
        }
        /** @brief 포즈 자리에서 따라가는 오브젝트 자리까지의 거리(m)입니다. 1인칭은 0 에 가깝고 3인칭은 암 길이다. 대상이 없거나 씬 컴포넌트가 없으면 값이 없다. */
        FUNCTION( Watch = "CameraDirector.TargetDistance", Tooltip = "Distance in m from the target's camera director pose to the object it follows (0 in first person, the arm in third person)" )
        optional<float32> findTargetDistance() const
        {
            const GameObject* const     pTarget = ReflectedMethod<const GameObject*()>::call( getTarget(), "findTarget" );
            const SceneComponent* const pScene  = pTarget != nullptr ? pTarget->getComponent<SceneComponent>() : nullptr;
            if ( pScene == nullptr )
                return nullopt;
            return ( ReflectedMethod<const CameraPose&()>::call( getTarget(), "getPose" )._position - pScene->getWorldMatrix().getTranslation() ).getLength();
        }
        /** @brief 같은 오브젝트의 카메라에 건 가림 구멍의 반지름(화면 높이 비율, 구멍이 없으면 0)입니다. 카메라 컴포넌트가 없으면 값이 없다. */
        FUNCTION( Watch = "CameraDirector.OcclusionHoleRadius", Tooltip = "Radius of the occlusion hole on the target's camera as a fraction of the screen height (0 when none)" )
        optional<float32> findOcclusionHoleRadius() const
        {
            const CameraComponent* const pCamera = getTarget().getOwner().getComponent<CameraComponent>();
            if ( pCamera == nullptr )
                return nullopt;
            return pCamera->getOcclusionHole()._z;
        }
    };
} // namespace sw

#include "CameraDirectorDevEntries.cpp.gen.inl"
