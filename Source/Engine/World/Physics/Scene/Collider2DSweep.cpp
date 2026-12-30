#include "pch.h"

#include "Engine/World/Physics/Scene/Collider2DSweep.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Physics/Collision/CollisionLayers.h"
#include "Engine/World/Physics/IPhysicsScene.h"

namespace sw
{
    namespace
    {
        struct Collider2DSweepInternal
        {
            /** @brief 이보다 덜 움직였으면 쓸지 않습니다(제자리 겹침은 센서가 측정한다). */
            static constexpr float32 kMinSweepDistance = MathUtil::kLooseEpsilon;

            static SweptOverlap2D makeSweptOverlap( const BoxCollider2DComponent::FrameMove& self, PhysicsBodyHandle otherBody, uint64 otherUserData, float32 hitFraction, bool bOtherTrigger )
            {
                SweptOverlap2D overlap;
                overlap._selfBody      = self._body;
                overlap._otherBody     = otherBody;
                overlap._selfUserData  = self._userData;
                overlap._otherUserData = otherUserData;
                overlap._hitFraction   = hitFraction;
                overlap._bSelfTrigger  = self._bTrigger;
                overlap._bOtherTrigger = bOtherTrigger;
                return overlap;
            }
        };
    } // namespace

    Collider2DSweep::Collider2DSweep()
        : _listCollider{}
        , _listMove{}
        , _listMovedBody{}
        , _listHit{}
        , _listAtEnd{}
        , _listSwept{}
    {
    }

    void Collider2DSweep::registerCollider( BoxCollider2DComponent& collider )
    {
        collider.addToColliderList( OwnerKey<Collider2DSweep>{}, _listCollider );
    }

    void Collider2DSweep::unregisterCollider( BoxCollider2DComponent& collider )
    {
        collider.removeFromColliderList( OwnerKey<Collider2DSweep>{}, _listCollider );
    }

    void Collider2DSweep::sweep( const IPhysicsScene2D* pScene, PhysicsContactEvents& inoutContacts )
    {
        if ( pScene == nullptr )
            return;
        _listMove.clear();
        bool bAnyContinuous = false;
        for ( const BoxCollider2DComponent* pCollider : _listCollider )
        {
            if ( pCollider->hasMovedThisFrame() == false )
                continue;
            _listMove.push_back( pCollider->makeFrameMove() );
            bAnyContinuous = bAnyContinuous || pCollider->isContinuous();
        }
        if ( bAnyContinuous == false )
            return;
        _listMovedBody.clear();
        for ( const BoxCollider2DComponent::FrameMove& move : _listMove )
        {
            _listMovedBody.push_back( move._body.getPacked() );
        }
        VectorUtil::sort( _listMovedBody );
        for ( const BoxCollider2DComponent::FrameMove& move : _listMove )
        {
            if ( move._bContinuous )
                sweepMove( move, *pScene, inoutContacts );
        }
    }

    void Collider2DSweep::sweepMove( const BoxCollider2DComponent::FrameMove& move, const IPhysicsScene2D& scene, PhysicsContactEvents& inoutContacts )
    {
        using Internal       = Collider2DSweepInternal;
        const float2  delta  = move._to._center - move._from._center;
        const float32 length = delta.getLength();
        if ( length <= Internal::kMinSweepDistance )
            return;

        // 레이어 행렬이 이 콜라이더와 부딪히게 둔 레이어만, 트리거까지 본다(트리거도 겹침을 받는다). 자기 바디는 뺀다.
        const CollisionLayers& layers = scene.getLayerCollision();
        PhysicsQueryFilter     filter{ PhysicsLayerMask::makeFromBits( layers.getLayerMask( move._layer ) ) };
        filter._ignoreBody       = move._body;
        filter._bIncludeTriggers = SW_TRUE;
        _listSwept.clear();

        // 1) 가만히 있던 바디 — 이번 자리 그대로 Box2D 로 쓴다. 움직인 콜라이더의 바디는 2) 가 측정한다(이번 자리에 선 채로 측정하면 틀린다).
        const PhysicsShapeDesc2D box   = move._from.makeShapeDesc();
        const float32            angle = move._from.getAngle();
        _listHit.clear();
        (void)scene.shapeCastAll( box, move._from._center, angle, delta * ( 1.0f / length ), length, filter, _listHit );
        _listAtEnd.clear();
        if ( _listHit.empty() == false )
            (void)scene.overlapShape( box, move._to._center, angle, filter, _listAtEnd );
        for ( const PhysicsCastHit2D& hit : _listHit )
        {
            const bool bMovedBody     = std::binary_search( _listMovedBody.begin(), _listMovedBody.end(), hit._body.getPacked() );
            const bool bStartedInside = hit._fraction <= 0.0f;
            const bool bStillInside   = VectorUtil::contains( _listAtEnd, hit._body );
            // 출발점 · 도착점의 겹침은 센서가 낸다. 지나친 것만 남는다.
            const bool bSensorReports = bStartedInside || bStillInside;
            if ( bMovedBody || bSensorReports )
                continue;
            _listSwept.push_back( Internal::makeSweptOverlap( move, hit._body, hit._userData, hit._fraction, scene.isBodyTrigger( hit._body ) ) );
        }

        // 2) 이번 프레임에 움직인 콜라이더 — 둘 다 출발점에서, 이 이동에서 상대의 이동을 뺀 만큼 쓴다(Box2D 총알 TOI · 유니티 Continuous Dynamic).
        //    함께 움직인 상대(나란히 나는 산탄)는 차이가 없어 제자리 겹침이 전부다.
        //    상자는 바디의 회전 그대로다(분리축 쓸기 — `BoxCollider2DComponent::Shape::sweep`).
        for ( const BoxCollider2DComponent::FrameMove& other : _listMove )
        {
            const bool bSkipOther = &other == &move || layers.shouldCollide( move._layer, other._layer ) == false;
            if ( bSkipOther )
                continue;
            const float2  relative       = delta - ( other._to._center - other._from._center );
            const float32 relativeLength = relative.getLength();
            if ( relativeLength <= Internal::kMinSweepDistance )
                continue;
            // 움직인 콜라이더 수만큼 짝마다 분리축 쓸기를 하지 않는다 — 두 상자의 외접원이 상대 이동을 더해도 닿지 못하면 쓸기도 닿지 못한다(삼각 부등식).
            const float32 reach = move._from._halfExtents.getLength() + other._from._halfExtents.getLength() + relativeLength;
            if ( float2::isWithinDistance( move._from._center, other._from._center, reach ) == false )
                continue;
            float32    hitFraction  = 0.0f;
            const bool bEntered     = move._from.sweep( relative, other._from, hitFraction ) && hitFraction > 0.0f;
            const bool bStillInside = bEntered && move._to.overlaps( other._to );
            if ( bEntered == false || bStillInside )
                continue;
            _listSwept.push_back( Internal::makeSweptOverlap( move, other._body, other._userData, hitFraction, other._bTrigger ) );
        }

        // 먼저 닿은 것이 먼저 받는다(총알이 뒤의 적부터 맞지 않는다). 같은 시점끼리는 모은 순서 그대로다.
        VectorUtil::sort<SortStability::Stable>( _listSwept, []( const SweptOverlap2D& lhs, const SweptOverlap2D& rhs )
        { return lhs._hitFraction < rhs._hitFraction; } );
        for ( const SweptOverlap2D& overlap : _listSwept )
        {
            inoutContacts.queueSweptOverlap2D( overlap );
        }
    }
} // namespace sw
