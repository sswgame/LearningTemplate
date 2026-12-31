/**
 * @file HoldingCellComponent.h
 * @brief 감옥 · 우리입니다. 가둔 쪽을 칸 안에 붙잡아 둡니다(NPC · 동료 · 몬스터). 누가 왜 갇혔는지는 `CustodyState` 가 기록합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class CustodyState;
    class GameObject;
    class GameObjectManager;

    /**
     * @class HoldingCellComponent
     * @brief 가둔 쪽을 칸 자리로 옮기고 `_radius` 밖으로 나가면 되돌립니다. 압송 → 수감(압수) → 석방(반환)의 절차도 여기 있습니다.
     * @details 압수품은 칸 오브젝트의 `InventoryComponent`(보관함)에 두고, 섞이지 않게 한 번에 한 죄수의 것만 맡습니다.
     *          구금 기록의 죄수 id 는 오브젝트 id 다(`CustodyState` 가 불러올 때 그 id 로 옮긴다).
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

        /** @brief 죄 · 형기 없이 잡아 가둡니다(NPC · 동료 · 몬스터). 이미 갇혔거나 칸이 찼으면 false 이고 기록이 남지 않습니다. */
        [[nodiscard]] bool capture( CustodyState& custody, GameObject& who, const hashed_string& regionID );
        /** @brief 체포한 @p prisoner 를 칸 쪽으로 @p deltaTime 만큼 걸립니다. 칸에 닿았으면 true 입니다(그 뒤에 `jail`). 게임 스레드(틱 밖). */
        [[nodiscard]] bool escort( GameObject& prisoner, float32 deltaTime ) const;
        /** @brief 체포 상태의 @p prisoner 를 가두고 소지품을 보관함으로 압수합니다. 칸이 찼거나 보관함이 남의 것을 맡고 있으면 false 입니다. */
        [[nodiscard]] bool jail( CustodyState& custody, GameObject& prisoner );
        /** @brief @p who 하나를 내보냅니다. 갇혀 있지 않았으면 false 입니다. */
        bool release( const GameObject& who );
        /** @brief 보관함에 맡은 것이 @p prisoner 의 것이면 돌려줍니다(석방 · 탈옥 뒤 회수). */
        void returnBelongings( GameObject& prisoner );
        /** @brief 문을 부숩니다. 모두 나가고 풀려난 수를 반환합니다. */
        int32 open();
        int32 getCaptiveCount() const { return static_cast<int32>( _listCaptive.size() ); }

    private:
        [[nodiscard]] bool confine( GameObject& who );
        /** @brief 칸 밖으로 나간 쪽을 되돌리고 사라진 쪽을 지웁니다(틱 뒤 — 남의 자리를 고친다). */
        void holdCaptives( GameObjectManager& manager );

    private:
        PROPERTY( Category = "Cell", DisplayName = "Capacity", Min = 1 )
        int32 _capacity{ 4 };
        PROPERTY( Category = "Cell", DisplayName = "Radius", Min = 0.0, Units = m, Meta = "Shape=Sphere" )
        float32 _radius{ 2.0f };
        // shortcut: 압송은 직선으로 걷는다, 벽이 있는 감옥을 만들 때 `NavMeshAgentComponent` 로 올린다
        PROPERTY( Category = "Cell", DisplayName = "Escort Speed", Min = 0.1, Tooltip = "Walking speed of a prisoner on the way to this cell" )
        float32 _escortSpeed{ 1.5f };
        PROPERTY( RuntimeState )
        vector<GameObjectHandle> _listCaptive{};
        PROPERTY( RuntimeState )
        GameObjectHandle _belongingsOwner{}; ///< 보관함에 맡긴 소지품의 주인(없으면 무효)
    };
} // namespace sw
