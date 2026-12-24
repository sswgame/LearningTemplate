/**
 * @file BattleHUDComponent.h
 * @brief 전장 지휘관의 HUD 값을 모으고, 발견 명령이 찾은 적에 표식을 답니다(배틀필드 커맨더 화면).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Memory/Memory.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class BattleCommandComponent;
    class BattleHUDViewModel;
    class GameObjectManager;

    /**
     * @class BattleHUDComponent
     * @brief `BattleCommandComponent` · `CommanderComponent` · `HUDControllerComponent` 와 같은 오브젝트에 붙습니다. 틱 뒤에 값을 모아 뷰모델에 넣고 HUD 에 겁니다.
     */
    REFLECT( Category = "UI", DisplayName = "Battle HUD", Tooltip = "Feeds the commander HUD and marks spotted enemies (needs a HUD Controller, Battle Command and Mark)" )
    class SW_GAME_API BattleHUDComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit BattleHUDComponent( GameObject& owner );
        ~BattleHUDComponent() override;

        void onTick( TickContext& context ) override;
        void onEndPlay() override;

    private:
        /** @brief 씬에서 값을 읽어 뷰모델에 넣고 HUD 에 겁니다(게임 스레드, 틱 밖). */
        void update( GameObjectManager& manager );
        void markFoundEnemies( GameObjectManager& manager, const BattleCommandComponent& command );

    private:
        PROPERTY( Transient )
        unique_ptr<BattleHUDViewModel> _viewModel;
        PROPERTY( Transient )
        int32 _seenSpotCount{ 0 };
    };
} // namespace sw
