#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Loot/ItemBoxComponent.h"

#include "Core/Hash/RandomMix.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Object/GameObject/Tick/TickSchedule.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/IItemCollector.h"

namespace sw
{
    namespace
    {
        struct ItemBoxComponentInternal
        {
            struct ChoiceWeight
            {
                float32 operator()( const ItemBoxChoice& choice ) const { return choice._weight; }
            };
        };
    } // namespace

    ItemBoxComponent::ItemBoxComponent( GameObject& owner )
        : TriggerComponent( owner, GameplayAuthority::Local ) // 줍기(`PickupComponent`)처럼 닿은 월드마다 연다. 서버 판정으로는 가방 복제를 본 뒤 둘을 함께 옮긴다
        , _bHideWhenOpened{ SW_TRUE }
        , _respawnDelay{ Duration::fromSeconds( 3 ) }
    {
        setOnce( false ); // 몇 번 여는지는 `_maxOpenCount` 가 정한다
    }

    bool ItemBoxComponent::onVolumeActivated( const GameObject& activator )
    {
        // 받을 가방이 없는 몸(발판 · 통 · 탄)은 닿아도 줄 대상이 아니라 조용히 건너뛴다(언리얼 줍기 아이템이 폰만 받는 자리, docs/agents/Gameplay.md 지역 효과 예외).
        if ( _openBy == ItemBoxOpenKind::Use || IItemCollector::findForTarget( activator ) == nullptr )
            return false;
        if ( _openBy == ItemBoxOpenKind::Bump && isBumpFromBelow( GimmickUtil::findBodyVelocity( activator ) ) == false )
            return false;
        return open( activator ).empty() == false;
    }

    void ItemBoxComponent::onBeginPlay()
    {
        TriggerComponent::onBeginPlay();
        if ( _openBy != ItemBoxOpenKind::Use )
            return;
        _usedSubscription = InteractableComponent::registerCompleted<&ItemBoxComponent::handleUsed>( *this );
        if ( _usedSubscription.isActive() == false )
            SW_LOG_ERROR_ID( "ItemBox.UseNeedsInteractable", "Item box '%#' opens by use but has no InteractableComponent - it never opens", getOwnerName().c_str() );
    }

    void ItemBoxComponent::onStateApplied( bool /*bRestored*/ )
    {
        GameObject& owner = getOwner();
        GimmickUtil::setInteractableEnabled( owner, isAvailable() );
        // 쓰러지는 중인 몸은 아직 켜져 있다 — 다 쓰러지면 `stepOnce` 가 끈다.
        const bool bHidden = _bHideWhenOpened && isAvailable() == false && _fallStepsLeft == 0;
        GimmickUtil::setBodyActive( owner, bHidden == false, this );
    }

    void ItemBoxComponent::handleUsed( const GameObject& user )
    {
        if ( hasActivatorTag( user ) )
            (void)open( user ); // 못 주면 giveItem 이 경고를 남긴다
    }

    hashed_string ItemBoxComponent::open( const GameObject& target )
    {
        GameObject& owner       = getOwner();
        const bool  bCannotOpen = isAvailable() == false || _choiceList.empty();
        if ( bCannotOpen )
            return hashed_string{};
        // 시드와 연 횟수로 뽑는다. 같은 순서로 열면 같은 것이 나온다.
        DeterministicRandom32 random( RandomMix::hashCoord( _openCount, 0, _seed ) );
        const optional<int32> index = random.pickWeightedIndex( _choiceList, ItemBoxComponentInternal::ChoiceWeight{} );
        if ( index.has_value() == false )
        {
            ++_openCount;
            return hashed_string{};
        }
        const ItemBoxChoice& choice = _choiceList[static_cast<size_t>( *index )];
        // 받는 쪽이 없거나 가방이 차면 열지 않는다 — 아이템을 버리지 않고, 연 횟수도 그대로라 다음에 같은 것이 나온다(경고는 giveItem 이 남긴다).
        if ( GimmickUtil::giveItem( owner, target, choice._item.key(), choice._count ) == false )
            return hashed_string{};
        ++_openCount;
        ++_cycleOpenCount;
        const bool bSpent        = _maxOpenCount > 0 && _openCount >= _maxOpenCount;
        const bool bCycleDone    = _cycleOpenCount >= _openCountPerRespawn;
        const bool bWaitsRespawn = bCycleDone && _respawnDelay > Duration::zero();
        if ( bSpent == false && bWaitsRespawn )
            _respawnStepsLeft = TickSchedule::computeIntervalCount( kTickInterval, _respawnDelay, 1 );
        if ( bCycleDone && bWaitsRespawn == false )
            _cycleOpenCount = 0; // 다시 나타나기를 기다리지 않는다(낚시터)
        if ( isAvailable() )
            return choice._item.key(); // 늘 있는 상자(낚시터) · 아직 남은 채집 지점
        GimmickUtil::setInteractableEnabled( owner, false );
        if ( _bHideWhenOpened )
            hideBody( owner, target );
        return choice._item.key();
    }

    void ItemBoxComponent::hideBody( GameObject& owner, const GameObject& opener )
    {
        const SceneComponent* pRoot = owner.getPrimarySceneComponent();
        if ( _fallDuration <= Duration::zero() || pRoot == nullptr )
        {
            GimmickUtil::setBodyActive( owner, false, this );
            return;
        }
        const SceneComponent* pOpener = opener.getPrimarySceneComponent();
        const float3          away    = pOpener != nullptr ? pRoot->getWorldPosition() - pOpener->getWorldPosition() : float3{ 0.0f, 0.0f, 1.0f };
        _fallYaw                      = OrientationUtil::computeYaw( away );
        _standingRotation             = pRoot->getLocalRotation();
        _fallStepsLeft                = TickSchedule::computeIntervalCount( kTickInterval, _fallDuration, 1 );
    }

    void ItemBoxComponent::applyFall( float32 amount )
    {
        SceneComponent* pRoot = findOwnerScene();
        if ( pRoot == nullptr )
            return;
        // 쓰러지는 쪽을 앞(+Z)으로 본 요에서 앞으로 눕힌다(피치). 서 있던 회전은 그 앞에 얹고, 오브젝트 원점이 밑동이라 축은 밑동이다.
        const quaternion standing = quaternion::makeFromYawPitchRoll( _standingRotation._y, _standingRotation._x, _standingRotation._z );
        const float3     axis{ MathUtil::cos( _fallYaw ), 0.0f, -MathUtil::sin( _fallYaw ) };
        const quaternion fallen = quaternion::concatenate( standing, quaternion::makeFromAxisAngle( axis, MathUtil::kHalfPi * amount ) ).normalized();
        pRoot->setLocalRotation( amount > 0.0f ? fallen.getEulerAngles() : _standingRotation );
    }

    void ItemBoxComponent::onTick( TickContext& context )
    {
        TriggerComponent::onTick( context );
        context.forEachStep( *this, &ItemBoxComponent::stepOnce );
    }

    void ItemBoxComponent::stepOnce()
    {
        GameObject& owner = getOwner();
        if ( _fallStepsLeft > 0 )
        {
            --_fallStepsLeft;
            const int32   total = TickSchedule::computeIntervalCount( kTickInterval, _fallDuration, 1 );
            const float32 time  = 1.0f - static_cast<float32>( _fallStepsLeft ) / static_cast<float32>( total );
            applyFall( time * time );
            if ( _fallStepsLeft == 0 )
                GimmickUtil::setBodyActive( owner, false, this );
            return; // 다시 나타나는 시간은 다 쓰러진 뒤부터 센다
        }
        if ( _respawnStepsLeft <= 0 )
            return;
        --_respawnStepsLeft;
        if ( _respawnStepsLeft > 0 )
            return;
        _cycleOpenCount = 0;
        if ( _bHideWhenOpened && _fallDuration > Duration::zero() )
            applyFall( 0.0f );
        GimmickUtil::setBodyActive( owner, true, this );
        GimmickUtil::setInteractableEnabled( owner, true );
    }
} // namespace sw
