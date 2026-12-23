#include "pch.h"

#include "Engine/World/Physics/Component/BoxCollider2DComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/AABB.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/World/Physics/Collision/CollisionLayers.h"
#include "Engine/World/Physics/Collision/PhysicsCastHit.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

namespace sw
{
    namespace
    {
        struct BoxCollider2DComponentInternal
        {
            /**
             * @brief 바디 상자의 가장 작은 반 크기입니다.
             * @details Box2D 는 크기 0 인 상자를 받지 않는다(단언). 크기 0 콜라이더(점)는 이 크기의 상자로 측정한다 — 점이 닿는 것만 겹친다.
             */
            static constexpr float32 kMinHalfExtent = 0.0005f;
            /** @brief 이보다 덜 움직였으면 연속 판정의 쓸기를 하지 않습니다(제자리 겹침은 센서가 측정한다). */
            static constexpr float32 kMinSweepDistance = 1.0e-4f;

            /** @brief 축 방향이 이보다 짧으면(배율 0) 그 축은 월드 축으로 둔다. */
            static constexpr float32 kMinAxisLength = 1.0e-6f;

            static PhysicsShapeDesc2D makeBox( const float2& halfExtents )
            {
                PhysicsShapeDesc2D shape;
                shape._type        = PhysicsShapeType2D::Box;
                shape._halfExtents = halfExtents;
                return shape;
            }

            static float32 dot( const float2& a, const float2& b ) { return a._x * b._x + a._y * b._y; }

            /** @brief 상자 @p box 를 축 @p axis 에 투영한 반 길이입니다. */
            static float32 projectRadius( const BoxCollider2DShape& box, const float2& axis )
            {
                return MathUtil::abs( dot( box._axisX, axis ) ) * box._halfExtents._x + MathUtil::abs( dot( box._axisY, axis ) ) * box._halfExtents._y;
            }

            /** @brief 상자 둘의 분리축 넷입니다(각 상자의 두 축). */
            static void collectAxes( const BoxCollider2DShape& a, const BoxCollider2DShape& b, float2 ( &outArrAxis )[4] )
            {
                outArrAxis[0] = a._axisX;
                outArrAxis[1] = a._axisY;
                outArrAxis[2] = b._axisX;
                outArrAxis[3] = b._axisY;
            }

            /** @brief 행렬 행(@p x, @p y)의 방향(단위)과 길이입니다. 길이가 0 이면 @p fallback 방향 · 길이 0 이다. */
            static float2 normalizeAxis( float32 x, float32 y, const float2& fallback, float32& outLength )
            {
                const float2 axis{ x, y };
                outLength = axis.getLength();
                return outLength > kMinAxisLength ? axis * ( 1.0f / outLength ) : fallback;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    BoxCollider2DShape BoxCollider2DShape::makeAxisAligned( const float2& minB, const float2& maxB )
    {
        BoxCollider2DShape shape;
        shape._center      = float2{ ( minB._x + maxB._x ) * 0.5f, ( minB._y + maxB._y ) * 0.5f };
        shape._halfExtents = float2{ ( maxB._x - minB._x ) * 0.5f, ( maxB._y - minB._y ) * 0.5f };
        return shape;
    }

    float32 BoxCollider2DShape::getAngle() const
    {
        return MathUtil::atan2( _axisX._y, _axisX._x );
    }

    void BoxCollider2DShape::computeBounds( float2& outMin, float2& outMax ) const
    {
        // 축마다 두 축 성분의 절댓값으로 반 크기를 모은다(언리얼 `FBox::TransformBy`).
        const float32 extentX = MathUtil::abs( _axisX._x ) * _halfExtents._x + MathUtil::abs( _axisY._x ) * _halfExtents._y;
        const float32 extentY = MathUtil::abs( _axisX._y ) * _halfExtents._x + MathUtil::abs( _axisY._y ) * _halfExtents._y;
        outMin                = float2{ _center._x - extentX, _center._y - extentY };
        outMax                = float2{ _center._x + extentX, _center._y + extentY };
    }

    bool BoxCollider2DShape::containsPoint( const float2& point ) const
    {
        using Internal      = BoxCollider2DComponentInternal;
        const float2 offset = point - _center;
        return MathUtil::abs( Internal::dot( offset, _axisX ) ) <= _halfExtents._x && MathUtil::abs( Internal::dot( offset, _axisY ) ) <= _halfExtents._y;
    }

    bool BoxCollider2DShape::overlaps( const BoxCollider2DShape& other ) const
    {
        using Internal = BoxCollider2DComponentInternal;
        float2 arrAxis[4];
        Internal::collectAxes( *this, other, arrAxis );
        const float2 offset = other._center - _center;
        for ( const float2& axis : arrAxis )
        {
            if ( MathUtil::abs( Internal::dot( offset, axis ) ) > Internal::projectRadius( *this, axis ) + Internal::projectRadius( other, axis ) )
                return false; // 이 축에서 갈린다
        }
        return true;
    }

    bool BoxCollider2DShape::sweep( const float2& delta, const BoxCollider2DShape& other, float32& outFraction ) const
    {
        // 축마다 겹치는 시점 구간 [들어감, 나감] 을 구해 모두의 교집합을 본다 — 들어감의 가장 늦은 때가 처음 닿는 때다.
        using Internal = BoxCollider2DComponentInternal;
        float2 arrAxis[4];
        Internal::collectAxes( *this, other, arrAxis );
        float32 enter = 0.0f;
        float32 leave = 1.0f;
        for ( const float2& axis : arrAxis )
        {
            const float32 gap      = Internal::dot( other._center - _center, axis );
            const float32 reach    = Internal::projectRadius( *this, axis ) + Internal::projectRadius( other, axis );
            const float32 velocity = Internal::dot( delta, axis );
            if ( MathUtil::abs( velocity ) <= Internal::kMinAxisLength )
            {
                if ( MathUtil::abs( gap ) > reach )
                    return false; // 이 축으로 움직이지 않고 갈려 있다
                continue;
            }
            const float32 first  = ( gap - reach ) / velocity;
            const float32 second = ( gap + reach ) / velocity;
            enter                = MathUtil::max( enter, MathUtil::min( first, second ) );
            leave                = MathUtil::min( leave, MathUtil::max( first, second ) );
            if ( enter > leave )
                return false;
        }
        outFraction = enter;
        return true;
    }
} // namespace sw

namespace sw
{
    BoxCollider2DComponent::BoxCollider2DComponent( GameObject& owner )
        : PhysicsComponent{ owner, PhysicsComponentPhase::Body }
        , _body{}
        , _bodyCenter{}
        , _bodyHalfExtent{}
        , _bodyAxisX{ 1.0f, 0.0f }
        , _sweepOrigin{}
        , _frameFromCenter{}
        , _bodyOffsetPosition{}
        , _bodyHalfExtents{}
        , _bodyLayerName{}
        , _bodyLayer{ 0 }
        , _bBodyTrigger{ SW_FALSE }
        , _bContinuous{ SW_FALSE }
        , _bTrigger{ SW_FALSE }
        , _bSweepOriginValid{ SW_FALSE }
        , _colliderIndex{ kNotRegistered }
    {
    }

    void BoxCollider2DComponent::onBeginPlay()
    {
        PhysicsComponent::onBeginPlay();
        // 바디는 첫 물리 프레임에 생긴다. 그 전에 첫 틱이 옮긴 길(쏘자마자 얇은 적을 건너뛴 총알)도 쓸리도록 시작한 자리를 출발점으로 둔다.
        _sweepOrigin       = getWorldShape()._center;
        _bSweepOriginValid = true;
    }

    void BoxCollider2DComponent::onRegister( GameObjectManager& manager )
    {
        PhysicsComponent::onRegister( manager );
        registerFixedStep<&BoxCollider2DComponent::onPhysicsFrameBegin>( manager, FixedStepGroup::FrameBegin );
        manager.getSubsystem<sw::ScenePhysicsSubsystem>().registerCollider2D( this );
    }

    void BoxCollider2DComponent::onUnregister( GameObjectManager& manager )
    {
        manager.getSubsystem<sw::ScenePhysicsSubsystem>().unregisterCollider2D( this );
        PhysicsComponent::onUnregister( manager );
    }

    BoxCollider2DShape BoxCollider2DComponent::getWorldShape() const
    {
        // 상자(오프셋 · 반 크기)는 콜라이더의 로컬 공간에 있다 — 월드 행렬의 회전 · 배율을 받는다(유니티 `BoxCollider2D.size` · 언리얼 `BoxExtent`).
        // 행렬 행의 XY 가 로컬 X · Y 의 월드 방향 × 배율이다 — 방향은 축, 길이는 반 크기에 곱한다.
        using Internal            = BoxCollider2DComponentInternal;
        const float4x4     world  = getWorldMatrix();
        const float3       center = float3::transform( float3::fromPlanar( _offsetPosition ), world );
        float32            scaleX = 0.0f;
        float32            scaleY = 0.0f;
        BoxCollider2DShape shape;
        shape._center      = float2{ center._x, center._y };
        shape._axisX       = Internal::normalizeAxis( world._11, world._12, float2{ 1.0f, 0.0f }, scaleX );
        shape._axisY       = Internal::normalizeAxis( world._21, world._22, float2{ -shape._axisX._y, shape._axisX._x }, scaleY );
        shape._halfExtents = float2{ _halfExtents._x * scaleX, _halfExtents._y * scaleY };
        return shape;
    }

    void BoxCollider2DComponent::getBounds( float2& outMin, float2& outMax ) const
    {
        getWorldShape().computeBounds( outMin, outMax );
    }

    bool BoxCollider2DComponent::getWorldBounds( float3& outCenter, float32& outRadius ) const
    {
        const BoxCollider2DShape shape = getWorldShape();
        outCenter                      = float3{ shape._center._x, shape._center._y, getWorldPosition()._z };
        outRadius                      = shape._halfExtents.getLength(); // 반 대각선
        return true;
    }

    bool BoxCollider2DComponent::getWorldBox( AABB& outBox ) const
    {
        float2 minB{};
        float2 maxB{};
        getBounds( minB, maxB );
        const float32 worldZ = getWorldPosition()._z;
        outBox               = AABB{
            float3{minB._x, minB._y, worldZ},
            float3{maxB._x, maxB._y, worldZ}
        };
        return true;
    }

    bool BoxCollider2DComponent::overlapsBounds( const BoxCollider2DComponent* pOther ) const
    {
        if ( pOther == nullptr )
            return false;
        return getWorldShape().overlaps( pOther->getWorldShape() );
    }

    bool BoxCollider2DComponent::isTouching( const BoxCollider2DComponent* pOther ) const
    {
        if ( pOther == nullptr )
            return false;

        // 바디(지난 프레임의 상자)가 아니라 지금 상자로 측정한다 — 등록 전후로 답이 갈리지 않는다. 레이어 행렬은 물리 씬의 것 그대로다.
        // 2D 씬이 없으면 거를 행렬이 없다(기본 행렬 `CollisionLayers` 는 모두 부딪힌다). 프로필 이름을 못 풀면 바디도 없는 콜라이더라 닿지 않는다.
        const ScenePhysicsSubsystem* pPhysics = getScenePhysics() != nullptr ? getScenePhysics() : pOther->getScenePhysics();
        const IPhysicsScene2D*       pScene   = pPhysics != nullptr ? pPhysics->findScene2D() : nullptr;
        const bool                   bOverlap = getWorldShape().overlaps( pOther->getWorldShape() );
        if ( pScene == nullptr || bOverlap == false )
            return bOverlap;
        const optional<uint8> layerA = pPhysics->resolveLayer( _layer );
        const optional<uint8> layerB = pPhysics->resolveLayer( pOther->_layer );
        return layerA.has_value() && layerB.has_value() && pScene->getLayerCollision().shouldCollide( *layerA, *layerB );
    }

    bool BoxCollider2DComponent::containsPoint( const float2& point ) const
    {
        return getWorldShape().containsPoint( point );
    }

    bool BoxCollider2DComponent::overlapsBounds( const float2& minB, const float2& maxB ) const
    {
        return getWorldShape().overlaps( BoxCollider2DShape::makeAxisAligned( minB, maxB ) );
    }

    void BoxCollider2DComponent::createBody( ScenePhysicsSubsystem& physics, const BoxCollider2DShape& shape )
    {
        IPhysicsScene2D* pScene = physics.findScene2D();
        if ( pScene == nullptr )
            return;
        const optional<uint8> layer = physics.resolveLayer( _layer );
        if ( layer.has_value() == false )
            return; // 바디 없이 남는다 — 다음 물리 프레임이 다시 본다(`resolveLayer` 가 알렸다)
        PhysicsBodyDesc2D desc;
        desc._listShape.push_back( BoxCollider2DComponentInternal::makeBox( shape._halfExtents ) );
        desc._position      = shape._center;
        desc._rotation      = shape.getAngle();
        desc._userData      = getOwner().getObjectID();
        desc._gravityFactor = 0.0f;
        desc._type          = PhysicsBodyType::Kinematic;
        desc._layer         = *layer;
        desc._bTrigger      = _bTrigger;
        desc._bOverlapOnly  = true;  // 막는 콜라이더도 센서다 — 키네마틱끼리는 접촉이 없어서 센서여야 겹침이 난다
        desc._bAllowSleep   = false; // 잠든 키네마틱은 옮겨도 깨어날 일이 없다 — 센서 판정에서 빠지지 않게 깨워 둔다
        _body               = pScene->createBody( desc );
        if ( _body.isValid() )
            markBodyCreated();
        _bodyCenter     = shape._center;
        _bodyAxisX      = shape._axisX;
        _bodyHalfExtent = shape._halfExtents;
        _bodyLayerName  = _layer;
        _bodyLayer      = desc._layer;
        _bBodyTrigger   = _bTrigger;
    }

    void BoxCollider2DComponent::onPhysicsFrameBegin( const FixedStepContext& context )
    {
        ScenePhysicsSubsystem& physics = context.getPhysics();
        // 시작 전(편집 중)이거나 꺼진 콜라이더는 겹침에 들지 않는다 — 유니티도 꺼진 콜라이더를 시뮬레이션에서 뺀다.
        if ( isSimulated() == false )
        {
            releasePhysics( physics );
            return;
        }
        IPhysicsScene2D* pScene = physics.getScene2D();
        if ( pScene == nullptr )
            return;

        // 트랜스폼(칸의 월드 변경 번호) · 상자 값 · 레이어 · 트리거가 바디를 만든 때와 같으면 상자를 다시 재지 않는다 — 서 있는 콜라이더는 이 비교로 끝난다.
        // 이번 프레임의 출발점은 지난 중심 그대로라 움직인 콜라이더로도 보지 않는다(`hasMovedThisFrame`).
        const bool bTransformChanged = consumeTransformChange().hasChanged(); // 상자는 트랜스폼의 것이다(보간해 쓰지 않는다)
        const bool bTeleported       = consumeTeleport();
        const bool bRebuild          = consumeRebuild();
        // 바디는 이 컴포넌트만 지운다(씬을 내릴 때는 `ScenePhysicsSubsystem::onSceneCleared` 가 먼저 놓게 한다) — 프레임마다 백엔드에 묻지 않고 Debug 에서만 확인한다.
        SW_ASSERT( _body.isValid() == false || pScene->isBodyValid( _body ) );
        const bool bSameInput = _body.isValid() && bTransformChanged == false && bTeleported == false && bRebuild == false && _bodyOffsetPosition == _offsetPosition &&
                                _bodyHalfExtents == _halfExtents && _bodyLayerName == _layer && _bBodyTrigger == _bTrigger;
        if ( bSameInput )
        {
            _frameFromCenter   = _bodyCenter;
            _sweepOrigin       = _bodyCenter;
            _bSweepOriginValid = true;
            return;
        }

        BoxCollider2DShape shape   = getWorldShape();
        _bodyOffsetPosition        = _offsetPosition;
        _bodyHalfExtents           = _halfExtents;
        shape._halfExtents         = float2{ MathUtil::max( shape._halfExtents._x, BoxCollider2DComponentInternal::kMinHalfExtent ),
                                             MathUtil::max( shape._halfExtents._y, BoxCollider2DComponentInternal::kMinHalfExtent ) };
        const float2& center       = shape._center;
        const float2& halfExtents  = shape._halfExtents;
        const float32 angle        = shape.getAngle();
        const bool    bPoseChanged = _bodyCenter != center || _bodyAxisX != shape._axisX;

        // 순간이동 표시는 위에서 쓰고 지웠다 — 바디가 새로 들어도 남겨 두면 다음 이동을 잘못 건너뛴다.
        // 이번 프레임의 출발점 — 시작한 자리 또는 지난 프레임의 중심이다. 순간이동했거나 출발점이 없으면 제자리다(쓸지 않고, 움직인 상대로도 보지 않는다).
        // 쓸기는 여기서 하지 않는다 — 모든 콜라이더가 이번 자리로 옮겨진 뒤 씬 물리가 부른다(`ScenePhysicsSubsystem::sweepContinuousColliders2D`).
        _frameFromCenter = ( _bSweepOriginValid && bTeleported == false ) ? _sweepOrigin : center;
        // 레이어 · 트리거가 바뀌면 다시 만든다 — 세터는 표시를 남기지 않으므로 매 프레임 바디를 만든 값과 비교한다. 크기(상자 값 · 트랜스폼 배율)만 바뀌면
        // 바디는 두고 셰이프만 간다 — 다시 만들면 겹쳐 있던 쌍마다 끝 → 시작이 난다(감사 S-4, 강체 `applyScaledShape` 와 같다).
        const bool bKindChanged = _body.isValid() && ( _bodyLayerName != _layer || _bBodyTrigger != _bTrigger );
        const bool bSizeChanged = _body.isValid() && _bodyHalfExtent != halfExtents;
        if ( bRebuild || bKindChanged )
        {
            releasePhysics( physics );
            createBody( physics, shape );
        }
        else if ( bSizeChanged )
        {
            const PhysicsShapeDesc2D box = BoxCollider2DComponentInternal::makeBox( halfExtents );
            if ( pScene->setBodyShape( _body, span<const PhysicsShapeDesc2D>{ &box, 1 }, hashed_string{}, 0.0f ) == false )
            {
                releasePhysics( physics );
                return;
            }
            _bodyHalfExtent = halfExtents;
            if ( bPoseChanged )
            {
                pScene->setBodyTransform( _body, center, angle );
                _bodyCenter = center;
                _bodyAxisX  = shape._axisX;
            }
        }
        else if ( _body.isValid() == false )
        {
            createBody( physics, shape );
        }
        else if ( bPoseChanged )
        {
            pScene->setBodyTransform( _body, center, angle );
            _bodyCenter = center;
            _bodyAxisX  = shape._axisX;
        }
        // 다시 만든 바디도 출발점을 잇는다 — 바디를 놓으며 지운 출발점을 이번 중심으로 다시 둔다.
        _sweepOrigin       = center;
        _bSweepOriginValid = true;
    }

    BoxCollider2DShape BoxCollider2DComponent::makeBodyShape( const float2& center ) const
    {
        BoxCollider2DShape shape;
        shape._center      = center;
        shape._axisX       = _bodyAxisX;
        shape._axisY       = float2{ -_bodyAxisX._y, _bodyAxisX._x };
        shape._halfExtents = _bodyHalfExtent;
        return shape;
    }

    SweptOverlap2D BoxCollider2DComponent::makeSweptOverlap( PhysicsBodyHandle otherBody, uint64 otherUserData, float32 hitFraction, bool bOtherTrigger ) const
    {
        SweptOverlap2D overlap;
        overlap._selfBody      = _body;
        overlap._otherBody     = otherBody;
        overlap._selfUserData  = getOwner().getObjectID();
        overlap._otherUserData = otherUserData;
        overlap._hitFraction   = hitFraction;
        overlap._bSelfTrigger  = _bBodyTrigger;
        overlap._bOtherTrigger = bOtherTrigger;
        return overlap;
    }

    void BoxCollider2DComponent::sweepPassedBodies( ScenePhysicsSubsystem& physics, const vector<BoxCollider2DComponent*>& listMoved )
    {
        using Internal                = BoxCollider2DComponentInternal;
        const IPhysicsScene2D* pScene = physics.findScene2D();
        const float2           delta  = _bodyCenter - _frameFromCenter;
        const float32          length = delta.getLength();
        if ( pScene == nullptr || length <= Internal::kMinSweepDistance )
            return;

        // 레이어 행렬이 이 콜라이더와 부딪히게 둔 레이어만, 트리거까지 본다(트리거도 겹침을 받는다). 자기 바디는 뺀다.
        const CollisionLayers& layers = pScene->getLayerCollision();
        PhysicsQueryFilter     filter;
        filter._ignoreBody       = _body;
        filter._layerMask        = layers.getLayerMask( _bodyLayer );
        filter._bIncludeTriggers = SW_TRUE;

        SweepScratch2D&         scratch   = physics.getSweepScratch2D();
        vector<SweptOverlap2D>& listSwept = scratch._listSwept;
        listSwept.clear();

        // 1) 가만히 있던 바디 — 이번 자리 그대로 Box2D 로 쓴다. 움직인 콜라이더의 바디는 2) 가 측정한다(이번 자리에 선 채로 측정하면 틀린다).
        const PhysicsShapeDesc2D  box     = Internal::makeBox( _bodyHalfExtent );
        const float32             angle   = makeBodyShape( _frameFromCenter ).getAngle();
        vector<PhysicsCastHit2D>& listHit = scratch._listHit;
        listHit.clear();
        (void)pScene->shapeCastAll( box, _frameFromCenter, angle, delta * ( 1.0f / length ), length, filter, listHit );
        vector<PhysicsBodyHandle>& listAtEnd = scratch._listAtEnd;
        listAtEnd.clear();
        if ( listHit.empty() == false )
            (void)pScene->overlapShape( box, _bodyCenter, angle, filter, listAtEnd );
        for ( const PhysicsCastHit2D& hit : listHit )
        {
            const bool bMovedBody     = std::binary_search( scratch._listMovedBody.begin(), scratch._listMovedBody.end(), hit._body.packed() );
            const bool bStartedInside = hit._fraction <= 0.0f;
            const bool bStillInside   = VectorUtil::contains( listAtEnd, hit._body );
            // 출발점 · 도착점의 겹침은 센서가 낸다. 지나친 것만 남는다.
            const bool bSensorReports = bStartedInside || bStillInside;
            if ( bMovedBody || bSensorReports )
                continue;
            listSwept.push_back( makeSweptOverlap( hit._body, hit._userData, hit._fraction, pScene->isBodyTrigger( hit._body ) ) );
        }

        // 2) 이번 프레임에 움직인 콜라이더 — 둘 다 출발점에서, 이 이동에서 상대의 이동을 뺀 만큼 쓴다(Box2D 총알 TOI · 유니티 Continuous Dynamic).
        //    함께 움직인 상대(나란히 나는 산탄)는 차이가 없어 제자리 겹침이 전부다.
        //    상자는 바디의 회전 그대로다(분리축 쓸기 — `BoxCollider2DShape::sweep`).
        const BoxCollider2DShape fromShape = makeBodyShape( _frameFromCenter );
        const BoxCollider2DShape toShape   = makeBodyShape( _bodyCenter );
        for ( const BoxCollider2DComponent* pOther : listMoved )
        {
            const bool bSkipOther = pOther == this || layers.shouldCollide( _bodyLayer, pOther->_bodyLayer ) == false;
            if ( bSkipOther )
                continue;
            const float2  relative       = delta - ( pOther->_bodyCenter - pOther->_frameFromCenter );
            const float32 relativeLength = relative.getLength();
            if ( relativeLength <= Internal::kMinSweepDistance )
                continue;
            // 움직인 콜라이더 수만큼 짝마다 분리축 쓸기를 하지 않는다 — 두 상자의 외접원이 상대 이동을 더해도 닿지 못하면 쓸기도 닿지 못한다(삼각 부등식).
            const float32 reach = _bodyHalfExtent.getLength() + pOther->_bodyHalfExtent.getLength() + relativeLength;
            if ( ( pOther->_frameFromCenter - _frameFromCenter ).getLengthSquared() > reach * reach )
                continue;
            float32    hitFraction  = 0.0f;
            const bool bEntered     = fromShape.sweep( relative, pOther->makeBodyShape( pOther->_frameFromCenter ), hitFraction ) && hitFraction > 0.0f;
            const bool bStillInside = bEntered && toShape.overlaps( pOther->makeBodyShape( pOther->_bodyCenter ) );
            if ( bEntered == false || bStillInside )
                continue;
            listSwept.push_back( makeSweptOverlap( pOther->_body, pOther->getOwner().getObjectID(), hitFraction, pOther->_bBodyTrigger ) );
        }

        // 먼저 닿은 것이 먼저 받는다(총알이 뒤의 적부터 맞지 않는다). 같은 시점끼리는 모은 순서 그대로다.
        VectorUtil::sort<SortStability::Stable>( listSwept, []( const SweptOverlap2D& lhs, const SweptOverlap2D& rhs )
        { return lhs._hitFraction < rhs._hitFraction; } );
        for ( const SweptOverlap2D& overlap : listSwept )
        {
            physics.queueSweptOverlap2D( overlap );
        }
    }

    void BoxCollider2DComponent::releasePhysics( ScenePhysicsSubsystem& physics )
    {
        _bSweepOriginValid = false; // 다시 켠 콜라이더가 꺼진 자리에서 쓸리지 않게
        if ( _body.isValid() == false )
            return;
        IPhysicsScene2D* pScene = physics.findScene2D();
        if ( pScene != nullptr )
            pScene->destroyBody( _body );
        _body = PhysicsBodyHandle{};
    }
} // namespace sw
