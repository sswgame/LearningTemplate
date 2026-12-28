#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Movement/JumpMoveComponent.h"

#include "Engine/World/Character/Hit/CharacterHitResult.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Object/GameObject/Tick/TickSchedule.h"
#include "Engine/World/Physics/Component/CharacterControllerComponent.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Character/Movement/CharacterMovementComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Loot/ItemBoxComponent.h"

namespace sw
{
    namespace
    {
        struct JumpMoveComponentInternal
        {
            static constexpr int32   kLastStage   = 2;    ///< 셋째 점프가 끝이다
            static constexpr float32 kProbeLift   = 0.2f; ///< 발밑 광선을 발보다 이만큼 위에서 쏜다
            static constexpr float32 kProbeLength = 0.5f;
        };
    } // namespace

    JumpMoveComponent::JumpMoveComponent( GameObject& owner )
        : Component{ owner }
        , _bWasGrounded{ SW_TRUE }
        , _bJumped{ SW_FALSE }
        , _bPounding{ SW_FALSE }
    {
    }

    void JumpMoveComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( const CharacterMovementComponent* const pMovement = getOwner().getComponent<CharacterMovementComponent>() )
            _baseJumpSpeed = pMovement->getJumpSpeed();
    }

    void JumpMoveComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const CharacterControllerComponent* const pController = getOwner().getComponent<CharacterControllerComponent>();
        const PawnComponent* const                pPawn       = getOwner().getComponent<PawnComponent>();
        if ( pController == nullptr || pPawn == nullptr )
            return;
        const bool bGrounded = pController->isGrounded();
        const bool bCanPound = bGrounded == false && _bPounding == SW_FALSE;
        if ( bCanPound && pPawn->wasNamedButtonTriggered( _poundButton ) )
            startPound();
        if ( bGrounded && _bWasGrounded == SW_FALSE )
        {
            const bool bWasPounding = _bPounding == SW_TRUE;
            handleLanding();
            // 상자를 여는 것은 남의 오브젝트에 쓰므로 틱 뒤다.
            if ( bWasPounding )
            {
                context.deferPostTickOnComponent( *this, []( JumpMoveComponent& self, GameObjectManager& postManager )
                { self.openBoxBelow( postManager ); } );
            }
        }
        if ( bGrounded == false && _bWasGrounded == SW_TRUE )
            handleLeaveGround( pController->getVelocity()._y );
        _bWasGrounded = bGrounded ? SW_TRUE : SW_FALSE;
        context.forEachStep( *this, &JumpMoveComponent::stepOnce );
    }

    void JumpMoveComponent::stepOnce()
    {
        if ( _windowStepsLeft == 0 || _bWasGrounded == SW_FALSE )
            return;
        if ( --_windowStepsLeft == 0 )
            applyStage( 0 );
    }

    void JumpMoveComponent::onStateApplied( bool bRestored )
    {
        Component::onStateApplied( bRestored );
        if ( _baseJumpSpeed > 0.0f )
            applyStage( _chainStage );
    }

    void JumpMoveComponent::handleLeaveGround( float32 verticalSpeed )
    {
        _bJumped         = verticalSpeed > 0.0f ? SW_TRUE : SW_FALSE;
        _windowStepsLeft = 0;
        if ( _bJumped == SW_FALSE )
            applyStage( 0 ); // 걸어서 떨어지면 잇지 않는다
    }

    void JumpMoveComponent::handleLanding()
    {
        if ( _bPounding == SW_TRUE )
        {
            _bPounding = SW_FALSE;
            _bJumped   = SW_FALSE;
            ++_poundCount;
            applyStage( 0 );
            return;
        }
        if ( _bJumped == SW_FALSE )
            return;
        _bJumped = SW_FALSE;
        ++_jumpLandingCount;
        if ( _chainStage >= JumpMoveComponentInternal::kLastStage )
        {
            applyStage( 0 );
            return;
        }
        applyStage( _chainStage + 1 );
        _windowStepsLeft = TickSchedule::computeIntervalCount( kTickInterval, _chainWindow, 1 );
    }

    void JumpMoveComponent::startPound()
    {
        _bPounding = SW_TRUE;
        if ( CharacterControllerComponent* const pController = getOwner().getComponent<CharacterControllerComponent>() )
            pController->launch( float3{ 0.0f, -_poundSpeed, 0.0f } );
    }

    void JumpMoveComponent::applyStage( int32 stage )
    {
        _chainStage = stage;
        if ( stage == 0 )
            _windowStepsLeft = 0;
        CharacterMovementComponent* const pMovement = getOwner().getComponent<CharacterMovementComponent>();
        if ( pMovement == nullptr )
            return;
        float32 scale = 1.0f;
        if ( stage > 0 )
            scale = stage == 1 ? _secondJumpScale : _thirdJumpScale;
        pMovement->setJumpSpeed( _baseJumpSpeed * scale );
    }

    void JumpMoveComponent::openBoxBelow( GameObjectManager& manager )
    {
        const SceneComponent* const pScene = findOwnerScene();
        if ( pScene == nullptr )
            return;
        const float3           origin      = pScene->getWorldPosition() + float3{ 0.0f, JumpMoveComponentInternal::kProbeLift, 0.0f };
        const PhysicsLayerMask groundLayer = manager.getSubsystem<ScenePhysicsSubsystem>().getGroundQueryLayerMask(); // 발밑에 낀 다른 몸 · 파편이 상자를 가리지 않는다
        CharacterHitResult     hit;
        const bool             bHit = CharacterHitResult::raycast3D( manager, origin, float3{ 0.0f, -1.0f, 0.0f }, JumpMoveComponentInternal::kProbeLength, groundLayer, getOwner().getObjectID(), hit );
        if ( bHit == false || hit._pObject == nullptr )
            return;
        GameObject* const       pObject = manager.findGameObjectByID( hit._pObject->getObjectID() );
        ItemBoxComponent* const pBox    = pObject != nullptr ? pObject->getComponent<ItemBoxComponent>() : nullptr;
        if ( pBox != nullptr )
            (void)pBox->open( getOwner() ); // 못 주면 giveItem 이 경고를 남긴다
    }
} // namespace sw
