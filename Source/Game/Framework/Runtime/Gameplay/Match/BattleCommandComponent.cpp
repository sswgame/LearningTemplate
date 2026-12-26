#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Match/BattleCommandComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/EnergyBladeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/TelekinesisComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/BattleSoldierComponent.h"
#include "Game/Framework/Runtime/Gameplay/Match/CommanderComponent.h"

namespace sw
{
    namespace
    {
        /** @brief `Button` 차례의 입력 액션 이름입니다(`battlefield.input.xml`). */
        constexpr const utf8* kArrButtonAction[] = { "BattleOrder", "BattleNextSquad", "BattleNextTarget", "BattleSupport", "BattleRescue", "BattleSpot",
                                                     "BladeSwing", "ForcePush", "ForcePull", "BladeGuard" };
    } // namespace

    BattleCommandComponent::BattleCommandComponent( GameObject& owner )
        : Component{ owner }
        , _bGuardHeld{ SW_FALSE }
    {
    }

    void BattleCommandComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        static_assert( SW_COUNT_OF( kArrButtonAction ) == kButtonCount );
        for ( int32 index = 0; index < kButtonCount; ++index )
        {
            _arrButtonIndex[index] = PawnComponent::findOwnerButton( *this, hashed_string( kArrButtonAction[index] ) );
        }
    }

    void BattleCommandComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.deferPostTickOnComponent( *this, []( BattleCommandComponent& command, GameObjectManager& manager )
        { command.apply( manager ); } );
    }

    int32 BattleCommandComponent::getSelectedSquad() const
    {
        return _squadIndex < static_cast<int32>( _listSquad.size() ) ? _listSquad[static_cast<size_t>( _squadIndex )] : 0;
    }

    string BattleCommandComponent::getSelectedTarget() const
    {
        return _targetIndex < static_cast<int32>( _listTarget.size() ) ? _listTarget[static_cast<size_t>( _targetIndex )] : string{};
    }

    bool BattleCommandComponent::wasPressed( Button button ) const
    {
        const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
        return pPawn != nullptr && pPawn->wasButtonTriggered( _arrButtonIndex[static_cast<int32>( button )] );
    }

    void BattleCommandComponent::apply( GameObjectManager& manager )
    {
        updateDownedCount( manager );
        CommanderComponent* const pCommander = getOwner().getComponent<CommanderComponent>();
        if ( pCommander == nullptr )
            return;
        if ( wasPressed( Button::NextSquad ) && _listSquad.empty() == false )
            _squadIndex = ( _squadIndex + 1 ) % static_cast<int32>( _listSquad.size() );
        if ( wasPressed( Button::NextTarget ) && _listTarget.empty() == false )
            _targetIndex = ( _targetIndex + 1 ) % static_cast<int32>( _listTarget.size() );
        if ( wasPressed( Button::Order ) && pCommander->orderSquad( getSelectedSquad(), getSelectedTarget() ) )
            ++_orderCount;
        if ( wasPressed( Button::Support ) )
            (void)pCommander->callSupport( getSelectedTarget() ); // 대기시간 중이면 HUD 가 남은 시간을 보인다
        if ( wasPressed( Button::Rescue ) )
            orderRescue( manager );
        if ( wasPressed( Button::Spot ) )
            spotEnemies( manager );
        applyDuelist( manager );
    }

    void BattleCommandComponent::updateDownedCount( GameObjectManager& manager )
    {
        const CommanderComponent* const pCommander = getOwner().getComponent<CommanderComponent>();
        const int32                     team       = pCommander != nullptr ? pCommander->getTeam() : 0;
        int32                           count      = 0;
        manager.forEachActiveRegistered<BattleSoldierComponent>( _listSoldierScratch, [team, &count]( BattleSoldierComponent& soldier )
        {
            if ( soldier.getTeam() == team && soldier.isDowned() )
                ++count;
        } );
        _downedCount = count;
    }

    void BattleCommandComponent::orderRescue( GameObjectManager& manager )
    {
        CommanderComponent* const pCommander = getOwner().getComponent<CommanderComponent>();
        string                    downedName;
        manager.forEachActiveRegistered<BattleSoldierComponent>( _listSoldierScratch, [pCommander, &downedName]( BattleSoldierComponent& soldier )
        {
            const bool bAlly = soldier.getTeam() == pCommander->getTeam();
            const bool bHurt = bAlly && soldier.isDowned();
            if ( downedName.empty() && bHurt )
                downedName = soldier.getOwner().getName().c_str();
        } );
        if ( downedName.empty() == false && pCommander->orderSquad( getSelectedSquad(), downedName ) )
            ++_orderCount;
    }

    void BattleCommandComponent::spotEnemies( GameObjectManager& manager )
    {
        const CommanderComponent* const pCommander = getOwner().getComponent<CommanderComponent>();
        const int32                     team       = pCommander->getTeam();
        vector<float3>                  listEye;
        manager.forEachActiveRegistered<BattleSoldierComponent>( _listSoldierScratch, [team, &listEye]( BattleSoldierComponent& soldier )
        {
            const SceneComponent* const pScene = soldier.getOwner().getPrimarySceneComponent();
            const bool                  bEye   = soldier.getTeam() == team && soldier.isAlive();
            if ( bEye && pScene != nullptr )
                listEye.push_back( pScene->getWorldPosition() );
        } );
        _listFoundEnemy.clear();
        manager.forEachActiveRegistered<BattleSoldierComponent>( _listSoldierScratch, [this, team, &listEye]( BattleSoldierComponent& soldier )
        {
            const SceneComponent* const pScene = soldier.getOwner().getPrimarySceneComponent();
            const bool                  bEnemy = soldier.getTeam() != team && soldier.isAlive();
            if ( bEnemy == false || pScene == nullptr )
                return;
            const float3 position = pScene->getWorldPosition();
            const bool   bSeen    = ContainerUtil::containsIf( listEye, [this, &position]( const float3& eye )
            { return ( position - eye ).getLength() <= _spotRadius; } );
            if ( bSeen )
                _listFoundEnemy.push_back( soldier.getOwner().getHandle() );
        } );
        _foundCount = static_cast<int32>( _listFoundEnemy.size() );
        ++_spotCommandCount;
    }

    void BattleCommandComponent::applyDuelist( GameObjectManager& manager )
    {
        GameObject* const pDuelist = _duelist.empty() ? nullptr : manager.findGameObjectByName( _duelist );
        if ( pDuelist == nullptr )
            return;
        EnergyBladeComponent* const pBlade = pDuelist->getComponent<EnergyBladeComponent>();
        if ( pBlade != nullptr )
        {
            const PawnComponent* const pPawn = getOwner().getComponent<PawnComponent>();
            const bool                 bHeld = pPawn != nullptr && pPawn->isButtonDown( _arrButtonIndex[static_cast<int32>( Button::BladeGuard )] );
            if ( bHeld != _bGuardHeld )
            {
                _bGuardHeld = bHeld;
                (void)( bHeld ? pBlade->startGuard() : pBlade->stopGuard() );
            }
            if ( wasPressed( Button::BladeSwing ) )
                (void)pBlade->swing();
            _guardRatio = pBlade->getGuardRatio();
        }
        TelekinesisComponent* const pForce = pDuelist->getComponent<TelekinesisComponent>();
        if ( pForce == nullptr )
            return;
        if ( wasPressed( Button::ForcePush ) )
            (void)pForce->push();
        if ( wasPressed( Button::ForcePull ) )
            (void)pForce->pull();
    }
} // namespace sw
