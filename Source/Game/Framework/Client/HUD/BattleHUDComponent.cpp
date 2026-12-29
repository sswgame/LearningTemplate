/**
 * @file BattleHUDComponent.cpp
 * @brief 전장 지휘관의 HUD 값을 모으고, 발견 명령이 찾은 적에 표식을 답니다(배틀필드 커맨더 화면).
 */
#include "pch.h"

#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Client/HUD/BattleHUDViewModel.h"
#include "Game/Framework/Client/Mark/MarkComponent.h"
#include "Game/Framework/Runtime/Base/GameMode/Interface/IHUDViewModelBinder.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Match/BattleCommandComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/CommanderComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class BattleHUDComponent
     * @brief `BattleCommandComponent` · `CommanderComponent` · `HUDControllerComponent` 와 같은 오브젝트에 붙습니다. 틱 뒤에 값을 모아 뷰모델에 넣고 HUD 에 겁니다.
     */
    REFLECT( Category = "UI", DisplayName = "Battle HUD", Tooltip = "Feeds the commander HUD and marks spotted enemies (needs a HUD Controller, Battle Command and Mark)" )
    class BattleHUDComponent : public Component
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
        PROPERTY( NoSave )
        unique_ptr<BattleHUDViewModel> _viewModel;
        PROPERTY( NoSave )
        int32 _seenSpotCount{ 0 };
    };

    BattleHUDComponent::BattleHUDComponent( GameObject& owner )
        : Component{ owner }
        , _viewModel{}
    {
    }

    BattleHUDComponent::~BattleHUDComponent() = default;

    void BattleHUDComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.deferPostTickOnComponent( *this, []( BattleHUDComponent& self, GameObjectManager& manager )
        { self.update( manager ); } );
    }

    void BattleHUDComponent::onEndPlay()
    {
        IHUDViewModelBinder::release( getOwner(), _viewModel );
        Component::onEndPlay();
    }

    void BattleHUDComponent::update( GameObjectManager& manager )
    {
        const GameObject&                   owner      = getOwner();
        const BattleCommandComponent* const pCommand   = owner.getComponent<BattleCommandComponent>();
        const CommanderComponent* const     pCommander = owner.getComponent<CommanderComponent>();
        const bool                          bMissing   = pCommand == nullptr || pCommander == nullptr;
        if ( bMissing )
            return;
        markFoundEnemies( manager, *pCommand );

        (void)IHUDViewModelBinder::ensureBound( getOwner(), _viewModel );
        BattleHUDViewModel& hud = *_viewModel;
        hud.set( hud._target, pCommand->getSelectedTarget() );
        hud.set( hud._squad, pCommand->getSelectedSquad() );
        hud.set( hud._found, static_cast<int32>( pCommand->getFoundEnemies().size() ) );
        hud.set( hud._downed, pCommand->getDownedCount() );
        hud.setCeil( hud._supportWait, pCommander->getSupportWait() );
        hud.setRatio( hud._guardRatio, pCommand->getGuardRatio() );
    }

    void BattleHUDComponent::markFoundEnemies( GameObjectManager& manager, const BattleCommandComponent& command )
    {
        MarkComponent* const pMark = getOwner().getComponent<MarkComponent>();
        if ( pMark == nullptr || _seenSpotCount == command.getSpotCommandCount() )
            return;
        _seenSpotCount = command.getSpotCommandCount();
        for ( const GameObjectHandle& handle : command.getFoundEnemies() )
        {
            const GameObject* const     pEnemy = manager.resolveGameObject( handle );
            const SceneComponent* const pScene = pEnemy != nullptr ? pEnemy->getPrimarySceneComponent() : nullptr;
            if ( pScene != nullptr && pMark->hasTargetMark( handle ) == false )
                (void)pMark->markAt( PingType::Enemy, pScene->getWorldPosition(), handle );
        }
    }
} // namespace sw

#include "BattleHUDComponent.cpp.gen.inl"
