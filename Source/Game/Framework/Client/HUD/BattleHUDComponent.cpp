#include "pch.h"

#include "Game/Framework/Client/HUD/BattleHUDComponent.h"

#include "Core/Math/MathUtil.h"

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

namespace sw
{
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
        IHUDViewModelBinder* const pBinder         = game::findSubsystem<IHUDViewModelBinder>();
        const bool                 bViewModelBound = pBinder != nullptr && _viewModel != nullptr;
        if ( bViewModelBound )
            (void)pBinder->bindHUDViewModel( getOwner(), nullptr ); // 뷰모델은 이 컴포넌트와 함께 사라진다 — HUD 에서 먼저 뗀다
        _viewModel.reset();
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

        BattleHUDValues values;
        values._target      = pCommand->getSelectedTarget();
        values._squad       = pCommand->getSelectedSquad();
        values._found       = static_cast<int32>( pCommand->getFoundEnemies().size() );
        values._downed      = pCommand->getDownedCount();
        values._supportWait = static_cast<int32>( MathUtil::ceil( pCommander->getSupportWait() ) );
        values._guardRatio  = pCommand->getGuardRatio();

        if ( _viewModel == nullptr )
            _viewModel = make_unique<BattleHUDViewModel>();
        _viewModel->setValues( values );
        if ( IHUDViewModelBinder* const pBinder = game::findSubsystem<IHUDViewModelBinder>() )
            (void)pBinder->bindHUDViewModel( getOwner(), _viewModel.get() );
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
                (void)pMark->markAt( MarkKind::Enemy, pScene->getWorldPosition(), handle );
        }
    }
} // namespace sw
