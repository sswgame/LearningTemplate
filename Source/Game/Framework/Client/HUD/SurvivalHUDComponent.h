/**
 * @file SurvivalHUDComponent.h
 * @brief 생존자의 HUD 값을 모읍니다 — 물결 · 처치 · 재료 · 설치된 함정 · 따라오는 동료 · 몸 상태(Project Zomboid 의 상태 표시).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class SurvivalHUDViewModel;

    /**
     * @class SurvivalHUDComponent
     * @brief `HUDControllerComponent` 와 같은 오브젝트(생존자)에 붙습니다. 틱 뒤에 값을 모아 뷰모델에 넣고 HUD 에 겁니다.
     */
    REFLECT( Category = "UI", DisplayName = "Survival HUD", Tooltip = "Feeds the survival HUD of the survivor this object is (needs a HUD Controller)" )
    class SW_GAME_API SurvivalHUDComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit SurvivalHUDComponent( GameObject& owner );
        ~SurvivalHUDComponent() override;

        void onTick( TickContext& context ) override;
        void onEndPlay() override;

    private:
        /** @brief 씬에서 값을 읽어 뷰모델에 넣고 HUD 에 겁니다(게임 스레드, 틱 밖). */
        void update( const GameObjectManager& manager );

    private:
        PROPERTY( Required, Category = "HUD", DisplayName = "Material", Tooltip = "Item of the survivor's bag shown as the building material" )
        hashed_string _material{};
        PROPERTY( DefaultName, Category = "HUD", DisplayName = "Health Need", Tooltip = "Need of the survivor shown as the health bar" )
        hashed_string _healthNeed{ "health" };
        PROPERTY( DefaultName, Category = "HUD", DisplayName = "Wound Need", Tooltip = "Need of the survivor shown as the wound bar" )
        hashed_string _woundNeed{ "wound" };
        PROPERTY( DefaultName, Category = "HUD", DisplayName = "Infection Need", Tooltip = "Need of the survivor shown as the infection bar" )
        hashed_string _infectionNeed{ "infection" };
        PROPERTY( DefaultName, Category = "HUD", DisplayName = "Hunger Need", Tooltip = "Need of the survivor shown as the hunger bar" )
        hashed_string _hungerNeed{ "hunger" };
        PROPERTY( DefaultName, Category = "HUD", DisplayName = "Water Need", Tooltip = "Need of the survivor shown as the thirst bar" )
        hashed_string _waterNeed{ "thirst" };

        PROPERTY( NoSave )
        unique_ptr<SurvivalHUDViewModel> _viewModel;
    };
} // namespace sw
