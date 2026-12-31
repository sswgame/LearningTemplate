/**
 * @file SurfaceModifierComponent.h
 * @brief 칠해 둔 바닥 물질입니다. 들어온 강체의 속도를 바꿉니다 — 가속(달리는 방향으로 빨라짐)과 반발(면 법선으로 튕김), 포탈 2 의 두 젤입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Game/Framework/Runtime/Base/Trigger/TriggerComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 젤의 종류입니다. */
    ENUM()
    enum class GelType : uint8
    {
        Speed = 0, ///< 면을 따라 가는 속도를 `_speed` 까지 올린다
        Repulsion, ///< 법선 방향으로 튕긴다
    };

    /**
     * @class SurfaceModifierComponent
     * @brief 젤이 칠해진 볼륨 하나입니다. 같은 오브젝트의 트리거 강체에 들어온 동적 강체와 캐릭터에 듭니다. 서버가 판정합니다.
     * @details 가속 젤 위의 캐릭터는 안에 있는 동안 틱마다 걷는 방향으로 면 속도를 더 받는다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Gel Surface", Tooltip = "Painted surface: speeds up or bounces the rigid bodies that enter" )
    class SW_GAME_API SurfaceModifierComponent : public TriggerComponent
    {
    public:
        REFLECT_BODY();

        explicit SurfaceModifierComponent( GameObject& owner );
        ~SurfaceModifierComponent() override = default;

        void onTick( TickContext& context ) override;

        /**
         * @brief 젤을 지난 속도입니다. @p normal 은 단위 벡터입니다.
         * @details 가속은 면에 나란한 성분만 @p speed 까지 늘린다(이미 빠르면 그대로, 멈춰 있으면 방향이 없어 그대로). 반발은 법선 성분을 바깥으로 뒤집고
         *          크기를 @p speed 이상으로 둔다 — 높이 떨어진 것은 그만큼 높이 튄다.
         */
        static float3 computeVelocity( GelType type, const float3& velocity, const float3& normal, float32 speed );

    protected:
        [[nodiscard]] bool onVolumeActivated( const GameObject& activator ) override;
        void               onBodyExited( const GameObject& other ) override;
        /** @brief 오브젝트가 꺼지면 탄 캐릭터를 잊습니다. 꺼진 오브젝트에는 이탈 사건이 오지 않고, 다시 켜면 안의 몸이 진입으로 다시 옵니다. */
        void onOwnerActiveInHierarchyChanged() override;

    private:
        /** @brief 가속 젤 위의 캐릭터에 면 속도를 더합니다(게임 스레드, 틱 밖). */
        void boostRiders();

    private:
        PROPERTY( Category = "Gel", DisplayName = "Type" )
        GelType _type{ GelType::Speed };
        PROPERTY( Category = "Gel", DisplayName = "Speed", Min = 0.0, Units = "m/s" )
        float32 _speed{ 10.0f };
        PROPERTY( Category = "Gel", DisplayName = "Normal", Tooltip = "World direction out of the painted face", Meta = "Shape=Arrow, ShapeAxes=World" )
        float3 _normal{ 0.0f, 1.0f, 0.0f };

        PROPERTY( RuntimeState, Category = "Gel", DisplayName = "Apply Count", Tooltip = "Runtime" )
        int32 _applyCount{ 0 };
        PROPERTY( RuntimeState, Category = "Gel", DisplayName = "Exit Speed", Tooltip = "Runtime, speed given to the last body" )
        float32 _exitSpeed{ 0.0f };
        PROPERTY( NoSave )
        vector<GameObjectHandle> _listRider; ///< 가속 젤 안에 있는 캐릭터
    };
} // namespace sw
