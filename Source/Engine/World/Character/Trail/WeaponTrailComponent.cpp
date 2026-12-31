#include "pch.h"

#include "Engine/World/Character/Trail/WeaponTrailComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

namespace sw
{
    WeaponTrailComponent::WeaponTrailComponent( GameObject& owner )
        : Component{ owner }
        , _listSample{}
        , _trailObject{}
        , _mesh{}
        , _bShown{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    void WeaponTrailComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        // 띠 오브젝트는 시작할 때 꺼 둔 채 만든다 — 틱 안에서 오브젝트를 만들지 않는다. 정점이 월드 공간이라 원점에 둔다.
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        StringBuilder<constant::buffer::kMax128> name;
        name.appendFormat( "%#_WeaponTrail", getOwner().getName().c_str() );
        GameObject* pTrail = pManager->createGameObject( hashed_string( name.view() ) );
        if ( pTrail == nullptr )
            return;
        pTrail->setTransient( true );
        MeshComponent* pMesh = pTrail->addComponent<MeshComponent>();
        if ( pMesh != nullptr )
            pMesh->setMaterialPath( _materialPath );
        pTrail->setActive( false );
        _trailObject = pTrail->getHandle();
    }

    void WeaponTrailComponent::onEndPlay()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager != nullptr )
            pManager->destroyGameObject( _trailObject );
        _listSample.clear();
        _mesh.reset();
        _bShown = SW_FALSE;
        Component::onEndPlay();
    }

    void WeaponTrailComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _listSample.empty() && _bShown == SW_FALSE )
            return;
        advanceSamples( MathUtil::max( context.getDeltaTime().count(), 0.0f ) );
        // 띠는 다른 오브젝트다 — 메시 쓰기는 틱 뒤에 한다.
        context.deferPostTickOnComponent( *this, []( WeaponTrailComponent& trail )
        { trail.rebuildMesh(); } );
    }

    void WeaponTrailComponent::addSample( const float3& base, const float3& tip )
    {
        if ( _listSample.size() >= computeMaxSampleCount() )
            _listSample.erase( _listSample.begin() );
        _listSample.push_back( WeaponTrailSample{ base, tip, 0.0f } );
        ++_sampleTotal;
    }

    void WeaponTrailComponent::advanceSamples( float32 deltaSeconds )
    {
        for ( WeaponTrailSample& sample : _listSample )
        {
            sample._age += deltaSeconds;
        }
        const float32 lifetime = _lifetime.toSecondsFloat32();
        // 표본은 넣은 차례라 늙은 것이 앞에 모인다.
        size_t expiredCount = 0;
        while ( expiredCount < _listSample.size() && _listSample[expiredCount]._age >= lifetime )
        {
            ++expiredCount;
        }
        _listSample.erase( _listSample.begin(), _listSample.begin() + static_cast<ptrdiff_t>( expiredCount ) );
    }

    bool WeaponTrailComponent::rebuildVertices( const vector<WeaponTrailSample>& listSample, uint32 maxSampleCount, float32 lifetime, vector<MeshVertex>& outListVertex )
    {
        outListVertex.clear();
        const bool bTooFew = listSample.size() < kMinSampleCount || maxSampleCount < kMinSampleCount;
        if ( bTooFew || lifetime <= 0.0f )
            return false;
        const uint32 segmentCount = maxSampleCount - 1;
        outListVertex.reserve( static_cast<size_t>( segmentCount ) * kVerticesPerSegment );
        const float3 fold = listSample.back()._tip;
        for ( uint32 segment = 0; segment < segmentCount; ++segment )
        {
            float3     arrCorner[4] = { fold, fold, fold, fold }; // 밑동0 · 끝0 · 밑동1 · 끝1
            const bool bUsed        = static_cast<size_t>( segment ) + 1 < listSample.size();
            if ( bUsed )
            {
                for ( size_t end = 0; end < 2; ++end )
                {
                    const WeaponTrailSample& sample = listSample[segment + end];
                    arrCorner[end * 2]              = sample._base + ( sample._tip - sample._base ) * MathUtil::saturate( sample._age / lifetime );
                    arrCorner[end * 2 + 1]          = sample._tip;
                }
            }
            const float3 normal = ( arrCorner[1] - arrCorner[0] ).cross( arrCorner[2] - arrCorner[0] ).normalized();
            // u 는 표본 번호의 비율이다. 구간의 앞 · 뒤 값을 정점마다 나누지 않고 한 번만 구한다.
            const float32 arrU[2]       = { static_cast<float32>( segment ) / static_cast<float32>( segmentCount ), static_cast<float32>( segment + 1 ) / static_cast<float32>( segmentCount ) };
            const uint32  arrFace[2][6] = {
                {0, 1, 2, 2, 1, 3},
                {0, 2, 1, 2, 3, 1}
            };
            for ( uint32 face = 0; face < 2; ++face )
            {
                for ( const uint32 corner : arrFace[face] )
                {
                    const float2 uv{ arrU[corner / 2], static_cast<float32>( corner % 2 ) }; // 모서리 0 · 1 은 앞 표본, 2 · 3 은 뒤 표본
                    outListVertex.push_back( MeshVertex::make( arrCorner[corner], face == 0 ? normal : normal * -1.0f, uv ) );
                }
            }
        }
        return true;
    }

    uint32 WeaponTrailComponent::computeMaxSampleCount() const
    {
        return MathUtil::min( MathUtil::max( _maxSamples, kMinSampleCount ), kMaxSampleCount );
    }

    void WeaponTrailComponent::rebuildMesh()
    {
        GameObjectManager* pManager = findMutableManager();
        GameObject*        pTrail   = pManager != nullptr ? pManager->resolveGameObject( _trailObject ) : nullptr;
        MeshComponent*     pMesh    = pTrail != nullptr ? pTrail->getComponent<MeshComponent>() : nullptr;
        if ( pMesh == nullptr )
            return;
        vector<MeshVertex> listVertex;
        if ( rebuildVertices( _listSample, computeMaxSampleCount(), _lifetime.toSecondsFloat32(), listVertex ) == false )
        {
            pTrail->setActive( false );
            _bShown = SW_FALSE;
            return;
        }
        const bool bReuse = _mesh != nullptr && pMesh->getRawMesh() == _mesh.get() && _mesh->getVertexCount() == listVertex.size();
        if ( bReuse == false )
            _mesh = Mesh::create( MeshCPUAccess::Keep );
        if ( _mesh->setDynamicVertices( std::move( listVertex ) ) == false )
            return;
        if ( bReuse )
            pMesh->markMeshGeometryDirty();
        else
            pMesh->setMesh( _mesh );
        const float3 tint = _color.toLinearRGB();
        pMesh->setCustomData( 0, float4{ tint._x, tint._y, tint._z, _color._a } );
        pTrail->setActive( true );
        _bShown = SW_TRUE;
    }
} // namespace sw
