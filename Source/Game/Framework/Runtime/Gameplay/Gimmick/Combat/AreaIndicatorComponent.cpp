#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/AreaIndicatorComponent.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/OrientationUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/TagComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/World/Query/ScenePhysicsRaycastQuery.h"

namespace sw
{
    namespace
    {
        constexpr float32 kGroundLift = 0.03f; ///< 바닥과 겹쳐 깜박이지 않게 띄우는 높이(m)
        constexpr float32 kLayerLift  = 0.01f; ///< 차오름 띠가 바탕 띠보다 더 뜨는 높이(m)
        constexpr float32 kBaseAlpha  = 0.35f; ///< 바탕 띠의 알파 비율
    } // namespace

    bool AreaShape::contains( float32 x, float32 z ) const
    {
        if ( _type == AreaShapeType::Line )
        {
            const bool bAlong = 0.0f <= z && z <= _radius;
            return bAlong && MathUtil::abs( x ) <= _width * 0.5f;
        }
        const float32 distance = float2{ x, z }.getLength();
        const bool    bInRing  = _innerRadius <= distance && distance <= _radius;
        if ( bInRing == false || _type == AreaShapeType::Circle )
            return bInRing;
        return MathUtil::abs( OrientationUtil::computeYaw( float3{ x, 0.0f, z } ) ) <= _halfAngle.radians();
    }

    bool AreaShape::containsAt( const float2& origin, const float2& forward, const float2& point ) const
    {
        const float2 delta = point - origin;
        return contains( delta.dot( forward.perpendicularRight() ), delta.dot( forward ) );
    }

    float2 AreaShape::computePoint( float32 u, float32 v ) const
    {
        if ( _type == AreaShapeType::Line )
            return float2{ ( u - 0.5f ) * _width, v * _radius };
        const float32 halfAngle = _type == AreaShapeType::Circle ? MathUtil::kPi : _halfAngle.radians();
        const float32 angle     = ( u * 2.0f - 1.0f ) * halfAngle;
        const float32 distance  = _innerRadius + ( _radius - _innerRadius ) * v;
        return OrientationUtil::computeForwardXZ( angle ) * distance;
    }

    AreaIndicatorComponent::AreaIndicatorComponent( GameObject& owner )
        : Component{ owner }
        , _bHostile{ SW_TRUE }
        , _bActivateOnBeginPlay{ SW_FALSE }
        , _bPlaying{ SW_FALSE }
        , _reserved{ 0 }
        , _listPoint{}
        , _baseObject{}
        , _fillObject{}
    {
    }

    void AreaIndicatorComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        // 띠 오브젝트는 시작할 때 꺼 둔 채 만든다 — 틱 안에서 오브젝트를 만들지 않는다. 정점이 월드 공간이라 원점에 둔다.
        GameObjectManager* pManager = findMutableManager();
        if ( pManager == nullptr )
            return;
        struct BandObject
        {
            GameObjectHandle& _handle;
            const utf8*       _pSuffix;
        };
        for ( const BandObject& band : {
                  BandObject{_baseObject, "AreaBase"},
                  BandObject{_fillObject, "AreaFill"}
        } )
        {
            StringBuilder<constant::buffer::kMax128> name;
            name.appendFormat( "%#_%#", getOwner().getName().c_str(), band._pSuffix );
            GameObject* pLayer = pManager->createGameObject( hashed_string( name.view() ) );
            if ( pLayer == nullptr )
                continue;
            pLayer->setTransient( true );
            MeshComponent* pMesh = pLayer->addComponent<MeshComponent>();
            if ( pMesh != nullptr )
                pMesh->setMaterialPath( _materialPath );
            pLayer->setActive( false );
            band._handle = pLayer->getHandle();
        }
        if ( _bActivateOnBeginPlay == SW_TRUE )
            activate();
    }

    void AreaIndicatorComponent::onEndPlay()
    {
        GameObjectManager* pManager = findMutableManager();
        if ( pManager != nullptr )
        {
            pManager->destroyGameObject( _baseObject );
            pManager->destroyGameObject( _fillObject );
        }
        _listPoint.clear();
        _bPlaying     = SW_FALSE;
        _shownFillRow = kNotShown;
        Component::onEndPlay();
    }

    void AreaIndicatorComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _bPlaying == SW_FALSE )
            return;
        context.forEachStep( *this, &AreaIndicatorComponent::stepOnce );
        // 바닥 광선 · 띠 메시 · 피해는 남의 오브젝트를 읽고 쓰므로 틱 뒤에 한다.
        context.deferPostTickOnComponent( *this, []( AreaIndicatorComponent& indicator, GameObjectManager& manager )
        { indicator.applyProgress( manager ); } );
    }

    void AreaIndicatorComponent::stepOnce()
    {
        _elapsed += kTickInterval.toSecondsFloat32();
    }

    void AreaIndicatorComponent::activate()
    {
        _elapsed      = 0.0f;
        _bPlaying     = SW_TRUE;
        _shownFillRow = kNotShown;
        _listPoint.clear();
    }

    AreaShape AreaIndicatorComponent::makeShape() const
    {
        return AreaShape{ _shapeType, _radius, _innerRadius, _halfAngle, _width };
    }

    bool AreaIndicatorComponent::tryComputeShapeAxes( float3& outOrigin, float3& outRight, float3& outUp, float3& outAhead ) const
    {
        const SceneComponent* const pRoot = getOwner().getPrimarySceneComponent();
        if ( pRoot == nullptr )
            return false;
        const float4x4& world = pRoot->getWorldMatrix();
        outOrigin             = float3::transform( float3{}, world );
        outRight              = float3::transformVector( float3{ 1.0f, 0.0f, 0.0f }, world ).normalized();
        outUp                 = float3::transformVector( float3{ 0.0f, 1.0f, 0.0f }, world ).normalized();
        outAhead              = float3::transformVector( float3{ 0.0f, 0.0f, 1.0f }, world ).normalized();
        return true;
    }

    void AreaIndicatorComponent::showPreview( GameObjectManager& manager, const AreaShape& shape )
    {
        float3 origin{};
        float3 right{};
        float3 up{};
        float3 forward{};
        if ( _bPlaying == SW_TRUE || tryComputeShapeAxes( origin, right, up, forward ) == false )
            return;
        const float3 ahead      = origin + forward;
        const bool   bSameShape = shape._type == _shapeType && shape._radius == _radius && shape._innerRadius == _innerRadius && shape._width == _width;
        const bool   bSamePlace = float3::getDistance( origin, _previewOrigin ) < MathUtil::kCoarseEpsilon && float3::getDistance( ahead, _previewAhead ) < MathUtil::kCoarseEpsilon;
        const bool   bSameAngle = shape._halfAngle.radians() == _halfAngle.radians();
        const bool   bSameLook  = bSameShape && bSameAngle;
        const bool   bBuilt     = bSamePlace && _listPoint.empty() == false;
        if ( bSameLook && bBuilt )
            return;
        _shapeType     = shape._type;
        _radius        = shape._radius;
        _innerRadius   = shape._innerRadius;
        _halfAngle     = shape._halfAngle;
        _width         = shape._width;
        _previewOrigin = origin;
        _previewAhead  = ahead;
        _listPoint.clear();
        computeGroundPoints( manager );
        showLayer( manager, _baseObject, kRowCount, kBaseAlpha );
    }

    void AreaIndicatorComponent::hidePreview( GameObjectManager& manager )
    {
        if ( _bPlaying == SW_TRUE || _listPoint.empty() )
            return;
        _listPoint.clear();
        showLayer( manager, _baseObject, 0, 0.0f );
    }

    void AreaIndicatorComponent::rebuildVertices( const vector<float3>& listPoint, uint32 rowCount, vector<MeshVertex>& outListVertex )
    {
        outListVertex.clear();
        if ( listPoint.size() != kPointCount )
            return;
        outListVertex.reserve( static_cast<size_t>( kRowCount ) * kVerticesPerRow );
        const float3 up{ 0.0f, 1.0f, 0.0f };
        for ( uint32 row = 0; row < kRowCount; ++row )
        {
            for ( uint32 column = 0; column < kColumnCount; ++column )
            {
                const uint32 nearIndex                  = row * ( kColumnCount + 1 ) + column;
                const uint32 farIndex                   = nearIndex + kColumnCount + 1;
                const uint32 arrIndex[kVerticesPerCell] = { nearIndex, farIndex, nearIndex + 1, nearIndex + 1, farIndex, farIndex + 1, nearIndex, nearIndex + 1, farIndex, nearIndex + 1, farIndex + 1, farIndex };
                for ( uint32 corner = 0; corner < kVerticesPerCell; ++corner )
                {
                    const float3& point = listPoint[row < rowCount ? arrIndex[corner] : 0u];
                    outListVertex.push_back( MeshVertex::make( point, corner < kVerticesPerCell / 2 ? up : up * -1.0f, float2{ 0.0f, 0.0f } ) );
                }
            }
        }
    }

    void AreaIndicatorComponent::computeGroundPoints( const GameObjectManager& manager )
    {
        float3 origin{};
        float3 right{};
        float3 up{};
        float3 ahead{};
        if ( tryComputeShapeAxes( origin, right, up, ahead ) == false )
            return;
        const AreaShape                shape = makeShape();
        const ScenePhysicsRaycastQuery query{ manager };
        const float3                   reach{ 0.0f, _height, 0.0f };
        _listPoint.reserve( kPointCount );
        for ( uint32 row = 0; row <= kRowCount; ++row )
        {
            for ( uint32 column = 0; column <= kColumnCount; ++column )
            {
                const float2 local = shape.computePoint( static_cast<float32>( column ) / kColumnCount, static_cast<float32>( row ) / kRowCount );
                float3       point = origin + right * local._x + ahead * local._y;
                (void)tryGetGround( manager, query, point + reach, point - reach, point._y );
                point._y += kGroundLift;
                _listPoint.push_back( point );
            }
        }
    }

    bool AreaIndicatorComponent::tryGetGround( const GameObjectManager& manager, const IRaycastQuery& query, const float3& from, const float3& to, float32& outHeight ) const
    {
        // 캐릭터 · 파편은 땅 층이 거른다. 대상이 세상 층의 몸(허수아비 · 움직이는 표적)이면 그것도 바닥이 아니다 — 그 아래를 다시 쏜다(겹쳐 선 수만큼만)
        const PhysicsLayerMask groundLayer = manager.getSubsystem<ScenePhysicsSubsystem>().getGroundQueryLayerMask();
        float3                 start       = from;
        uint64                 ignore      = getOwnerObjectID();
        for ( uint32 attempt = 0; attempt < kMaxGroundAttempts; ++attempt )
        {
            WorldRayHit hit;
            if ( query.raycast( start, to, groundLayer, ignore, hit ) == false )
                return false;
            const GameObject*   pHit = manager.findGameObjectByID( hit._objectID );
            const TagComponent* pTag = pHit != nullptr ? pHit->getComponent<TagComponent>() : nullptr;
            if ( pTag == nullptr || pTag->getTags().hasAnyTag( _targetTags ) == false )
            {
                outHeight = hit._point._y;
                return true;
            }
            start  = hit._point - float3{ 0.0f, kGroundLift, 0.0f };
            ignore = hit._objectID;
        }
        return false;
    }

    void AreaIndicatorComponent::applyProgress( GameObjectManager& manager )
    {
        if ( _bPlaying == SW_FALSE )
            return;
        if ( _listPoint.empty() )
            computeGroundPoints( manager );
        const float32 fillTime = _fillTime.toSecondsFloat32();
        const float32 fill     = fillTime > 0.0f ? MathUtil::saturate( _elapsed / fillTime ) : 1.0f;
        if ( fill >= 1.0f )
        {
            _bPlaying     = SW_FALSE;
            _shownFillRow = kNotShown;
            applyHits( manager );
            showLayer( manager, _baseObject, 0, 0.0f );
            showLayer( manager, _fillObject, 0, 0.0f );
            return;
        }
        // 띠는 행 단위로 차므로 행 수가 바뀐 때만 다시 만든다(프레임마다 정점 수천 개를 올리지 않는다).
        const uint32 fillRow = static_cast<uint32>( MathUtil::ceil( fill * kRowCount ) );
        if ( fillRow == _shownFillRow )
            return;
        if ( _shownFillRow == kNotShown )
            showLayer( manager, _baseObject, kRowCount, kBaseAlpha );
        _shownFillRow = fillRow;
        showLayer( manager, _fillObject, fillRow, 1.0f );
    }

    void AreaIndicatorComponent::applyHits( GameObjectManager& manager )
    {
        float3 origin{};
        float3 right{};
        float3 up{};
        float3 ahead{};
        if ( tryComputeShapeAxes( origin, right, up, ahead ) == false )
            return;
        const AreaShape     shape = makeShape();
        vector<GameObject*> listTarget;
        manager.getTagIndex().findObjectsWithTags( _targetTags, listTarget );
        for ( const GameObject* pTarget : listTarget )
        {
            const SceneComponent* pScene = pTarget->getPrimarySceneComponent();
            if ( pScene == nullptr || pTarget == &getOwner() )
                continue;
            const float3 offset  = pScene->getWorldPosition() - origin;
            const bool   bInside = MathUtil::abs( offset.dot( up ) ) <= _height && shape.contains( offset.dot( right ), offset.dot( ahead ) );
            if ( bInside == false )
                continue;
            ++_hitCount;
            GimmickUtil::applyDamage( *pTarget, &getOwner(), _damageType, _damage );
        }
    }

    void AreaIndicatorComponent::showLayer( GameObjectManager& manager, GameObjectHandle handle, uint32 rowCount, float32 alphaScale )
    {
        GameObject*    pLayer = manager.resolveGameObject( handle );
        MeshComponent* pMesh  = pLayer != nullptr ? pLayer->getComponent<MeshComponent>() : nullptr;
        if ( pMesh == nullptr )
            return;
        vector<MeshVertex> listVertex;
        if ( rowCount > 0 )
            rebuildVertices( _listPoint, rowCount, listVertex );
        if ( listVertex.empty() )
        {
            pLayer->setActive( false );
            return;
        }
        if ( alphaScale >= 1.0f )
        {
            for ( MeshVertex& vertex : listVertex )
            {
                vertex.setPosition( vertex.getPosition() + float3{ 0.0f, kLayerLift, 0.0f } );
            }
        }
        // 메시는 띠마다 한 번 만든다(정점 수 고정).
        const bool       bReuse = pMesh->getRawMesh() != nullptr && pMesh->getRawMesh()->getVertexCount() == listVertex.size();
        shared_ptr<Mesh> mesh   = bReuse ? pMesh->getMesh() : Mesh::create( MeshCPUAccess::Keep );
        if ( mesh->setDynamicVertices( std::move( listVertex ) ) == false )
            return;
        if ( bReuse )
            pMesh->markMeshGeometryDirty();
        else
            pMesh->setMesh( mesh );
        const SRGBColor& color = _bHostile == SW_TRUE ? _hostileColor : _friendlyColor;
        const float3     tint  = color.toLinearRGB();
        pMesh->setCustomData( 0, float4{ tint._x, tint._y, tint._z, color._a * alphaScale } );
        pLayer->setActive( true );
    }
} // namespace sw
