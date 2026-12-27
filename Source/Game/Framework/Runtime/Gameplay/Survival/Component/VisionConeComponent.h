/**
 * @file VisionConeComponent.h
 * @brief 보는 방향 밖의 위협을 가리는 시야 원뿔입니다(Project Zomboid: 등 뒤는 안 보이고, 바로 곁은 기척으로 안다).
 * @details 렌더에서만 빼므로(`GameObject::setRenderHidden`) AI · 판정 · 결정성에는 닿지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Object/ComponentHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /**
     * @class VisionConeComponent
     * @brief 이 오브젝트의 앞(+Z)을 기준으로 원뿔 밖 · 사거리 밖의 살아 있는 `InfectedComponent` 오브젝트 메시를 숨깁니다.
     */
    REFLECT( Category = "Survival", DisplayName = "Vision Cone", Tooltip = "Hides threats outside the view cone of this object" )
    class SW_GAME_API VisionConeComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( VisionConeComponent );

        explicit VisionConeComponent( GameObject& owner );
        ~VisionConeComponent() override = default;

        /** @brief 원뿔 밖 위협을 숨기고 안의 것은 되돌립니다(프레임 시스템이 부른다, 게임 스레드 · 틱 밖). */
        void applyVisibility( GameObjectManager& manager );

        /** @brief @p target 이 보이면 true 입니다. 평면(XZ)에서 @p nearRadius 안이면 방향과 무관하게 보이고, 그 밖은 사거리와 반각 안이어야 합니다. */
        [[nodiscard]] static bool isVisible( const float3& eye, const float3& forward, const float3& target, float32 range, Radians halfAngle, float32 nearRadius );

        FUNCTION( Watch = "Vision.HiddenCount", Tooltip = "Threats hidden by the view cone" )
        int32 getHiddenCount() const { return _hiddenCount; }

    protected:
        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;

    private:
        PROPERTY( Transient )
        vector<ComponentHandle> _listScratch;
        PROPERTY( Category = "Vision", DisplayName = "Range", Min = 0.0, Units = m )
        float32 _range{ 20.0f };
        PROPERTY( Category = "Vision", DisplayName = "Half Angle", Min = 1.0, Max = 180.0 )
        Radians _halfAngle{ Radians::fromDegrees( 70.0f ) };
        PROPERTY( Category = "Vision", DisplayName = "Near Radius", Min = 0.0, Units = m, Tooltip = "Heard or felt even behind the back" )
        float32 _nearRadius{ 1.0f };
        PROPERTY( Transient )
        int32 _hiddenCount{ 0 };
    };
} // namespace sw
