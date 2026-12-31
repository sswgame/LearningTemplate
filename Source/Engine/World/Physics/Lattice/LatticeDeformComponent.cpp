#include "pch.h"

#include "Engine/World/Physics/Lattice/LatticeDeformComponent.h"

#include "Core/Base/atomic.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Mesh/LatticeDeform.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshCache.h"
#include "Engine/Rendering/Graphics/Mesh/MeshDeformProgram.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"
#include "Engine/World/Physics/Field/ForceFieldSubsystem.h"

#include "shared/mesh/mesh_modifier_math.hlsli" // SW_MODIFIER_LATTICE(GPU 실행기와 한 벌)

namespace sw
{
    namespace
    {
        constexpr float32 kLatticeMaxStepSeconds  = 1.0f / 120.0f;            ///< 용수철 적분 한 걸음의 상한
        constexpr float32 kLatticeMaxFrameSeconds = 0.1f;                     ///< 긴 프레임은 잘라 낸다(걸음 수 상한)
        constexpr float32 kRestThreshold          = MathUtil::kCoarseEpsilon; ///< 변위 · 속도가 이 아래면 멎은 것

        float3 divideBySize( const float3& value, const float3& size )
        {
            return float3{ size._x > MathUtil::kEpsilon ? value._x / size._x : 0.0f, size._y > MathUtil::kEpsilon ? value._y / size._y : 0.0f,
                           size._z > MathUtil::kEpsilon ? value._z / size._z : 0.0f };
        }
    } // namespace

    /**
     * @struct LatticeDeformMeshBuild
     * @brief 원본 메시를 복사해 GPU 변형용 메시로 짓는 일 하나입니다. 게임 스레드가 원본을 채워 내고 끝나면 건다(`attachMesh`).
     * @details 놓은 CPU 정점은 파일을 다시 읽어 되돌리므로 워커에서 한다. 버려도 태스크가 자기 참조를 쥐어 끝까지 돈다.
     */
    struct LatticeDeformMeshBuild
    {
        shared_ptr<Mesh> _sourceMesh{};
        shared_ptr<Mesh> _mesh{}; ///< 변형용 메시. 원본의 정점을 읽지 못했으면 nullptr
        atomic<bool>     _bDone{ false };

        void run()
        {
            SW_PROFILE_SCOPE( "LatticeDeform.MeshBuild" );
            _mesh = makeCopy( *_sourceMesh );
            if ( _mesh != nullptr )
                MeshCache::initRHIOnWorker( *_mesh );
            _bDone.store( true, std::memory_order_release );
        }

    private:
        static shared_ptr<Mesh> makeCopy( Mesh& source )
        {
            if ( source.retainCPUVertices() == false )
                return nullptr;
            vector<MeshVertex> listVertex = source.getCPUView().getVertices();
            vector<uint32>     listIndex  = source.getIndices();
            shared_ptr<Mesh>   copy       = Mesh::create( MeshCPUAccess::Keep );
            if ( copy->setGeometryWithTangents( std::move( listVertex ), std::move( listIndex ) ) == false || copy->setSections( source.getSections() ) == false )
                return nullptr;
            copy->setGPUMorphEnabled( true );
            return copy;
        }
    };

    LatticeDeformComponent::LatticeDeformComponent( GameObject& owner )
        : Component{ owner }
        , _bLoopSquash{ SW_FALSE }
        , _bAnchorBase{ SW_TRUE }
        , _bSquashPlaying{ SW_FALSE }
        , _bAtRest{ SW_FALSE }
        , _bRejected{ SW_FALSE }
        , _reserved{ 0 }
        , _listOffset{}
        , _listVelocity{}
        , _listAcceleration{}
        , _sourceMesh{}
        , _deformMesh{}
        , _meshBuild{}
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
        _meshBuild.reset();
        Component::onEndPlay();
    }

    void LatticeDeformComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _bRejected != SW_FALSE )
            return;
        const bool   bWasAtRest = _bAtRest != SW_FALSE;
        const size_t pointCount = static_cast<size_t>( getCountX() ) * getCountY() * getCountZ();
        const bool   bPushed    = collectAcceleration( _listAcceleration );
        const bool   bAwake     = bWasAtRest == false || _listOffset.size() != pointCount;
        if ( bAwake || bPushed )
            step( context.getDeltaTime().count(), _listAcceleration ); // 멎은 격자는 미는 힘이 생길 때까지 적분하지 않는다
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
        vector<float3> listIdentity;
        LatticeDeform::populateIdentity( getCountX(), getCountY(), getCountZ(), listIdentity );
        for ( size_t index = 0; index < listIdentity.size() && index < _listVelocity.size(); ++index )
        {
            const float3  position = float3::transform( _boxMin + float3::multiply( listIdentity[index], size ), world );
            const float32 weight   = MathUtil::saturate( 1.0f - float3::getDistance( position, center ) / radius );
            _listVelocity[index] += push * weight;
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
        if ( _squashCurve._listKey.empty() )
            return;
        _squashTime     = 0.0f;
        _bSquashPlaying = SW_TRUE;
        _bAtRest        = SW_FALSE;
    }

    void LatticeDeformComponent::step( float32 deltaSeconds, const vector<float3>& listAcceleration )
    {
        const size_t pointCount = static_cast<size_t>( getCountX() ) * getCountY() * getCountZ();
        if ( _listOffset.size() != pointCount )
            resetLattice();
        const float32 frameSeconds = MathUtil::min( MathUtil::max( deltaSeconds, 0.0f ), kLatticeMaxFrameSeconds );
        const size_t  countX       = static_cast<size_t>( getCountX() );
        const size_t  countY       = static_cast<size_t>( getCountY() );
        float32       remaining    = frameSeconds;
        while ( remaining > 0.0f )
        {
            // 마지막 걸음은 남은 만큼만 가고 그만큼 뺀다 — 남은 시간이 정확히 0 이 되어 걸음 수가 반올림에 매이지 않는다
            const float32 stepSeconds = MathUtil::min( remaining, kLatticeMaxStepSeconds );
            remaining -= stepSeconds;
            for ( size_t index = 0; index < pointCount; ++index )
            {
                const bool bAnchored = _bAnchorBase != SW_FALSE && ( index / countX ) % countY == 0;
                if ( bAnchored )
                    continue;
                float3 acceleration = _listOffset[index] * -_stiffness - _listVelocity[index] * _damping;
                if ( index < listAcceleration.size() )
                    acceleration += listAcceleration[index];
                // 속도를 먼저 올린다(반암시 오일러 — 용수철이 발산하지 않는다)
                _listVelocity[index] += acceleration * stepSeconds;
                _listOffset[index] += _listVelocity[index] * stepSeconds;
                const float32 length = _listOffset[index].getLength();
                if ( length > _maxOffset && length > 0.0f )
                    _listOffset[index] = _listOffset[index] * ( _maxOffset / length );
            }
        }
        if ( _bSquashPlaying != SW_FALSE && _squashCurve._listKey.empty() == false )
        {
            _squashTime += frameSeconds;
            const float32 endTime = _squashCurve._listKey.back()._time;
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
            bRest = _listOffset[index].getLength() < kRestThreshold &&
                    _listVelocity[index].getLength() < kRestThreshold;
        }
        if ( bRest )
        {
            for ( size_t index = 0; index < pointCount; ++index )
            {
                _listOffset[index]   = float3{};
                _listVelocity[index] = float3{};
            }
        }
        _bAtRest = bRest ? SW_TRUE : SW_FALSE;
    }

    void LatticeDeformComponent::rebuildControlPoints( vector<float3>& outListPoint ) const
    {
        LatticeDeform::populateIdentity( getCountX(), getCountY(), getCountZ(), outListPoint );
        float32 squash = 0.0f;
        if ( _bSquashPlaying != SW_FALSE )
        {
            const optional<float32> value = _squashCurve.evaluate( _squashTime );
            if ( value.has_value() )
                squash = value.value();
        }
        for ( size_t index = 0; index < outListPoint.size(); ++index )
        {
            float3& point = outListPoint[index];
            // 윗면은 높이 비율만큼 내려가고 옆면은 그만큼 부푼다
            const float3 bulge{ ( point._x - 0.5f ) * squash, -point._y * squash, ( point._z - 0.5f ) * squash };
            point += bulge;
            if ( index < _listOffset.size() )
                point += _listOffset[index];
        }
    }

    void LatticeDeformComponent::resetLattice()
    {
        const size_t pointCount = static_cast<size_t>( getCountX() ) * getCountY() * getCountZ();
        _listOffset.clear();
        _listVelocity.clear();
        _listOffset.resize( pointCount );
        _listVelocity.resize( pointCount );
        _bAtRest = SW_FALSE;
    }

    float32 LatticeDeformComponent::computeMaxOffset() const
    {
        float32 result = 0.0f;
        for ( const float3& offset : _listOffset )
        {
            result = MathUtil::max( result, offset.getLength() );
        }
        return result;
    }

    float3 LatticeDeformComponent::toBoxRatio( const float3& worldVector, const float4x4& world, const float3& boxSize )
    {
        return divideBySize( float3::transformVector( worldVector, world.inverseAffine() ), boxSize );
    }

    void LatticeDeformComponent::rebuildProgram( const AABB& box, int32 countX, int32 countY, int32 countZ, const vector<float3>& listPoint, vector<float4>& outListProgram )
    {
        outListProgram.clear();
        outListProgram.push_back( float4{ 1.0f, 0.0f, 0.0f, 0.0f } ); // 머리: 기록 하나
        const size_t recordStart = MeshDeformProgram::appendRecord( outListProgram, SW_MODIFIER_LATTICE, 0u, box, float4x4{} );
        const size_t paramStart  = outListProgram.size();
        // 매개변수는 해상도 셋(에디터 모디파이어와 같은 배치), 그 뒤가 입력 블록이다
        outListProgram.push_back( float4{ static_cast<float32>( countX ), 0.0f, 0.0f, 0.0f } );
        outListProgram.push_back( float4{ static_cast<float32>( countY ), 0.0f, 0.0f, 0.0f } );
        outListProgram.push_back( float4{ static_cast<float32>( countZ ), 0.0f, 0.0f, 0.0f } );
        LatticeDeform::packInputs( box, countX, countY, countZ, listPoint, outListProgram );
        outListProgram[recordStart]._y = static_cast<float32>( outListProgram.size() - paramStart );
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
        if ( bUnsupported )
        {
            SW_LOG_ERROR_ID( "LatticeDeform.MeshUnsupported", "격자 변형은 스킨 없고 구간이 하나 이하인 메시만 받습니다: %#", getOwner().getName().c_str() );
            _bRejected = SW_TRUE;
            return false;
        }
        if ( _meshBuild == nullptr || _meshBuild->_sourceMesh != source )
            startMeshBuild( source );
        if ( _meshBuild->_bDone.load( std::memory_order_acquire ) == false )
            return false; // 걸 때까지 원본을 그린다. 틱마다 다시 묻는다
        const shared_ptr<Mesh> copy = _meshBuild->_mesh;
        _meshBuild.reset();
        if ( copy == nullptr )
        {
            SW_LOG_ERROR_ID( "LatticeDeform.MeshUnreadable", "격자 변형이 원본 메시의 정점을 복사하지 못했습니다: %#", getOwner().getName().c_str() );
            _bRejected = SW_TRUE;
            return false;
        }

        _boxMin             = copy->getLocalBoundsMin();
        _boxMax             = copy->getLocalBoundsMax();
        _sourceMesh         = source;
        _deformMesh         = copy;
        _sourceBoundsRadius = meshComponent.getBoundsRadius();
        meshComponent.setMesh( copy );
        // 컬링은 CPU 가 아는 휴지 모양을 보므로 최대 변위만큼 넓힌다
        meshComponent.setBoundsRadius( _sourceBoundsRadius + _maxOffset * ( _boxMax - _boxMin ).getLength() );
        return true;
    }

    void LatticeDeformComponent::startMeshBuild( const shared_ptr<Mesh>& source )
    {
        const shared_ptr<LatticeDeformMeshBuild> build = make_shared<LatticeDeformMeshBuild>();
        build->_sourceMesh                             = source;
        _meshBuild                                     = build;
        if ( FrameJob::isBackgroundAvailable() == false )
        {
            build->run(); // 결정적 실행 · 워커 없음: 그 자리에서 짓는다
            return;
        }
        // 파일 메시를 읽으므로 로드 그룹에 넣는다. 핫 리로드가 메시를 제자리에서 바꾸기 전에 이 그룹을 기다린다.
        engine::EngineScopeUtil::getSubsystem<AssetManager>().getLoadJobGroup().launchLoadJob( "LatticeDeformMeshBuild", SW_DELEGATE_LAMBDA( TaskDelegate, [build]()
        { build->run(); } ) );
    }

    bool LatticeDeformComponent::collectAcceleration( vector<float3>& outListAcceleration ) const
    {
        outListAcceleration.clear();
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
        LatticeDeform::populateIdentity( getCountX(), getCountY(), getCountZ(), outListAcceleration );
        for ( float3& value : outListAcceleration )
        {
            const float3 position    = float3::transform( _boxMin + float3::multiply( value, size ), world );
            const float3 airVelocity = forceField.computeAirVelocity( position, float3{} );
            bPushed                  = bPushed || airVelocity.getLengthSquared() > 0.0f;
            value                    = divideBySize( float3::transformVector( airVelocity, worldToLocal ), size ) * _fieldResponse;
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
        vector<float3> listPoint;
        rebuildControlPoints( listPoint );
        vector<float4> listProgram;
        rebuildProgram( AABB{ _boxMin, _boxMax }, getCountX(), getCountY(), getCountZ(), listPoint, listProgram );
        _deformMesh->setGPUDeformProgram( listProgram );
    }
} // namespace sw
