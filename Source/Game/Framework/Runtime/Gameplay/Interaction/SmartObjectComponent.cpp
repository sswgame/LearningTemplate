#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Interaction/SmartObjectComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Asset/Cache/SharedAssetRef.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/GameObject/Tick/TickContext.h"

namespace sw
{
    SmartObjectComponent::SmartObjectComponent()
        : _listClaimant{}
        , _def{}
        , _mutex{}
        , _catalogReload{}
        , _bHasOverride{ SW_FALSE }
    {
    }

    void SmartObjectComponent::resolveDefinition()
    {
        _catalogReload.markSeen();
        const bool                           bLookUp = _bHasOverride == SW_FALSE && _smartObjectID.empty() == false;
        shared_ptr<const InteractionCatalog> pCatalog;
        const SmartObjectDef*                pDef = nullptr;
        if ( bLookUp && _catalogPath.empty() )
        {
            SW_LOG_ERROR_ID( "SmartObjectComponent.SmartObjectNoCatalog", "Smart object '%#' has no catalog path - set Catalog", _smartObjectID.c_str() );
        }
        else if ( bLookUp )
        {
            pCatalog = SharedAssetCache<InteractionCatalog>::acquire( _catalogPath ).snapshot();
            pDef     = pCatalog != nullptr ? pCatalog->findSmartObject( _smartObjectID.key() ) : nullptr;
            if ( pDef == nullptr )
                SW_LOG_ERROR_ID( "SmartObjectComponent.SmartObjectNot", "Smart object '%#' is not in %#", _smartObjectID.c_str(), _catalogPath.c_str() );
        }
        ScopedLock<mutex> lock{ _mutex };
        if ( pDef != nullptr )
            _def = *pDef; // 정의를 베낀다 — 테이블을 쥐지 않는다
        fitClaimants();   // 정의를 못 찾아도 목록(세이브 · 편집)을 지금 정의의 슬롯 수에 맞춘다
    }

    void SmartObjectComponent::fitClaimants()
    {
        // 차지 상태는 슬롯 번호로 이어진다. 줄어든 슬롯의 차지는 해제된다.
        _listClaimant.resize( _def._listSlot.size() );
        for ( size_t slot = 0; slot < _listClaimant.size(); ++slot )
        {
            const bool bSecondClaim = _listClaimant[slot].isValid() && VectorUtil::findIndex( _listClaimant, _listClaimant[slot] ).value() != slot;
            if ( bSecondClaim )
                _listClaimant[slot] = GameObjectHandle{};
        }
    }

    void SmartObjectComponent::onPostLoad()
    {
        Component::onPostLoad();
        resolveDefinition();
    }

    void SmartObjectComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( getSlotCount() == 0 )
            resolveDefinition();
    }

    void SmartObjectComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        // 상호작용 테이블 파일이 바뀌었으므로 새 테이블에서 슬롯을 다시 찾는다. 차지 상태는 슬롯 번호로 이어지고, 줄어든 슬롯의 차지는 해제된다.
        if ( _bHasOverride == SW_FALSE && _catalogReload.isStale() )
            resolveDefinition();
    }

    void SmartObjectComponent::onPropertyChanged( hashed_string propertyName )
    {
        Component::onPropertyChanged( propertyName );
        resolveDefinition();
    }

    void SmartObjectComponent::setSmartObjectID( const hashed_string& id )
    {
        _smartObjectID = CatalogKey<SmartObjectDef>( id );
        resolveDefinition();
    }

    void SmartObjectComponent::setCatalogPath( string_view path )
    {
        _catalogPath = path;
        resolveDefinition();
    }

    void SmartObjectComponent::setDefinition( const SmartObjectDef& def )
    {
        ScopedLock<mutex> lock{ _mutex };
        _bHasOverride = SW_TRUE;
        _def          = def;
        _listClaimant.assign( def._listSlot.size(), GameObjectHandle{} );
    }

    void SmartObjectComponent::releaseDeadClaimants()
    {
        const GameObjectManager* pManager = findManager();
        if ( pManager == nullptr )
            return;
        for ( GameObjectHandle& claimant : _listClaimant )
        {
            if ( claimant.isValid() && pManager->resolveGameObject( claimant ) == nullptr )
                claimant = GameObjectHandle{};
        }
    }

    bool SmartObjectComponent::claimSlot( const GameObject& claimant, int32 slot )
    {
        ScopedLock<mutex> lock{ _mutex };
        releaseDeadClaimants();
        const bool bInRange = 0 <= slot && slot < static_cast<int32>( _def._listSlot.size() );
        if ( bInRange == false )
            return false;
        const GameObjectHandle handle = claimant.getHandle();
        GameObjectHandle&      holder = _listClaimant[static_cast<size_t>( slot )];
        if ( holder == handle )
            return true;
        if ( holder.isValid() || VectorUtil::contains( _listClaimant, handle ) )
            return false;
        holder = handle;
        return true;
    }

    optional<int32> SmartObjectComponent::claimFreeSlot( const GameObject& claimant, const TagContainer& requiredTags )
    {
        ScopedLock<mutex> lock{ _mutex };
        releaseDeadClaimants();
        const GameObjectHandle handle = claimant.getHandle();
        const optional<int32>  owned  = VectorUtil::findIndex<int32>( _listClaimant, handle );
        if ( owned.has_value() )
            return owned;
        for ( size_t slot = 0; slot < _def._listSlot.size(); ++slot )
        {
            const bool bFits = _listClaimant[slot].isValid() == false && _def._listSlot[slot]._tags.hasAllTags( requiredTags );
            if ( bFits )
            {
                _listClaimant[slot] = handle;
                return static_cast<int32>( slot );
            }
        }
        return nullopt;
    }

    bool SmartObjectComponent::releaseSlot( const GameObject& claimant )
    {
        ScopedLock<mutex>      lock{ _mutex };
        const optional<size_t> slot = VectorUtil::findIndex( _listClaimant, claimant.getHandle() );
        if ( slot.has_value() == false )
            return false;
        _listClaimant[*slot] = GameObjectHandle{};
        return true;
    }

    optional<int32> SmartObjectComponent::findSlotOf( const GameObject& claimant ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        return VectorUtil::findIndex<int32>( _listClaimant, claimant.getHandle() );
    }

    int32 SmartObjectComponent::countFreeSlots() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return VectorUtil::countBy<&GameObjectHandle::isValid>( _listClaimant, false );
    }

    hashed_string SmartObjectComponent::getDefinitionID() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _def._id;
    }

    int32 SmartObjectComponent::getSlotCount() const
    {
        ScopedLock<mutex> lock{ _mutex };
        return static_cast<int32>( _def._listSlot.size() );
    }

    bool SmartObjectComponent::computeSlotTransform( int32 slot, float3& outPosition, float32& outYaw ) const
    {
        ScopedLock<mutex>     lock{ _mutex };
        const GameObject*     pOwner   = getOwner();
        const SceneComponent* pScene   = pOwner != nullptr ? pOwner->getPrimarySceneComponent() : nullptr;
        const bool            bInRange = 0 <= slot && slot < static_cast<int32>( _def._listSlot.size() );
        if ( bInRange == false || pScene == nullptr )
            return false;
        const SmartObjectSlotDef& slotDef = _def._listSlot[static_cast<size_t>( slot )];
        const float4x4            world   = pScene->getWorldMatrix();
        outPosition                       = float3::transform( slotDef._offset, world );
        const float3 forward              = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, world );
        outYaw                            = MathUtil::atan2( forward._x, forward._z ) + slotDef._yaw.radians();
        return true;
    }
} // namespace sw
