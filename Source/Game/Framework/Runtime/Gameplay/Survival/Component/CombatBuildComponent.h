/**
 * @file CombatBuildComponent.h
 * @brief 싸우는 중에 버튼 한 번으로 곁의 방벽을 바로 짓고 고칩니다(Fortnite 의 즉시 건설).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /**
     * @class CombatBuildComponent
     * @brief 폰의 버튼(`_buildButton`)을 누르면 손이 닿는 가장 가까운, 할 일이 있는 `BarricadeComponent` 를 `buildOrRepair` 합니다.
     * @details 상호작용의 누름 시간이 없고 걸으면서 쓴다. 재료 값은 바리케이드가 정한 그대로다.
     */
    REFLECT( Category = "Survival", DisplayName = "Combat Build", Tooltip = "Builds or repairs the nearest barricade at once on a button press" )
    class SW_GAME_API CombatBuildComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit CombatBuildComponent( GameObject& owner );
        ~CombatBuildComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 닿는 방벽 하나를 짓거나 고칩니다(게임 스레드, 틱 밖). 할 것이 없거나 재료가 모자라면 false 입니다. */
        bool buildNearest( GameObjectManager& manager );

        FUNCTION( Watch = "Build.Count", Tooltip = "Barricades built or repaired at once" )
        int32 getBuildCount() const { return _buildCount; }

    private:
        PROPERTY( Transient )
        optional<int32> _buttonIndex;
        PROPERTY( Category = "Build", DisplayName = "Build Button", Tooltip = "Pawn button that builds at once" )
        hashed_string _buildButton{};
        PROPERTY( Category = "Build", DisplayName = "Reach", Min = 0.0, Units = m, Tooltip = "Distance from the edge of the barricade" )
        float32 _reach{ 1.5f };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _buildCount{ 0 };
    };
} // namespace sw
