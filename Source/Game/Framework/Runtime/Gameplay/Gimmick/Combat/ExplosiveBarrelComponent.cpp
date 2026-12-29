#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/ExplosiveBarrelComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/vector.h"

#include "Engine/World/Destruction/Fracture/FractureBaseComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Object/GameObject/Tick/TickSchedule.h"

#include "Game/Framework/Runtime/Character/Combat/Health/IHealthSource.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/GimmickTriggerComponent.h"

namespace sw
{
    namespace
    {
        struct ExplosiveBarrelComponentInternal
        {
            /** @brief 폭발 신호 · 맞음 출처 이름입니다. 터질 때마다 intern 표를 찾지 않게 한 번만 만든다. */
            static const hashed_string& getBlastType()
            {
                static const hashed_string s_name( ExplosiveBarrelComponent::kBlastType );
                return s_name;
            }
        };
    } // namespace

    ExplosiveBarrelComponent::ExplosiveBarrelComponent( GameObject& owner )
        : Component{ owner }
        , _bExploded{ SW_FALSE }
        , _bBlastConsumed{ SW_FALSE }
        , _blastCenter{}
    {
    }

    void ExplosiveBarrelComponent::restore()
    {
        GimmickTriggerComponent* pTrigger = getOwner().getComponent<GimmickTriggerComponent>();
        if ( pTrigger != nullptr )
            (void)pTrigger->consumeDamage(); // 아직 읽지 않은 피해는 앞 판의 것이다
        _damageTaken    = 0.0f;
        _bExploded      = SW_FALSE;
        _bBlastConsumed = SW_FALSE;
        _fuseStepsLeft  = constant::invalid_index::kInt32;
        _instigator     = GameObjectHandle{};
        onStateApplied( true );
    }

    bool ExplosiveBarrelComponent::consumeBlast()
    {
        if ( _bExploded == SW_FALSE || _bBlastConsumed == SW_TRUE )
            return false;
        _bBlastConsumed = SW_TRUE;
        return true;
    }

    void ExplosiveBarrelComponent::onStateApplied( bool /*bRestored*/ )
    {
        GameObject&                  owner     = getOwner();
        const FractureBaseComponent* pFracture = owner.getComponent<FractureBaseComponent>();
        if ( pFracture == nullptr || pFracture->hasFractureData() == false ) // 파쇄 몸은 조각 상태가 따로 있다
            GimmickUtil::setBodyActive( owner, _bExploded == SW_FALSE, this );
    }

    void ExplosiveBarrelComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        context.forEachStep( *this, &ExplosiveBarrelComponent::stepOnce );
    }

    void ExplosiveBarrelComponent::stepOnce()
    {
        GameObject&              owner    = getOwner();
        GimmickTriggerComponent* pTrigger = getOwner().getComponent<GimmickTriggerComponent>();
        if ( _bExploded )
            return;
        if ( _fuseTime > Duration::zero() )
        {
            if ( _fuseStepsLeft < 0 )
                _fuseStepsLeft = TickSchedule::computeIntervalCount( kTickInterval, _fuseTime, 1 );
            if ( --_fuseStepsLeft <= 0 )
            {
                explode( owner );
                return;
            }
        }
        if ( pTrigger == nullptr )
            return;
        _damageTaken += pTrigger->consumeDamage();
        if ( _damageTaken >= _health )
            explode( owner );
    }

    void ExplosiveBarrelComponent::explode( GameObject& owner )
    {
        _bExploded                        = true;
        const GameObjectManager* pManager = owner.getManager(); // 틱에서 부른다 — 반경 피해는 명령 버퍼로
        const SceneComponent*    pScene   = owner.getPrimarySceneComponent();
        const float3             center   = pScene != nullptr ? pScene->getWorldPosition() : float3{};
        GimmickUtil::sendCue( owner, ExplosiveBarrelComponentInternal::getBlastType(), center, _damage );
        // 파괴 컴포넌트가 있으면 몸을 끄지 않는다. 조각으로 부서져 날아가며, 조각의 그래픽과 바디가 그 몸이다.
        FractureBaseComponent* pSelfFracture = owner.getComponent<FractureBaseComponent>();
        if ( pSelfFracture != nullptr && pSelfFracture->hasFractureData() )
            GimmickUtil::breakAtCenter( *pSelfFracture, center, _fractureStrain * 2.0f, _blastImpulse );
        else
            GimmickUtil::setBodyActive( owner, false, this );
        if ( pManager == nullptr || _radius <= 0.0f )
            return;
        _blastCenter = center;
        pManager->executeOrDeferPostTickOnComponent( *this, []( ExplosiveBarrelComponent& self, GameObjectManager& manager )
        { self.applyRadialDamage( manager ); } );
    }

    void ExplosiveBarrelComponent::applyRadialDamage( GameObjectManager& manager ) const
    {
        const float3& center = _blastCenter;
        GimmickUtil::publishBlast( manager, center, _radius, _blastWindSpeed );
        // 반경 안의 것에 거리 감쇠 피해를 준다. 다른 드럼통은 자기 스텝에 터지며 연쇄가 이어진다. 파괴 오브젝트는 경계가 반경에 닿으면 위치 기반 폭발로 깬다.
        // 피해를 받는 쪽은 트리거(`GimmickTriggerComponent`, 피해를 쌓는다) · 체력 원천(`IHealthSource`, 맞음 길로 깎인다) · 파괴 컴포넌트뿐이라 그 등록 목록(`ComponentRegistry`)만 본다. 씬 전체를 돌지 않는다
        // (2D · 3D 몸 없는 트리거도 든다). 조각 깨기는 새 컴포넌트를 등록하므로 고르기를 먼저 끝내고 쓰기(조각 깨기 · 피해 이벤트)는 그 뒤에 한다.
        struct BlastTarget
        {
            GameObject*            _pObject;
            FractureBaseComponent* _pFracture; ///< 경계가 반경에 닿은 파괴 컴포넌트(없으면 nullptr)
            float32                _distance;
        };
        GameObject&         owner  = getOwner();
        const uint64        selfID = owner.getObjectID();
        const float32       radius = _radius;
        vector<BlastTarget> listTarget;
        const auto          consider = [selfID, radius, &center, &listTarget]( GameObject* pObject, FractureBaseComponent* pFracture )
        {
            const SceneComponent* pOther = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
            if ( pOther == nullptr || pObject->getObjectID() == selfID )
                return;
            if ( VectorUtil::containsBy<&BlastTarget::_pObject>( listTarget, pObject ) )
                return; // 트리거와 파괴 컴포넌트를 함께 가진 오브젝트는 한 번만
            const bool    bReached = pFracture != nullptr && pFracture->isReachedBy( center, radius );
            const float32 distance = float3::getDistance( pOther->getWorldPosition(), center );
            if ( bReached || distance <= radius )
                listTarget.push_back( BlastTarget{ pObject, bReached ? pFracture : nullptr, distance } );
        };
        const ComponentRegistry& registry = manager.getComponentRegistry();
        for ( FractureBaseComponent* pFracture : registry.getAll<FractureBaseComponent>() )
        {
            consider( &pFracture->getOwner(), pFracture );
        }
        for ( GimmickTriggerComponent* pTrigger : registry.getAll<GimmickTriggerComponent>() )
        {
            consider( &pTrigger->getOwner(), pTrigger->getOwner().getComponent<FractureBaseComponent>() );
        }
        const ComponentRegistry::InterfaceView<IHealthSource> healthView = registry.getAllInterfaces<IHealthSource>();
        for ( size_t index = 0; index < healthView.size(); ++index )
        {
            const Component* const pHealth = healthView.getComponent( index );
            consider( &pHealth->getOwner(), pHealth->getOwner().getComponent<FractureBaseComponent>() );
        }
        const GameObject* pInstigator = manager.resolveGameObject( _instigator );
        const GameObject* pSource     = pInstigator != nullptr ? pInstigator : &owner;
        for ( const BlastTarget& target : listTarget )
        {
            if ( target._pFracture != nullptr )
                target._pFracture->applyRadialDamageAtWorld( center, radius, _fractureStrain, _blastImpulse );
            if ( target._distance > radius )
                continue;
            ExplosiveBarrelComponent* pChained = target._pObject->getComponent<ExplosiveBarrelComponent>();
            if ( pChained != nullptr )
                pChained->setInstigator( _instigator );
            GimmickUtil::applyDamage( *target._pObject, pSource, ExplosiveBarrelComponentInternal::getBlastType(), _damage * GimmickUtil::computeBlastScale( target._distance, radius, 0.0f ) );
        }
    }
} // namespace sw
