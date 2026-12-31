#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

#include "Game/Framework/Runtime/Base/GameMode/GameComponent.h"
#include "Game/Framework/Runtime/Character/Camera/CameraModeState.h"
#include "Game/Framework/Runtime/Character/Camera/CameraPose.h"
#include "Game/Framework/Runtime/Character/Camera/ICameraFocusSource.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class FollowCameraComponent
     * @brief 같은 오브젝트의 `CameraComponent` 를 `TickGroup::PostUpdate` 에서 둡니다의 틱 뒤에 둡니다(디렉터가 `PrePhysics` 에서 초점을 적은 뒤). 자기 카메라에만 씁니다.
     */
    REFLECT( Category = "Camera", DisplayName = "Follow Camera", Tooltip = "Follows the game director focus from a fixed offset" )
    class FollowCameraComponent : public GameComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate; ///< 플레이어 컨트롤러(DuringPhysics)가 옮긴 자리가 적용된 뒤(물리 뒤 단계)에 읽는다.

        explicit FollowCameraComponent( GameObject& owner );
        ~FollowCameraComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

    private:
        /** @brief 게임 모드의 초점을 물어 카메라를 둡니다. 게임 스레드, 틱 밖. */
        void followFocus( GameObjectManager& manager );
        /** @brief 초점에 오프셋을 더한 자리에서 초점을 보게 둡니다. */
        void applyToCamera( const float3& focus );

    private:
        PROPERTY( Category = "Camera", DisplayName = "Offset", Tooltip = "Camera position relative to the focus", Units = m, Meta = "Shape=None" )
        float3 _offset{ 0.0f, 15.0f, -11.0f };
        PROPERTY( Category = "Camera", DisplayName = "Min Far Plane", Tooltip = "Far plane is at least this far", Min = 1.0, Units = m )
        float32 _minFarPlane{ 120.0f };
    };

    FollowCameraComponent::FollowCameraComponent( GameObject& owner )
        : GameComponent{ owner }
    {
    }

    void FollowCameraComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        applyToCamera( float3{ 0.0f, 0.0f, 0.0f } );
    }

    void FollowCameraComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        // 초점을 내는 쪽(`ICameraFocusSource`)은 자기 오브젝트의 컴포넌트를 찾아 답할 수 있다 — 다른 워커가 그 오브젝트를 틱하는 동안 부르지 않고 틱 뒤에 묻는다.
        context.deferPostTickOnComponent( *this, []( FollowCameraComponent& self, GameObjectManager& manager )
        { self.followFocus( manager ); } );
    }

    void FollowCameraComponent::followFocus( GameObjectManager& manager )
    {
        const GameObject* const         pGameMode = manager.resolveGameObject( getGameMode() );
        const ICameraFocusSource* const pSource   = pGameMode != nullptr ? pGameMode->findInterface<ICameraFocusSource>() : nullptr;
        GameObjectHandle                focusObject{};
        float3                          focusPosition{ 0.0f, 0.0f, 0.0f };
        if ( pSource == nullptr || pSource->tryGetCameraFocus( focusObject, focusPosition ) == false )
        {
            applyToCamera( float3{ 0.0f, 0.0f, 0.0f } );
            return;
        }
        // 디렉터의 초점 자리는 PrePhysics 에서 적은 틱 전 자리다 — 그대로 쓰면 한 프레임 늦게 따라가므로 초점 오브젝트 메시의 자리를 읽는다.
        const GameObject* const    pFocus = manager.resolveGameObject( focusObject );
        const MeshComponent* const pMesh  = pFocus != nullptr ? pFocus->getComponent<MeshComponent>() : nullptr;
        applyToCamera( pMesh != nullptr ? pMesh->getWorldPosition() : focusPosition );
    }

    void FollowCameraComponent::applyToCamera( const float3& focus )
    {
        CameraComponent* pCamera = getOwner().getComponent<CameraComponent>();
        const float32    length  = _offset.getLength();
        if ( pCamera == nullptr || length <= MathUtil::kEpsilon )
            return;
        // 오프셋은 궤도 모드(`CameraPresetMode::Orbit`)의 요 · 피치 · 거리다 — 카메라는 초점에서 오프셋만큼 떨어져 초점을 본다.
        // 모드 계산은 틱 중의 월드 행렬을 읽지 않으므로(틱 안의 자리 쓰기는 틱 뒤에 보인다) 이번 프레임의 초점으로 바로 놓인다.
        CameraPresetDef def;
        def._view._mode         = CameraPresetMode::Orbit;
        def._view._distance     = length;
        def._view._pitch        = Radians::fromRadians( MathUtil::asin( MathUtil::clamp( _offset._y / length, -1.0f, 1.0f ) ) );
        def._view._yaw          = Radians::fromRadians( OrientationUtil::computeYaw( _offset * -1.0f ) );
        def._lens._fieldOfViewY = Radians::fromRadians( pCamera->getFieldOfViewY() );
        def._lens._nearPlane    = pCamera->getNearPlane();
        def._lens._farPlane     = MathUtil::max( pCamera->getFarPlane(), _minFarPlane );
        CameraTarget target;
        target._focus = focus;
        CameraPose::applyToCamera( *pCamera, CameraModeState::evaluatePreset( def, target ) );
    }
} // namespace sw

#include "FollowCameraComponent.cpp.gen.inl"
