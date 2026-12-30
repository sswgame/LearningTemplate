#include "pch.h"

#include "Game/Samples/Hub/HarborRunner/HarborGunnerComponent.h"

#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/Math/Ray.h"

#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Smoke/SmokeHoleQueueSubsystem.h"

#include "Game/Framework/Runtime/Base/Random/WorldSeed.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileDef.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Samples/Hub/Shooter3D/ShooterAnimationParameter.h"
#include "Game/Samples/Hub/Shooter3D/ShooterEffectComponent.h"

namespace sw
{
    namespace
    {
        struct HarborGunnerComponentInternal
        {
            /** @brief 총 한 자루의 섬광 · 탄도선 하나를 꺼냅니다. 풀은 하나만 돌려 쓴다(보이는 시간이 연사 간격보다 짧다). */
            static MeshComponent* spawnShotEffect( GameObjectManager& manager, PrefabPool& inoutPool, const string& prefabPath, const utf8* pName, Duration lifetimeSeconds )
            {
                if ( inoutPool.getPrefabPath() != prefabPath )
                    inoutPool = PrefabPool( prefabPath, 1, SpawnLifetime::Derived ); // 처음 쓰거나 되살린 뒤
                return ShooterEffectComponent::spawnFromPool( manager, inoutPool, 1, pName, lifetimeSeconds );
            }
        };
    } // namespace

    HarborGunnerComponent::HarborGunnerComponent( GameObject& owner )
        : Component{ owner }
        , _flashPool{ string{}, 0, SpawnLifetime::Derived }
        , _tracerPool{ string{}, 0, SpawnLifetime::Derived }
        , _tintCache{}
        , _bArmed{ SW_FALSE }
        , _bHeld{ SW_FALSE }
        , _bPressed{ SW_FALSE }
        , _reserved{ 0 }
        , _soundQueue{}
        , _listTagged{}
        , _listCandidate{}
    {
    }

    void HarborGunnerComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        const PawnComponent* const pPawn    = _fireButton.empty() ? nullptr : getOwner().getComponent<PawnComponent>();
        const bool                 bHeld    = pPawn != nullptr && pPawn->isNamedButtonDown( _fireButton );
        const bool                 bPressed = pPawn != nullptr && pPawn->wasNamedButtonTriggered( _fireButton );
        _bHeld                              = bHeld ? SW_TRUE : SW_FALSE;
        _bPressed                           = bPressed ? SW_TRUE : SW_FALSE;
        _frameTime                          = context.getDeltaTime();
        context.deferPostTickOnComponent( *this, []( HarborGunnerComponent& self, GameObjectManager& manager )
        { self.step( manager ); } );
    }

    void HarborGunnerComponent::step( GameObjectManager& manager )
    {
        GameObject&           owner = getOwner();
        SceneComponent* const pRoot = findOwnerScene();
        if ( pRoot == nullptr || bindWeapon() == false )
            return;
        const bool bStanding = TargetFilter::isSelectable( owner );
        updateDownedPose();
        _weapon.update( _frameTime );
        const bool bOnItsOwn  = _fireButton.empty();
        const bool bPressed   = bOnItsOwn || _bPressed == SW_TRUE;
        const bool bWantsFire = bPressed || _bHeld == SW_TRUE; // 누르고 있을 때 이어 쏘는지는 총 데이터(`automatic`)가 정한다
        if ( bStanding == false || bWantsFire == false )
            return;

        const float3            eye     = pRoot->getWorldPosition() + float3{ 0.0f, _eyeHeight, 0.0f };
        const GameObject* const pTarget = pickTarget( manager, eye );
        if ( pTarget == nullptr && bOnItsOwn )
            return;
        float3 rotation = pRoot->getLocalRotation();
        float3 aimPoint = eye + OrientationUtil::computeForward( rotation._y ) * _aimRange; // 대상이 없으면 앞으로 쏜다
        if ( pTarget != nullptr )
        {
            aimPoint    = pTarget->findWorldPosition().value_or( eye ) + float3{ 0.0f, _eyeHeight, 0.0f };
            rotation._y = OrientationUtil::computeYaw( aimPoint - eye );
            pRoot->setLocalRotation( rotation );
        }
        Ray aim;
        aim._origin    = eye;
        aim._direction = ( aimPoint - eye ).normalizedOr( OrientationUtil::computeForward( rotation._y ), MathUtil::kEpsilon );
        WeaponState::Shot shot;
        // 자동 조준이라 고른 대상은 맞는다 — 퍼짐이 정한 광선은 쓰지 않는다(GTA 3 의 잠긴 조준).
        if ( _weapon.pullTrigger( aim, bPressed, shot ) == WeaponFireResult::Fired )
        {
            static const hashed_string s_damageType( "Bullet" );
            SmokeHoleQueueSubsystem::addHole( manager, SmokeHole::makeTracer( eye, aimPoint ) );
            showShot( manager, eye + aim._direction * _muzzleDistance, aimPoint );
            if ( pTarget != nullptr )
                GimmickUtil::applyDamage( *pTarget, &owner, s_damageType, _weapon.getShot()._damage );
        }
        _weapon.queueSound( _soundQueue, eye );
        _soundQueue.playAll();
    }

    bool HarborGunnerComponent::bindWeapon()
    {
        const bool bBound = _weapon.getDef()._id == _weaponID.key();
        if ( _bArmed == SW_TRUE && bBound )
            return true;
        const WeaponCatalog* const     pWeapons     = GameInstanceSubsystem::findSubsystem<const WeaponCatalog>();
        const ProjectileCatalog* const pProjectiles = GameInstanceSubsystem::findSubsystem<const ProjectileCatalog>();
        const WeaponDef* const         pWeapon      = pWeapons != nullptr ? pWeapons->find( _weaponID.key() ) : nullptr;
        const ProjectileDef* const     pProjectile  = pWeapon != nullptr && pProjectiles != nullptr ? pProjectiles->find( pWeapon->_projectileID.key() ) : nullptr;
        if ( pProjectile == nullptr )
        {
            SW_LOG_ERROR_ONCE_ID( "HarborGunner.WeaponMissing", "'%#': 총 '%#' 이나 그 탄이 공용 무기 표에 없다 - 쏘지 않는다", getOwnerName().c_str(), _weaponID.c_str() );
            return false;
        }
        if ( _bArmed == SW_TRUE )
            return _weapon.replaceDefinition( *pWeapon, *pProjectile );
        const bool bEquipped = _weapon.equip( *pWeapon, *pProjectile, _reserveAmmo, WorldSeed::makeForWorld( *this, _seed ) );
        _bArmed              = bEquipped ? SW_TRUE : SW_FALSE;
        return bEquipped;
    }

    const GameObject* HarborGunnerComponent::pickTarget( const GameObjectManager& manager, const float3& eye )
    {
        const GameObject& owner = getOwner();
        InteractionView   viewer;
        viewer._position = eye;
        viewer._objectID = owner.getObjectID();
        _listCandidate.clear();
        manager.getTagIndex().findObjectsWithTags( _targetTags, _listTagged );
        for ( const GameObject* const pObject : _listTagged )
        {
            const optional<float3> position = pObject->findWorldPosition();
            if ( position.has_value() == false || TargetFilter::isSelectableBy( owner, *pObject ) == false )
                continue;
            InteractionCandidate candidate;
            candidate._position    = *position + float3{ 0.0f, _eyeHeight, 0.0f };
            candidate._objectID    = pObject->getObjectID();
            candidate._maxDistance = _aimRange;
            _listCandidate.push_back( candidate );
        }
        const optional<int32> pick = InteractionView::selectBest( viewer, _listCandidate, &manager );
        return pick.has_value() ? manager.findGameObjectByID( _listCandidate[static_cast<size_t>( *pick )]._objectID ) : nullptr;
    }

    void HarborGunnerComponent::updateDownedPose()
    {
        GameObject&                      owner     = getOwner();
        SkeletalAnimatorComponent* const pAnimator = owner.getComponent<SkeletalAnimatorComponent>();
        if ( pAnimator == nullptr )
            return;
        // 숨은 것(고를 수 없음)과 쓰러진 것을 가른다 — 숨었다 나온 사람이 쓰러지는 동작을 하지 않게.
        pAnimator->getParameters().set( ShooterAnimationParameter::kDead, owner.getTags().hasTag( TargetFilter::getDeadTag(), TagMatch::Exact ) );
    }

    void HarborGunnerComponent::showShot( GameObjectManager& manager, const float3& muzzle, const float3& end )
    {
        const ResolvedShot& shot  = _weapon.getShot();
        MeshComponent*      pMesh = HarborGunnerComponentInternal::spawnShotEffect( manager, _flashPool, _flashPrefab.path(), "HarborMuzzleFlash", _effectTime );
        if ( pMesh != nullptr )
        {
            pMesh->setLocalPosition( muzzle );
            (void)_tintCache.applyLinear( *pMesh, shot._tracerColor );
            pMesh->setVisible( true );
        }
        if ( shot._tracerWidth <= 0.0f )
            return; // 탄도선이 없는 탄
        pMesh = HarborGunnerComponentInternal::spawnShotEffect( manager, _tracerPool, _tracerPrefab.path(), "HarborTracer", _effectTime );
        if ( pMesh == nullptr || ShooterEffectComponent::placeSegment( *pMesh, muzzle, end, shot._tracerWidth ) == false )
            return;
        (void)_tintCache.applyLinear( *pMesh, shot._tracerColor );
        pMesh->setVisible( true );
    }
} // namespace sw
