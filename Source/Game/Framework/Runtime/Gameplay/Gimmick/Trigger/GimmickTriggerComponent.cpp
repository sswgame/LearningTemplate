#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/GimmickTriggerComponent.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Physics/Component/RigidBody2DComponent.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Game/Framework/Runtime/Base/GameFrameworkOverlapAccess.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Base/Trigger/OccupantIndex.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"

namespace sw
{
    /**
     * @class TriggerWeightOverrideComponent
     * @brief 눌림판이 측정하는 무게입니다. 데이터로 덮어쓸 때 씁니다. 없으면 강체(`RigidBodyComponent`, `RigidBody2DComponent`)의 질량을 쓰고, 그것도 없으면 트리거의 기본 무게를 씁니다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Gimmick Weight", Tooltip = "Weight a pressure plate measures for this object" )
    class TriggerWeightOverrideComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit TriggerWeightOverrideComponent( GameObject& owner )
            : Component{ owner }
        {
        }
        ~TriggerWeightOverrideComponent() override = default;

        float32 getWeight() const { return _weight; }
        void    setWeight( float32 weight ) { _weight = weight; }

    private:
        PROPERTY( Category = "Gimmick", DisplayName = "Weight", Min = 0.0, Units = kg )
        float32 _weight{ 1.0f };
    };

    namespace
    {
        struct GimmickTriggerComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "GTRG" };
        };

        const StatefulComponentAutoRegister<GimmickTriggerComponent> s_gimmickTriggerComponentStateRegistration{ "GimmickTriggerComponent" };
    } // namespace

    GimmickTriggerComponent::GimmickTriggerComponent( GameObject& owner )
        : Component{ owner }
        , _bCountTriggers{ SW_FALSE }
        , _pendingDamage{ 0.0f }
        , _seenCompletedCount{ 0 }
        , _signal{ 0.0f }
    {
    }

    bool GimmickTriggerComponent::canAcceptOccupant( const GameObject& object ) const
    {
        return _requiredTags.getTagCount() == 0 || object.getTags().hasAllTags( _requiredTags );
    }

    OccupantIndex* GimmickTriggerComponent::findOccupantIndex() const
    {
        const GameObjectManager* pManager = findManager();
        return pManager != nullptr ? OccupantIndex::find( *pManager ) : nullptr;
    }

    void GimmickTriggerComponent::addOccupant( const GameObject& object )
    {
        const GameObjectHandle handle = object.getHandle();
        (void)VectorUtil::addUnique( _listOccupant, handle );
        OccupantIndex* pIndex = findOccupantIndex();
        if ( pIndex != nullptr )
            pIndex->add( OccupantRelation::Overlap, handle, _indexSource );
    }

    void GimmickTriggerComponent::removeOccupant( GameObjectHandle handle )
    {
        VectorUtil::removeSingle( _listOccupant, handle );
        OccupantIndex* pIndex = findOccupantIndex();
        if ( pIndex != nullptr )
            pIndex->remove( OccupantRelation::Overlap, handle, _indexSource );
    }

    void GimmickTriggerComponent::handleOverlapBegin( const OverlapInfo& overlap )
    {
        const bool bIgnoredTrigger = overlap._bOtherTrigger == SW_TRUE && _bCountTriggers == false;
        const bool bIgnoreOverlap  = overlap._pOther == nullptr || bIgnoredTrigger || canAcceptOccupant( *overlap._pOther ) == false;
        if ( bIgnoreOverlap )
            return;
        (void)VectorUtil::addUnique( overlap._bOtherTrigger == SW_TRUE ? _listTriggerOccupant : _listBodyOccupant, overlap._pOther->getHandle() );
        addOccupant( *overlap._pOther );
    }

    void GimmickTriggerComponent::handleOverlapEnd( const OverlapInfo& overlap )
    {
        // 세지 않은 상대 트리거(감지 범위)의 이탈은 몸의 겹침이 아니다 — 몸이 아직 안이면 빼지 않는다(진입과 같은 거름).
        if ( overlap._bOtherTrigger == SW_TRUE && _bCountTriggers == false )
            return;
        if ( overlap._pOther != nullptr )
        {
            // 몸과 트리거를 따로 센다 — 한쪽이 나가도 다른 쪽이 안이면 남는다.
            const GameObjectHandle    handle    = overlap._pOther->getHandle();
            vector<GameObjectHandle>& listType  = overlap._bOtherTrigger == SW_TRUE ? _listTriggerOccupant : _listBodyOccupant;
            vector<GameObjectHandle>& listOther = overlap._bOtherTrigger == SW_TRUE ? _listBodyOccupant : _listTriggerOccupant;
            (void)VectorUtil::removeSingleSwap( listType, handle );
            if ( VectorUtil::contains( listOther, handle ) == false )
                removeOccupant( handle );
            return;
        }
        // 상대가 사라졌으므로 살아 있지 않은 핸들을 모두 뺀다.
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr )
            return;
        const auto isGone = [pManager]( const GameObjectHandle& handle )
        { return pManager->resolveGameObject( handle ) == nullptr; };
        OccupantIndex* pIndex = OccupantIndex::find( *pManager );
        if ( pIndex != nullptr )
        {
            for ( const GameObjectHandle& handle : _listOccupant )
            {
                if ( isGone( handle ) )
                    pIndex->remove( OccupantRelation::Overlap, handle, _indexSource );
            }
        }
        VectorUtil::removeIf( _listOccupant, isGone );
        VectorUtil::removeIf( _listBodyOccupant, isGone );
        VectorUtil::removeIf( _listTriggerOccupant, isGone );
    }

    float32 GimmickTriggerComponent::computeOccupantWeight() const
    {
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr )
            return 0.0f;
        float32 total = 0.0f;
        for ( const GameObjectHandle& handle : _listOccupant )
        {
            const GameObject* pOccupant = pManager->resolveGameObject( handle );
            if ( pOccupant == nullptr )
                continue;
            // 데이터에 적힌 무게를 먼저 쓰고, 없으면 강체의 질량(바디가 있으면 바디의 값)을 쓰고, 그것도 없으면 트리거의 기본 무게를 쓴다.
            const TriggerWeightOverrideComponent* pWeight = pOccupant->getComponent<TriggerWeightOverrideComponent>();
            const RigidBodyComponent*             pBody3D = pOccupant->getComponent<RigidBodyComponent>();
            const RigidBody2DComponent*           pBody2D = pOccupant->getComponent<RigidBody2DComponent>();
            if ( pWeight != nullptr )
                total += pWeight->getWeight();
            else if ( pBody3D != nullptr )
                total += pBody3D->getBodyMass() > 0.0f ? pBody3D->getBodyMass() : pBody3D->getMass();
            else if ( pBody2D != nullptr )
                total += pBody2D->getBodyMass() > 0.0f ? pBody2D->getBodyMass() : pBody2D->getMass();
            else
                total += _defaultWeight;
        }
        return total;
    }

    void GimmickTriggerComponent::applyDamage( float32 amount )
    {
        if ( amount > 0.0f )
            (void)_pendingDamage.fetch_add( amount );
    }

    float32 GimmickTriggerComponent::consumeDamage()
    {
        return _pendingDamage.exchange( 0.0f );
    }

    GimmickTriggerImpulse GimmickTriggerComponent::peekDamage() const
    {
        GimmickTriggerImpulse read;
        read._pending = _pendingDamage.load( std::memory_order_relaxed );
        read._amount  = read._pending;
        return read;
    }

    GimmickTriggerImpulse GimmickTriggerComponent::peekUses() const
    {
        const InteractableComponent* pInteractable = getOwner().getComponent<InteractableComponent>();
        GimmickTriggerImpulse        read;
        read._completedCount = pInteractable != nullptr ? pInteractable->getCompletedCount() : _seenCompletedCount.load( std::memory_order_relaxed );
        read._amount         = static_cast<float32>( read._completedCount - _seenCompletedCount.load( std::memory_order_relaxed ) );
        return read;
    }

    void GimmickTriggerComponent::acknowledgeDamage( const GimmickTriggerImpulse& read )
    {
        (void)_pendingDamage.fetch_add( -read._pending );
    }

    void GimmickTriggerComponent::acknowledgeUses( const GimmickTriggerImpulse& read )
    {
        _seenCompletedCount.store( read._completedCount, std::memory_order_relaxed );
    }

    void GimmickTriggerComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        _indexSource = getOwner().getHandle();
        manager.acquireFrameSystem<OccupantIndex>();
        _overlapBeginSubscription = GameObjectEvents::listen<&GimmickTriggerComponent::handleOverlapBegin>( *this, GameFrameworkOverlapAccess::getOverlapBeginEvent() );
        _overlapEndSubscription   = GameObjectEvents::listen<&GimmickTriggerComponent::handleOverlapEnd>( *this, GameFrameworkOverlapAccess::overlapEnd() );
    }

    void GimmickTriggerComponent::onUnregister( GameObjectManager& manager )
    {
        // 시작 전에 내려도 색인에서 뺀다(없는 쌍을 빼는 것은 아무 일도 아니다). 이 때는 소유자가 끊겼을 수 있어 매니저 인자로 찾는다.
        OccupantIndex* pIndex = OccupantIndex::find( manager );
        if ( pIndex != nullptr )
        {
            for ( const GameObjectHandle& handle : _listOccupant )
            {
                pIndex->remove( OccupantRelation::Overlap, handle, _indexSource );
            }
        }
        manager.releaseFrameSystem<OccupantIndex>();
        Component::onUnregister( manager );
    }

    void GimmickTriggerComponent::serializeState( StateIO& io )
    {
        // 피해 · 사용은 틱 뒤에 쌓이고 다음 회로 스텝이 읽는다 — 그 사이에 뜬 상태가 잃지 않게 싣는다. 완료 수는 저장하지 않아 "안 읽은 수" 로 싣는다.
        const InteractableComponent* pInteractable = getOwner().getComponent<InteractableComponent>();
        const uint32                 completed     = pInteractable != nullptr ? pInteractable->getCompletedCount() : _seenCompletedCount.load( std::memory_order_relaxed );
        float32                      damage        = _pendingDamage.load( std::memory_order_relaxed );
        uint32                       unreadUses    = completed - _seenCompletedCount.load( std::memory_order_relaxed );
        const bool                   bNothing      = io.isWriting() && damage == 0.0f && unreadUses == 0;
        if ( bNothing )
            return;
        io.header( GimmickTriggerComponentInternal::kStateFormat );
        io.value( damage );
        io.value( unreadUses );
        if ( io.isWriting() )
            return;
        io.validate( damage >= 0.0f ); // `applyDamage` 는 양수만 쌓는다
        io.end();
        if ( io.isOk() == false )
            return;
        _pendingDamage.store( damage, std::memory_order_relaxed );
        _seenCompletedCount.store( completed - unreadUses, std::memory_order_relaxed );
    }

    void GimmickTriggerComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        OccupantIndex* pIndex = findOccupantIndex();
        if ( pIndex == nullptr )
            return;
        for ( const GameObjectHandle& handle : _listOccupant )
        {
            pIndex->add( OccupantRelation::Overlap, handle, _indexSource );
        }
    }

    void GimmickTriggerComponent::onEndPlay()
    {
        OccupantIndex* pIndex = findOccupantIndex();
        if ( pIndex != nullptr )
        {
            for ( const GameObjectHandle& handle : _listOccupant )
            {
                pIndex->remove( OccupantRelation::Overlap, handle, _indexSource );
            }
        }
        Component::onEndPlay();
    }
} // namespace sw

#include "GimmickTriggerComponent.cpp.gen.inl"
