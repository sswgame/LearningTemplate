/**
 * @file WaterWakeComponent.h
 * @brief 물 위를 지나는 오브젝트가 잔물결 층(`WaterRippleRenderer`)에 남기는 항적 · 물거품의 원천입니다.
 * @details 그림 전용이다. 오브젝트 자리가 물(`WaterBodyComponent`)의 수면 가까이에 있을 때만 원천이 되고, 렌더러가 프레임 사이 이동 속력에 비례해 물을 누르고 거품을 남긴다.
 *          부력 · 수면 질의(게임 판정)는 CPU 의 거스트너 식 그대로라 리플레이 · 서버 결정성과 무관하다. 컴포넌트는 값과 수집만 들고 틱이 없다.
 *          언리얼 Water 의 Fluid Simulation 힘, 유니티 HDRP 의 Water Deformer · Foam Generator 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /** @brief 항적 원천 하나의 그리기 값입니다(게임 스레드가 패킷에 싣고 렌더 스레드가 읽는다). */
    struct WaterWakeDrawData
    {
        uint64  _key{ 0 };          ///< 컴포넌트 id. 렌더러가 지난 프레임의 자리를 이것으로 찾아 속력을 잰다
        float3  _position{};        ///< 월드 자리
        float32 _radius{ 0.0f };    ///< 물을 누르는 반지름(m)
        float32 _depth{ 0.0f };     ///< `_fullSpeed` 로 움직일 때 누르는 깊이(m)
        float32 _foam{ 0.0f };      ///< `_fullSpeed` 로 움직일 때 남기는 거품(0..1)
        float32 _fullSpeed{ 1.0f }; ///< 세기가 다 차는 속력(m/s)
    };

    /**
     * @class WaterWakeComponent
     * @brief 오브젝트가 물 위에서 움직이면 항적과 물거품을 남기게 합니다(파일 머리말 참고).
     */
    REFLECT( Category = "Environment", DisplayName = "Water Wake", Tooltip = "Leaves ripples and foam on the water the object moves across (visual only; buoyancy and surface queries are unchanged)" )
    class SW_API WaterWakeComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( WaterWakeComponent );

        explicit WaterWakeComponent( GameObject& owner );
        ~WaterWakeComponent() override = default;

        /** @brief 켜져 있고 물의 수면 가까이에 있는 원천을 @p outList 에 채웁니다(앞의 내용은 지운다). 게임 스레드, 틱 밖(패킷 수집)에서 부릅니다. */
        static void collectDrawData( const GameObjectManager& manager, vector<WaterWakeDrawData>& outList );
        /** @brief 켜져 있고 오브젝트 자리가 물의 수면에서 `_surfaceReach` 안이면 true 입니다. 이때 움직이면 항적이 남는다. */
        FUNCTION( Watch = "Water.WakeOnSurface", Tooltip = "1 while the wake source on target is close enough to a water surface to leave a wake when it moves" )
        bool isOnWaterSurface() const { return findSurfacePosition().has_value(); }

    private:
        /** @brief 켜져 있고 수면 가까이면 오브젝트의 월드 자리입니다. 아니면 없음입니다. */
        optional<float3> findSurfacePosition() const;

    private:
        PROPERTY( Category = "Wake", DisplayName = "Radius", Min = 0.05, Units = m, Tooltip = "Radius of the water pressed down under the object", Meta = "Shape=Circle, ShapeAxes=Ground" )
        float32 _radius{ 1.5f };
        PROPERTY( Category = "Wake", DisplayName = "Depth", Min = 0.0, Units = m, Tooltip = "How far the water is pressed down at full speed" )
        float32 _depth{ 0.15f };
        PROPERTY( Category = "Wake", DisplayName = "Foam", Min = 0.0, Max = 1.0, Tooltip = "Foam left behind at full speed" )
        float32 _foam{ 0.8f };
        PROPERTY( Category = "Wake", DisplayName = "Full Speed", Min = 0.01, Units = "m/s", Tooltip = "Speed at which the wake reaches its full depth and foam" )
        float32 _fullSpeed{ 4.0f };
        PROPERTY( Category = "Wake", DisplayName = "Surface Reach", Min = 0.0, Units = m, Tooltip = "The object leaves a wake only within this height of the water surface", Meta = "Shape=None" )
        float32 _surfaceReach{ 1.0f };
    };
} // namespace sw
