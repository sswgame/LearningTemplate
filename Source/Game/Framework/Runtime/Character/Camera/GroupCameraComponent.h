/**
 * @file GroupCameraComponent.h
 * @brief 로컬 플레이어들의 폰을 한 화면에 담는 카메라입니다(한 화면 협동).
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
    /** @brief 여러 자리를 담는 초점과 거리 배율입니다. */
    struct GroupFraming
    {
        float3  _focus{};
        float32 _zoom{ 1.0f };
    };

    /**
     * @class GroupCameraComponent
     * @brief 카메라 오브젝트에 붙습니다. 로컬 플레이어가 자동 빙의하는 폰들의 가운데에서 `_offset` × 배율만큼 떨어지고, 회전은 씬에 적은 값을 둡니다.
     * @details 폰이 `_freeExtent` 보다 벌어지면 1 m 마다 `_zoomPerMeter` 씩 물러난다(언리얼 타깃 그룹 · Cinemachine `TargetGroup` 자리).
     */
    REFLECT( Category = "Camera", DisplayName = "Group Camera", Tooltip = "Keeps every local player pawn on one screen" )
    class SW_GAME_API GroupCameraComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate; ///< 폰이 움직인 뒤에 읽는다

        explicit GroupCameraComponent( GameObject& owner );
        ~GroupCameraComponent() override = default;

        void onTick( TickContext& context ) override;

    private:
        friend struct GroupCameraComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 틱 뒤 게임 스레드: 남의 폰 자리를 읽어 자기 카메라를 옮깁니다. */
        void follow();
        /** @brief 자리들의 수평 범위 가운데와 배율입니다. 자리가 없으면 없음입니다. */
        static optional<GroupFraming> computeFraming( const vector<float3>& positions, float32 freeExtent, float32 zoomPerMeter, float32 maxZoom );

    private:
        PROPERTY( Category = "Camera", DisplayName = "Offset", Tooltip = "Camera position relative to the focus at zoom 1", Units = m )
        float3 _offset{ 0.0f, 14.0f, -19.6f };
        PROPERTY( Category = "Camera", DisplayName = "Free Extent", Tooltip = "Half spread the players may have before the camera backs off", Min = 0.0, Units = m )
        float32 _freeExtent{ 3.0f };
        PROPERTY( Category = "Camera", DisplayName = "Zoom Per Meter", Tooltip = "Distance scale added per meter beyond the free extent", Min = 0.0 )
        float32 _zoomPerMeter{ 0.15f };
        PROPERTY( Category = "Camera", DisplayName = "Max Zoom", Tooltip = "Largest distance scale", Min = 1.0 )
        float32 _maxZoom{ 2.5f };
        PROPERTY( Transient, ReadOnly, Category = "Camera", DisplayName = "Zoom", Tooltip = "Current distance scale" )
        float32 _zoom{ 1.0f };
    };
} // namespace sw
