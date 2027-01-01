/**
 * @file BarricadeComponent.h
 * @brief 문 · 창 바리케이드와 방벽입니다. 위협(`InfectedComponent`)이 막히면 부수거나 기어오르고, 사람이 수리합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Subscription.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;

    /**
     * @class BarricadeComponent
     * @brief 반경 `_radius` 를 막는 내구도 벽 · 문입니다. 내구도가 0 이면 지나갈 수 있고 몸(메시 · 충돌체)을 끕니다. 수리하면 다시 막습니다.
     * @details 벽에 몰린 감염체는 서로를 디디고 쌓여(`addPile`) 쌓인 높이만큼 더 높은 벽을 넘는다(월드 워 Z 의 무리 벽타기).
     *          기지 짓기: `_bStartsAsSite` 인 자리는 비어 있고, 같은 오브젝트의 상호작용을 끝낸 사람이 가방의 재료를 내면 선다. 선 뒤의 상호작용은 수리다(7 Days to Die).
     */
    REFLECT( Category = "Survival", DisplayName = "Barricade", Tooltip = "A breakable wall or door that blocks threats until its health runs out" )
    class SW_GAME_API BarricadeComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( BarricadeComponent );

        explicit BarricadeComponent( GameObject& owner );
        ~BarricadeComponent() override = default;

        void onBeginPlay() override;
        /** @brief 몸의 켜짐은 상태에 싣지 않는다 — 되돌린 내구도 · 지은 여부에서 다시 세운다. */
        void onStateApplied( bool bRestored ) override;

        /** @brief 지을 자리가 비었거나 상했으면 true 입니다. */
        bool needsWork() const { return isBuilt() == false || _damageTaken > 0.0f; }
        /** @brief @p worker 가 짓거나(빈 자리) 고칩니다(상한 벽). 할 일이 없거나 가방의 재료가 모자라면 false 를 반환합니다. */
        bool buildOrRepair( const GameObject& worker );

        /** @brief 내구도를 @p amount 만큼 깎습니다(0 아래로 가지 않는다). */
        void damage( float32 amount );
        /** @brief 내구도를 @p amount 만큼 고칩니다(최대까지). 쌓인 무리는 치운 것으로 봅니다. */
        void    repair( float32 amount );
        bool    isStanding() const { return isBuilt() && _damageTaken < _maxHealth; }
        float32 getRadius() const { return _radius; }
        float32 getHeight() const { return _height; }
        /** @brief 벽에 붙은 감염체 하나가 디딤대 높이를 @p height 만큼 올립니다. */
        void addPile( float32 height ) { _pileHeight += height; }
        /** @brief 손이 @p reach 까지 닿는 감염체가 쌓인 무리를 딛고 넘을 수 있으면 true 입니다. */
        bool allowsClimb( float32 reach ) const { return reach > 0.0f && reach + _pileHeight >= _height; }

    private:
        /** @brief 서 있는지에 맞춰 몸(메시 · 충돌체)을 켜거나 끕니다. */
        void showState();
        /** @brief 상호작용을 끝낸 쪽이 `buildOrRepair` 합니다. */
        void handleUsed( const GameObject& user ) { (void)buildOrRepair( user ); }
        bool isBuilt() const { return _bStartsAsSite == SW_FALSE || _bBuilt == SW_TRUE; }

    private:
        Subscription _usedSubscription; ///< 같은 오브젝트의 상호작용 완료 구독
        PROPERTY( Category = "Build", DisplayName = "Material", Tooltip = "Item taken from the worker's bag to build or repair" )
        hashed_string _material{};
        PROPERTY( Category = "Build", DisplayName = "Material Count", Min = 0, Tooltip = "Items per build or repair; 0 is free" )
        int32 _materialCount{ 0 };
        PROPERTY( Category = "Build", DisplayName = "Repair Amount", Min = 0.0 )
        float32 _repairAmount{ 50.0f };
        PROPERTY( Category = "Build", DisplayName = "Starts As Site", Min = 0, Max = 1, Tooltip = "An empty site until someone builds it with materials" )
        uint8 _bStartsAsSite{ SW_FALSE };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bBuilt{ SW_FALSE };
        PROPERTY( Category = "Barricade", DisplayName = "Max Health", Min = 1.0 )
        float32 _maxHealth{ 100.0f };
        PROPERTY( Category = "Barricade", DisplayName = "Radius", Min = 0.0, Units = m, Meta = "Shape=Circle, ShapeAxes=Ground" )
        float32 _radius{ 1.0f };
        PROPERTY( Category = "Barricade", DisplayName = "Height", Min = 0.0, Units = m )
        float32 _height{ 2.5f };
        PROPERTY( RuntimeState, Min = 0.0 )
        float32 _damageTaken{ 0.0f }; ///< 내구도는 `_maxHealth - _damageTaken` 이라 시작 값을 따로 맞추지 않는다
        PROPERTY( RuntimeState, Min = 0.0 )
        float32 _pileHeight{ 0.0f };
    };
} // namespace sw
