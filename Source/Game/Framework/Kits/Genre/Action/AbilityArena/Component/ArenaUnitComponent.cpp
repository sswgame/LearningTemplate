#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaUnitComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/Name/TagRegistry.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Kits/Genre/Action/AbilityArena/Component/ArenaGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileDef.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Character/Movement/MovementConstraint.h"
#include "Game/Framework/Runtime/Gameplay/Ability/Ability.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/AreaIndicatorComponent.h"
#include "Game/Framework/Runtime/Gameplay/Party/PartyComponent.h"

#include "sw/config/ArenaInputActions.gen.h" // 아레나 미니게임 입력 맵(`game/input/ability_arena/arena.input.xml`)의 액션 이름

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        struct ArenaUnitComponentInternal
        {
            static constexpr float32 kSendDistance = 5.0f; ///< 보내기 명령이 바라보는 쪽으로 짚는 거리(m)
            static constexpr float32 kMinAimWidth  = 0.1f; ///< 탄 반지름 0(선분)도 보이는 최소 폭(m, `AreaIndicatorComponent` 의 Width 하한)

            /** @brief 모델의 앞(+Z)이 @p facing 을 보게 하는 로컬 회전입니다. */
            static float3 makeFacingRotation( const float3& facing ) { return float3{ 0.0f, OrientationUtil::computeYaw( facing ), 0.0f }; }
        };

        const StatefulComponentAutoRegister<ArenaUnitComponent> s_arenaUnitComponentStateRegistration{ "ArenaUnitComponent" };
    } // namespace

    ArenaUnitComponent::ArenaUnitComponent( GameObject& owner )
        : GameComponent{ owner }
        , _bButtonsResolved{ SW_FALSE }
        , _reserved{ 0 }
        , _listButtonIndex{}
    {
    }

    void ArenaUnitComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _bButtonsResolved = SW_FALSE; // 지난 버튼은 비우지 않는다 — 시작 전에 입힌 상태(키 복원)가 남아야 다음 틱의 뗌이 기록과 같다. 새 몸은 생성자 · 풀 되돌리기가 0 으로 둔다
    }

    void ArenaUnitComponent::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 쓰러짐 비율의 [0, 1](NaN 포함)은 칸의 Min · Max 가 거절한다
        if ( io.isReading() == false || io.isOk() == false )
            return;
        // 쓰러진 몸은 틱이 회전을 다시 적지 않고, 몸의 트랜스폼은 상태 코덱에 없다. 읽은 쪽으로 모델을 여기서 돌린다
        MeshComponent* const pMesh = getOwner().getComponent<MeshComponent>();
        if ( pMesh != nullptr )
            pMesh->setLocalRotation( ArenaUnitComponentInternal::makeFacingRotation( _facing ) );
    }

    SpawnStateReset ArenaUnitComponent::resetToSpawnState()
    {
        _deathRemainRatio   = 1.0f;
        _previousButtonDown = 0;
        _aimingInputID      = 0;
        return SpawnStateReset::Reset;
    }

    bool ArenaUnitComponent::isDashing( const AbilitySystemComponent& abilitySystem )
    {
        static constexpr HashedNameLiteral kDashingTag{ "State.Dashing" };
        return abilitySystem.getOwnedTagCounts().hasMatchingTag( TagRegistry::requireNative( kDashingTag ) );
    }

    void ArenaUnitComponent::initializeUnit( GameObjectHandle gameMode, const float3& facing )
    {
        linkGameMode( gameMode );
        _facing = facing;
    }

    void ArenaUnitComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        GameObject&             owner              = getOwner();
        MeshComponent*          pMesh              = getOwner().getComponent<MeshComponent>();
        AbilitySystemComponent* pAbilitySystem     = getOwner().getComponent<AbilitySystemComponent>();
        const PawnComponent*    pPawn              = getOwner().getComponent<PawnComponent>();
        const bool              bMissingComponents = pMesh == nullptr || pAbilitySystem == nullptr || pPawn == nullptr || context.getDeltaTime().count() <= 0.0f;
        if ( bMissingComponents )
            return;
        const ArenaGameModeComponent* pGameMode = findGameMode<ArenaGameModeComponent>();
        if ( pGameMode == nullptr )
            return;
        if ( _deathRemainRatio < 1.0f || pAbilitySystem->getOwnedTagCounts().hasMatchingTag( TargetFilter::getDeadTag() ) )
        {
            _deathRemainRatio = MathUtil::max( 0.0f, _deathRemainRatio - context.getDeltaTime().count() / pGameMode->getDeathLifeSpan().toSecondsFloat32() ); // 같은 시간 뒤 디렉터가 걷는다
            if ( _aimingInputID != 0 )
            {
                _aimingInputID = 0;
                deferAimPreview( context );
            }
            return;
        }

        // (1) 바라보는 쪽 — 어빌리티(투사체 방향)가 이번 틱의 쪽을 보게 버튼보다 먼저.
        const ControlIntent& intent = pPawn->getIntent();
        const float3         move   = intent.computeWorldMove().getHorizontal().normalizedOr( float3{}, MathUtil::kLooseEpsilon );
        if ( _facingMode == PawnFacingMode::ControlYaw )
            _facing = OrientationUtil::computeForward( intent._controlYaw );
        else if ( move.getLengthSquared() > 0.0f )
            _facing = move;

        // (2) 버튼 → 어빌리티 입력 번호. 플레이어의 영입 · 명령 버튼은 편성(남의 오브젝트)을 쓰므로 틱 뒤로 미룬다.
        static const hashed_string s_inviteButton{ ArenaInputActions::kArenaInvite };
        static const hashed_string s_orderButton{ ArenaInputActions::kArenaOrder };
        if ( _type == ArenaUnitType::Player && intent.wasTriggered( pPawn->findButton( s_inviteButton ) ) )
        {
            context.deferPostTickOnComponent( *this, []( ArenaUnitComponent& self, GameObjectManager& manager )
            {
                if ( PartyComponent* pParty = self.findParty( manager ) )
                    (void)pParty->submit( PartyCommand{ PartyCommandType::RecruitNext, false, hashed_string{}, float3{} } );
            } );
        }
        static const hashed_string s_selectButton{ ArenaInputActions::kArenaSelect };
        if ( _type == ArenaUnitType::Player && intent.wasTriggered( pPawn->findButton( s_selectButton ) ) )
        {
            context.deferPostTickOnComponent( *this, []( ArenaUnitComponent& self, GameObjectManager& manager )
            {
                if ( const PartyComponent* pParty = self.findParty( manager ) )
                    self.selectNextMember( *pParty );
            } );
        }
        if ( _type == ArenaUnitType::Player && intent.wasTriggered( pPawn->findButton( s_orderButton ) ) )
        {
            context.deferPostTickOnComponent( *this, []( ArenaUnitComponent& self, GameObjectManager& manager )
            {
                if ( PartyComponent* pParty = self.findParty( manager ) )
                    (void)pParty->submit( PartyCommand{ PartyCommandType::CycleOrder, false, self._selectedMember, float3{} } );
            } );
        }
        static const hashed_string s_sendButton{ ArenaInputActions::kArenaSend };
        if ( _type == ArenaUnitType::Player && intent.wasTriggered( pPawn->findButton( s_sendButton ) ) )
        {
            context.deferPostTickOnComponent( *this, []( ArenaUnitComponent& self, GameObjectManager& manager )
            {
                PartyComponent* const               pParty = self.findParty( manager );
                const MeshComponent* const          pBody  = self.getOwner().getComponent<MeshComponent>();
                const ArenaGameModeComponent* const pMode  = self.findGameMode<ArenaGameModeComponent>();
                const bool                          bReady = pParty != nullptr && pBody != nullptr && pMode != nullptr;
                if ( bReady == false )
                    return;
                float3        point    = manager.getWorldOrigin().toAbsolute( pBody->getLocalPosition() ) + self._facing * ArenaUnitComponentInternal::kSendDistance;
                const float32 halfSize = pMode->getArenaHalfSize();
                point._x               = MathUtil::clamp( point._x, -halfSize, halfSize );
                point._z               = MathUtil::clamp( point._z, -halfSize, halfSize );
                (void)pParty->submit( PartyCommand{ PartyCommandType::SendTo, false, self._selectedMember, point } );
            } );
        }
        const bool bWasAiming = _aimingInputID != 0;
        pressAbilityButtons( *pPawn, *pAbilitySystem );
        if ( bWasAiming || _aimingInputID != 0 )
            deferAimPreview( context );

        // (3) 이동 — 이동 속도는 어트리뷰트의 current 다(대시 ×3 · 둔화 이펙트가 그대로 반영된다).
        // 경계 · 유닛 스냅샷은 절대 자리다 — 월드 원점이 옮겨져도 아레나가 따라 밀리지 않는다.
        const WorldOrigin& worldOrigin = owner.getManager()->getWorldOrigin();
        float3             position    = worldOrigin.toAbsolute( pMesh->getLocalPosition() );
        const float3       direction   = isDashing( *pAbilitySystem ) ? _facing : move;
        // 이동 속도 어트리뷰트가 없는 유닛은 움직이지 않는다(0 을 지어내지 않고 그 뜻을 여기서 정한다).
        const optional<float32> speed = pAbilitySystem->getAttributeValue( CombatAttributes::moveSpeed() );
        // 속박 · 기절 · 둔화 배율은 공용 이동기와 같은 계약으로 읽는다(`MovementConstraint`).
        const MovementConstraint constraint = MovementConstraint::read( owner );
        const bool               bWantsMove = direction.getLengthSquared() > 0.0f && speed.has_value();
        if ( bWantsMove && constraint._bMoveBlocked == SW_FALSE )
            position = position + direction * ( *speed * constraint._speedScale * context.getDeltaTime().count() );
        if ( ArenaUnitSnapshot::isArenaEnemyType( _type ) )
            separateFromEnemies( *pGameMode, position );
        const float32 halfSize = pGameMode->getArenaHalfSize();
        position._x            = MathUtil::clamp( position._x, -halfSize, halfSize );
        position._z            = MathUtil::clamp( position._z, -halfSize, halfSize );
        pMesh->setLocalPosition( worldOrigin.toLocal( position ) );
        // 모델의 앞(+Z)을 바라보는 쪽으로 — AI 는 움직이지 않고도 몸을 돌린다.
        pMesh->setLocalRotation( ArenaUnitComponentInternal::makeFacingRotation( _facing ) );
    }

    PartyComponent* ArenaUnitComponent::findParty( GameObjectManager& manager ) const
    {
        const ArenaGameModeComponent* pDirector = findGameMode<ArenaGameModeComponent>();
        const GameObject*             pState    = pDirector != nullptr ? pDirector->findPlayerState() : nullptr;
        GameObject*                   pObject   = pState != nullptr ? manager.resolveGameObject( pState->getHandle() ) : nullptr;
        return pObject != nullptr ? pObject->getComponent<PartyComponent>() : nullptr;
    }

    void ArenaUnitComponent::selectNextMember( const PartyComponent& party )
    {
        // 고른 것이 없으면(모두) 처음 나와 있는 일원, 마지막 다음은 다시 모두
        bool bPassed = _selectedMember.empty() || party.isMemberActive( _selectedMember ) == false;
        for ( const PartyMember& member : party.getMembers() )
        {
            if ( bPassed && member._bActive )
            {
                _selectedMember = member._id;
                return;
            }
            bPassed = bPassed || member._id == _selectedMember;
        }
        _selectedMember = hashed_string{};
    }

    void ArenaUnitComponent::pressAbilityButtons( const PawnComponent& pawn, AbilitySystemComponent& abilitySystem )
    {
        if ( _bButtonsResolved == SW_FALSE )
        {
            _listButtonIndex.clear();
            for ( const ArenaAbilityButton& button : _listAbilityButton )
            {
                _listButtonIndex.push_back( pawn.findButton( button._button ) );
            }
            _bButtonsResolved = SW_TRUE;
        }
        // 발동은 누름, 지난 틱에 누르고 있던 버튼을 놓으면 뗌(차지 · 콤보 어빌리티가 뗌을 받는다). AI 의 한 번 누름은 다음 틱에 뗌이 된다.
        const ControlIntent& intent = pawn.getIntent();
        _aimingInputID              = 0;
        for ( size_t buttonIndex = 0; buttonIndex < _listButtonIndex.size(); ++buttonIndex )
        {
            const optional<int32> slot    = _listButtonIndex[buttonIndex];
            const int32           inputID = _listAbilityButton[buttonIndex]._inputID;
            if ( ControlIntent::isInRange( slot ) == false )
                continue;
            const bool bWasDown = ( _previousButtonDown & ( 1u << *slot ) ) != 0;
            if ( _listAbilityButton[buttonIndex]._bAimOnHold )
            {
                // 누르는 동안은 조준만 하고, 뗀 틱에 눌림 · 뗌을 함께 넘긴다
                if ( intent.isDown( slot ) )
                {
                    _aimingInputID = inputID;
                }
                else if ( bWasDown || intent.wasTriggered( slot ) )
                {
                    abilitySystem.abilityInputPressed( inputID );
                    abilitySystem.abilityInputReleased( inputID );
                }
                continue;
            }
            if ( intent.wasTriggered( slot ) )
                abilitySystem.abilityInputPressed( inputID );
            if ( bWasDown && intent.isDown( slot ) == false )
                abilitySystem.abilityInputReleased( inputID );
        }
        _previousButtonDown = intent._buttonDown;
    }

    bool ArenaUnitComponent::tryMakeAimShape( const Ability& ability, const ProjectileCatalog* pProjectiles, AreaShape& outShape )
    {
        const hashed_string projectileID = ability.getNameParameter( "projectile" );
        if ( projectileID.empty() == false )
        {
            const ProjectileDef* pProjectile = pProjectiles != nullptr ? pProjectiles->find( projectileID ) : nullptr;
            if ( pProjectile == nullptr || pProjectile->_range <= 0.0f )
                return false;
            outShape._type   = AreaShapeType::Line;
            outShape._radius = pProjectile->_range;
            outShape._width  = MathUtil::max( pProjectile->_radius * 2.0f, ArenaUnitComponentInternal::kMinAimWidth );
            return true;
        }
        const optional<float32> range = ability.getParameter( "range" );
        if ( range.has_value() == false )
            return false;
        outShape._type   = AreaShapeType::Circle;
        outShape._radius = *range;
        return true;
    }

    void ArenaUnitComponent::deferAimPreview( TickContext& context ) const
    {
        context.deferPostTickOnComponent( *this, []( ArenaUnitComponent& self, GameObjectManager& manager )
        { self.updateAimPreview( manager ); } );
    }

    void ArenaUnitComponent::updateAimPreview( GameObjectManager& manager )
    {
        AreaIndicatorComponent* const       pIndicator     = getOwner().getComponent<AreaIndicatorComponent>();
        const AbilitySystemComponent* const pAbilitySystem = getOwner().getComponent<AbilitySystemComponent>();
        if ( pIndicator == nullptr || pAbilitySystem == nullptr )
            return;
        const Ability* const pAbility = pAbilitySystem->abilities().findAbility( pAbilitySystem->abilities().findHandleByInput( _aimingInputID ) );
        AreaShape            shape;
        if ( pAbility != nullptr && tryMakeAimShape( *pAbility, GameInstanceSubsystem::findSubsystem<const ProjectileCatalog>(), shape ) )
            pIndicator->showPreview( manager, shape );
        else
            pIndicator->hidePreview( manager );
    }

    void ArenaUnitComponent::separateFromEnemies( const ArenaGameModeComponent& gameMode, float3& inoutPosition ) const
    {
        const GameObjectHandle           self     = getOwner().getHandle();
        const vector<ArenaUnitSnapshot>& listView = gameMode.getUnitViews();
        const ArenaUnitSnapshot*         pView    = listView.data();
        for ( size_t viewIndex = 0; viewIndex < listView.size(); ++viewIndex )
        {
            const ArenaUnitSnapshot& other = pView[viewIndex];
            if ( other._object == self || ArenaUnitSnapshot::isArenaEnemyType( other._type ) == false )
                continue;
            const float3  apart    = inoutPosition - other._position._value;
            const float32 distance = apart.getLength();
            const float32 overlap  = gameMode.getUnitRadius() * 2.0f - distance;
            if ( overlap <= 0.0f || distance < MathUtil::kLooseEpsilon )
                continue;
            inoutPosition = inoutPosition + apart * ( 0.5f * overlap / distance );
        }
    }
} // namespace sw
