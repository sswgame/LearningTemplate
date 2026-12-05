#include "pch.h"

#include "Engine/Navigation/Component/NavMeshLinkComponent.h"

#include "Core/Hash/Hash.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Navigation/NavMeshGeometry.h"
#include "Engine/Navigation/NavMeshSettings.h"
#include "Engine/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"

namespace sw
{
    namespace
    {
        struct NavMeshLinkComponentInternal
        {
            /** @brief 링크 번호를 정할 때 위치를 자르는 단위(센티미터)입니다. 부동소수 잡음이 번호를 바꾸지 않게 합니다. */
            static constexpr float32 kIDQuantumPerMeter = 100.0f;

            static uint64 quantize( float32 value )
            {
                return static_cast<uint64>( MathUtil::roundToInt<int64>( value * kIDQuantumPerMeter ) );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    NavMeshLinkComponent::NavMeshLinkComponent()
        : _reportedBounds{ AABB::empty() }
        , _navIndex{ SceneNavigationSubsystem::kNotRegistered }
        , _bEnabledDirty{ SW_FALSE }
        , _bBidirectional{ SW_TRUE }
        , _bLinkEnabled{ SW_TRUE }
        , _reserved{ 0 }
    {
    }

    void NavMeshLinkComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        _navRegistration = manager.getSubsystem<SceneNavigationSubsystem>().registerLink( this );
        // 플레이 중에 생긴 링크는 그 위치의 타일을 다시 베이크해야 포함된다(내비메시가 아직 없으면 알림은 버려진다).
        invalidateLinkArea();
    }

    void NavMeshLinkComponent::onUnregister( GameObjectManager& manager )
    {
        SceneNavigationSubsystem& navigation = manager.getSubsystem<SceneNavigationSubsystem>();
        if ( _reportedBounds.isValid() )
            navigation.invalidateArea( _reportedBounds, true );
        _navRegistration.reset();
        Component::onUnregister( manager );
    }

    void NavMeshLinkComponent::onPropertyChanged( hashed_string propertyName )
    {
        Component::onPropertyChanged( propertyName );
        _bEnabledDirty = SW_TRUE;
        invalidateLinkArea();
    }

    void NavMeshLinkComponent::invalidateLinkArea()
    {
        GameObject*        pOwner   = getOwner();
        GameObjectManager* pManager = pOwner != nullptr ? pOwner->getMutableManager() : nullptr;
        if ( pManager == nullptr )
            return;
        SceneNavigationSubsystem& navigation = pManager->getSubsystem<SceneNavigationSubsystem>();
        if ( _reportedBounds.isValid() )
            navigation.invalidateArea( _reportedBounds, true );
        float3 start{};
        float3 end{};
        if ( computeWorldEndpoints( start, end ) == false )
            return;
        NavOffMeshLink link;
        link._start     = start;
        link._end       = end;
        link._radius    = _width;
        _reportedBounds = link.computeBounds();
        navigation.invalidateArea( _reportedBounds, true );
    }

    bool NavMeshLinkComponent::computeWorldEndpoints( float3& outStart, float3& outEnd ) const
    {
        const GameObject*     pOwner = getOwner();
        const SceneComponent* pScene = pOwner != nullptr ? pOwner->getPrimarySceneComponent() : nullptr;
        if ( pScene == nullptr )
            return false;
        const float4x4 world = pScene->getWorldMatrix();
        outStart             = float3::transform( _startOffset, world );
        outEnd               = float3::transform( _endOffset, world );
        return true;
    }

    uint32 NavMeshLinkComponent::computeLinkID( const float3& start, const float3& end, const hashed_string& linkType )
    {
        using Internal = NavMeshLinkComponentInternal;
        Hasher hasher;
        for ( const float32 value : { start._x, start._y, start._z, end._x, end._y, end._z } )
        {
            hasher.add( Internal::quantize( value ) );
        }
        const uint64 hash = hasher.add( static_cast<uint64>( linkType.getHash() ) ).finish();
        const uint32 fold = static_cast<uint32>( hash ^ ( hash >> 32 ) );
        // 0 은 번호 없는 링크다.
        return fold != 0 ? fold : 1u;
    }

    uint32 NavMeshLinkComponent::computeCurrentLinkID() const
    {
        float3 start{};
        float3 end{};
        if ( computeWorldEndpoints( start, end ) == false )
            return 0;
        return computeLinkID( toAbsolute( start ), toAbsolute( end ), _linkType );
    }

    float3 NavMeshLinkComponent::toAbsolute( const float3& local ) const
    {
        const GameObject*        pOwner   = getOwner();
        const GameObjectManager* pManager = pOwner != nullptr ? pOwner->getManager() : nullptr;
        return pManager != nullptr ? pManager->getWorldOrigin().toAbsolute( local ) : local;
    }

    bool NavMeshLinkComponent::makeLink( const NavMeshSettings& settings, uint8 fallbackArea, NavOffMeshLink& outLink ) const
    {
        outLink = NavOffMeshLink{};
        if ( computeWorldEndpoints( outLink._start, outLink._end ) == false )
            return false;
        outLink._radius         = _width;
        outLink._userID         = computeLinkID( toAbsolute( outLink._start ), toAbsolute( outLink._end ), _linkType );
        outLink._bBidirectional = _bBidirectional ? SW_TRUE : SW_FALSE;
        if ( _areaName.empty() )
        {
            outLink._area = fallbackArea;
            return true;
        }
        // 모르는 영역을 오브젝트 영역으로 바꿔 넣으면 막으려던 링크가 열린다 — 넣지 않는다. 재베이크마다 되풀이하지 않게 영역 이름마다 한 번 남긴다.
        const optional<uint8> area = settings.findAreaIndex( _areaName );
        if ( area.has_value() == false )
        {
            const GameObject* pOwner = getOwner();
            SW_LOG_ERROR_ONCE_FOR_ID( "SceneNavigationSubsystem.NavMeshLinkNamesUnknown", _areaName.view(), "NavMesh link on '%#' names unknown area '%#' - the link is left out of the bake",
                                      pOwner != nullptr ? pOwner->getName().c_str() : "", _areaName.c_str() );
            return false;
        }
        outLink._area = *area;
        return true;
    }

    void NavMeshLinkComponent::setStartOffset( const float3& offset )
    {
        _startOffset = offset;
        invalidateLinkArea();
    }

    void NavMeshLinkComponent::setEndOffset( const float3& offset )
    {
        _endOffset = offset;
        invalidateLinkArea();
    }

    void NavMeshLinkComponent::setWidth( float32 width )
    {
        _width = width;
        invalidateLinkArea();
    }

    void NavMeshLinkComponent::setBidirectional( bool bBidirectional )
    {
        _bBidirectional = bBidirectional;
        invalidateLinkArea();
    }

    void NavMeshLinkComponent::setAreaName( const hashed_string& areaName )
    {
        _areaName = areaName;
        invalidateLinkArea();
    }

    void NavMeshLinkComponent::setLinkType( const hashed_string& linkType )
    {
        // 종류 이름은 번호에 포함된다 — 다시 베이크해야 새 번호로 알린다. 막힌 상태도 새 번호로 다시 적용한다.
        _linkType      = linkType;
        _bEnabledDirty = SW_TRUE;
        invalidateLinkArea();
    }

    void NavMeshLinkComponent::setLinkEnabled( bool bEnabled )
    {
        if ( _bLinkEnabled == bEnabled )
            return;
        _bLinkEnabled  = bEnabled;
        _bEnabledDirty = SW_TRUE;
    }
} // namespace sw
