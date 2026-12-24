/**
 * @file HoldingCellComponent.h
 * @brief 감옥 · 우리입니다. 가둔 쪽을 칸 안에 붙잡아 둡니다(NPC · 동료 · 몬스터). 누가 왜 갇혔는지는 `CustodyState` 가 기록합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GameObjectManager;

    /**
     * @class HoldingCellComponent
     * @brief `confine` 한 쪽을 칸 자리로 옮기고, `_radius` 밖으로 나가면 되돌립니다. `open` 은 모두 풀어 줍니다(문을 열거나 부순 것).
     */
    REFLECT( Category = "Law", DisplayName = "Holding Cell", Tooltip = "Keeps confined characters inside a jail cell or cage" )
    class SW_GAME_API HoldingCellComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( HoldingCellComponent );

        static constexpr TickGroup kTickGroup = TickGroup::PostPhysics; ///< 이번 프레임에 움직인 자리를 본다

        explicit HoldingCellComponent( GameObject& owner );
        ~HoldingCellComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 가둡니다. 칸이 찼거나 자리를 알 수 없으면 false 입니다. */
        [[nodiscard]] bool confine( GameObject& who );
        /** @brief 모두 풀어 줍니다. 풀려난 수를 반환합니다. */
        int32 open();
        int32 getCaptiveCount() const { return static_cast<int32>( _listCaptive.size() ); }

    private:
        /** @brief 칸 밖으로 나간 쪽을 되돌리고 사라진 쪽을 지웁니다(틱 뒤 — 남의 자리를 고친다). */
        void holdCaptives( GameObjectManager& manager );

    private:
        PROPERTY( Category = "Cell", DisplayName = "Capacity", Min = 1 )
        int32 _capacity{ 4 };
        PROPERTY( Category = "Cell", DisplayName = "Radius", Min = 0.0, Units = m )
        float32 _radius{ 2.0f };
        PROPERTY( RuntimeState )
        vector<GameObjectHandle> _listCaptive{};
    };
} // namespace sw
