/**
 * @file ClusterDriveComponent.h
 * @brief 관절로 묶인 강체 덩어리를 폰의 의도로 굴립니다(여러 몸이 뭉친 덩어리).
 * @details 같은 오브젝트와 자식 오브젝트의 `RigidBodyComponent` 전부에 의도 방향의 힘을 줍니다. 몸끼리의 연결은 씬의 `JointComponent` 가 합니다.
 *          가려는 쪽 속도가 `Max Speed` 에 닿은 몸은 더 밀지 않습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class RigidBodyComponent;

    /**
     * @class ClusterDriveComponent
     * @brief 묶음의 강체마다 질량에 비례한 힘을 주는 이동입니다.
     */
    REFLECT( Category = "Movement", DisplayName = "Cluster Drive", Tooltip = "Pushes every rigid body of this object and its children along the pawn's move intent" )
    class SW_GAME_API ClusterDriveComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PrePhysics;

        explicit ClusterDriveComponent( GameObject& owner );
        ~ClusterDriveComponent() override = default;

        void onTick( TickContext& context ) override;

    private:
        /** @brief 의도를 읽어 묶음의 동적 바디에 힘을 줍니다(게임 스레드, 틱 밖). */
        void drive();
        /** @brief 몸 하나를 @p move 쪽으로 밉니다. */
        void applyDrive( RigidBodyComponent& body, const float3& move ) const;

    private:
        PROPERTY( Category = "Move", DisplayName = "Acceleration", Min = 0.0, Units = "m/s2", Tooltip = "Acceleration given to every body of the bundle" )
        float32 _acceleration{ 12.0f };
        PROPERTY( Category = "Move", DisplayName = "Max Speed", Min = 0.0, Units = "m/s", Tooltip = "Bodies this fast along the move are not pushed further" )
        float32 _maxSpeed{ 3.0f };
        PROPERTY( Transient )
        vector<GameObject*> _listPending{}; ///< 자식 순회 버퍼(용량 재사용)
        PROPERTY( Transient )
        vector<GameObject*> _listChild{};
    };
} // namespace sw
