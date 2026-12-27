#include "pch.h"

#include "Engine/World/Physics/Lattice/LatticeDeformComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/Mesh/LatticeDeform.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshDeformProgram.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Field/ForceFieldSubsystem.h"

#include "shared/mesh/mesh_modifier_math.hlsli" // SW_MODIFIER_LATTICE(GPU 실행기와 한 벌)

namespace sw
{
    namespace
    {
        struct LatticeDeformComponentInternal
        {
            static constexpr float32 kMaxStepSeconds  = 1.0f / 120.0f;            ///< 용수철 적분 한 걸음의 상한
            static constexpr float32 kMaxFrameSeconds = 0.1f;                     ///< 긴 프레임은 잘라 낸다(걸음 수 상한)
            static constexpr float32 kRestThreshold   = MathUtil::kCoarseEpsilon; ///< 변위 · 속도가 이 아래면 멎은 것

            static float3 divideBySize( const float3& value, const float3& size )
            {
                return float3{ size._x > MathUtil::kEpsilon ? value._x / size._x : 0.0f, size._y > MathUtil::kEpsilon ? value._y / size._y : 0.0f,
                               size._z > MathUtil::kEpsilon ? value._z / size._z : 0.0f };
            }
        };
    } // namespace

    LatticeDeformComponent::LatticeDeformComponent( GameObject& owner )
        : Component{ owner }
        , _bLoopSquash{ SW_FALSE }
        , _bAnchorBase{ SW_TRUE }
        , _bSquashPlaying{ SW_FALSE }
        , _bAtRest{ SW_FALSE }
        , _bRejected{ SW_FALSE }
        , _reserved{ 0 }
        , _offsets{}
        , _velocities{}
        , _accelerations{}
        , _sourceMesh{}
        , _deformMesh{}
    {
    }

    void LatticeDeformComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _bRejected = SW_FALSE;
        resetLattice();
        playSquash();
    }

    void LatticeDeformComponent::onEndPlay()
    {
        MeshComponent* pMesh = getOwner().getComponent<MeshComponent>();
        if ( pMesh != nullptr && isAttached( *pMesh ) )
        {
            pMesh->setMesh( _sourceMesh );
            pMesh->setBoundsRadius( _sourceBoundsRadius );
        }
        _deformMesh.reset();
        _sourceMesh.reset();
        Component::onEndPlay();
    }

    void LatticeDeformComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _bRejected != SW_FALSE )
            return;
        const bool   bWasAtRest = _bAtRest != SW_FALSE;
        const size_t pointCount = static_cast<size_t>( getCountX() ) * getCountY() * getCountZ();
        const bool   bPushed    = collectAcceleration( _accelerations );
        const bool   bAwake     = bWasAtRest == false || _offsets.size() != pointCount;
        if ( bAwake || bPushed )
            step( context.getDeltaTime().count(), _accelerations ); // 멎은 격자는 미는 힘이 생길 때까지 적분하지 않는다
        // 멎어 있고 이미 걸었으면 올리지 않는다
        const MeshComponent* pMesh   = getOwner().getComponent<MeshComponent>();
        const bool           bStayed = bWasAtRest && isAtRest();
        const bool           bDrawn  = pMesh != nullptr && isAttached( *pMesh );
        if ( bStayed && bDrawn )
            return;
        context.deferPostTickOnComponent( *this, []( LatticeDeformComponent& lattice )
        { lattice.uploadProgram(); } );
    }

    void LatticeDeformComponent::applyImpulse( const float3& center, float32 radius, const float3& velocity )
    {
        const MeshComponent* pMesh  = getOwner().getComponent<MeshComponent>();
        const bool           bReady = pMesh != nullptr && _deformMesh != nullptr;
        if ( bReady == false || radius <= 0.0f )
            return;
        const float4x4 world = pMesh->getWorldMatrix();
        const float3   size  = _boxMax - _boxMin;
        const float3   push  = toBoxRatio( velocity, world, size );
        vector<float3> identities;
        LatticeDeform::populateIdentity( getCountX(), getCountY(), getCountZ(), identities );
        for ( size_t index = 0; index < identities.size() && index < _velocities.size(); ++index )
        {
            const float3  position = float3::transform( _boxMin + float3::multiply( identities[index], size ), world );
            const float32 weight   = MathUtil::saturate( 1.0f - float3::getDistance( position, center ) / radius );
            _velocities[index] += push * weight;
        }
        _bAtRest = SW_FALSE;
    }

    void LatticeDeformComponent::applyHit( const float3& sourcePosition )
    {
        const MeshComponent* pMesh = getOwner().getComponent<MeshComponent>();
        if ( pMesh == nullptr || _deformMesh == nullptr )
            return;
        const float4x4 world     = pMesh->getWorldMatrix();
        const float3   center    = float3::transform( ( _boxMin + _boxMax ) * 0.5f, world );
        const float3   direction = ( center - sourcePosition ).normalized();
        const float32  reach     = float3::transformVector( _boxMax - _boxMin, world ).getLength();
        applyImpulse( center - direction * ( reach * 0.5f ), reach, direction * _hitSpeed );
        playSquash();
    }

    void LatticeDeformComponent::playSquash()
    {
        if ( _squashCurve._keys.empty() )
            return;
        _squashTime     = 0.0f;
        _bSquashPlaying = SW_TRUE;
        _bAtRest        = SW_FALSE;
    }

    void LatticeDeformComponent::step( float32 deltaSeconds, const vector<float3>& accelerations )
    {
        const size_t pointCount = static_cast<size_t>( getCountX() ) * getCountY() * getCountZ();
        if ( _offsets.size() != pointCount )
            resetLattice();
        const float32 frameSeconds = MathUtil::min( MathUtil::max( deltaSeconds, 0.0f ), LatticeDeformComponentInternal::kMaxFrameSeconds );
        const size_t  countX       = static_cast<size_t>( getCountX() );
        const size_t  countY       = static_cast<size_t>( getCountY() );
        float32       remaining    = frameSeconds;
        while ( remaining > 0.0f )
        {
            // 마지막 걸음은 남은 만큼만 가고 그만큼 뺀다 — 남은 시간이 정확히 0 이 되어 걸음 수가 반올림에 매이지 않는다
            const float32 stepSeconds = MathUtil::min( remaining, LatticeDeformComponentInternal::kMaxStepSeconds );
            remaining -= stepSeconds;
            for ( size_t index = 0; index < pointCount; ++index )
            {
                const bool bAnchored = _bAnchorBase != SW_FALSE && ( index / countX ) % countY == 0;
                if ( bAnchored )
                    continue;
                float3 acceleration = _offsets[index] * -_stiffness - _velocities[index] * _damping;
                if ( index < accelerations.size() )
                    acceleration += accelerations[index];
                // 속도를 먼저 올린다(반암시 오일러 — 용수철이 발산하지 않는다)
                _velocities[index] += acceleration * stepSeconds;
                _offsets[index] += _velocities[index] * stepSeconds;
                const float32 length = _offsets[index].getLength();
                if ( length > _maxOffset && length > 0.0f )
                    _offsets[index] = _offsets[index] * ( _maxOffset / length );
            }
        }
        if ( _bSquashPlaying != SW_FALSE && _squashCurve._keys.empty() == false )
        {
            _squashTime += frameSeconds;
            const float32 endTime = _squashCurve._keys.back()._time;
            if ( _squashTime >= endTime )
            {
                if ( _bLoopSquash != SW_FALSE && endTime > 0.0f )
                    _squashTime = MathUtil::fmod( _squashTime, endTime );
                else
                    _bSquashPlaying = SW_FALSE;
            }
        }
        _peakOffset = MathUtil::max( _peakOffset, computeMaxOffset() );

        bool bRest = _bSquashPlaying == SW_FALSE;
        for ( size_t index = 0; bRest && index < pointCount; ++index )
        {
            bRest = _offsets[index].getLength() < LatticeDeformComponentInternal::kRestThreshold &&
                    _velocities[index].getLength() < LatticeDeformComponentInternal::kRestThreshold;
        }
        if ( bRest )
        {
            for ( size_t index = 0; index < pointCount; ++index )
            {
                _offsets[index]    = float3{};
                _velocities[index] = float3{};
            }
        }
        _bAtRest = bRest ? SW_TRUE : SW_FALSE;
    }

    void LatticeDeformComponent::rebuildControlPoints( vector<float3>& outPoints ) const
    {
        LatticeDeform::populateIdentity( getCountX(), getCountY(), getCountZ(), outPoints );
        float32 squash = 0.0f;
        if ( _bSquashPlaying != SW_FALSE )
        {
            const optional<float32> value = _squashCurve.evaluate( _squashTime );
            if ( value.has_value() )
                squash = value.value();
        }
        for ( size_t index = 0; index < outPoints.size(); ++index )
        {
            float3& point = outPoints[index];
            // 윗면은 높이 비율만큼 내려가고 옆면은 그만큼 부푼다
            const float3 bulge{ ( point._x - 0.5f ) * squash, -point._y * squash, ( point._z - 0.5f ) * squash };
            point += bulge;
            if ( index < _offsets.size() )
                point += _offsets[index];
        }
    }

    void LatticeDeformComponent::resetLattice()
    {
        const size_t pointCount = static_cast<size_t>( getCountX() ) * getCountY() * getCountZ();
        _offsets.clear();
        _velocities.clear();
        _offsets.resize( pointCount );
        _velocities.resize( pointCount );
        _bAtRest = SW_FALSE;
    }

    float32 LatticeDeformComponent::computeMaxOffset() const
    {
        float32 result = 0.0f;
        for ( const float3& offset : _offsets )
        {
            result = MathUtil::max( result, offset.getLength() );
        }
        return result;
    }

    float3 LatticeDeformComponent::toBoxRatio( const float3& worldVector, const float4x4& world, const float3& boxSize )
    {
        return LatticeDeformComponentInternal::divideBySize( float3::transformVector( worldVector, world.inverseAffine() ), boxSize );
    }

    void LatticeDeformComponent::rebuildProgram( const AABB& box, int32 countX, int32 countY, int32 countZ, const vector<float3>& points, vector<float4>& outPrograms )
    {
        outPrograms.clear();
        outPrograms.push_back( float4{ 1.0f, 0.0f, 0.0f, 0.0f } ); // 머리: 기록 하나
        const size_t recordStart = MeshDeformProgram::appendRecord( outPrograms, SW_MODIFIER_LATTICE, 0u, box, float4x4{} );
        const size_t paramStart  = outPrograms.size();
        // 매개변수는 해상도 셋(에디터 모디파이어와 같은 배치), 그 뒤가 입력 블록이다
        outPrograms.push_back( float4{ static_cast<float32>( countX ), 0.0f, 0.0f, 0.0f } );
        outPrograms.push_back( float4{ static_cast<float32>( countY ), 0.0f, 0.0f, 0.0f } );
        outPrograms.push_back( float4{ static_cast<float32>( countZ ), 0.0f, 0.0f, 0.0f } );
        LatticeDeform::packInputs( box, countX, countY, countZ, points, outPrograms );
        outPrograms[recordStart]._y = static_cast<float32>( outPrograms.size() - paramStart );
    }

    int32 LatticeDeformComponent::getCountX() const
    {
        return LatticeDeform::clampResolution( static_cast<int32>( _resolutionX ) );
    }
    int32 LatticeDeformComponent::getCountY() const
    {
        return LatticeDeform::clampResolution( static_cast<int32>( _resolutionY ) );
    }
    int32 LatticeDeformComponent::getCountZ() const
    {
        return LatticeDeform::clampResolution( static_cast<int32>( _resolutionZ ) );
    }

    bool LatticeDeformComponent::isAttached( const MeshComponent& meshComponent ) const
    {
        return _deformMesh != nullptr && meshComponent.getRawMesh() == _deformMesh.get();
    }

    bool LatticeDeformComponent::attachMesh( MeshComponent& meshComponent )
    {
        const shared_ptr<Mesh> source = meshComponent.getMesh();
        if ( source == nullptr )
            return false; // 아직 읽는 중
        const bool bUnsupported = source->hasSkin() || source->getSections().size() > 1;
        if ( bUnsupported || source->retainCPUVertices() == false )
        {
            SW_LOG_ERROR_ID( "LatticeDeform.MeshUnsupported", "격자 변형은 스킨 없고 구간이 하나 이하인 메시만 받습니다: %#", getOwner().getName().c_str() );
            _bRejected = SW_TRUE;
            return false;
        }
        vector<MeshVertex> vertices = source->getCPUView().getVertices();
        vector<uint32>     indices  = source->getIndices();
        AABB               box      = AABB::empty();
        for ( const MeshVertex& vertex : vertices )
        {
            box = box.unionWith( vertex.getPosition() );
        }
        shared_ptr<Mesh> copy = Mesh::create( MeshCPUAccess::Keep );
        if ( copy->setGeometryWithTangents( std::move( vertices ), std::move( indices ) ) == false || copy->setSections( source->getSections() ) == false )
        {
            _bRejected = SW_TRUE;
            return false;
        }
        copy->setGPUMorphEnabled( true );

        _boxMin             = box._min;
        _boxMax             = box._max;
        _sourceMesh         = source;
        _deformMesh         = copy;
        _sourceBoundsRadius = meshComponent.getBoundsRadius();
        meshComponent.setMesh( copy );
        // 컬링은 CPU 가 아는 휴지 모양을 보므로 최대 변위만큼 넓힌다
        meshComponent.setBoundsRadius( _sourceBoundsRadius + _maxOffset * box.getSize().getLength() );
        return true;
    }

    bool LatticeDeformComponent::collectAcceleration( vector<float3>& outAccelerations ) const
    {
        outAccelerations.clear();
        const MeshComponent*     pMesh    = getOwner().getComponent<MeshComponent>();
        const GameObjectManager* pManager = getOwner().getManager();
        const bool               bReady   = pMesh != nullptr && pManager != nullptr;
        const bool               bDriven  = _deformMesh != nullptr && _fieldResponse > 0.0f;
        if ( bReady == false || bDriven == false )
            return false;
        const ForceFieldSubsystem& forceField = pManager->getSubsystem<ForceFieldSubsystem>();
        if ( forceField.hasSource() == false )
            return false;
        const float4x4 world        = pMesh->getWorldMatrix();
        const float4x4 worldToLocal = world.inverseAffine();
        const float3   size         = _boxMax - _boxMin;
        bool           bPushed{ false };
        LatticeDeform::populateIdentity( getCountX(), getCountY(), getCountZ(), outAccelerations );
        for ( float3& value : outAccelerations )
        {
            const float3 position    = float3::transform( _boxMin + float3::multiply( value, size ), world );
            const float3 airVelocity = forceField.computeAirVelocity( position, float3{} );
            bPushed                  = bPushed || airVelocity.getLengthSquared() > 0.0f;
            value                    = LatticeDeformComponentInternal::divideBySize( float3::transformVector( airVelocity, worldToLocal ), size ) * _fieldResponse;
        }
        return bPushed;
    }

    void LatticeDeformComponent::uploadProgram()
    {
        MeshComponent* pMesh = getOwner().getComponent<MeshComponent>();
        if ( pMesh == nullptr || _bRejected != SW_FALSE )
            return;
        if ( isAttached( *pMesh ) == false && attachMesh( *pMesh ) == false )
            return;
        vector<float3> points;
        rebuildControlPoints( points );
        vector<float4> programs;
        rebuildProgram( AABB{ _boxMin, _boxMax }, getCountX(), getCountY(), getCountZ(), points, programs );
        _deformMesh->setGPUDeformProgram( programs );
    }
} // namespace sw
