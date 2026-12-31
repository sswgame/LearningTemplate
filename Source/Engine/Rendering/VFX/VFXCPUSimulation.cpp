#include "pch.h"

#include "Engine/Rendering/VFX/VFXCPUSimulation.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/array.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Engine/Base/EngineThreadAccess.h"

#include "shared/effects/vfx_module_math.hlsli"

namespace sw
{
    namespace
    {
        /** @brief 난수 한 줄(입자 하나가 쓰는 splitmix64 수열)입니다. GPU 시뮬레이션이 같은 수열을 만듭니다. */
        struct VFXCPUSimulationInternal
        {
            static constexpr uint32 kRandomWordBits = 64; ///< splitmix64 가 내는 낱말의 비트 수

            /** @brief 정수 난수에서 float 에 정확히 담기는 비트 수입니다. */
            static constexpr uint32 kFloatRandomBits = 24;

            /** @brief 방출기 씨앗과 입자 번호로 정해지는 수열의 시작 상태입니다. 풀 안의 자리와 무관합니다. */
            [[nodiscard]] static uint64 makeParticleState( uint64 emitterSeed, uint64 particleIndex )
            {
                return RandomMix::deriveSeed( RandomMix::mix64( emitterSeed ), particleIndex );
            }

            /** @brief 수열의 다음 값을 [0, 1) 의 float 으로 돌려줍니다. */
            [[nodiscard]] static float32 nextUnitFloat( uint64& inoutState )
            {
                const uint64 bits = RandomMix::splitMix64Next( inoutState ) >> ( kRandomWordBits - kFloatRandomBits );
                return static_cast<float32>( bits ) / static_cast<float32>( 1u << kFloatRandomBits );
            }
        };
    } // namespace

    VFXCPUSimulation::VFXCPUSimulation( shared_ptr<const VFXEmitterDef> pDef, uint64 seed, float32 spawnScale )
        : _clock{ std::move( pDef ), spawnScale }
        , _seed{ seed }
        , _listParticle{}
        , _freeSlot{}
        , _listOrderScratch{}
        , _userValues{}
        , _emitterToSimulation{}
        , _bWarnedPoolFull{ SW_FALSE }
        , _environment{}
        , _simulationToWorld{}
        , _worldToSimulation{}
    {
        SW_ASSERT( getDef()._maxParticles >= 1 );
        SW_ASSERT( getDef().computeSupportedTargets().has( ProcessorType::CPU ) ); // 깊이 충돌 같은 GPU 전용 모듈은 여기 오지 않는다
        _listParticle.reserve( getDef()._maxParticles );
        resetFreeSlots();
    }

    void VFXCPUSimulation::resetFreeSlots()
    {
        const uint32 slotCount = getDef()._maxParticles;
        _freeSlot.clear();
        for ( uint32 slot = slotCount; slot > 0; --slot )
        {
            _freeSlot.push( slot - 1u ); // 작은 번호가 먼저 나가게 큰 번호부터 쌓는다
        }
    }

    void VFXCPUSimulation::restart()
    {
        _listParticle.clear();
        resetFreeSlots();
        _clock.restart();
        // 이미 낸 경고(풀이 참)는 다시 켜지 않는다 — 다시 시작해도 같은 데이터 문제다.
    }

    void VFXCPUSimulation::update( float32 deltaSeconds, const IVFXCollisionScene* pCollision )
    {
        const uint32 stepCount = _clock.takeDueSteps( deltaSeconds );
        for ( uint32 stepIndex = 0; stepIndex < stepCount; ++stepIndex )
        {
            step( constant::time::kDefaultFixedStepSeconds, pCollision );
        }
    }

    void VFXCPUSimulation::rewind( Duration rewound, const IVFXCollisionScene* pCollision )
    {
        const optional<uint64> target = _clock.rewind( rewound );
        if ( target.has_value() == false )
            return;
        _listParticle.clear();
        resetFreeSlots();
        const float32 stepSeconds = constant::time::kDefaultFixedStepSeconds;
        for ( uint64 done = _clock.skipExpiredSteps( 0u, *target, stepSeconds ); done < *target; ++done )
        {
            step( stepSeconds, pCollision );
        }
    }

    void VFXCPUSimulation::step( float32 stepSeconds, const IVFXCollisionScene* pCollision )
    {
        SW_ASSERT( stepSeconds > 0.0f );
        const IVFXCollisionScene* const pActiveCollision = getDef()._collision.needsPhysicsQuery() ? pCollision : nullptr;
        spawnParticles( _clock.spawnStep( stepSeconds ), pActiveCollision );
        integrateStep( stepSeconds, pActiveCollision );
    }

    void VFXCPUSimulation::spawnParticles( const VFXSpawnStep& spawn, const IVFXCollisionScene* pCollision )
    {
        const VFXEmitterDef& def        = getDef();
        const uint32         freeCount  = def._maxParticles - getAliveCount();
        const uint32         spawnCount = MathUtil::min( spawn._count, freeCount );
        if ( spawnCount < spawn._count && _bWarnedPoolFull == false )
        {
            SW_LOG_WARNING_ID( "VFX.PoolFull", "VFX emitter '%#': pool of %# particles is full, dropping new particles", def._name, def._maxParticles );
            _bWarnedPoolFull = SW_TRUE;
        }

        // 풀이 차서 못 만든 입자(뒤쪽 번호)도 시계가 번호를 이미 썼다 — 풀 상태가 나머지 입자의 난수를 바꾸지 않게 한다.
        const bool bLooksUp = def._collision._openSkyDistance > 0.0f && pCollision != nullptr;
        for ( uint32 firstSpawn = 0; firstSpawn < spawnCount; firstSpawn += IVFXCollisionScene::kMaxSegmentCount )
        {
            const uint32 firstParticle = getAliveCount();
            const uint32 endSpawn      = MathUtil::min( firstSpawn + IVFXCollisionScene::kMaxSegmentCount, spawnCount );
            for ( uint32 spawnIndex = firstSpawn; spawnIndex < endSpawn; ++spawnIndex )
            {
                _listParticle.push_back( makeParticle( spawn._firstParticleIndex + spawnIndex ) );
            }
            if ( bLooksUp )
                removeCoveredParticles( firstParticle, *pCollision );
            for ( uint32 particleIndex = firstParticle; particleIndex < getAliveCount(); ++particleIndex )
            {
                (void)_freeSlot.tryPop( _listParticle[particleIndex]._instanceSlot ); // spawnCount 가 빈 칸 수 이하라 늘 있다
            }
        }
    }

    VFXCPUSimulation::Particle VFXCPUSimulation::makeParticle( uint64 particleIndex ) const
    {
        const VFXEmitterDef& def   = getDef();
        uint64               state = VFXCPUSimulationInternal::makeParticleState( _seed, particleIndex );

        Particle particle{};
        particle._particleIndex = particleIndex;
        particle._lifetime      = MathUtil::lerpDelta( def._lifetimeMin.toSecondsFloat32(), def._lifetimeMax.toSecondsFloat32(), VFXCPUSimulationInternal::nextUnitFloat( state ) );
        particle._velocity._x   = MathUtil::lerpDelta( def._velocityMin._x, def._velocityMax._x, VFXCPUSimulationInternal::nextUnitFloat( state ) );
        particle._velocity._y   = MathUtil::lerpDelta( def._velocityMin._y, def._velocityMax._y, VFXCPUSimulationInternal::nextUnitFloat( state ) );
        particle._velocity._z   = MathUtil::lerpDelta( def._velocityMin._z, def._velocityMax._z, VFXCPUSimulationInternal::nextUnitFloat( state ) );
        // 모양은 속도 뒤의 난수 셋, 회전은 그 뒤 둘이다. 모양과 무관하게 늘 셋을 써서 회전의 수열이 모양에 따라 바뀌지 않는다(GPU makeParticle 과 같은 순서).
        const float32 shapeU0 = VFXCPUSimulationInternal::nextUnitFloat( state );
        const float32 shapeU1 = VFXCPUSimulationInternal::nextUnitFloat( state );
        const float32 shapeU2 = VFXCPUSimulationInternal::nextUnitFloat( state );
        float3        outward{};
        particle._position = def._shape.computeOffset( shapeU0, shapeU1, shapeU2, outward );
        particle._velocity += outward * def._shape._outwardSpeed;
        particle._angle           = MathUtil::lerpDelta( def._rotation._angleMin, def._rotation._angleMax, VFXCPUSimulationInternal::nextUnitFloat( state ) );
        particle._angularVelocity = MathUtil::lerpDelta( def._rotation._angularVelocityMin, def._rotation._angularVelocityMax, VFXCPUSimulationInternal::nextUnitFloat( state ) );
        particle._position        = float3::transform( particle._position, _emitterToSimulation );
        particle._velocity        = float3::transformVector( particle._velocity, _emitterToSimulation );
        return particle;
    }

    void VFXCPUSimulation::removeCoveredParticles( uint32 firstParticle, const IVFXCollisionScene& collision )
    {
        // 트인 하늘에서만 태어난다(강수) — 지붕이 생성 상자보다 높은 실내에서 비가 생기지 않는다. 생성은 초당 수백이라 한 번의 광선은 단계마다의 충돌보다 싸다
        // (언리얼 · 유니티 강수가 위에서 내려다본 가림 깊이를 보는 자리 — 물리 광선이라 따로 그리지 않는다).
        const VFXCollisionDef&                                                   rule  = getDef()._collision;
        const uint32                                                             count = getAliveCount() - firstParticle;
        array<IVFXCollisionScene::Segment, IVFXCollisionScene::kMaxSegmentCount> arrSegment{};
        for ( uint32 index = 0; index < count; ++index )
        {
            arrSegment[index]._from = _listParticle[firstParticle + index]._position;
            arrSegment[index]._to   = arrSegment[index]._from + float3{ 0.0f, rule._openSkyDistance, 0.0f };
        }
        array<IVFXCollisionScene::Hit, IVFXCollisionScene::kMaxSegmentCount> arrRoof{};
        const uint32                                                         roofCount = collision.raycastSegments( span<const IVFXCollisionScene::Segment>{ arrSegment.data(), count }, rule._layerMask, arrRoof );
        uint32                                                               roofIndex = 0;
        uint32                                                               keptCount = 0;
        for ( uint32 index = 0; index < count; ++index )
        {
            if ( roofIndex < roofCount && arrRoof[roofIndex]._segmentIndex == index )
            {
                ++roofIndex;
                continue;
            }
            _listParticle[firstParticle + keptCount] = _listParticle[firstParticle + index];
            ++keptCount;
        }
        _listParticle.resize( firstParticle + keptCount );
    }

    void VFXCPUSimulation::integrateStep( float32 stepSeconds, const IVFXCollisionScene* pCollision )
    {
        // 입자마다 같은 값은 한 번만 구한다. GPU 와 같이, 바람 · 힘장에서 받을 것이 없으면 행렬 왕복도 하지 않는다.
        const VFXEmitterDef&                        def          = getDef();
        const float3                                gravityDelta = def._gravity * stepSeconds;
        const float32                               dragFactor   = def._force.computeDragFactor( stepSeconds );
        const uint32                                fieldCount   = def._force.computeFieldCount( static_cast<uint32>( _environment._listForce.size() ) );
        const bool                                  bEnvironment = def._force._windResponse > 0.0f || fieldCount > 0u;
        const span<const shadermath::VFXForceField> listField{ _environment._listForce.data(), fieldCount };
        const float3                                worldGravity  = bEnvironment ? float3::transformVector( def._gravity, _simulationToWorld ) : float3::Zero;
        const uint32                                particleCount = getAliveCount();
        // 목록의 주소는 한 번만 꺼낸다 — 검사 구성의 `vector` 는 읽기마다 원자 값을 고친다.
        Particle* const pParticle = _listParticle.data();
        // 읽는 것: 방출기 정의 · 힘장 · 행렬 · 물리 씬. 쓰는 것: 제 블록의 입자뿐이다. 블록 경계는 입자 수로만 정해져 워커 수와 무관하게 결과가 같다.
        const uint32 blockTotal = MathUtil::divideAndRoundUp( particleCount, IVFXCollisionScene::kMaxSegmentCount );
        EngineThreadAccess::parallelFor( blockTotal, ParallelSchedule::byCost(),
                                         [this, &def, &gravityDelta, &worldGravity, &listField, pParticle, pCollision, particleCount, dragFactor, stepSeconds, bEnvironment]( uint32 start, uint32 end )
        {
            for ( uint32 blockIndex = start; blockIndex < end; ++blockIndex )
            {
                const uint32                                                             firstParticle = blockIndex * IVFXCollisionScene::kMaxSegmentCount;
                const uint32                                                             blockCount    = MathUtil::min( IVFXCollisionScene::kMaxSegmentCount, particleCount - firstParticle );
                array<IVFXCollisionScene::Segment, IVFXCollisionScene::kMaxSegmentCount> arrSegment{};
                for ( uint32 index = 0; index < blockCount; ++index )
                {
                    Particle& particle      = pParticle[firstParticle + index];
                    arrSegment[index]._from = particle._position;
                    particle._velocity += gravityDelta;
                    particle._velocity += def._force.computeTurbulence( particle._position ) * stepSeconds;
                    particle._velocity = particle._velocity * dragFactor;
                    if ( bEnvironment )
                        applyForceEnvironment( particle, worldGravity, listField, stepSeconds );
                    particle._position += particle._velocity * stepSeconds;
                    particle._age += stepSeconds;
                    arrSegment[index]._to = particle._position;
                }
                if ( pCollision != nullptr )
                    resolveCollisions( span<Particle>{ pParticle + firstParticle, blockCount }, span<const IVFXCollisionScene::Segment>{ arrSegment.data(), blockCount }, *pCollision );
            }
        } );

        // 제거는 풀의 차례와 빈 칸 목록을 바꾸므로 이 스레드가 앞에서부터 한다.
        uint32 aliveCount    = particleCount;
        uint32 particleIndex = 0;
        while ( particleIndex < aliveCount )
        {
            Particle& particle = pParticle[particleIndex];
            if ( particle._age < particle._lifetime )
            {
                ++particleIndex;
                continue;
            }
            // 칸을 빈 칸 목록에 돌려주고 마지막 입자와 바꿔 지운다. 바뀐 입자는 아직 보지 않았으므로 같은 자리를 다시 본다.
            _freeSlot.push( particle._instanceSlot );
            --aliveCount;
            particle = pParticle[aliveCount];
        }
        _listParticle.resize( aliveCount );
    }

    void VFXCPUSimulation::applyForceEnvironment( Particle& particle, const float3& gravity, span<const shadermath::VFXForceField> listField, float32 stepSeconds ) const
    {
        const VFXForceDef& force    = getDef()._force;
        const float3       position = float3::transform( particle._position, _simulationToWorld );
        float3             velocity = float3::transformVector( particle._velocity, _simulationToWorld );
        velocity                    = shadermath::VFXModuleMath::applyWind( velocity, _environment._windVelocity, force._windResponse, stepSeconds );
        for ( const shadermath::VFXForceField& field : listField )
        {
            velocity = shadermath::VFXModuleMath::applyField( field, position, velocity, gravity, force._fieldScale, stepSeconds );
        }
        particle._velocity = float3::transformVector( velocity, _worldToSimulation );
    }

    void VFXCPUSimulation::resolveCollisions( span<Particle> listParticle, span<const IVFXCollisionScene::Segment> listSegment, const IVFXCollisionScene& collision ) const
    {
        const VFXCollisionDef&                                               rule = getDef()._collision;
        array<IVFXCollisionScene::Hit, IVFXCollisionScene::kMaxSegmentCount> arrHit{};
        const uint32                                                         hitCount = collision.raycastSegments( listSegment, rule._layerMask, arrHit );
        for ( uint32 hitIndex = 0; hitIndex < hitCount; ++hitIndex )
        {
            const IVFXCollisionScene::Hit& hit      = arrHit[hitIndex];
            Particle&                      particle = listParticle[hit._segmentIndex];
            if ( rule._mode == VFXCollisionMode::Kill )
            {
                particle._age = particle._lifetime;
                continue;
            }
            // 튀기: 법선 성분은 뒤집어 반발 계수만큼, 접선 성분은 마찰만큼 줄인다. 위치는 닿은 점에서 살짝 띄운다(남은 이동은 버린다 — 한 단계에 한 번만 튄다).
            particle._velocity = shadermath::VFXModuleMath::computeBounceVelocity( particle._velocity, hit._normal, rule._restitution, rule._friction );
            particle._position = hit._point + hit._normal * VFXCollisionDef::kSurfaceSkin;
        }
    }

    void VFXCPUSimulation::writeParticles( vector<GPUParticle>& outListParticle ) const
    {
        const VFXEmitterDef&  def           = getDef();
        const uint32          particleCount = getAliveCount();
        const Particle* const pParticle     = _listParticle.data();
        outListParticle.resize( particleCount );
        // 띠는 태어난 순서로 잇는다. 풀 안의 자리는 지우기(마지막과 바꾸기)마다 섞이므로 번호로 다시 줄 세운다. 순서 배열은 띠에만 필요하다.
        const bool      bRibbon   = def._renderMode == VFXRenderMode::Ribbon;
        vector<uint32>& listOrder = _listOrderScratch;
        if ( bRibbon )
        {
            listOrder.resize( particleCount );
            for ( uint32 slot = 0; slot < particleCount; ++slot )
            {
                listOrder[slot] = slot;
            }
            VectorUtil::sort( listOrder, [pParticle]( uint32 slotA, uint32 slotB )
            { return pParticle[slotA]._particleIndex < pParticle[slotB]._particleIndex; } );
        }
        const uint32* const pOrder = bRibbon ? listOrder.data() : nullptr;
        // 커브는 같은 효과를 쓰는 모든 방출기가 함께 읽는다 — 뷰를 한 번만 꺼낸다(입자마다 꺼내면 검사 구성에서 워커들이 한 캐시 라인을 다툰다, `FloatCurve::evaluateKeys`).
        const span<const FloatCurveKey> listSizeKey  = def._sizeOverLife._listKey;
        const span<const FloatCurveKey> listRedKey   = def._colorOverLife._red._listKey;
        const span<const FloatCurveKey> listGreenKey = def._colorOverLife._green._listKey;
        const span<const FloatCurveKey> listBlueKey  = def._colorOverLife._blue._listKey;
        const span<const FloatCurveKey> listAlphaKey = def._colorOverLife._alpha._listKey;
        // 읽는 것: 입자 · 순서 · 커브 뷰 · 사용자 값. 쓰는 것: 제 출력 칸 하나뿐이다.
        EngineThreadAccess::parallelFor( span<GPUParticle>( outListParticle ), ParallelSchedule::byCost(),
                                         [&userValues = _userValues, pParticle, pOrder, listSizeKey, listRedKey, listGreenKey, listBlueKey, listAlphaKey]( uint32 orderIndex, GPUParticle& output )
        {
            const Particle& particle = pParticle[pOrder != nullptr ? pOrder[orderIndex] : orderIndex];
            // 수명이 다한 입자는 `integrateStep` 이 지우므로 비율은 늘 0..1 이고, 데이터 검증이 커브 키를 보장한다.
            const float32 lifeRatio = particle._age / particle._lifetime;
            output._positionSize    = float4( particle._position, *FloatCurve::evaluateKeys( listSizeKey, lifeRatio ) * userValues._sizeScale );
            output._color           = float4( *FloatCurve::evaluateKeys( listRedKey, lifeRatio ) * userValues._tint._x, *FloatCurve::evaluateKeys( listGreenKey, lifeRatio ) * userValues._tint._y,
                                              *FloatCurve::evaluateKeys( listBlueKey, lifeRatio ) * userValues._tint._z, *FloatCurve::evaluateKeys( listAlphaKey, lifeRatio ) * userValues._tint._w );
            output._rotationLife    = float4( shadermath::VFXModuleMath::computeRotationAngle( particle._angle, particle._angularVelocity, particle._age ), lifeRatio, 0.0f, 0.0f );
            output._velocity        = float4( particle._velocity, 0.0f );
        } );
    }

    void VFXCPUSimulation::writeInstanceSlots( vector<uint32>& outListSlot ) const
    {
        SW_ASSERT( getDef()._renderMode != VFXRenderMode::Ribbon ); // 띠는 `writeParticles` 가 번호 순으로 줄 세운다 — 순서가 맞지 않는다
        outListSlot.clear();
        outListSlot.reserve( _listParticle.size() );
        for ( const Particle& particle : _listParticle )
        {
            outListSlot.push_back( particle._instanceSlot );
        }
    }
} // namespace sw
