#include "pch.h"

#include "Engine/World/Physics/Jolt/JoltPhysicsScene.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/World/Physics/Collision/MeshCollisionAsset.h"
#include "Engine/World/Physics/IPhysicsDebugRenderer.h"
#include "Engine/World/Physics/Jolt/JoltJobManager.h"
#include "Engine/World/Physics/Jolt/JoltUtil.h"

#include <Jolt/Jolt.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/StaticArray.h>
#include <Jolt/Geometry/RayAABox.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/CollisionDispatch.h>
#include <Jolt/Physics/Collision/EstimateCollisionResponse.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <Jolt/Physics/Collision/TransformedShape.h>
#include <Jolt/Physics/Constraints/DistanceConstraint.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/PulleyConstraint.h>
#include <Jolt/Physics/Constraints/SliderConstraint.h>
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>
#include <Jolt/Physics/StateRecorderImpl.h>

namespace sw
{
    namespace
    {
        /**
         * @brief 바깥에서 온 상태 · 구운 셰이프 바이트를 Jolt 에 읽어 줍니다. 바이트가 모자라면 남은 자리를 0 으로 채우고 실패로 남습니다.
         * @details `StateRecorderImpl` 은 모자란 자리를 건드리지 않는데, Jolt `ManifoldCache::RestoreState`(v5.7.0)는 초기화하지 않은 수(`uint32 num_manifolds;`)로 읽어 고리를 돈다.
         *          잘린 바이트면 스택에 남은 값만큼 같은 키를 접촉 캐시에 넣어 단언이 난다. 0 이면 고리가 돌지 않고, 부른 쪽이 `IsFailed` 로 거절한다.
         */
        class JoltStateReader final : public JPH::StateRecorder
        {
        public:
            explicit JoltStateReader( span<const uint8> bytes )
                : _bytes{ bytes }
                , _offset{ 0 }
                , _bFailed{ SW_FALSE }
            {
            }

            void ReadBytes( void* pOutData, size_t byteCount ) override
            {
                const size_t readCount = MathUtil::min( byteCount, _bytes.size() - _offset );
                if ( readCount > 0 )
                    Memory::copy( pOutData, _bytes.data() + _offset, readCount );
                if ( readCount < byteCount )
                {
                    Memory::set( static_cast<uint8*>( pOutData ) + readCount, 0, byteCount - readCount );
                    _bFailed = SW_TRUE;
                }
                _offset += readCount;
            }
            /** @brief 읽기 전용입니다. 쓰면 실패로 남습니다. */
            void WriteBytes( const void* /*pData*/, size_t /*byteCount*/ ) override { _bFailed = SW_TRUE; }
            bool IsEOF() const override { return _bFailed == SW_TRUE; }
            bool IsFailed() const override { return _bFailed == SW_TRUE; }

        private:
            span<const uint8> _bytes;
            size_t            _offset;
            uint8             _bFailed : 1;
        };

        /** @brief Jolt 바이너리 셰이프를 바이트 벡터에 씁니다(`PhysicsBackend::cookShape3D`). */
        class JoltByteWriter final : public JPH::StreamOut
        {
        public:
            explicit JoltByteWriter( vector<uint8>& outBytes )
                : _writer{ outBytes }
            {
            }

            void WriteBytes( const void* pData, size_t byteCount ) override { _writer.writeBytes( static_cast<const uint8*>( pData ), byteCount ); }
            bool IsFailed() const override { return _writer.hasFailed(); }

        private:
            ByteWriter _writer;
        };

        struct JoltPhysicsSceneInternal
        {
            /**
             * @brief 볼록 껍질 · 삼각 메시를 점에서 짓습니다. 점을 직접 적은 셰이프와 임포트 · 쿠킹(`PhysicsBackend::cookShape3D`)이 함께 지나, 구운 것과 지은 것이 같습니다.
             * @param density 볼록 껍질의 밀도(삼각 메시는 부피가 없어 쓰지 않는다)
             */
            static JPH::Shape::ShapeResult buildPointShape( PhysicsShapeType3D type, span<const float3> listPoint, span<const uint32> listIndex,
                                                            const JPH::PhysicsMaterial* pMaterial, float32 density )
            {
                if ( type == PhysicsShapeType3D::ConvexHull )
                {
                    JPH::Array<JPH::Vec3> listHullPoint;
                    listHullPoint.reserve( listPoint.size() );
                    for ( const float3& point : listPoint )
                    {
                        listHullPoint.push_back( JoltUtil::toJolt( point ) );
                    }
                    JPH::ConvexHullShapeSettings settings{ listHullPoint, JPH::cDefaultConvexRadius, pMaterial };
                    settings.SetEmbedded();
                    settings.SetDensity( density );
                    return settings.Create();
                }
                JPH::VertexList listVertex;
                listVertex.reserve( listPoint.size() );
                for ( const float3& point : listPoint )
                {
                    listVertex.push_back( JPH::Float3{ point._x, point._y, point._z } );
                }
                JPH::IndexedTriangleList listTriangle;
                listTriangle.reserve( listIndex.size() / 3 );
                for ( size_t index = 0; index + 2 < listIndex.size(); index += 3 )
                {
                    listTriangle.push_back( JPH::IndexedTriangle{ listIndex[index], listIndex[index + 1], listIndex[index + 2], 0 } );
                }
                JPH::PhysicsMaterialList listMaterial;
                listMaterial.push_back( pMaterial );
                JPH::MeshShapeSettings settings{ std::move( listVertex ), std::move( listTriangle ), std::move( listMaterial ) };
                settings.SetEmbedded();
                return settings.Create();
            }

            /** @brief 임포트 · 쿠킹이 구운 바이트를 되살리고 재질과 밀도를 입힙니다(트리 · 껍질을 다시 짓지 않는다). */
            static JPH::Shape::ShapeResult restorePointShape( span<const uint8> bytes, const JPH::PhysicsMaterial* pMaterial, float32 density )
            {
                JPH::Shape::ShapeResult result;
                if ( bytes.empty() )
                {
                    result.SetError( "the collision asset has no cooked shape of this kind (see its cook log)" );
                    return result;
                }
                JoltStateReader reader{ bytes };
                result = JPH::Shape::sRestoreFromBinaryState( reader );
                if ( result.HasError() )
                    return result;
                JPH::Shape* const                         pShape = result.Get().GetPtr();
                const JPH::RefConst<JPH::PhysicsMaterial> material{ pMaterial };
                pShape->RestoreMaterialState( &material, 1 );
                if ( pShape->GetType() == JPH::EShapeType::Convex )
                    static_cast<JPH::ConvexShape*>( pShape )->SetDensity( density );
                return result;
            }

            static constexpr float32 kVelocityLimitRatio  = 0.999f;
            static constexpr float4  kCharacterShapeColor = float4{ 0.9f, 0.4f, 1.0f, 1.0f };

            /** @brief 삼각 메시 바디에 주는 질량 상자의 가장 얇은 변(m)입니다 — 평평한 메시의 질량이 0 이 되지 않게 한다. */
            static constexpr float32 kMinMeshMassBoxSize = 0.1f;
            /** @brief 캐릭터가 미는 충격량의 감쇠 · 겹침 해소 비율입니다 — Jolt `CharacterVirtual::HandleContact` 와 같은 값(그 셈을 확정 단계로 옮겼다). */
            static constexpr float32 kCharacterPushDamping               = 0.9f;
            static constexpr float32 kCharacterPushPenetrationResolution = 0.4f;
            /** @brief 일괄 이동을 나누는 가장 작은 청크 수입니다 — 청크가 하나면 호출 스레드가 바로 돈다. */
            static constexpr uint32 kCharacterChunkSerialThreshold = 2;
            /**
             * @brief 서 있는 캐릭터가 둘레의 깨어 있는 바디 · 정적 바디 · 옮겨진 캐릭터를 살피는 여유(m)입니다(`JoltPhysicsScene::CharacterManager::isResting`). 여기에 계단 높이를 더한다.
             *        Jolt 가 접촉을 미리 잡는 거리(`CharacterVirtualSettings::mPredictiveContactDistance` 0.1)와 패딩(`mCharacterPadding` 0.02)의 합보다 넉넉히 둔다(Jolt 5.7.0 `CharacterVirtual.h`).
             */
            static constexpr float32 kCharacterRestReach = 0.25f;

            static constexpr auto kArrMotionType = EnumArray<PhysicsBodyType, JPH::EMotionType>::makeKeyed( {
                {   PhysicsBodyType::Static,    JPH::EMotionType::Static},
                {PhysicsBodyType::Kinematic, JPH::EMotionType::Kinematic},
                {  PhysicsBodyType::Dynamic,   JPH::EMotionType::Dynamic},
            } );

            static JPH::EMotionType toMotionType( PhysicsBodyType type ) { return kArrMotionType[type]; }

            static bool isIdentityLocal( const PhysicsShapeDesc3D& shape )
            {
                const float3& position = shape._localPosition;
                const float3& rotation = shape._localRotation;
                return position._x == 0.0f && position._y == 0.0f && position._z == 0.0f && rotation._x == 0.0f && rotation._y == 0.0f && rotation._z == 0.0f;
            }

            /** @brief 상자 반 크기에 맞는 볼록 반지름입니다. 기본값(0.05)이 반 크기보다 크면 Jolt 가 상자를 거부합니다. */
            static float32 computeBoxConvexRadius( const float3& halfExtents )
            {
                const float32 smallest = MathUtil::min( MathUtil::min( halfExtents._x, halfExtents._y ), halfExtents._z );
                return MathUtil::min( smallest * 0.5f, static_cast<float32>( JPH::cDefaultConvexRadius ) );
            }

            /**
             * @brief 만들 때 넘기는 각속도를 바디 상한 안으로 줄입니다.
             * @details Jolt 는 상한을 넘는 시작 각속도에 단언한다. 상한에 붙어 돌던 바디에서 읽은 값(갈라진 파괴 덩어리가 부모 운동을 이을 때)도
             *          길이를 다시 측정하면 반올림으로 상한을 한 ulp 넘을 수 있어서, 조금 안쪽으로 줄인다.
             */
            static JPH::Vec3 clampAngularVelocity( const JPH::Vec3& velocity, float32 maxLength )
            {
                const float32 limit    = maxLength * kVelocityLimitRatio;
                const float32 lengthSq = velocity.LengthSq();
                return lengthSq > limit * limit ? velocity * ( limit / MathUtil::sqrt( lengthSq ) ) : velocity;
            }

            /**
             * @brief 셰이프 @p pShape 의 질량 · 관성입니다(@p mass 가 0 보다 크면 그 질량으로 맞춘다).
             * @details 삼각 메시는 부피가 없어 Jolt 가 질량을 셀 수 없다(움직임 정보를 만들면 단언) — 경계 상자의 질량 · 관성을 준다. 평평한 메시도 두께를 둔다.
             */
            static JPH::MassProperties computeMassProperties( const JPH::Shape& shape, float32 density, float32 mass )
            {
                JPH::MassProperties massProperties;
                if ( shape.MustBeStatic() )
                {
                    const JPH::Vec3 boxSize = JPH::Vec3::sMax( shape.GetLocalBounds().GetSize(), JPH::Vec3::sReplicate( kMinMeshMassBoxSize ) );
                    massProperties.SetMassAndInertiaOfSolidBox( boxSize, density );
                }
                else
                {
                    massProperties = shape.GetMassProperties();
                }
                if ( mass > 0.0f )
                    massProperties.ScaleToMass( mass );
                return massProperties;
            }

            static float32 combineFriction( float32 frictionA, float32 frictionB ) { return MathUtil::sqrt( frictionA * frictionB ); }

            /** @brief 질의 마스크(엔진 레이어 비트)로 오브젝트 레이어를 거릅니다. */
            class LayerMaskFilter final : public JPH::ObjectLayerFilter
            {
            public:
                explicit LayerMaskFilter( PhysicsLayerMask layerMask )
                    : _layerMask{ layerMask }
                {
                }

                bool ShouldCollide( JPH::ObjectLayer layer ) const override { return _layerMask.contains( JoltPhysicsScene::LayerUtil::getLayer( layer ) ); }

            private:
                PhysicsLayerMask _layerMask;
            };

            /** @brief 쏘는 쪽 바디와 쏘는 오브젝트의 모든 바디(사용자 값 기준), 그리고 원하면 트리거를 결과에서 뺍니다. */
            class QueryBodyFilter final : public JPH::BodyFilter
            {
            public:
                QueryBodyFilter( const JoltPhysicsScene& scene, JPH::BodyID ignoreBody, const PhysicsQueryFilter& filter )
                    : _scene{ scene }
                    , _ignoreBody{ ignoreBody }
                    , _bIncludeTriggers{ filter._bIncludeTriggers }
                    , _ignoreUserData{ filter._ignoreUserData }
                {
                }

                bool ShouldCollide( const JPH::BodyID& bodyID ) const override { return bodyID != _ignoreBody; }
                bool ShouldCollideLocked( const JPH::Body& body ) const override
                {
                    if ( _bIncludeTriggers == false && body.IsSensor() )
                        return false;
                    // 바디의 Jolt 사용자 값은 엔진 핸들이다. 엔진 사용자 값(오브젝트 id)은 씬의 기록에 있다.
                    return _ignoreUserData == 0 || _scene.getBodyUserData( PhysicsBodyHandle::fromPacked( body.GetUserData() ) ) != _ignoreUserData;
                }

            private:
                const JoltPhysicsScene& _scene;
                JPH::BodyID             _ignoreBody;
                uint8                   _bIncludeTriggers : 1;
                uint64                  _ignoreUserData;
            };

            /** @brief 질의 하나의 레이어 · 바디 필터입니다. 무시할 바디는 부르는 쪽이 Jolt 번호로 풀어 준다(`BodyTable::findID`). */
            struct QueryFilters
            {
                LayerMaskFilter _layer;
                QueryBodyFilter _body;

                QueryFilters( const JoltPhysicsScene& scene, JPH::BodyID ignoreBody, const PhysicsQueryFilter& filter )
                    : _layer{ filter._layerMask }
                    , _body{ scene, ignoreBody, filter }
                {
                }
            };

            /**
             * @brief 캐릭터는 트리거와 캐릭터 속 바디에 막히지 않습니다.
             * @details 캐릭터끼리는 캐릭터 대 캐릭터 충돌(`JoltPhysicsScene::CharacterSnapshotCollision`)이 막는다. 속 바디는 갱신 끝에야 따라와 한 갱신 늦은 자리라, 그것에도 막히면
             *          같은 캐릭터를 두 번 다른 자리에서 본다. 제 속 바디도 여기서 거른다.
             */
            class CharacterBodyFilter final : public JPH::BodyFilter
            {
            public:
                explicit CharacterBodyFilter( const JoltPhysicsScene::BodyTable& bodies )
                    : _bodies{ bodies }
                {
                }

                // 속 바디는 번호만 보고 잠그기 전에 버린다(Jolt `NarrowPhaseQuery` 는 이것이 false 면 바디를 잠그지 않는다) — 무리에서는 질의마다 이웃 속 바디가 다 걸린다.
                bool ShouldCollide( const JPH::BodyID& bodyID ) const override { return _bodies.isCharacterInner( bodyID ) == false; }
                bool ShouldCollideLocked( const JPH::Body& body ) const override { return body.IsSensor() == false; }

            private:
                const JoltPhysicsScene::BodyTable& _bodies;
            };

            /**
             * @brief 넓은 단계 상자 질의에 걸린 바디를 봅니다: 깨어 있는 것이 있는지(하나 찾으면 멈춘다)와 정적 바디의 다이제스트. 캐릭터 속 바디는 세지 않는다 — 캐릭터는 사본 격자가 본다.
             * @details Jolt 5.7.0 `BroadPhaseQuery::CollideAABox` 가 바디 번호마다 `AddHit` 을 부른다. 다이제스트는 바디마다 (번호 · 셰이프 · 자리 · 회전 · 경계 크기)의 해시를 더한 값이라
             *          질의 차례와 관계없다. 경계 크기는 지운 셰이프의 주소가 다른 셰이프에 다시 쓰인 경우를 가른다. 잠든 동적 바디는 어느 쪽에도 세지 않는다.
             */
            class SurroundingsCollector final : public JPH::CollideShapeBodyCollector
            {
            public:
                SurroundingsCollector( const JoltPhysicsScene::BodyTable& bodies, const JPH::BodyLockInterface& bodyLocks )
                    : _bodies{ bodies }
                    , _bodyLocks{ bodyLocks }
                    , _staticDigest{ 0 }
                    , _bActive{ SW_FALSE }
                {
                }

                void AddHit( const JPH::BodyID& bodyID ) override
                {
                    if ( _bodies.isCharacterInner( bodyID ) )
                        return;
                    const JPH::Body* const pBody = _bodyLocks.TryGetBody( bodyID );
                    if ( pBody == nullptr )
                        return;
                    if ( pBody->IsActive() )
                    {
                        _bActive = SW_TRUE;
                        ForceEarlyOut();
                        return;
                    }
                    if ( pBody->IsStatic() == false )
                        return;
                    const JPH::RVec3 position = pBody->GetPosition();
                    const JPH::Quat  rotation = pBody->GetRotation();
                    const JPH::Vec3  size     = pBody->GetWorldSpaceBounds().GetSize();
                    const uint64     placed   = Hash::compute<HashAlgorithm::Local>( bodyID.GetIndexAndSequenceNumber(), pBody->GetShape(), position.GetX(), position.GetY(), position.GetZ() );
                    _staticDigest += Hash::compute<HashAlgorithm::Local>( placed, rotation.GetX(), rotation.GetY(), rotation.GetZ(), rotation.GetW(), size.GetX(), size.GetY(), size.GetZ() );
                }

                bool   hasActive() const { return _bActive == SW_TRUE; }
                uint64 getStaticDigest() const { return _staticDigest; }

            private:
                const JoltPhysicsScene::BodyTable& _bodies;
                const JPH::BodyLockInterface&      _bodyLocks;
                uint64                             _staticDigest;
                uint8                              _bActive : 1;
            };

            /**
             * @brief 선분 묶음을 싸는 상자에 걸린 바디의 셰이프 사본을 모아, 선분마다 잠금 없이 가장 가까운 닿음을 찾습니다(`JoltPhysicsScene::raycastSegments`).
             * @details 바디를 고르는 차례(번호 필터 → 바디 잠금 → 잠근 필터 → 사본)와 셰이프 판정은 Jolt 5.7.0 `NarrowPhaseQuery::CastRay( ray, ioHit )` 의 수집기와 같다.
             */
            class SegmentCandidateCollector final : public JPH::CollideShapeBodyCollector
            {
            public:
                SegmentCandidateCollector( const JPH::BodyLockInterface& bodyLocks, const JPH::BodyFilter& bodyFilter )
                    : _bodyLocks{ bodyLocks }
                    , _bodyFilter{ bodyFilter }
                    , _listCandidate{}
                    , _bOverLimit{ SW_FALSE }
                {
                }

                void AddHit( const JPH::BodyID& bodyID ) override
                {
                    if ( _bodyFilter.ShouldCollide( bodyID ) == false )
                        return;
                    const JPH::BodyLockRead lock{ _bodyLocks, bodyID };
                    if ( lock.SucceededAndIsInBroadPhase() == false || _bodyFilter.ShouldCollideLocked( lock.GetBody() ) == false )
                        return;
                    if ( _listCandidate.size() == kMaxCandidateCount )
                    {
                        _bOverLimit = SW_TRUE;
                        ForceEarlyOut();
                        return;
                    }
                    _listCandidate.push_back( Candidate{ lock.GetBody().GetTransformedShape(), lock.GetBody().GetWorldSpaceBounds() } );
                }

                bool isEmpty() const { return _listCandidate.empty(); }
                /** @brief 바디가 상한보다 많아 다 모으지 못했으면 true 입니다. 이때 `castRay` 의 답은 쓰지 않는다. */
                bool isOverLimit() const { return _bOverLimit == SW_TRUE; }

                [[nodiscard]] bool castRay( const JPH::RRayCast& ray, JPH::RayCastResult& outHit ) const
                {
                    const JPH::Vec3            origin{ ray.mOrigin };
                    const JPH::RayInvDirection inverseDirection{ ray.mDirection };
                    bool                       bHit = false;
                    for ( const Candidate& candidate : _listCandidate )
                    {
                        if ( JPH::RayAABox( origin, inverseDirection, candidate._bounds.mMin, candidate._bounds.mMax ) < outHit.mFraction )
                            bHit = candidate._shape.CastRay( ray, outHit ) || bHit;
                    }
                    return bHit;
                }

            private:
                /** @brief 선분마다 훑을 바디 수의 상한입니다. 넘으면 상자를 하나씩 보는 것보다 넓은 단계 트리가 싸서 선분마다 `CastRay` 로 쏜다. */
                static constexpr uint32 kMaxCandidateCount = 64;

                struct Candidate
                {
                    JPH::TransformedShape _shape;
                    JPH::AABox            _bounds;
                };

            private:
                const JPH::BodyLockInterface&                   _bodyLocks;
                const JPH::BodyFilter&                          _bodyFilter;
                JPH::StaticArray<Candidate, kMaxCandidateCount> _listCandidate;
                uint8                                           _bOverLimit : 1;
            };

            /** @brief @p axis 에 수직인 단위 벡터 하나입니다. */
            static JPH::Vec3 makePerpendicular( JPH::Vec3Arg axis ) { return axis.GetNormalizedPerpendicular(); }

            static void applyMotor( JPH::TwoBodyConstraint& constraint, PhysicsJointType type, const PhysicsJointMotor& motor )
            {
                const bool bOff = motor._mode == PhysicsMotorMode::Off || motor._maxForce <= 0.0f;
                if ( type == PhysicsJointType::Hinge )
                {
                    JPH::HingeConstraint& hinge = static_cast<JPH::HingeConstraint&>( constraint );
                    if ( bOff )
                    {
                        hinge.SetMotorState( JPH::EMotorState::Off );
                        return;
                    }
                    hinge.GetMotorSettings().SetTorqueLimit( motor._maxForce );
                    if ( motor._mode == PhysicsMotorMode::Velocity )
                    {
                        hinge.SetTargetAngularVelocity( motor._target );
                        hinge.SetMotorState( JPH::EMotorState::Velocity );
                    }
                    else
                    {
                        hinge.SetTargetAngle( motor._target );
                        hinge.SetMotorState( JPH::EMotorState::Position );
                    }
                    return;
                }
                if ( type == PhysicsJointType::Slider )
                {
                    JPH::SliderConstraint& slider = static_cast<JPH::SliderConstraint&>( constraint );
                    if ( bOff )
                    {
                        slider.SetMotorState( JPH::EMotorState::Off );
                        return;
                    }
                    slider.GetMotorSettings().SetForceLimit( motor._maxForce );
                    if ( motor._mode == PhysicsMotorMode::Velocity )
                    {
                        slider.SetTargetVelocity( motor._target );
                        slider.SetMotorState( JPH::EMotorState::Velocity );
                    }
                    else
                    {
                        slider.SetTargetPosition( motor._target );
                        slider.SetMotorState( JPH::EMotorState::Position );
                    }
                }
            }

            /**
             * @brief 도르래 관절 가운데 짐이 하나인 것(윈치 — B 가 월드)의 로프를 지은 거리 구속입니다. 짐이 둘인 도르래면 nullptr 입니다.
             * @details Jolt 5.7.0 `PulleyConstraint` 는 한쪽 바디가 정적이면 그쪽 야코비안 칸을 채우지 않고(`IndependentAxisConstraintPart::CalculateConstraintProperties`
             *          의 `if (!inBody2.IsStatic())`) 속도 풀이에서는 그 칸을 늘 읽는다(`SolveVelocityConstraint` 의 `mRatioR2xN2.Dot( 각속도 0 )`). `Vec3` 기본 생성자는
             *          값을 정하지 않아, 힙 블록에 남은 비트가 NaN · 무한이면 0 을 곱해도 NaN 이고 짐의 자리가 NaN 이 된다(실행마다 다르다). 짐이 하나인 로프는
             *          바퀴 점까지의 최대 거리와 같은 식이라, 정적 바디의 칸을 읽지 않는 `DistanceConstraint`(`AxisConstraintPart`)로 짓는다.
             *          출처: https://raw.githubusercontent.com/jrouwe/JoltPhysics/v5.7.0/Jolt/Physics/Constraints/ConstraintPart/IndependentAxisConstraintPart.h
             *          shortcut: 5.7.0 의 결함을 피하는 길이다. master 는 두 칸을 바디 종류와 무관하게 채운다(같은 경로의 master 파일) — 그 고침이 든 판으로 올리면
             *          `PulleyConstraint` 하나로 되돌리고 `createJointImpl` 의 정적 짐 거절도 지운다.
             */
            static JPH::DistanceConstraint* findSingleLoadRope( JPH::TwoBodyConstraint& pulleyJoint )
            {
                return pulleyJoint.GetSubType() == JPH::EConstraintSubType::Distance ? static_cast<JPH::DistanceConstraint*>( &pulleyJoint ) : nullptr;
            }

            /** @brief 관절 종류에 맞는 Jolt 구속을 만듭니다. 만들지 못하면 null 입니다. */
            static JPH::TwoBodyConstraint* createConstraint( JPH::BodyInterface& bodyInterface, const PhysicsJointDesc3D& desc, const JPH::BodyID& bodyIDA, const JPH::BodyID& bodyIDB )
            {
                const JPH::Vec3 anchor = JoltUtil::toJolt( desc._anchor );
                const JPH::Vec3 axis   = JoltUtil::toJolt( desc._axis ).NormalizedOr( JPH::Vec3::sAxisY() );

                JPH::TwoBodyConstraint* pConstraint = nullptr;
                switch ( desc._type )
                {
                    case PhysicsJointType::Fixed:
                    {
                        JPH::FixedConstraintSettings settings;
                        settings.SetEmbedded();
                        settings.mAutoDetectPoint = true;
                        pConstraint               = bodyInterface.CreateConstraint( &settings, bodyIDA, bodyIDB );
                        break;
                    }
                    case PhysicsJointType::Hinge:
                    {
                        JPH::HingeConstraintSettings settings;
                        settings.SetEmbedded();
                        settings.mPoint1 = settings.mPoint2 = anchor;
                        settings.mHingeAxis1 = settings.mHingeAxis2 = axis;
                        settings.mNormalAxis1 = settings.mNormalAxis2 = JoltPhysicsSceneInternal::makePerpendicular( axis );
                        if ( desc._bLimitsEnabled )
                        {
                            settings.mLimitsMin = desc._minLimit;
                            settings.mLimitsMax = desc._maxLimit;
                        }
                        pConstraint = bodyInterface.CreateConstraint( &settings, bodyIDA, bodyIDB );
                        break;
                    }
                    case PhysicsJointType::Cone:
                    {
                        JPH::SwingTwistConstraintSettings settings;
                        settings.SetEmbedded();
                        const JPH::Vec3 planeAxis = JoltUtil::toJolt( desc._normalAxis ).NormalizedOr( JoltPhysicsSceneInternal::makePerpendicular( axis ) );
                        settings.mPosition1 = settings.mPosition2 = anchor;
                        settings.mTwistAxis1 = settings.mTwistAxis2 = axis;
                        settings.mPlaneAxis1 = settings.mPlaneAxis2 = planeAxis;
                        // 엔진은 "축 둘레의 스윙 한계"로 적는다. Jolt 의 plane 반각이 plane 축 둘레, normal 반각이 그 둘에 수직인 축 둘레다.
                        settings.mPlaneHalfConeAngle  = desc._swingLimitNormal;
                        settings.mNormalHalfConeAngle = desc._swingLimitPlane;
                        settings.mTwistMinAngle       = desc._minLimit;
                        settings.mTwistMaxAngle       = desc._maxLimit;
                        pConstraint                   = bodyInterface.CreateConstraint( &settings, bodyIDA, bodyIDB );
                        break;
                    }
                    case PhysicsJointType::Distance:
                    {
                        JPH::DistanceConstraintSettings settings;
                        settings.SetEmbedded();
                        settings.mPoint1 = anchor;
                        settings.mPoint2 = JoltUtil::toJolt( desc._anchorB );
                        if ( desc._bLimitsEnabled )
                        {
                            settings.mMinDistance = desc._minLimit;
                            settings.mMaxDistance = desc._maxLimit;
                        }
                        pConstraint = bodyInterface.CreateConstraint( &settings, bodyIDA, bodyIDB );
                        break;
                    }
                    case PhysicsJointType::Slider:
                    {
                        JPH::SliderConstraintSettings settings;
                        settings.SetEmbedded();
                        settings.mPoint1 = settings.mPoint2 = anchor;
                        settings.SetSliderAxis( axis );
                        if ( desc._bLimitsEnabled )
                        {
                            settings.mLimitsMin = desc._minLimit;
                            settings.mLimitsMax = desc._maxLimit;
                        }
                        pConstraint = bodyInterface.CreateConstraint( &settings, bodyIDA, bodyIDB );
                        break;
                    }
                    case PhysicsJointType::Pulley:
                    {
                        if ( bodyIDB.IsInvalid() )
                        {
                            // 짐이 하나인 로프(윈치)는 바퀴 점까지의 최대 거리 구속으로 짓는다(`findSingleLoadRope`). 한계는 도르래와 같다 — 당기기만 하고, 끄면 지을 때 길이다.
                            JPH::DistanceConstraintSettings rope;
                            rope.SetEmbedded();
                            rope.mPoint1      = anchor;
                            rope.mPoint2      = JoltUtil::toJolt( desc._fixedPointA );
                            rope.mMinDistance = desc._bLimitsEnabled ? desc._minLimit : 0.0f;
                            rope.mMaxDistance = desc._bLimitsEnabled ? desc._maxLimit : -1.0f;
                            pConstraint       = bodyInterface.CreateConstraint( &rope, bodyIDA, bodyIDB );
                            break;
                        }
                        JPH::PulleyConstraintSettings settings;
                        settings.SetEmbedded();
                        settings.mBodyPoint1  = anchor;
                        settings.mBodyPoint2  = JoltUtil::toJolt( desc._anchorB );
                        settings.mFixedPoint1 = JoltUtil::toJolt( desc._fixedPointA );
                        settings.mFixedPoint2 = JoltUtil::toJolt( desc._fixedPointB );
                        // 로프는 당기기만 한다(느슨해지면 힘이 없다). 기본 최대 길이 -1 은 지을 때 길이다.
                        settings.mMinLength = 0.0f;
                        settings.mMaxLength = -1.0f;
                        if ( desc._bLimitsEnabled )
                        {
                            settings.mMinLength = desc._minLimit;
                            settings.mMaxLength = desc._maxLimit;
                        }
                        pConstraint = bodyInterface.CreateConstraint( &settings, bodyIDA, bodyIDB );
                        break;
                    }
                }
                return pConstraint;
            }

            /** @brief 캐릭터 캡슐 셰이프입니다(바닥이 원점 — 발). 지을 수 없으면 오류를 남기고 nullptr 입니다. */
            static JPH::RefConst<JPH::Shape> createCharacterShape( float32 radius, float32 halfHeight )
            {
                // 캡슐 바닥이 캐릭터 원점(발)에 오도록 올려 둔다.
                JPH::RefConst<JPH::Shape> pResult;
                JPH::CapsuleShapeSettings capsule{ halfHeight, radius };
                capsule.SetEmbedded();
                JPH::RotatedTranslatedShapeSettings offset{
                    JPH::Vec3{ 0.0f, halfHeight + radius, 0.0f },
                    JPH::Quat::sIdentity(), &capsule
                };
                offset.SetEmbedded();
                const JPH::Shape::ShapeResult result = offset.Create();
                if ( result.HasError() )
                {
                    SW_LOG_ERROR_ID( "PhysicsScene.CreateCharacter", "createCharacter: %#", result.GetError().c_str() );
                    return pResult;
                }
                pResult = result.Get();
                return pResult;
            }

            /** @brief Jolt 기록기가 뜬 바이트(시스템 · 구속 · 캐릭터 · 소프트 바디 하나)입니다. */
            static vector<uint8> copyRecorded( JPH::StateRecorderImpl& recorder )
            {
                const std::string bytes = recorder.GetData();
                return StringUtil::toBytes( bytes );
            }

            /** @brief `copyRecorded` 의 바이트로 Jolt 객체(`Constraint` · `CharacterVirtual` · `Body`)를 되돌립니다. 바이트가 모자라면 false 입니다. */
            template <typename TJoltObject>
            static bool restoreRecorded( TJoltObject& object, span<const uint8> bytes )
            {
                JoltStateReader reader( bytes );
                object.RestoreState( reader );
                return reader.IsFailed() == false;
            }

            /**
             * @brief 뜬 칸의 사용자 값(뜰 때의 오브젝트 id)을 @p mapUserData 로 지금 id 로 옮기고 (사용자 값, 차례) 순으로 다시 정렬합니다(`matchSavedToLive` 앞 단계).
             * @details 옮기면 크기 차례가 바뀔 수 있어 다시 정렬한다. 짝이 없는 사용자 값이 있으면 오류를 남기고 false 입니다(바디 · 소프트 바디 · 캐릭터가 같은 길).
             */
            template <typename TSaved>
            static bool tryRemapUserData( const unordered_map<uint64, uint64>& mapUserData, vector<TSaved>& inoutListSaved )
            {
                for ( TSaved& saved : inoutListSaved )
                {
                    const unordered_map<uint64, uint64>::const_iterator iter = mapUserData.find( saved._userData );
                    if ( iter == mapUserData.end() )
                    {
                        SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateUserDataUnmapped", "restoreSimulationState: saved user data %# has no counterpart in this scene - the scene snapshot did not restore that object", saved._userData );
                        return false;
                    }
                    saved._userData = iter->second;
                }
                VectorUtil::sort( inoutListSaved, Ascending<&TSaved::_userData, &TSaved::_ordinal>{} );
                return true;
            }

            /**
             * @brief (사용자 값, 차례) 순인 산 목록 @p listLive 에서, 같은 순인 뜬 칸 @p listSaved 마다 짝을 찾아 산 자리를 @p outListLiveIndex 에 둡니다.
             * @details 짝 없는 산 칸은 뜬 뒤에 선 것이라 건너뛴다(뜬 실행도 그것을 다음 물리 프레임에 새로 지었다).
             * @return 짝이 없는 첫 뜬 칸의 자리입니다. 모두 짝지었으면 @p listSaved 의 크기입니다.
             */
            template <typename TLive, typename TSaved>
            static size_t matchSavedToLive( const vector<TLive>& listLive, const vector<TSaved>& listSaved, vector<uint32>& outListLiveIndex )
            {
                outListLiveIndex.assign( listSaved.size(), 0u );
                size_t liveIndex = 0;
                for ( size_t savedIndex = 0; savedIndex < listSaved.size(); ++savedIndex )
                {
                    const TSaved& saved         = listSaved[savedIndex];
                    const auto    isBeforeSaved = [&saved]( const auto& live )
                    { return live._userData < saved._userData || ( live._userData == saved._userData && live._ordinal < saved._ordinal ); };
                    while ( liveIndex < listLive.size() && isBeforeSaved( listLive[liveIndex] ) )
                    {
                        ++liveIndex;
                    }
                    const bool bFound = liveIndex < listLive.size() && listLive[liveIndex]._userData == saved._userData && listLive[liveIndex]._ordinal == saved._ordinal;
                    if ( bFound == false )
                        return savedIndex;
                    outListLiveIndex[savedIndex] = static_cast<uint32>( liveIndex );
                    ++liveIndex;
                }
                return listSaved.size();
            }
        };

        /**
         * @brief Jolt `SaveState` 로 싣는 상태입니다. 관절 구속은 여기서 뺀다 — Jolt 는 구속 상태를 시스템 안 구속 차례로 짝짓는데 관절은 컴포넌트가 다른 차례로 다시 지을 수 있다.
         *        구속은 바디 짝 표 자리로 하나씩 따로 뜬다(`SimulationState::collectConstraints`).
         */
        constexpr JPH::EStateRecorderState kSimulationStateParts = JPH::EStateRecorderState::Global | JPH::EStateRecorderState::Bodies | JPH::EStateRecorderState::Contacts;
    } // namespace

    JoltPhysicsScene::JoltPhysicsScene( const PhysicsSettings& settings, JoltJobManager* pJobSystem )
        : _settings{ settings }
        , _broadPhaseLayers{}
        , _objectVsBroadPhaseFilter{}
        , _objectLayerPairFilter{}
        , _bodies{}
        , _contactListener{ _objectLayerPairFilter, _bodies }
        , _tempAllocator{ settings._tempAllocatorBytes }
        , _system{}
        , _pJobSystem{ pJobSystem }
        , _listActiveBodyID{}
        , _serialJobSystem{ JoltJobManager::kMaxJobCount }
        , _shapes{ _settings }
        , _joints{ _system }
        , _characters{ _system, _tempAllocator, _settings, _objectLayerPairFilter, _bodies }
        , _vehicles{ _system, _contactListener.getSurfaceVelocityMap() }
        , _softBodies{ _system, _tempAllocator }
        , _listMovedBody{}
        , _uniqueDestroyScratch{}
        , _listRemoveIDScratch{}
        , _listDestroyIDScratch{}
        , _listDestroyedScratch{}
        , _pPartialStep{}
        , _bTempFallbackWarned{ SW_FALSE }
    {
        _objectLayerPairFilter.setLayers( _settings.makeCollisionLayers() );
        _system.Init( _settings._maxBodyCount, 0, _settings._maxBodyPairCount, _settings._maxContactCount,
                      _broadPhaseLayers, _objectVsBroadPhaseFilter, _objectLayerPairFilter );
        _system.SetGravity( JoltUtil::toJolt( _settings._gravity ) );
        _system.SetContactListener( &_contactListener );
    }

    JoltPhysicsScene::~JoltPhysicsScene()
    {
        // 바퀴 차와 관절, 캐릭터, 바디 순서로 해제한다(차와 관절이 바디를 가리킨다).
        _vehicles.clear();
        _joints.clear();
        _characters.clear();
        _softBodies.clear();
        JPH::BodyInterface& bodyInterface = _system.GetBodyInterface();
        _bodies.forEach( [&bodyInterface]( PhysicsBodyHandle /*body*/, const JoltBodyRecord& record )
        {
            if ( record._bCharacterInner )
                return; // 위 `_characters.clear()` 에서 Jolt 가 이미 지웠다
            if ( record._bEnabled )
                bodyInterface.RemoveBody( record._bodyID );
            bodyInterface.DestroyBody( record._bodyID );
        } );
        _bodies.clear();
        _system.SetContactListener( nullptr );
    }

    // --- 시뮬레이션 ---------------------------------------------------------------------------------------------------------

    void JoltPhysicsScene::step( float32 fixedDeltaTime )
    {
        _contactListener.beginStep();
        // 스텝 앞에 깨어 있던 바디와 뒤에 깨어 있는 바디를 함께 든다(`getMovedBodies`) — 이 스텝에 잠든 바디도 마지막으로 조금 움직였다.
        _listMovedBody.clear();
        appendActiveBodies();
        if ( fixedDeltaTime > 0.0f )
        {
            // 작은 스텝은 호출 스레드에서 끝낸다. Jolt 는 솔버 · 소프트 바디 단계에 동시성 수만큼 잡을 내고, 일이 묶음 하나뿐이면 나머지 잡은
            // 양보하며 그 묶음이 끝나기를 기다린다. 코어를 나눠 쓰는 곳에서는 선점된 워커 하나가 스텝을 붙잡는다.
            // 스레드 수는 Jolt 결정성 조건(Docs/Architecture.md "Deterministic Simulation")에 없어 어느 쪽으로 돌아도 결과가 같다.
            const bool                     bSerial    = _system.GetNumActiveBodies( JPH::EBodyType::RigidBody ) <= _settings._serialStepMaxActiveBodies && _softBodies.getVertexCount() <= _settings._serialStepMaxSoftBodyVertices;
            JPH::JobSystem* const          pJobSystem = bSerial ? static_cast<JPH::JobSystem*>( &_serialJobSystem ) : _pJobSystem;
            const JPH::EPhysicsUpdateError error      = _system.Update( fixedDeltaTime, 1, &_tempAllocator, pJobSystem );
            if ( error != JPH::EPhysicsUpdateError::None )
                SW_LOG_WARNING_ID( "PhysicsScene.StepReportedOverflow", "Jolt step reported overflow flags 0x%# - raise the body pair / contact limits", static_cast<uint32>( error ) );
        }
        appendActiveBodies();
        VectorUtil::sortUnique( _listMovedBody );
        _contactListener.flush( _system, _pPartialStep.get() );
        reportTempAllocator();
    }

    // shortcut: 빠른 시계가 있는 동안 서는 바디를 걸음마다 떠서 되돌린다 — 바디가 많고 무거워 프레임을 넘기면 시계별 물리 씬으로 나눈다.
    struct JoltPhysicsScene::PartialStep
    {
        struct Owner
        {
            uint64          _userData{ 0 };
            PhysicsBodyType _type{ PhysicsBodyType::Static }; ///< 세우기 앞의 종류
        };
        /** @brief 세운 바디 하나의 걸음 앞 상태입니다. */
        struct FrozenBody
        {
            JPH::BodyID                        _bodyID{};
            JPH::EMotionType                   _motionType{ JPH::EMotionType::Dynamic };
            bool                               _bActive{ false };
            unique_ptr<JPH::StateRecorderImpl> _pState{};
        };
        /** @brief 접촉 캐시에서 이번 걸음에 갱신되는 쌍(@p bStepped) 또는 서 있는 쌍만 고릅니다. */
        class ContactFilter final : public JPH::StateRecorderFilter
        {
        public:
            ContactFilter( const PartialStep& partial, bool bStepped )
                : _partial{ partial }
                , _bStepped{ bStepped ? SW_TRUE : SW_FALSE }
            {
            }
            bool ShouldSaveContact( const JPH::BodyID& bodyA, const JPH::BodyID& bodyB ) const override { return _partial.isPairStepped( bodyA, bodyB ) == ( _bStepped == SW_TRUE ); }

        private:
            const PartialStep& _partial;
            uint8              _bStepped : 1;
        };

        const IPhysicsStepFilter&         _filter;
        unordered_map<uint32, Owner>      _mapOwner{}; ///< Jolt 바디 번호 → 주인
        vector<FrozenBody>                _listFrozen{};
        vector<JPH::Ref<JPH::Constraint>> _listConstraint{}; ///< 흐르는 동적 바디가 없는 구속(차례대로 `_constraintState` 에 떴다)
        JPH::StateRecorderImpl            _constraintState{};
        JPH::StateRecorderImpl            _standingContacts{}; ///< 서 있는 쌍의 걸음 앞 접촉 캐시

        explicit PartialStep( const IPhysicsStepFilter& filter )
            : _filter{ filter }
        {
        }

        Owner findOwner( const JPH::BodyID& bodyID ) const
        {
            const unordered_map<uint32, Owner>::const_iterator iter = _mapOwner.find( bodyID.GetIndexAndSequenceNumber() );
            return iter != _mapOwner.end() ? iter->second : Owner{};
        }
        bool isPairStepped( const JPH::BodyID& bodyA, const JPH::BodyID& bodyB ) const
        {
            const Owner ownerA = findOwner( bodyA );
            const Owner ownerB = findOwner( bodyB );
            return _filter.isPairStepped( ownerA._userData, ownerA._type, ownerB._userData, ownerB._type );
        }
    };

    void JoltPhysicsScene::beginPartialStep( const IPhysicsStepFilter& filter )
    {
        SW_ASSERT( _pPartialStep == nullptr );
        _pPartialStep               = make_unique<PartialStep>( filter );
        PartialStep&        partial = *_pPartialStep;
        JPH::BodyInterface& bodies  = _system.GetBodyInterfaceNoLock();

        const auto addBody = [&partial, &bodies, &filter]( uint64 userData, const JPH::BodyID& bodyID )
        {
            const JPH::EMotionType motionType                     = bodies.GetMotionType( bodyID );
            const PhysicsBodyType  movingType                     = motionType == JPH::EMotionType::Dynamic ? PhysicsBodyType::Dynamic : PhysicsBodyType::Kinematic;
            const PhysicsBodyType  bodyType                       = motionType == JPH::EMotionType::Static ? PhysicsBodyType::Static : movingType;
            partial._mapOwner[bodyID.GetIndexAndSequenceNumber()] = PartialStep::Owner{ userData, bodyType };
            if ( motionType != JPH::EMotionType::Static && filter.isStepped( userData ) == false )
                partial._listFrozen.push_back( PartialStep::FrozenBody{ bodyID, motionType, false, nullptr } );
        };
        // 키네마틱 바디(캐릭터 속 바디 포함)도 세운다 — 지난 `moveKinematic` 의 속도가 남아 흘러간다.
        _bodies.forEach( [&addBody]( PhysicsBodyHandle /*body*/, const JoltBodyRecord& record )
        {
            if ( record._bEnabled )
                addBody( record._userData, record._bodyID );
        } );
        _softBodies.forEachBody( addBody );

        const PartialStep::ContactFilter standingContacts{ partial, false };
        _system.SaveState( partial._standingContacts, JPH::EStateRecorderState::Contacts, &standingContacts );

        // 흐르는 동적 바디가 없는 구속은 누적 충격량 · 모터 · 바퀴 회전을 되돌린다(바퀴 차는 잠든 차체도 스텝 리스너가 돈다).
        const auto isDynamicStepped = [this, &partial, &filter]( PhysicsBodyHandle body )
        {
            const JoltBodyRecord* const pRecord = findBody( body );
            if ( pRecord == nullptr )
                return false;
            return partial.findOwner( pRecord->_bodyID )._type == PhysicsBodyType::Dynamic && filter.isStepped( pRecord->_userData );
        };
        const auto saveConstraint = [&partial]( JPH::Constraint* pConstraint )
        {
            partial._listConstraint.push_back( JPH::Ref<JPH::Constraint>{ pConstraint } );
            pConstraint->SaveState( partial._constraintState );
        };
        _joints.forEachConstraint( [&isDynamicStepped, &saveConstraint]( const JointTable::Bodies& joined, JPH::Constraint* pConstraint )
        {
            const bool bStepped = isDynamicStepped( joined._bodyA ) || isDynamicStepped( joined._bodyB );
            if ( bStepped == false )
                saveConstraint( pConstraint );
        } );
        _vehicles.forEachConstraint( [&isDynamicStepped, &saveConstraint]( PhysicsBodyHandle chassis, JPH::Constraint* pConstraint )
        {
            if ( pConstraint != nullptr && isDynamicStepped( chassis ) == false )
                saveConstraint( pConstraint );
        } );

        const JPH::BodyLockInterface& locks = _system.GetBodyLockInterfaceNoLock();
        for ( PartialStep::FrozenBody& frozen : partial._listFrozen )
        {
            {
                const JPH::BodyLockWrite lock( locks, frozen._bodyID );
                JPH::Body&               body = lock.GetBody();
                frozen._bActive               = body.IsActive();
                frozen._pState                = make_unique<JPH::StateRecorderImpl>();
                _system.SaveBodyState( body, *frozen._pState );
                if ( body.IsSoftBody() == false )
                {
                    body.SetMotionType( JPH::EMotionType::Kinematic ); // 흐르는 쪽이 밀지 못하는 벽이다
                    body.SetLinearVelocity( JPH::Vec3::sZero() );
                    body.SetAngularVelocity( JPH::Vec3::sZero() );
                }
            }
            bodies.DeactivateBody( frozen._bodyID );
        }
    }

    void JoltPhysicsScene::endPartialStep()
    {
        if ( _pPartialStep == nullptr )
            return;
        PartialStep& partial = *_pPartialStep;
        // 접촉 캐시는 통째로 갈린다 — 서 있던 쌍(걸음 앞)과 흐른 쌍(지금)을 두 몫으로 이어 읽힌다.
        const PartialStep::ContactFilter steppedFilter{ partial, true };
        JPH::StateRecorderImpl           steppedContacts;
        _system.SaveState( steppedContacts, JPH::EStateRecorderState::Contacts, &steppedFilter );
        partial._standingContacts.Rewind();
        partial._standingContacts.SetIsLastPart( false );
        steppedContacts.Rewind();
        steppedContacts.SetIsLastPart( true );
        const bool bStanding = _system.RestoreState( partial._standingContacts );
        const bool bStepped  = _system.RestoreState( steppedContacts );
        if ( bStanding == false || bStepped == false )
            SW_LOG_WARNING_ID( "PhysicsScene.PartialStepContactsLost", "일부만 흐른 걸음 뒤 접촉 캐시를 되돌리지 못했습니다" );

        partial._constraintState.Rewind();
        for ( const JPH::Ref<JPH::Constraint>& pConstraint : partial._listConstraint )
        {
            pConstraint->RestoreState( partial._constraintState );
        }

        JPH::BodyInterface&           bodies = _system.GetBodyInterfaceNoLock();
        const JPH::BodyLockInterface& locks  = _system.GetBodyLockInterfaceNoLock();
        for ( PartialStep::FrozenBody& frozen : partial._listFrozen )
        {
            {
                const JPH::BodyLockWrite lock( locks, frozen._bodyID );
                if ( lock.Succeeded() == false )
                    continue; // 걸음 사이에 지워진 바디
                if ( lock.GetBody().IsSoftBody() == false )
                    lock.GetBody().SetMotionType( frozen._motionType );
            }
            // 깨어 있음을 먼저 맞춘다 — `ActivateBody` 는 잠듦 타이머를 0 으로 돌리고, 상태 되돌림이 그 위를 덮는다.
            if ( frozen._bActive )
                bodies.ActivateBody( frozen._bodyID );
            else
                bodies.DeactivateBody( frozen._bodyID );
            const JPH::BodyLockWrite lock( locks, frozen._bodyID );
            frozen._pState->Rewind();
            _system.RestoreBodyState( lock.GetBody(), *frozen._pState );
        }
        _pPartialStep.reset();
    }

    void JoltPhysicsScene::reportTempAllocator()
    {
        // 지난 스텝부터 이번 스텝까지(사이의 캐릭터 이동 · 질의 포함)의 몫이다. 프레임 카운터는 스텝 · 씬을 더한다.
        // 캐릭터 청크 블록도 같은 카운터에 든다(최고는 가장 큰 블록, 폴백은 합).
        size_t       peakBytes          = _tempAllocator.consumePeakBytes();
        const uint32 fallbackCount      = _tempAllocator.consumeFallbackCount();
        size_t       chunkPeakBytes     = 0;
        uint32       chunkFallbackCount = 0;
        _characters.consumeChunkUsage( chunkPeakBytes, chunkFallbackCount );
        peakBytes = MathUtil::max( peakBytes, chunkPeakBytes );
        SW_PROFILE_COUNT( "Physics.TempAllocator.peakBytes", peakBytes );
        SW_PROFILE_COUNT( "Physics.TempAllocator.fallbacks", fallbackCount + chunkFallbackCount );
        if ( fallbackCount + chunkFallbackCount == 0 || _bTempFallbackWarned )
            return;
        _bTempFallbackWarned = SW_TRUE; // 씬마다 한 번 — 이어지는 스텝은 카운터로 본다
        SW_LOG_WARNING_ID( "PhysicsScene.TempAllocatorFallback",
                           "Jolt temp blocks overflowed this step - scene block (%# bytes) %# times, character chunk blocks (%# bytes) %# times - fell back to the heap; raise PhysicsSettings::_tempAllocatorBytes / _characterChunkTempBytes",
                           _tempAllocator.getByteSize(), fallbackCount, _settings._characterChunkTempBytes, chunkFallbackCount );
    }

    void JoltPhysicsScene::appendActiveBodies()
    {
        _system.GetActiveBodies( JPH::EBodyType::RigidBody, _listActiveBodyID );
        for ( const JPH::BodyID& bodyID : _listActiveBodyID )
        {
            const PhysicsBodyHandle body = _bodies.findHandle( bodyID );
            if ( body.isValid() == false )
                continue;
            // 세운 바디는 바퀴 · 소프트 바디가 깨워도 움직인 바디가 아니다(끝에 되돌아간다).
            const bool bStanding = _pPartialStep != nullptr && _pPartialStep->_filter.isStepped( _pPartialStep->findOwner( bodyID )._userData ) == false;
            if ( bStanding == false )
                _listMovedBody.push_back( body );
        }
    }

    float3 JoltPhysicsScene::getGravity() const
    {
        return JoltUtil::toEngine( _system.GetGravity() );
    }

    void JoltPhysicsScene::setLayerCollision( const CollisionLayers& layers )
    {
        _objectLayerPairFilter.setLayers( layers );
        _characters.wakeResting();
    }

    void JoltPhysicsScene::drawDebug( IPhysicsDebugRenderer& renderer ) const
    {
        _bodies.forEach( [&]( PhysicsBodyHandle body, const JoltBodyRecord& /*record*/ )
        { IPhysicsDebugRenderer::drawBody( renderer, *this, body ); } );
        _characters.drawDebug( renderer );
        _softBodies.drawDebug( renderer );
    }

    // --- 셰이프 -----------------------------------------------------------------------------------------------------------

    expected<vector<uint8>> PhysicsBackend::cookShape3D( PhysicsShapeType3D type, span<const float3> listPoint, span<const uint32> listIndex )
    {
        // 짓기는 Jolt 할당기 훅이 걸려 있어야 한다(`initialize3D`). 팩토리는 그때 서고 `shutdown3D` 에서 내려간다.
        if ( JPH::Factory::sInstance == nullptr )
            return unexpected( Error{ Error::Type::Unsupported, "the 3D physics backend is not initialized" } );
        // 재질은 되살릴 때 입히고 밀도는 그때 다시 정한다. 여기서는 트리 · 껍질의 모양만 남는다.
        const JPH::Shape::ShapeResult result = JoltPhysicsSceneInternal::buildPointShape( type, listPoint, listIndex, nullptr, PhysicsMaterialDef{}._density );
        if ( result.HasError() )
            return unexpected( Error{ Error::Type::InvalidArgument, "the physics backend rejected the shape", result.GetError().c_str() } );
        vector<uint8>  bytes;
        JoltByteWriter writer{ bytes };
        result.Get()->SaveBinaryState( writer );
        return bytes;
    }

    uint32 PhysicsBackend::getShapeCookVersion3D()
    {
        // Jolt 셰이프 바이너리는 라이브러리 판이 바뀌면 읽지 못하고, 되살릴 때 구조를 검사하지 않는다. 아래 24 비트가 라이브러리 판(major · minor · patch)이고,
        // 그 위의 기능 비트는 플랫폼 빌드마다 달라 넣지 않는다.
        // 출처: https://github.com/jrouwe/JoltPhysics/blob/v5.7.0/Docs/Architecture.md (셰이프 저장 절)
        return static_cast<uint32>( JPH_VERSION_ID & 0xFFFFFFu );
    }

    JoltPhysicsScene::ShapeTable::ShapeTable( const PhysicsSettings& settings )
        : _settings{ settings }
        , _listJoltMaterial{}
        , _shapes{}
    {
        _listJoltMaterial.reserve( _settings._listMaterial.size() );
        for ( const PhysicsMaterialDef& material : _settings._listMaterial )
        {
            _listJoltMaterial.push_back( JPH::Ref<Material>{ JoltUtil::createObject<Material>( material._name, material._friction, material._restitution ) } );
        }
    }

    const JPH::PhysicsMaterial* JoltPhysicsScene::ShapeTable::findJoltMaterial( const hashed_string& name ) const
    {
        for ( size_t materialIndex = 0; materialIndex < _settings._listMaterial.size(); ++materialIndex )
        {
            if ( _settings._listMaterial[materialIndex]._name == name )
                return _listJoltMaterial[materialIndex].GetPtr();
        }
        // 이름은 `resolveMaterial` 이 설정 표에서 골라 온다 — 여기 닿으면 표와 Jolt 재질 목록이 어긋난 결함이라 첫 재질로 바꾸지 않는다.
        SW_ASSERT( false && "JoltPhysicsScene::findJoltMaterial: the material was resolved from the settings but has no Jolt material" );
        return nullptr;
    }

    JPH::RefConst<JPH::Shape> JoltPhysicsScene::ShapeTable::createSingleJoltShape( const PhysicsShapeDesc3D& shape, const PhysicsMaterialDef& material,
                                                                                   const JPH::PhysicsMaterial* pMaterial )
    {
        JPH::Shape::ShapeResult result;
        switch ( shape._type )
        {
            case PhysicsShapeType3D::Box:
            {
                JPH::BoxShapeSettings settings{ JoltUtil::toJolt( shape._halfExtents ), JoltPhysicsSceneInternal::computeBoxConvexRadius( shape._halfExtents ), pMaterial };
                settings.SetEmbedded();
                settings.SetDensity( material._density );
                result = settings.Create();
                break;
            }
            case PhysicsShapeType3D::Sphere:
            {
                JPH::SphereShapeSettings settings{ shape._radius, pMaterial };
                settings.SetEmbedded();
                settings.SetDensity( material._density );
                result = settings.Create();
                break;
            }
            case PhysicsShapeType3D::Capsule:
            {
                JPH::CapsuleShapeSettings settings{ shape._halfHeight, shape._radius, pMaterial };
                settings.SetEmbedded();
                settings.SetDensity( material._density );
                result = settings.Create();
                break;
            }
            case PhysicsShapeType3D::ConvexHull:
            case PhysicsShapeType3D::TriangleMesh:
            {
                const PhysicsShapeDesc3D::Geometry geometry = shape.loadGeometry();
                if ( geometry._pAsset != nullptr )
                    result = JoltPhysicsSceneInternal::restorePointShape( geometry._cooked, pMaterial, material._density );
                else
                    result = JoltPhysicsSceneInternal::buildPointShape( shape._type, geometry._listPoint, geometry._listIndex, pMaterial, material._density );
                break;
            }
            case PhysicsShapeType3D::Count:
            {
                return nullptr; // 끝 표식 — 데이터 읽기가 거절한다
            }
        }
        if ( result.HasError() )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.RejectedShape", "Jolt rejected a %# shape: %#", static_cast<uint32>( shape._type ), result.GetError().c_str() );
            return nullptr;
        }
        return result.Get();
    }

    JPH::RefConst<JPH::Shape> JoltPhysicsScene::ShapeTable::createJoltShape( span<const PhysicsShapeDesc3D> listShape, const hashed_string& defaultMaterial, bool bAllowMesh ) const
    {
        JPH::RefConst<JPH::Shape>        pResult; // 빈 목록은 공통 입구(`PhysicsBodyDesc::validateShapes`)가 거절했다
        JPH::StaticCompoundShapeSettings compound;
        compound.SetEmbedded();
        for ( const PhysicsShapeDesc3D& shape : listShape )
        {
            if ( shape.isTriangleSurface() && bAllowMesh == false ) // 새 바디는 공통 입구가 봤다 — 남는 것은 이미 있는 동적 바디의 `setBodyShape`
            {
                SW_LOG_ERROR_ID( "PhysicsScene.TriangleMeshShapesNeed", "Triangle mesh shapes need a Static or Kinematic body (a moving mesh has no volume)" );
                return pResult;
            }
            const PhysicsMaterialDef* pMaterial = _settings.resolveMaterial( shape._material, defaultMaterial );
            if ( pMaterial == nullptr )
                return pResult;
            JPH::RefConst<JPH::Shape> pShape = createSingleJoltShape( shape, *pMaterial, findJoltMaterial( pMaterial->_name ) );
            if ( pShape == nullptr )
                return pResult;
            if ( listShape.size() == 1 )
            {
                if ( JoltPhysicsSceneInternal::isIdentityLocal( shape ) )
                {
                    pResult = std::move( pShape );
                    return pResult;
                }
                JPH::RotatedTranslatedShapeSettings offset{ JoltUtil::toJolt( shape._localPosition ),
                                                            JoltUtil::toJolt( quaternion::makeFromYawPitchRoll( shape._localRotation ) ), pShape.GetPtr() };
                offset.SetEmbedded();
                JPH::Shape::ShapeResult result = offset.Create();
                if ( result.HasError() )
                {
                    SW_LOG_ERROR_ID( "PhysicsScene.RejectedShapeOffset", "Jolt rejected a shape offset: %#", result.GetError().c_str() );
                    return pResult;
                }
                pResult = result.Get();
                return pResult;
            }
            compound.AddShape( JoltUtil::toJolt( shape._localPosition ), JoltUtil::toJolt( quaternion::makeFromYawPitchRoll( shape._localRotation ) ), pShape.GetPtr() );
        }
        JPH::Shape::ShapeResult result = compound.Create();
        if ( result.HasError() )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.RejectedCompoundShape", "Jolt rejected a compound shape: %#", result.GetError().c_str() );
            return pResult;
        }
        pResult = result.Get();
        return pResult;
    }

    JoltPhysicsScene::ShapeTable::Record JoltPhysicsScene::ShapeTable::acquireBodyShape( span<const PhysicsShapeDesc3D> listShape, const hashed_string& material,
                                                                                         bool bAllowMesh )
    {
        bool bCooked  = false;
        bool bRefused = false; // 동적 바디의 삼각 메시는 `createJoltShape` 가 거절해야 한다 — 남의 셰이프를 주지 않는다
        for ( const PhysicsShapeDesc3D& shape : listShape )
        {
            bCooked  = bCooked || shape.findPrimitiveHalfExtents().has_value() == false;
            bRefused = bRefused || ( bAllowMesh == false && shape.isTriangleSurface() );
        }
        const bool bShareable = bCooked && bRefused == false;

        vector<shared_ptr<const MeshCollisionAsset>> listMeshData;
        if ( bShareable )
        {
            listMeshData.reserve( listShape.size() );
            for ( const PhysicsShapeDesc3D& shape : listShape )
            {
                listMeshData.push_back( shape.loadGeometry()._pAsset );
            }
            for ( const CookedShape& cooked : _listCooked )
            {
                const ShapeDescList& listCookedShape = *cooked._record._pListShape;
                bool                 bSame           = listCookedShape.size() == listShape.size() && cooked._material == material;
                for ( size_t shapeIndex = 0; bSame && shapeIndex < listShape.size(); ++shapeIndex )
                {
                    bSame = cooked._listMeshData[shapeIndex] == listMeshData[shapeIndex] && listCookedShape[shapeIndex].isBitwiseEqual( listShape[shapeIndex] );
                }
                if ( bSame )
                    return cooked._record;
            }
        }

        Record record;
        record._pShape = createJoltShape( listShape, material, bAllowMesh );
        if ( record._pShape == nullptr )
            return record;
        record._pListShape = make_shared<const ShapeDescList>( listShape.begin(), listShape.end() );
        if ( bShareable )
            _listCooked.push_back( CookedShape{ record, material, std::move( listMeshData ) } );
        return record;
    }

    void JoltPhysicsScene::ShapeTable::releaseUnusedBodyShapes()
    {
        // 참조가 이 목록 하나뿐인 셰이프는 쓰는 바디가 없다(Jolt 는 `DestroyBody` · `SetShape` 에서 바디의 참조를 놓는다).
        VectorUtil::removeIf( _listCooked, []( const CookedShape& cooked )
        { return cooked._record._pShape->GetRefCount() == 1; } );
    }

    PhysicsShapeHandle JoltPhysicsScene::ShapeTable::create( span<const PhysicsShapeDesc3D> listShape, const hashed_string& material )
    {
        Record record;
        record._pShape = createJoltShape( listShape, material, true );
        if ( record._pShape == nullptr )
            return PhysicsShapeHandle{};
        record._pListShape = make_shared<const ShapeDescList>( listShape.begin(), listShape.end() );
        return PhysicsShapeHandle::fromSlot( _shapes.insert( std::move( record ) ) );
    }

    PhysicsShapeHandle JoltPhysicsScene::ShapeTable::createCompound( span<const PhysicsShapeHandle> listChild )
    {
        JPH::StaticCompoundShapeSettings compound;
        compound.SetEmbedded();
        ShapeDescList listDesc; // 선 그리기용이다. 자식 서술자를 이어 붙인다.
        for ( const PhysicsShapeHandle& child : listChild )
        {
            const Record* pChild = find( child );
            if ( pChild == nullptr )
            {
                SW_LOG_ERROR_ID( "PhysicsScene.CreateCompoundShapeChildShapeHandle", "createCompoundShape: a child shape handle is stale" );
                return PhysicsShapeHandle{};
            }
            compound.AddShape( JPH::Vec3::sZero(), JPH::Quat::sIdentity(), pChild->_pShape.GetPtr() );
            if ( pChild->_pListShape != nullptr )
                listDesc.insert( listDesc.end(), pChild->_pListShape->begin(), pChild->_pListShape->end() );
        }
        JPH::Shape::ShapeResult result = compound.Create();
        if ( result.HasError() )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.RejectedCompoundShape", "Jolt rejected a compound shape: %#", result.GetError().c_str() );
            return PhysicsShapeHandle{};
        }
        Record record;
        record._pShape     = result.Get();
        record._pListShape = make_shared<const ShapeDescList>( std::move( listDesc ) );
        return PhysicsShapeHandle::fromSlot( _shapes.insert( std::move( record ) ) );
    }

    PhysicsShapeHandle JoltPhysicsScene::createShapeImpl( span<const PhysicsShapeDesc3D> listShape, const hashed_string& material )
    {
        return _shapes.create( listShape, material );
    }

    PhysicsShapeHandle JoltPhysicsScene::createCompoundShapeImpl( span<const PhysicsShapeHandle> listChild )
    {
        return _shapes.createCompound( listChild );
    }

    void JoltPhysicsScene::destroyShape( PhysicsShapeHandle shape )
    {
        _shapes.destroy( shape );
    }

    // --- 바디 -------------------------------------------------------------------------------------------------------------

    PhysicsBodyHandle JoltPhysicsScene::BodyTable::insert( JoltBodyRecord record )
    {
        const JPH::BodyID       bodyID          = record._bodyID;
        const bool              bCharacterInner = record._bCharacterInner;
        const PhysicsBodyHandle body            = PhysicsBodyHandle::fromSlot( _bodies.insert( std::move( record ) ) );
        writeIndexEntry( bodyID, body, bCharacterInner );
        return body;
    }

    bool JoltPhysicsScene::BodyTable::take( PhysicsBodyHandle body, JoltBodyRecord& outRecord )
    {
        if ( _bodies.take( body.getSlot(), outRecord ) == false )
            return false;
        releaseID( outRecord._bodyID );
        return true;
    }

    void JoltPhysicsScene::BodyTable::setID( PhysicsBodyHandle body, const JPH::BodyID& bodyID )
    {
        JoltBodyRecord* const pRecord = find( body );
        SW_ASSERT( pRecord != nullptr );
        pRecord->_bodyID = bodyID;
        writeIndexEntry( bodyID, body, pRecord->_bCharacterInner );
    }

    void JoltPhysicsScene::BodyTable::clear()
    {
        _bodies.clear();
        _listIndexEntry.clear();
    }

    void JoltPhysicsScene::BodyTable::writeIndexEntry( const JPH::BodyID& bodyID, PhysicsBodyHandle body, bool bCharacterInner )
    {
        const JPH::uint32 index = bodyID.GetIndex();
        if ( index >= _listIndexEntry.size() )
            _listIndexEntry.resize( static_cast<size_t>( index ) + 1 );
        IndexEntry& entry      = _listIndexEntry[index];
        entry._bodyIDValue     = body.isValid() ? bodyID.GetIndexAndSequenceNumber() : JPH::BodyID::cInvalidBodyID;
        entry._body            = body;
        entry._bCharacterInner = bCharacterInner;
    }

    const JoltBodyRecord* JoltPhysicsScene::findBody( PhysicsBodyHandle body ) const
    {
        return _bodies.find( body );
    }

    JoltBodyRecord* JoltPhysicsScene::findBody( PhysicsBodyHandle body )
    {
        return _bodies.find( body );
    }

    PhysicsBodyHandle JoltPhysicsScene::createBodyUnadded( const PhysicsBodyDesc3D& desc )
    {
        PhysicsBodyHandle         handle{};
        JoltBodyRecord            record;
        JPH::RefConst<JPH::Shape> pShape;
        if ( desc._sharedShape.isValid() )
        {
            const ShapeTable::Record* pShapeRecord = _shapes.find( desc._sharedShape );
            if ( pShapeRecord == nullptr )
            {
                SW_LOG_ERROR_ID( "PhysicsScene.CreateBodySharedShapeHandle", "createBody: the shared shape handle is stale" );
                return handle;
            }
            pShape             = pShapeRecord->_pShape;
            record._pListShape = pShapeRecord->_pListShape;
        }
        else
        {
            ShapeTable::Record built = _shapes.acquireBodyShape( span<const PhysicsShapeDesc3D>{ desc._listShape.data(), desc._listShape.size() }, desc._material,
                                                                 desc._type != PhysicsBodyType::Dynamic );
            if ( built._pShape == nullptr )
                return handle;
            pShape             = std::move( built._pShape );
            record._pListShape = std::move( built._pListShape );
        }
        if ( desc._type == PhysicsBodyType::Dynamic && pShape->MustBeStatic() )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.CreateBodyDynamicBodyCannot", "createBody: a Dynamic body cannot use a triangle mesh shape" );
            return handle;
        }

        const PhysicsMaterialDef* pMaterialDef = _settings.resolveMaterial( desc._material, hashed_string{} );
        if ( pMaterialDef == nullptr )
            return handle;
        const PhysicsMaterialDef& material = *pMaterialDef;
        const bool                bMoving  = desc._type != PhysicsBodyType::Static;
        JPH::BodyCreationSettings settings{ pShape.GetPtr(), JoltUtil::toJolt( desc._position ), JoltUtil::toJolt( desc._rotation ),
                                            JoltPhysicsSceneInternal::toMotionType( desc._type ), LayerUtil::makeObjectLayer( desc._layer, bMoving ) };
        settings.mFriction                = material._friction;
        settings.mRestitution             = material._restitution;
        settings.mLinearDamping           = desc._linearDamping;
        settings.mAngularDamping          = desc._angularDamping;
        settings.mGravityFactor           = desc._gravityFactor;
        settings.mIsSensor                = desc._bTrigger || desc._bOverlapOnly;
        settings.mAllowSleeping           = desc._bAllowSleep;
        settings.mAllowDynamicOrKinematic = desc._bAllowTypeChange;
        settings.mMotionQuality           = desc._bContinuous ? JPH::EMotionQuality::LinearCast : JPH::EMotionQuality::Discrete;
        settings.mLinearVelocity          = JoltUtil::toJolt( desc._linearVelocity );
        settings.mAngularVelocity         = JoltPhysicsSceneInternal::clampAngularVelocity( JoltUtil::toJolt( desc._angularVelocity ), settings.mMaxAngularVelocity );
        if ( desc._bLockRotation )
            settings.mAllowedDOFs = JPH::EAllowedDOFs::TranslationX | JPH::EAllowedDOFs::TranslationY | JPH::EAllowedDOFs::TranslationZ;
        const bool bHasMotion = bMoving || desc._bAllowTypeChange;
        if ( bHasMotion && pShape->MustBeStatic() )
        {
            settings.mOverrideMassProperties = JPH::EOverrideMassProperties::MassAndInertiaProvided;
            settings.mMassPropertiesOverride = JoltPhysicsSceneInternal::computeMassProperties( *pShape, material._density, desc._mass );
        }
        else if ( desc._mass > 0.0f && bMoving )
        {
            settings.mOverrideMassProperties       = JPH::EOverrideMassProperties::CalculateInertia;
            settings.mMassPropertiesOverride.mMass = desc._mass;
        }

        JPH::Body* pBody = _system.GetBodyInterface().CreateBody( settings );
        if ( pBody == nullptr )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.CreateBodyOutOfBodies", "createBody: Jolt is out of bodies (limit %# - raise PhysicsSettings::_maxBodyCount)", _settings._maxBodyCount );
            return handle;
        }
        record._bodyID   = pBody->GetID();
        record._userData = desc._userData;
        record._type     = desc._type;
        record._layer    = desc._layer;
        record._bTrigger = desc._bTrigger;
        record._bEnabled = SW_TRUE;
        handle           = _bodies.insert( std::move( record ) );
        pBody->SetUserData( handle.getPacked() );
        return handle;
    }

    PhysicsBodyHandle JoltPhysicsScene::createBodyImpl( const PhysicsBodyDesc3D& desc )
    {
        PhysicsBodyHandle     handle  = createBodyUnadded( desc );
        const JoltBodyRecord* pRecord = findBody( handle );
        if ( pRecord == nullptr )
        {
            handle = PhysicsBodyHandle{};
            return handle;
        }
        const bool bActivate = desc._type != PhysicsBodyType::Static;
        _system.GetBodyInterface().AddBody( pRecord->_bodyID, bActivate ? JPH::EActivation::Activate : JPH::EActivation::DontActivate );
        return handle;
    }

    void JoltPhysicsScene::createBodiesImpl( span<const PhysicsBodyDesc3D> listDesc, vector<PhysicsBodyHandle>& outListBody )
    {
        // 넓은 단계 트리를 한 번에 고치려고, 움직이는 것과 정적인 것을 따로 모아 배치로 넣는다.
        vector<JPH::BodyID> listMovingID;
        vector<JPH::BodyID> listStaticID;
        for ( const PhysicsBodyDesc3D& desc : listDesc )
        {
            const PhysicsBodyHandle handle  = createBodyUnadded( desc );
            const JoltBodyRecord*   pRecord = findBody( handle );
            outListBody.push_back( handle );
            if ( pRecord == nullptr )
                continue;
            if ( desc._type == PhysicsBodyType::Static )
                listStaticID.push_back( pRecord->_bodyID );
            else
                listMovingID.push_back( pRecord->_bodyID );
        }
        JPH::BodyInterface& bodyInterface = _system.GetBodyInterface();
        if ( listStaticID.empty() == false )
        {
            const JPH::BodyInterface::AddState state = bodyInterface.AddBodiesPrepare( listStaticID.data(), static_cast<int32>( listStaticID.size() ) );
            bodyInterface.AddBodiesFinalize( listStaticID.data(), static_cast<int32>( listStaticID.size() ), state, JPH::EActivation::DontActivate );
        }
        if ( listMovingID.empty() == false )
        {
            const JPH::BodyInterface::AddState state = bodyInterface.AddBodiesPrepare( listMovingID.data(), static_cast<int32>( listMovingID.size() ) );
            bodyInterface.AddBodiesFinalize( listMovingID.data(), static_cast<int32>( listMovingID.size() ), state, JPH::EActivation::Activate );
        }
    }

    bool JoltPhysicsScene::setBodyShapeImpl( PhysicsBodyHandle body, span<const PhysicsShapeDesc3D> listShape, const hashed_string& material, float32 mass )
    {
        JoltBodyRecord* pRecord = findBody( body );
        if ( pRecord == nullptr )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.SetBodyShapeStaleBody", "setBodyShape: the body handle is stale" );
            return false;
        }
        ShapeTable::Record              built  = _shapes.acquireBodyShape( listShape, material, pRecord->_type != PhysicsBodyType::Dynamic );
        const JPH::RefConst<JPH::Shape> pShape = built._pShape;
        if ( pShape == nullptr )
            return false;
        const PhysicsMaterialDef* pMaterialDef = _settings.resolveMaterial( material, hashed_string{} );
        if ( pMaterialDef == nullptr )
            return false;
        // 바디 id 가 그대로라 접촉 쌍도 그대로다 — Jolt 는 옛 셰이프 쌍의 제거와 새 쌍의 추가를 같은 step 에 짝지어 알리고(같은 서브 셰이프 쌍이면 유지),
        // 추적기는 바디 쌍의 셰이프 쌍 수가 0 이 되지 않는 한 끝 · 시작을 내지 않는다.
        const bool             bStatic    = pRecord->_type == PhysicsBodyType::Static;
        const JPH::EActivation activation = bStatic ? JPH::EActivation::DontActivate : JPH::EActivation::Activate;
        JPH::BodyInterface&    bodies     = _system.GetBodyInterface();
        JPH::AABox             bounds     = bStatic ? bodies.GetTransformedShape( pRecord->_bodyID ).GetWorldSpaceBounds() : JPH::AABox{};
        bodies.SetShape( pRecord->_bodyID, pShape.GetPtr(), false, activation );
        if ( bStatic )
        {
            // 정적 바디의 셰이프가 바뀌면 그 위에서 자던 바디가 받침을 잃거나 묻힌다 — Jolt 는 깨우지 않으므로 옛 · 새 경계 안 바디를 깨운다(`setBodyTransform` 과 같다).
            bounds.Encapsulate( bodies.GetTransformedShape( pRecord->_bodyID ).GetWorldSpaceBounds() );
            bodies.ActivateBodiesInAABox( bounds, JPH::BroadPhaseLayerFilter{}, JPH::ObjectLayerFilter{} );
        }
        {
            // `SetShape` 의 질량 갱신은 셰이프 질량만 쓴다 — 만들 때와 같이 지정 질량 · 메시 상자 질량을 맞춘다. 움직임 정보가 없는 정적 바디는 질량이 없다.
            const JPH::BodyLockWrite lock{ _system.GetBodyLockInterface(), pRecord->_bodyID };
            if ( lock.Succeeded() && lock.GetBody().GetMotionPropertiesUnchecked() != nullptr )
            {
                JPH::MotionProperties& motion = *lock.GetBody().GetMotionPropertiesUnchecked();
                motion.SetMassProperties( motion.GetAllowedDOFs(), JoltPhysicsSceneInternal::computeMassProperties( *pShape, pMaterialDef->_density, mass ) );
            }
        }
        pRecord->_pListShape = std::move( built._pListShape );
        _shapes.releaseUnusedBodyShapes();
        return true;
    }

    void JoltPhysicsScene::destroyBody( PhysicsBodyHandle body )
    {
        destroyBodies( span<const PhysicsBodyHandle>{ &body, 1 } );
    }

    void JoltPhysicsScene::destroyJoints( const unordered_set<uint64>& uniqueBody )
    {
        // 관절 · 차가 없으면 표를 훑지 않는다 — 바디 하나씩 지우는 길(`destroyBody`)이 바디 수만큼 부른다.
        if ( _joints.empty() && _vehicles.empty() )
            return;
        vector<PhysicsJointHandle> listPendingDestroy;
        _joints.collectAttachedTo( uniqueBody, listPendingDestroy );
        for ( const PhysicsJointHandle& joint : listPendingDestroy )
        {
            destroyJoint( joint );
        }
        // 차체가 지워지는 바퀴 차도 함께.
        _vehicles.destroyAttachedTo( uniqueBody );
    }

    void JoltPhysicsScene::destroyBodies( span<const PhysicsBodyHandle> listBody )
    {
        if ( listBody.empty() )
            return;
        _uniqueDestroyScratch.clear();
        for ( const PhysicsBodyHandle& body : listBody )
        {
            _uniqueDestroyScratch.insert( body.getPacked() );
        }
        destroyJoints( _uniqueDestroyScratch );
        vector<JPH::BodyID>&       listRemoveID  = _listRemoveIDScratch;
        vector<JPH::BodyID>&       listDestroyID = _listDestroyIDScratch;
        vector<PhysicsBodyHandle>& listDestroyed = _listDestroyedScratch;
        listRemoveID.clear();
        listDestroyID.clear();
        listDestroyed.clear();
        for ( const PhysicsBodyHandle& body : listBody )
        {
            const JoltBodyRecord* pRecord = findBody( body );
            if ( pRecord != nullptr && pRecord->_bCharacterInner )
            {
                SW_LOG_ERROR_ID( "PhysicsScene.DestroyBodyBodyCharacterInner", "destroyBody: this body is a character's inner body - destroy the character instead" );
                continue;
            }
            JoltBodyRecord record;
            if ( _bodies.take( body, record ) == false )
                continue;
            if ( record._bEnabled )
                listRemoveID.push_back( record._bodyID );
            listDestroyID.push_back( record._bodyID );
            listDestroyed.push_back( body );
        }
        JPH::BodyInterface& bodyInterface = _system.GetBodyInterface();
        for ( const JPH::BodyID& bodyID : listRemoveID )
        {
            JoltUtil::wakeBodiesTouching( _system, bodyID );
        }
        if ( listRemoveID.empty() == false )
            bodyInterface.RemoveBodies( listRemoveID.data(), static_cast<int32>( listRemoveID.size() ) );
        if ( listDestroyID.empty() == false )
            bodyInterface.DestroyBodies( listDestroyID.data(), static_cast<int32>( listDestroyID.size() ) );
        _shapes.releaseUnusedBodyShapes();
        _contactListener.removeBodies( span<const PhysicsBodyHandle>{ listDestroyed.data(), listDestroyed.size() } );
    }

    uint32 JoltPhysicsScene::getBodyCount() const
    {
        return _bodies.size();
    }

    void JoltPhysicsScene::setBodyEnabled( PhysicsBodyHandle body, bool bEnabled )
    {
        JoltBodyRecord* pRecord = findBody( body );
        if ( pRecord == nullptr || pRecord->_bEnabled == bEnabled )
            return;
        JPH::BodyInterface& bodyInterface = _system.GetBodyInterface();
        if ( bEnabled )
        {
            bodyInterface.AddBody( pRecord->_bodyID, pRecord->_type != PhysicsBodyType::Static ? JPH::EActivation::Activate : JPH::EActivation::DontActivate );
        }
        else
        {
            JoltUtil::wakeBodiesTouching( _system, pRecord->_bodyID );
            bodyInterface.RemoveBody( pRecord->_bodyID );
            _contactListener.endContacts( body );
        }
        pRecord->_bEnabled = bEnabled;
    }

    bool JoltPhysicsScene::tryGetBodyTransform( PhysicsBodyHandle body, float3& outPosition, quaternion& outRotation ) const
    {
        const JoltBodyRecord* pRecord = findBody( body );
        if ( pRecord == nullptr )
            return false;
        JPH::RVec3 position;
        JPH::Quat  rotation{};
        _system.GetBodyInterface().GetPositionAndRotation( pRecord->_bodyID, position, rotation );
        outPosition = JoltUtil::toEngine( position );
        outRotation = JoltUtil::toEngine( rotation );
        return true;
    }

    void JoltPhysicsScene::readBodyStates( span<const PhysicsBodyHandle> listBody, span<PhysicsBodyState3D> outListState ) const
    {
        SW_ASSERT( listBody.size() == outListState.size() );
        // 스텝 밖이고 이 구간에 씬을 고치는 호출이 없다(계약) — 바디마다 잠그는 `GetBodyInterface` 대신 잠그지 않는 표에서 바디를 바로 읽는다.
        const JPH::BodyLockInterfaceNoLock& bodies = _system.GetBodyLockInterfaceNoLock();
        for ( size_t index = 0; index < listBody.size(); ++index )
        {
            const JoltBodyRecord* pRecord = findBody( listBody[index] );
            const JPH::Body*      pBody   = pRecord != nullptr ? bodies.TryGetBody( pRecord->_bodyID ) : nullptr;
            if ( pBody == nullptr )
                FatalFormat::reportFatalError( "JoltPhysicsScene::readBodyStates: the body handle is not live (pass only moved bodies whose owner matched)" );
            PhysicsBodyState3D& state = outListState[index];
            state._position           = JoltUtil::toEngine( pBody->GetPosition() );
            state._rotation           = JoltUtil::toEngine( pBody->GetRotation() );
            state._linearVelocity     = JoltUtil::toEngine( pBody->GetLinearVelocity() );
            state._angularVelocity    = JoltUtil::toEngine( pBody->GetAngularVelocity() );
        }
    }

    void JoltPhysicsScene::setBodyTransform( PhysicsBodyHandle body, const float3& position, const quaternion& rotation )
    {
        const JoltBodyRecord* pRecord = findBody( body );
        if ( pRecord == nullptr )
            return;
        const bool             bStatic    = pRecord->_type == PhysicsBodyType::Static;
        const JPH::EActivation activation = bStatic ? JPH::EActivation::DontActivate : JPH::EActivation::Activate;
        JPH::BodyInterface&    bodies     = _system.GetBodyInterface();
        // 정적 바디를 옮기면 옛 자리 위에서 자던 바디가 받침을 잃고 새 자리에서 자던 바디는 묻힌다 — Jolt 는 정적 바디 이동으로 이웃을 깨우지 않으므로 옛 · 새 경계 안 바디를 깨운다.
        // 두 경계를 합치지 않는다(멀리 순간이동하면 사이의 바디까지 깨어난다).
        const JPH::AABox oldBounds = bStatic ? bodies.GetTransformedShape( pRecord->_bodyID ).GetWorldSpaceBounds() : JPH::AABox{};
        bodies.SetPositionAndRotation( pRecord->_bodyID, JoltUtil::toJolt( position ), JoltUtil::toJolt( rotation ), activation );
        if ( bStatic )
        {
            bodies.ActivateBodiesInAABox( oldBounds, JPH::BroadPhaseLayerFilter{}, JPH::ObjectLayerFilter{} );
            bodies.ActivateBodiesInAABox( bodies.GetTransformedShape( pRecord->_bodyID ).GetWorldSpaceBounds(), JPH::BroadPhaseLayerFilter{}, JPH::ObjectLayerFilter{} );
        }
    }

    void JoltPhysicsScene::applyWorldOffset( const float3& delta )
    {
        JPH::BodyInterface& bodies = _system.GetBodyInterface();
        const JPH::Vec3     offset = JoltUtil::toJolt( delta );
        _bodies.forEach( [&bodies, &offset]( PhysicsBodyHandle /*body*/, const JoltBodyRecord& record )
        { bodies.SetPosition( record._bodyID, bodies.GetPosition( record._bodyID ) + offset, JPH::EActivation::DontActivate ); } );
        _softBodies.applyWorldOffset( offset );
        _characters.applyWorldOffset( delta );
        // 관절의 월드 점은 바디를 따라오지 않는다. 바디를 옮긴 뒤 함께 옮기지 않으면 관절이 바디를 옛 자리로 끌어당긴다.
        _joints.applyWorldOffset( delta );
    }

    void JoltPhysicsScene::moveKinematic( PhysicsBodyHandle body, const float3& targetPosition, const quaternion& targetRotation, float32 deltaTime )
    {
        const JoltBodyRecord* pRecord           = findBody( body );
        const bool            bNotKinematicBody = pRecord == nullptr || pRecord->_type != PhysicsBodyType::Kinematic || deltaTime <= 0.0f;
        if ( bNotKinematicBody )
            return;
        _system.GetBodyInterface().MoveKinematic( pRecord->_bodyID, JoltUtil::toJolt( targetPosition ), JoltUtil::toJolt( targetRotation ), deltaTime );
    }

    float3 JoltPhysicsScene::getLinearVelocity( PhysicsBodyHandle body ) const
    {
        const JoltBodyRecord* pRecord = findBody( body );
        return pRecord != nullptr ? JoltUtil::toEngine( _system.GetBodyInterface().GetLinearVelocity( pRecord->_bodyID ) ) : float3{};
    }

    void JoltPhysicsScene::setLinearVelocity( PhysicsBodyHandle body, const float3& velocity )
    {
        const JoltBodyRecord* pRecord = findBody( body );
        if ( pRecord != nullptr )
            _system.GetBodyInterface().SetLinearVelocity( pRecord->_bodyID, JoltUtil::toJolt( velocity ) );
    }

    void JoltPhysicsScene::setBodySurfaceVelocity( PhysicsBodyHandle body, const float3& velocity )
    {
        _contactListener.setSurfaceVelocity( body, findBody( body ) != nullptr ? velocity : float3{} );
    }

    float3 JoltPhysicsScene::getAngularVelocity( PhysicsBodyHandle body ) const
    {
        const JoltBodyRecord* pRecord = findBody( body );
        return pRecord != nullptr ? JoltUtil::toEngine( _system.GetBodyInterface().GetAngularVelocity( pRecord->_bodyID ) ) : float3{};
    }

    void JoltPhysicsScene::setAngularVelocity( PhysicsBodyHandle body, const float3& velocity )
    {
        const JoltBodyRecord* pRecord = findBody( body );
        if ( pRecord != nullptr )
            _system.GetBodyInterface().SetAngularVelocity( pRecord->_bodyID, JoltUtil::toJolt( velocity ) );
    }

    void JoltPhysicsScene::addForce( PhysicsBodyHandle body, const float3& force )
    {
        const JoltBodyRecord* pRecord = findBody( body );
        if ( pRecord != nullptr )
            _system.GetBodyInterface().AddForce( pRecord->_bodyID, JoltUtil::toJolt( force ) );
    }

    void JoltPhysicsScene::addImpulse( PhysicsBodyHandle body, const float3& impulse )
    {
        const JoltBodyRecord* pRecord = findBody( body );
        if ( pRecord != nullptr )
            _system.GetBodyInterface().AddImpulse( pRecord->_bodyID, JoltUtil::toJolt( impulse ) );
    }

    void JoltPhysicsScene::addImpulseAtPoint( PhysicsBodyHandle body, const float3& impulse, const float3& point )
    {
        const JoltBodyRecord* pRecord = findBody( body );
        if ( pRecord != nullptr )
            _system.GetBodyInterface().AddImpulse( pRecord->_bodyID, JoltUtil::toJolt( impulse ), JoltUtil::toJolt( point ) );
    }

    void JoltPhysicsScene::addTorque( PhysicsBodyHandle body, const float3& torque )
    {
        const JoltBodyRecord* pRecord = findBody( body );
        if ( pRecord != nullptr )
            _system.GetBodyInterface().AddTorque( pRecord->_bodyID, JoltUtil::toJolt( torque ) );
    }

    void JoltPhysicsScene::setBodyType( PhysicsBodyHandle body, PhysicsBodyType type )
    {
        JoltBodyRecord* pRecord = findBody( body );
        if ( pRecord == nullptr || pRecord->_type == type )
            return;
        JPH::BodyInterface& bodyInterface = _system.GetBodyInterface();
        if ( pRecord->_type == PhysicsBodyType::Static )
        {
            // 정적으로 만든 바디는 움직임 정보가 없다. `_bAllowTypeChange` 로 만든 것만 바꿀 수 있다.
            const JPH::BodyLockRead lock{ _system.GetBodyLockInterface(), pRecord->_bodyID };
            if ( lock.Succeeded() && lock.GetBody().GetMotionPropertiesUnchecked() == nullptr )
            {
                SW_LOG_ERROR_ID( "PhysicsScene.SetBodyTypeBodyCreatedStatic", "setBodyType: the body was created Static without _bAllowTypeChange" );
                return;
            }
        }
        const JPH::EActivation activation = type == PhysicsBodyType::Static ? JPH::EActivation::DontActivate : JPH::EActivation::Activate;
        bodyInterface.SetMotionType( pRecord->_bodyID, JoltPhysicsSceneInternal::toMotionType( type ), activation );
        bodyInterface.SetObjectLayer( pRecord->_bodyID, LayerUtil::makeObjectLayer( pRecord->_layer, type != PhysicsBodyType::Static ) );
        pRecord->_type = type;
    }

    void JoltPhysicsScene::setGravityFactor( PhysicsBodyHandle body, float32 factor )
    {
        const JoltBodyRecord* pRecord = findBody( body );
        if ( pRecord != nullptr )
            _system.GetBodyInterface().SetGravityFactor( pRecord->_bodyID, factor );
    }

    float32 JoltPhysicsScene::getBodyMass( PhysicsBodyHandle body ) const
    {
        const JoltBodyRecord* pRecord = findBody( body );
        if ( pRecord == nullptr )
            return 0.0f;
        const JPH::BodyLockRead lock{ _system.GetBodyLockInterface(), pRecord->_bodyID };
        if ( lock.Succeeded() == false || lock.GetBody().GetMotionPropertiesUnchecked() == nullptr )
            return 0.0f;
        const float32 inverseMass = lock.GetBody().GetMotionPropertiesUnchecked()->GetInverseMassUnchecked();
        return inverseMass > 0.0f ? 1.0f / inverseMass : 0.0f;
    }

    bool JoltPhysicsScene::isBodySleeping( PhysicsBodyHandle body ) const
    {
        const JoltBodyRecord* pRecord = findBody( body );
        return pRecord != nullptr && pRecord->_type != PhysicsBodyType::Static && _system.GetBodyInterface().IsActive( pRecord->_bodyID ) == false;
    }

    void JoltPhysicsScene::wakeBody( PhysicsBodyHandle body )
    {
        const JoltBodyRecord* pRecord      = findBody( body );
        const bool            bActivatable = pRecord != nullptr && pRecord->_bEnabled && pRecord->_type != PhysicsBodyType::Static;
        if ( bActivatable )
            _system.GetBodyInterface().ActivateBody( pRecord->_bodyID );
    }

    void JoltPhysicsScene::setPairCollisionEnabled( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB, bool bCollide )
    {
        _contactListener.setPairCollisionEnabled( bodyA, bodyB, bCollide );
    }

    // --- 캐릭터끼리 · 캐릭터 접촉 -------------------------------------------------------------------------------------------

    JoltPhysicsScene::CharacterSnapshotCollision::CharacterSnapshotCollision( const ObjectLayerPairFilter& layerFilter )
        : _pLayerFilter{ &layerFilter }
        , _listEntry{}
        , _mapHandle{}
        , _grid{ kCellSize }
        , _revision{ 0 }
        , _nextSequence{ 0 }
        , _emptyEntryCount{ 0 }
    {
    }

    void JoltPhysicsScene::CharacterSnapshotCollision::add( const JPH::CharacterVirtual* pCharacter, JPH::Ref<JPH::CharacterVirtual> pMirror, uint8 layer )
    {
        const SlotHandle gridHandle = SlotHandle::make( _nextSequence++, 1 );
        _listEntry.push_back( Entry{ pCharacter, std::move( pMirror ), gridHandle, layer, ++_revision } );
        _mapHandle[pCharacter] = gridHandle;
        refreshGrid( _listEntry.back() );
    }

    void JoltPhysicsScene::CharacterSnapshotCollision::remove( const JPH::CharacterVirtual* pCharacter )
    {
        const auto it = _mapHandle.find( pCharacter );
        if ( it == _mapHandle.end() )
            return;
        Entry* const pEntry = VectorUtil::findSortedBy<&Entry::_gridHandle>( _listEntry, it->second );
        SW_ASSERT( pEntry != nullptr );
        _grid.remove( pEntry->_gridHandle );
        _mapHandle.erase( pCharacter );
        // 칸은 비워만 둔다 — 지울 때마다 한 칸씩 당기면 지우는 수 × 남은 수만큼 옮긴다(한 프레임에 수백을 지우는 웨이브 · 셀 언로드).
        // 핸들 순서가 그대로라 이분 찾기는 빈 칸을 지나치고, 빈 칸의 핸들은 격자 · 표에 없어 찾을 일이 없다.
        pEntry->_pCharacter = nullptr;
        pEntry->_pMirror    = nullptr;
        ++_emptyEntryCount;
        if ( static_cast<size_t>( _emptyEntryCount ) * 2 <= _listEntry.size() )
            return;
        // 절반 넘게 비면 한 번에 당긴다(남은 것의 차례는 그대로다) — 지우기 하나의 몫은 평균 상수다.
        VectorUtil::removeIf( _listEntry, []( const Entry& entry )
        { return entry._pMirror == nullptr; } );
        _emptyEntryCount = 0;
    }

    void JoltPhysicsScene::CharacterSnapshotCollision::clear()
    {
        _listEntry.clear();
        _mapHandle.clear();
        _grid.clear();
        _emptyEntryCount = 0;
    }

    const JoltPhysicsScene::CharacterSnapshotCollision::Entry* JoltPhysicsScene::CharacterSnapshotCollision::findEntry( const JPH::CharacterVirtual* pCharacter ) const
    {
        const auto it = _mapHandle.find( pCharacter );
        return it != _mapHandle.end() ? &getEntry( it->second ) : nullptr;
    }

    JoltPhysicsScene::CharacterSnapshotCollision::Entry* JoltPhysicsScene::CharacterSnapshotCollision::findEntry( const JPH::CharacterVirtual* pCharacter )
    {
        const auto it = _mapHandle.find( pCharacter );
        return it != _mapHandle.end() ? VectorUtil::findSortedBy<&Entry::_gridHandle>( _listEntry, it->second ) : nullptr;
    }

    const JoltPhysicsScene::CharacterSnapshotCollision::Entry& JoltPhysicsScene::CharacterSnapshotCollision::getEntry( SlotHandle gridHandle ) const
    {
        const Entry* const pEntry = VectorUtil::findSortedBy<&Entry::_gridHandle>( _listEntry, gridHandle );
        SW_ASSERT( pEntry != nullptr );
        return *pEntry;
    }

    void JoltPhysicsScene::CharacterSnapshotCollision::refreshGrid( const Entry& entry )
    {
        JPH::AABox bounds = entry._pMirror->GetShape()->GetWorldSpaceBounds( entry._pMirror->GetCenterOfMassTransform().ToMat44(), JPH::Vec3::sOne() );
        bounds.ExpandBy( JPH::Vec3::sReplicate( entry._pMirror->GetCharacterPadding() ) );
        _grid.update( entry._gridHandle, bounds.mMin.GetX(), bounds.mMin.GetZ(), bounds.mMax.GetX(), bounds.mMax.GetZ() );
    }

    void JoltPhysicsScene::CharacterSnapshotCollision::commitPose( const JPH::CharacterVirtual& character )
    {
        Entry* const pEntry = findEntry( &character );
        if ( pEntry == nullptr )
            return;
        JPH::CharacterVirtual& mirror = *pEntry->_pMirror;
        mirror.SetLinearVelocity( character.GetLinearVelocity() );
        // 서 있는 캐릭터는 격자 상자가 그대로다 — 다시 셈하지 않는다(셰이프는 `commitShape` 가 따로 맞춘다).
        const bool bStill = mirror.GetPosition() == character.GetPosition() && mirror.GetRotation() == character.GetRotation();
        if ( bStill )
            return;
        mirror.SetPosition( character.GetPosition() );
        mirror.SetRotation( character.GetRotation() );
        pEntry->_movedRevision = ++_revision;
        refreshGrid( *pEntry );
    }

    void JoltPhysicsScene::CharacterSnapshotCollision::setPosition( const JPH::CharacterVirtual& character, JPH::RVec3Arg position )
    {
        Entry* const pEntry = findEntry( &character );
        if ( pEntry == nullptr )
            return;
        JPH::CharacterVirtual& mirror = *pEntry->_pMirror;
        mirror.SetPosition( position );
        pEntry->_movedRevision = ++_revision;
        refreshGrid( *pEntry );
    }

    void JoltPhysicsScene::CharacterSnapshotCollision::commitShape( const JPH::CharacterVirtual& character, const JPH::BroadPhaseLayerFilter& broadPhaseFilter,
                                                                    const JPH::ObjectLayerFilter& objectLayerFilter, const JPH::BodyFilter& bodyFilter, const JPH::ShapeFilter& shapeFilter,
                                                                    JPH::TempAllocator& allocator )
    {
        Entry* const pEntry = findEntry( &character );
        if ( pEntry == nullptr )
            return;
        JPH::CharacterVirtual& mirror = *pEntry->_pMirror;
        (void)mirror.SetShape( character.GetShape(), FLT_MAX, broadPhaseFilter, objectLayerFilter, bodyFilter, shapeFilter, allocator );
        pEntry->_movedRevision = ++_revision;
        refreshGrid( *pEntry );
    }

    bool JoltPhysicsScene::CharacterSnapshotCollision::hasMovedNeighbor( const JPH::CharacterVirtual& character, const JPH::AABox& bounds, uint64 sinceRevision ) const
    {
        CandidateList listCandidate;
        collectCandidates( bounds, listCandidate );
        for ( const SlotHandle candidate : listCandidate )
        {
            const Entry& entry = getEntry( candidate );
            if ( entry._pCharacter != &character && entry._movedRevision > sinceRevision )
                return true;
        }
        return false;
    }

    void JoltPhysicsScene::CharacterSnapshotCollision::collectCandidates( const JPH::AABox& bounds, CandidateList& outListCandidate ) const
    {
        const AABB2D queryBounds{
            float2{bounds.mMin.GetX() - kQuerySlack, bounds.mMin.GetZ() - kQuerySlack},
            float2{bounds.mMax.GetX() + kQuerySlack, bounds.mMax.GetZ() + kQuerySlack}
        };
        _grid.visitAABB( queryBounds, [&outListCandidate]( SlotHandle handle )
        { outListCandidate.push_back( handle ); } );
        // 여러 셀에 걸친 상대는 여러 번 온다 — 핸들 순(= 올린 차례)으로 정렬하고 겹친 것을 지운다.
        VectorUtil::sortUnique( outListCandidate );
    }

    void JoltPhysicsScene::CharacterSnapshotCollision::CollideCharacter( const JPH::CharacterVirtual* pCharacter, JPH::RMat44Arg centerOfMassTransform,
                                                                         const JPH::CollideShapeSettings& collideShapeSettings, JPH::RVec3Arg baseOffset,
                                                                         JPH::CollideShapeCollector& ioCollector ) const
    {
        // Jolt 5.6.0 `CharacterVsCharacterCollisionSimple::CollideCharacter` 를 그대로 옮기고, 상대만 사본으로 읽는다.
        const JPH::Mat44          transform1 = centerOfMassTransform.PostTranslated( -baseOffset ).ToMat44();
        const JPH::Shape* const   pShape1    = pCharacter->GetShape();
        JPH::CollideShapeSettings settings   = collideShapeSettings;
        const JPH::AABox          bounds1    = pShape1->GetWorldSpaceBounds( transform1, JPH::Vec3::sOne() );
        const Entry*              pSelf      = findEntry( pCharacter );
        const uint8               layer1     = pSelf != nullptr ? pSelf->_layer : 0;
        const CollisionLayers&    layers     = _pLayerFilter->getLayers();
        JPH::AABox                query      = pShape1->GetWorldSpaceBounds( centerOfMassTransform.ToMat44(), JPH::Vec3::sOne() );
        query.ExpandBy( JPH::Vec3::sReplicate( collideShapeSettings.mMaxSeparationDistance ) ); // 상대의 패딩은 격자 상자에 들어 있다
        CandidateList listCandidate;
        collectCandidates( query, listCandidate );
        for ( const SlotHandle candidate : listCandidate )
        {
            const Entry& entry    = getEntry( candidate );
            const bool   bSkipped = entry._pCharacter == pCharacter || ioCollector.ShouldEarlyOut();
            if ( bSkipped || layers.shouldCollide( layer1, entry._layer ) == false )
                continue;
            const JPH::Mat44 transform2 = entry._pMirror->GetCenterOfMassTransform().PostTranslated( -baseOffset ).ToMat44();
            // 상대의 패딩만큼 더 멀리서 잡는다 — 패딩 없는 셰이프와 부딪히고 Jolt 가 `GetContactsAtPosition` 에서 고친다.
            settings.mMaxSeparationDistance = collideShapeSettings.mMaxSeparationDistance + entry._pMirror->GetCharacterPadding();
            const JPH::Shape* const pShape2 = entry._pMirror->GetShape();
            JPH::AABox              bounds2 = pShape2->GetWorldSpaceBounds( transform2, JPH::Vec3::sOne() );
            bounds2.ExpandBy( JPH::Vec3::sReplicate( settings.mMaxSeparationDistance ) );
            if ( bounds1.Overlaps( bounds2 ) == false )
                continue;
            ioCollector.SetUserData( reinterpret_cast<uint64>( entry._pMirror.GetPtr() ) );
            JPH::CollisionDispatch::sCollideShapeVsShape( pShape1, pShape2, JPH::Vec3::sOne(), JPH::Vec3::sOne(), transform1, transform2, JPH::SubShapeIDCreator(),
                                                          JPH::SubShapeIDCreator(), settings, ioCollector );
        }
        ioCollector.SetUserData( 0 );
    }

    void JoltPhysicsScene::CharacterSnapshotCollision::CastCharacter( const JPH::CharacterVirtual* pCharacter, JPH::RMat44Arg centerOfMassTransform, JPH::Vec3Arg direction,
                                                                      const JPH::ShapeCastSettings& shapeCastSettings, JPH::RVec3Arg baseOffset, JPH::CastShapeCollector& ioCollector ) const
    {
        // Jolt 5.6.0 `CharacterVsCharacterCollisionSimple::CastCharacter` 를 그대로 옮기고, 상대만 사본으로 읽는다.
        const JPH::Mat44       transform1 = centerOfMassTransform.PostTranslated( -baseOffset ).ToMat44();
        const JPH::ShapeCast   shapeCast{ pCharacter->GetShape(), JPH::Vec3::sOne(), transform1, direction };
        const JPH::Vec3        origin       = shapeCast.mShapeWorldBounds.GetCenter();
        const JPH::Vec3        extents      = shapeCast.mShapeWorldBounds.GetExtent() + JPH::Vec3::sReplicate( shapeCastSettings.mExtraConvexRadius );
        JPH::ShapeCastSettings castSettings = shapeCastSettings;
        const JPH::ShapeFilter shapeFilter;
        const Entry*           pSelf  = findEntry( pCharacter );
        const uint8            layer1 = pSelf != nullptr ? pSelf->_layer : 0;
        const CollisionLayers& layers = _pLayerFilter->getLayers();
        // 쓸고 지나가는 상자 전체를 격자에서 찾는다(상대의 패딩은 격자 상자에 들어 있다).
        JPH::AABox query = pCharacter->GetShape()->GetWorldSpaceBounds( centerOfMassTransform.ToMat44(), JPH::Vec3::sOne() );
        query.ExpandBy( JPH::Vec3::sReplicate( shapeCastSettings.mExtraConvexRadius ) );
        JPH::AABox swept = query;
        swept.Translate( direction );
        query.Encapsulate( swept );
        CandidateList listCandidate;
        collectCandidates( query, listCandidate );
        for ( const SlotHandle candidate : listCandidate )
        {
            const Entry& entry    = getEntry( candidate );
            const bool   bSkipped = entry._pCharacter == pCharacter || ioCollector.ShouldEarlyOut();
            if ( bSkipped || layers.shouldCollide( layer1, entry._layer ) == false )
                continue;
            const JPH::Mat44 transform2 = entry._pMirror->GetCenterOfMassTransform().PostTranslated( -baseOffset ).ToMat44();
            const float32    padding    = entry._pMirror->GetCharacterPadding();
            // 상대의 패딩만큼 겉껍질을 두껍게 쓴다 — Jolt 가 `ValidateMovement` 에서 고친다.
            castSettings.mExtraConvexRadius = shapeCastSettings.mExtraConvexRadius + padding;
            const JPH::Shape* const pShape2 = entry._pMirror->GetShape();
            JPH::AABox              bounds2 = pShape2->GetWorldSpaceBounds( transform2, JPH::Vec3::sOne() );
            bounds2.ExpandBy( extents + JPH::Vec3::sReplicate( padding ) );
            if ( JPH::RayAABoxHits( origin, direction, bounds2.mMin, bounds2.mMax ) == false )
                continue;
            ioCollector.SetUserData( reinterpret_cast<uint64>( entry._pMirror.GetPtr() ) );
            JPH::CollisionDispatch::sCastShapeVsShapeWorldSpace( shapeCast, castSettings, pShape2, JPH::Vec3::sOne(), shapeFilter, transform2, JPH::SubShapeIDCreator(),
                                                                 JPH::SubShapeIDCreator(), ioCollector );
        }
        ioCollector.SetUserData( 0 );
    }

    void JoltPhysicsScene::CharacterContactListener::OnContactAdded( const JPH::CharacterVirtual*, const JPH::CharacterContact&, JPH::CharacterContactSettings& ioSettings )
    {
        ioSettings.mCanReceiveImpulses = false;
    }

    void JoltPhysicsScene::CharacterContactListener::OnContactPersisted( const JPH::CharacterVirtual*, const JPH::CharacterContact&, JPH::CharacterContactSettings& ioSettings )
    {
        ioSettings.mCanReceiveImpulses = false;
    }

    // --- 접촉 -------------------------------------------------------------------------------------------------------------

    JoltPhysicsScene::ContactListener::ContactListener( const ObjectLayerPairFilter& layerFilter, const BodyTable& bodies )
        : _layerFilter{ layerFilter }
        , _bodies{ bodies }
        , _pairFilter{}
        , _mapSurfaceVelocity{}
        , _tracker{}
        , _listEvent{}
        , _reportMutex{}
        , _listReport{}
    {
    }

    JPH::ValidateResult JoltPhysicsScene::ContactListener::OnContactValidate( const JPH::Body& bodyA, const JPH::Body& bodyB, JPH::RVec3Arg, const JPH::CollideShapeResult& )
    {
        if ( _pairFilter.isEmpty() )
            return JPH::ValidateResult::AcceptAllContactsForThisBodyPair;
        const PhysicsBodyHandle handleA = PhysicsBodyHandle::fromPacked( bodyA.GetUserData() );
        const PhysicsBodyHandle handleB = PhysicsBodyHandle::fromPacked( bodyB.GetUserData() );
        return _pairFilter.canCollide( handleA, handleB ) ? JPH::ValidateResult::AcceptAllContactsForThisBodyPair
                                                          : JPH::ValidateResult::RejectAllContactsForThisBodyPair;
    }

    void JoltPhysicsScene::ContactListener::OnContactAdded( const JPH::Body& bodyA, const JPH::Body& bodyB, const JPH::ContactManifold& manifold, JPH::ContactSettings& ioSettings )
    {
        record( bodyA, bodyB, manifold, ioSettings, PhysicsContactPhase::Begin );
    }

    void JoltPhysicsScene::ContactListener::OnContactPersisted( const JPH::Body& bodyA, const JPH::Body& bodyB, const JPH::ContactManifold& manifold,
                                                                JPH::ContactSettings& ioSettings )
    {
        record( bodyA, bodyB, manifold, ioSettings, PhysicsContactPhase::Stay );
    }

    void JoltPhysicsScene::ContactListener::OnContactRemoved( const JPH::SubShapeIDPair& subShapePair )
    {
        Report report;
        report._bodyA._body = _bodies.findHandle( subShapePair.GetBody1ID() );
        report._bodyB._body = _bodies.findHandle( subShapePair.GetBody2ID() );
        report._subShapeA   = subShapePair.GetSubShapeID1().GetValue();
        report._subShapeB   = subShapePair.GetSubShapeID2().GetValue();
        report._phase       = PhysicsContactPhase::End;
        scoped_lock<mutex> lock{ _reportMutex };
        _listReport.push_back( report );
    }

    void JoltPhysicsScene::ContactListener::record( const JPH::Body& bodyA, const JPH::Body& bodyB, const JPH::ContactManifold& manifold, JPH::ContactSettings& ioSettings,
                                                    PhysicsContactPhase phase )
    {
        // 겹침 응답 쌍(두 프로필 중 약한 쪽이 Overlap)은 밀어내지 않고 겹침만 낸다 — 이 쌍의 접촉을 센서로 돌린다(Jolt `ContactSettings::mIsSensor`).
        // 잡 스레드가 읽는다 — 응답 표는 step 사이(`setLayerCollision`)에만 바뀐다. 추가 · 유지 모두 매번 정해야 한다(설정은 접촉마다 새로 온다).
        const bool bOverlapPair = _layerFilter.getLayers().getResponse( LayerUtil::getLayer( bodyA.GetObjectLayer() ), LayerUtil::getLayer( bodyB.GetObjectLayer() ) ) == CollisionResponse::Overlap;
        if ( bOverlapPair )
            ioSettings.mIsSensor = true;
        // 서브 셰이프의 재질로 마찰과 반발을 섞는다(바디 값은 첫 셰이프의 재질).
        const Material* pMaterialA = Material::find( bodyA.GetShape()->GetMaterial( manifold.mSubShapeID1 ) );
        const Material* pMaterialB = Material::find( bodyB.GetShape()->GetMaterial( manifold.mSubShapeID2 ) );
        if ( pMaterialA != nullptr && pMaterialB != nullptr )
        {
            ioSettings.mCombinedFriction    = JoltPhysicsSceneInternal::combineFriction( pMaterialA->getFriction(), pMaterialB->getFriction() );
            ioSettings.mCombinedRestitution = MathUtil::max( pMaterialA->getRestitution(), pMaterialB->getRestitution() );
        }

        const PhysicsBodyHandle handleA = PhysicsBodyHandle::fromPacked( bodyA.GetUserData() );
        const PhysicsBodyHandle handleB = PhysicsBodyHandle::fromPacked( bodyB.GetUserData() );
        // 컨베이어: 접촉 설정은 접촉마다 새로 오므로 아래의 이른 반환보다 앞에서 정한다. 상대 면 속도는 B − A 다.
        // 출처: https://github.com/jrouwe/JoltPhysics/blob/v5.6.0/Samples/Tests/General/ConveyorBeltTest.cpp
        if ( _mapSurfaceVelocity.empty() == false )
        {
            const auto   foundA                       = _mapSurfaceVelocity.find( handleA.getPacked() );
            const auto   foundB                       = _mapSurfaceVelocity.find( handleB.getPacked() );
            const float3 velocityA                    = foundA != _mapSurfaceVelocity.end() ? foundA->second : float3{};
            const float3 velocityB                    = foundB != _mapSurfaceVelocity.end() ? foundB->second : float3{};
            ioSettings.mRelativeLinearSurfaceVelocity = JoltUtil::toJolt( velocityB - velocityA );
        }
        // 유지 값은 유지를 내는 쌍만 쓴다 — 나머지는 충격량 어림과 전역 잠금을 건너뛴다(감사 S-1). 추적기는 step 사이에만 쓰여 잡 스레드가 함께 읽어도 된다.
        if ( phase == PhysicsContactPhase::Stay && _tracker.isStayReported( handleA, handleB ) == false )
            return;

        Report report;
        report._bodyA._body         = handleA;
        report._bodyB._body         = handleB;
        report._bodyA._bTrigger     = bodyA.IsSensor();
        report._bodyB._bTrigger     = bodyB.IsSensor();
        report._bodyA._bOverlapOnly = bOverlapPair; // 이 쌍만의 표시다 — 추적기는 쌍마다 바디 정보를 든다
        report._bodyB._bOverlapOnly = bOverlapPair;
        report._bodyA._surface      = pMaterialA != nullptr ? pMaterialA->getName() : hashed_string{};
        report._bodyB._surface      = pMaterialB != nullptr ? pMaterialB->getName() : hashed_string{};
        report._point               = JoltUtil::toEngine( manifold.GetWorldSpaceContactPointOn1( 0 ) );
        report._normal              = JoltUtil::toEngine( manifold.mWorldSpaceNormal );
        report._subShapeA           = manifold.mSubShapeID1.GetValue();
        report._subShapeB           = manifold.mSubShapeID2.GetValue();
        report._phase               = phase;
        const bool bSolidPair       = bodyA.IsSensor() == false && bodyB.IsSensor() == false;
        if ( bSolidPair && bOverlapPair == false )
        {
            JPH::CollisionEstimationResult estimate;
            JPH::EstimateCollisionResponse( bodyA, bodyB, manifold, estimate, ioSettings );
            float32 impulse = 0.0f;
            for ( const float32 contactImpulse : estimate.mContactImpulse )
            {
                impulse += contactImpulse;
            }
            report._impulse = impulse;
        }
        scoped_lock<mutex> lock{ _reportMutex };
        _listReport.push_back( report );
    }

    bool JoltPhysicsScene::ContactListener::isEarlierReport( const Report& lhs, const Report& rhs )
    {
        if ( lhs._bodyA._body != rhs._bodyA._body )
            return lhs._bodyA._body < rhs._bodyA._body;
        if ( lhs._bodyB._body != rhs._bodyB._body )
            return lhs._bodyB._body < rhs._bodyB._body;
        if ( lhs._subShapeA != rhs._subShapeA )
            return lhs._subShapeA < rhs._subShapeA;
        if ( lhs._subShapeB != rhs._subShapeB )
            return lhs._subShapeB < rhs._subShapeB;
        return lhs._phase < rhs._phase;
    }

    void JoltPhysicsScene::ContactListener::beginStep()
    {
        _listEvent.clear();
        {
            scoped_lock<mutex> lock{ _reportMutex };
            _listReport.clear();
        }
        _tracker.refreshStayPairs(); // 잡 스레드가 이 스텝 동안 `isStayReported` 를 읽는다 — 바뀐 듣기를 먼저 적용한다
    }

    void JoltPhysicsScene::ContactListener::setSurfaceVelocity( PhysicsBodyHandle body, const float3& velocity )
    {
        if ( velocity.getLengthSquared() > 0.0f )
            _mapSurfaceVelocity[body.getPacked()] = velocity;
        else
            _mapSurfaceVelocity.erase( body.getPacked() );
    }

    void JoltPhysicsScene::ContactListener::removeBodies( span<const PhysicsBodyHandle> listBody )
    {
        _tracker.removeBodies( listBody );
        _pairFilter.removeBodies( listBody );
        for ( const PhysicsBodyHandle& body : listBody )
        {
            _mapSurfaceVelocity.erase( body.getPacked() );
        }
    }

    void JoltPhysicsScene::ContactListener::flush( const JPH::PhysicsSystem& system, const PartialStep* pPartialStep )
    {
        // 일부만 흐르는 걸음에서 두 바디의 접촉이 갱신되는가. 온전한 걸음이면 늘 참이다.
        const auto isStepped = [this, pPartialStep]( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB )
        { return pPartialStep == nullptr || pPartialStep->isPairStepped( _bodies.findID( bodyA ), _bodies.findID( bodyB ) ); };
        // 스텝이 끝나 잡 스레드는 더 붙이지 않는다 — 잠금은 다투지 않고, 목록을 만지는 자리가 모두 같은 잠금 아래라는 계약을 형식(`SW_GUARDED_BY`)으로 둔다.
        scoped_lock<mutex> lock{ _reportMutex };
        // 잡 스레드가 붙인 순서는 매번 다르다. 바디 쌍, 서브 셰이프, 단계 순으로 정렬해 같은 입력이면 같은 이벤트를 낸다.
        VectorUtil::sort( _listReport, &ContactListener::isEarlierReport );
        for ( Report& report : _listReport )
        {
            if ( report._bodyA._body.isValid() == false || report._bodyB._body.isValid() == false )
                continue;
            if ( isStepped( report._bodyA._body, report._bodyB._body ) == false )
                continue; // 서 있는 쌍은 접촉 캐시째 되돌린다 — 추적기도 모른다
            switch ( report._phase )
            {
                case PhysicsContactPhase::Begin:
                {
                    const JoltBodyRecord* pRecordA = _bodies.find( report._bodyA._body );
                    const JoltBodyRecord* pRecordB = _bodies.find( report._bodyB._body );
                    if ( pRecordA == nullptr || pRecordB == nullptr )
                        break;
                    report._bodyA._userData = pRecordA->_userData;
                    report._bodyB._userData = pRecordB->_userData;
                    _tracker.beginSubContact( report._bodyA, report._bodyB, report._point, report._normal, report._impulse );
                    break;
                }
                case PhysicsContactPhase::Stay:
                {
                    _tracker.persistSubContact( report._bodyA._body, report._bodyB._body, report._point, report._normal, report._impulse );
                    break;
                }
                case PhysicsContactPhase::End:
                {
                    // Jolt 는 바디가 잠들면 그 접촉마다 제거를 알린다(`JPH::ContactListener::OnContactAdded` 설명) — 떨어진 것이 아니니 끝내지 않고 쉬게 둔다.
                    if ( isPairAsleep( system, report._bodyA._body, report._bodyB._body ) )
                        _tracker.suspendSubContact( report._bodyA._body, report._bodyB._body );
                    else
                        _tracker.endSubContact( report._bodyA._body, report._bodyB._body );
                    break;
                }
            }
        }
        _listReport.clear();
        _tracker.resumeSubContacts( [this, &system]( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB )
        { return isPairAsleep( system, bodyA, bodyB ); } );
        _tracker.flushEvents( _listEvent, isStepped );
        // 상대 속도는 스텝 뒤 바디 상태로 채운다 — 2D 백엔드와 같은 때라 두 차원의 강체 반응이 같은 값을 본다. 잠금 없는 바디 창구(스텝 밖)다.
        const JPH::BodyInterface& bodies = system.GetBodyInterfaceNoLock();
        for ( PhysicsContactEvent3D& event : _listEvent )
        {
            if ( event.isOverlap() || event._phase == PhysicsContactPhase::End )
                continue;
            const JoltBodyRecord* const pRecordA = _bodies.find( event._bodyA );
            const JoltBodyRecord* const pRecordB = _bodies.find( event._bodyB );
            if ( pRecordA == nullptr || pRecordB == nullptr )
                continue;
            const JPH::RVec3 point        = JPH::RVec3( JoltUtil::toJolt( event._point ) );
            event._relativeVelocity       = JoltUtil::toEngine( bodies.GetPointVelocity( pRecordB->_bodyID, point ) - bodies.GetPointVelocity( pRecordA->_bodyID, point ) );
            event._relativeLinearVelocity = JoltUtil::toEngine( bodies.GetLinearVelocity( pRecordB->_bodyID ) - bodies.GetLinearVelocity( pRecordA->_bodyID ) );
        }
    }

    bool JoltPhysicsScene::ContactListener::isPairAsleep( const JPH::PhysicsSystem& system, PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB ) const
    {
        // 잠든 섬은 정적이 아닌 바디가 모두 잔다 — 두 바디 다 활성이 아니면(정적은 늘 활성이 아니다) 그 쌍은 잠들어 있다.
        const JoltBodyRecord* pRecordA = _bodies.find( bodyA );
        const JoltBodyRecord* pRecordB = _bodies.find( bodyB );
        if ( pRecordA == nullptr || pRecordB == nullptr )
            return false;
        const JPH::BodyInterface& bodies = system.GetBodyInterface();
        return bodies.IsActive( pRecordA->_bodyID ) == false && bodies.IsActive( pRecordB->_bodyID ) == false;
    }

    PhysicsVehicleHandle JoltPhysicsScene::createWheeledVehicleImpl( PhysicsBodyHandle chassis, const PhysicsWheeledVehicleDesc& desc )
    {
        const JoltBodyRecord* pChassis = findBody( chassis );
        if ( pChassis == nullptr || pChassis->_type != PhysicsBodyType::Dynamic )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.WheeledVehicleNeedsDynamic", "Wheeled vehicle needs a dynamic chassis body" );
            return PhysicsVehicleHandle{};
        }
        // 한 차체에 차 둘이면 두 구속이 같은 바디를 서로 다른 서스펜션으로 끈다(Jolt 는 막지 않는다). 언리얼 Chaos Vehicle 도 차체 하나에 이동 컴포넌트 하나다.
        if ( _vehicles.isAttachedTo( chassis ) )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.WheeledVehicleChassisTaken", "Wheeled vehicle chassis already has a vehicle" );
            return PhysicsVehicleHandle{};
        }
        return _vehicles.create( chassis, pChassis->_bodyID, LayerUtil::makeObjectLayer( pChassis->_layer, true ), desc );
    }

    void JoltPhysicsScene::destroyVehicle( PhysicsVehicleHandle vehicle )
    {
        wakeBody( _vehicles.destroy( vehicle ) );
    }

    bool JoltPhysicsScene::isVehicleValid( PhysicsVehicleHandle vehicle ) const
    {
        return _vehicles.isValid( vehicle );
    }

    void JoltPhysicsScene::setVehicleInput( PhysicsVehicleHandle vehicle, float32 forward, float32 right, float32 brake, float32 handBrake )
    {
        wakeBody( _vehicles.setInput( vehicle, forward, right, brake, handBrake ) ); // 입력이 있으면 자는 차체를 깨운다
    }

    bool JoltPhysicsScene::tryGetVehicleState( PhysicsVehicleHandle vehicle, PhysicsVehicleState& outState ) const
    {
        return _vehicles.tryGetState( vehicle, outState );
    }

    PhysicsSoftBodyHandle JoltPhysicsScene::createSoftBodyImpl( const PhysicsSoftBodyDesc& desc )
    {
        return _softBodies.create( desc, LayerUtil::makeObjectLayer( desc._layer, true ) );
    }

    // --- 시뮬레이션 상태(리플레이 키) -----------------------------------------------------------------------------------------

    /**
     * @brief 시뮬레이션 상태 바이트입니다. 엔진 칸(바디 짝 표 · 접촉 쌍 · 구속 · 캐릭터 · 소프트 바디) 뒤에 Jolt 시스템 바이트를 길이 없이 붙인다.
     * @details 시스템 바이트의 잘림 · 깨짐은 Jolt 가 되돌려 보아야 안다(`PhysicsScene.SimulationStateNotRestored` 뒤 되돌림). 바깥 리플레이 키 칸이 이 바이트 전체를 길이로 감싼다.
     */
    struct JoltPhysicsScene::SimulationState
    {
        using ContactTracker = ContactListener::ContactTracker;

        /** @brief 바퀴 차의 둘째 바디 자리입니다(차는 차체 하나에 건 구속이다). */
        static constexpr uint32 kVehicleBodyIndex = 0xFFFFFFFEu;

        /** @brief 상태를 싣는 바디 하나의 짝 열쇠입니다 — 다시 지은 씬에서 핸들 · Jolt 번호가 달라도 (사용자 값, 차례)는 같다. */
        struct LiveBody
        {
            uint64            _userData{ 0 };
            uint32            _ordinal{ 0 }; ///< 같은 사용자 값을 가진 바디 가운데 핸들 차례
            JPH::BodyID       _bodyID{};
            PhysicsBodyHandle _body{};
        };

        /**
         * @brief 상태를 싣는 구속 하나입니다(관절 · 바퀴 차). 두 바디의 짝 표 자리와 같은 쌍 안의 핸들 차례로 짝짓는다.
         * @details Jolt `SaveState( Constraints )` 는 시스템 안 구속 차례로 짝지어, 컴포넌트가 관절을 다른 차례로 다시 지은 씬에서 엇갈린다. 그래서 구속마다 `Constraint::SaveState` 로 따로 뜬다.
         */
        struct LiveConstraint
        {
            uint32           _bodyIndexA{ 0 };
            uint32           _bodyIndexB{ 0 }; ///< 월드에 건 관절은 `kNoBodyIndex`, 바퀴 차는 `kVehicleBodyIndex`
            uint32           _ordinal{ 0 };
            JPH::Constraint* _pConstraint{ nullptr };
        };

        /** @brief 상태를 싣는 캐릭터 하나입니다(바디와 같은 (사용자 값, 차례) 열쇠). */
        struct LiveCharacter
        {
            uint64                 _userData{ 0 };
            uint32                 _ordinal{ 0 };
            PhysicsCharacterHandle _character{};
        };

        /**
         * @brief 상태를 싣는 소프트 바디(천) 하나입니다(바디와 같은 (사용자 값, 차례) 열쇠).
         * @details Jolt `SaveState( Bodies )` 는 Jolt 번호로 짝짓는데 천은 컴포넌트가 다른 차례로 다시 지어 번호가 엇갈린다. 그래서 몸마다 `Body::SaveState`(정점 위치 · 속도 포함)로 따로 뜬다.
         */
        struct LiveSoftBody
        {
            uint64      _userData{ 0 };
            uint32      _ordinal{ 0 };
            JPH::BodyID _bodyID{};
        };

        /** @brief 상태 바이트의 소프트 바디 한 칸입니다. 되돌릴 때 사용자 값을 지금 id 로 옮긴다(`matchSoftBodies`). */
        struct SavedSoftBody
        {
            uint64        _userData{ 0 };
            uint32        _ordinal{ 0 };
            bool          _bActive{ false }; ///< 깨어 있었다. `Body::SaveState` 는 깨어 있음을 싣지 않는다(바디 관리자의 활성 목록이 든다)
            vector<uint8> _bytes{};          ///< Jolt `Body::SaveState`
        };

        /** @brief 상태 바이트의 바디 짝 표 한 칸입니다. */
        struct SavedBody
        {
            uint64      _userData{ 0 };
            uint32      _ordinal{ 0 };
            uint32      _savedIndex{ 0 }; ///< 짝 표에 쓴 자리(접촉 쌍 · 구속이 이 자리로 바디를 적는다). 바이트에 싣지 않고 되돌릴 때 매긴다
            JPH::BodyID _bodyID{};
        };

        /** @brief 상태 바이트의 구속 한 칸입니다(`LiveConstraint` 의 열쇠와 Jolt 바이트). */
        struct SavedConstraint
        {
            uint32        _bodyIndexA{ 0 };
            uint32        _bodyIndexB{ 0 };
            uint32        _ordinal{ 0 };
            uint32        _solveOrder{ 0 }; ///< `computeSolveOrder`
            vector<uint8> _bytes{};         ///< Jolt `Constraint::SaveState`
        };

        vector<SavedBody>                        _listBody;
        vector<ContactTracker::SavedPair>        _listPair;
        vector<SavedConstraint>                  _listConstraint;
        vector<CharacterManager::SavedCharacter> _listCharacter;
        vector<SavedSoftBody>                    _listSoftBody;
        vector<uint8>                            _systemBytes; ///< Jolt `PhysicsSystem::SaveState`(`kSimulationStateParts`)

        SW_DECLARE_STATE_IO();

        /**
         * @brief 상태를 싣는 산 바디를 (사용자 값, 차례) 순으로 모읍니다.
         * @details shortcut: 한 사용자 값의 바디 여럿(래그돌 · 파편)은 핸들 차례로 짝짓는다 — 다시 지을 때 같은 차례로 지어야 맞고, 다르면 바디 종류 대조가 아니라 상태가 엇갈린다. 바디마다 안정 열쇠가 생기면 그것으로 바꾼다.
         */
        static vector<LiveBody> collectBodies( const BodyTable& bodies );
        /**
         * @brief 상태를 싣는 산 구속을 (A 자리, B 자리, 차례) 순으로 모읍니다. @p mapBodyIndex 는 핸들 → 짝 표 자리입니다.
         * @details 짝 표에 없는 바디(꺼진 바디 · 캐릭터 속 바디)에 걸린 구속은 싣지 않는다 — 뜨는 쪽과 되돌리는 쪽이 같은 규칙이라 수가 맞는다.
         */
        static vector<LiveConstraint> collectConstraints( const JointTable& joints, const JoltVehicleManager& vehicles, const unordered_map<uint64, uint32>& mapBodyIndex );
        /** @brief 산 캐릭터를 (사용자 값, 차례) 순으로 모읍니다. */
        static vector<LiveCharacter> collectCharacters( const CharacterManager& characters );
        /** @brief 산 소프트 바디를 (사용자 값, 차례) 순으로 모읍니다. */
        static vector<LiveSoftBody> collectSoftBodies( const JoltSoftBodyManager& softBodies );
        /**
         * @brief @p listConstraint 의 구속마다 시스템 안 차례를 0 부터 빈틈 없이 접은 풀이 차례입니다(자리는 @p listConstraint 와 같다).
         * @details Jolt 는 섬 안의 구속을 시스템 안 차례로 푼다(`ConstraintManager::sSortConstraints`). 되돌리기가 이 차례로 구속을 다시 넣어야 첫 스텝이 같다.
         */
        static vector<uint32> computeSolveOrder( const JPH::PhysicsSystem& system, const vector<LiveConstraint>& listConstraint );

        /**
         * @brief 바디 칸의 사용자 값을 @p mapUserData 로 옮겨 다시 정렬하고, @p listLive 에서 짝을 찾아 칸마다 산 자리를 @p outListLiveIndex 에 냅니다. 정렬 앞 자리는 `SavedBody::_savedIndex` 에 남습니다.
         *        짝 없는 칸이 있거나 칸이 산 수보다 많으면 오류를 남기고 false 입니다. 짝 없는 산 것(뜬 뒤에 선 것)은 그대로 둡니다. 캐릭터 · 소프트 바디도 같습니다.
         */
        [[nodiscard]] bool matchBodies( const unordered_map<uint64, uint64>& mapUserData, const vector<LiveBody>& listLive, vector<uint32>& outListLiveIndex );
        [[nodiscard]] bool matchCharacters( const unordered_map<uint64, uint64>& mapUserData, const vector<LiveCharacter>& listLive, vector<uint32>& outListLiveIndex );
        [[nodiscard]] bool matchSoftBodies( const unordered_map<uint64, uint64>& mapUserData, const vector<LiveSoftBody>& listLive, vector<uint32>& outListLiveIndex );
        /**
         * @brief 구속 칸을 @p listLive 와 자리마다 견줍니다(같은 열쇠 순). 칸의 Jolt 바이트 · 풀이 차례는 되돌리기가 그대로 쓴다.
         *        수 · 열쇠가 다르거나, 풀이 차례가 범위 밖이거나 겹치면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool matchConstraints( const vector<LiveConstraint>& listLive ) const;
    };

    void JoltPhysicsScene::SimulationState::serializeState( StateIO& io )
    {
        // 접촉 쌍의 칸 배치도 여기 둔다. 추적기 헤더는 물리 씬 헤더가 모두 끌어 StateIO.h 를 include 하지 않는다.
        // 원소 하나의 최소 크기는 `io.list` 가 기본값 원소를 써 보고 센다(빈 표면 글 · 빈 Jolt 바이트는 길이 칸만).
        const auto contactBody = []( StateIO& entryIO, ContactTracker::SavedBody& body )
        {
            entryIO.value( body._index );
            entryIO.flag( body._bTrigger );
            entryIO.flag( body._bOverlapOnly );
            entryIO.value( body._surface );
        };
        io.list( _listBody, []( StateIO& entryIO, SavedBody& body )
        {
            entryIO.value( body._userData );
            entryIO.value( body._ordinal );
            uint32 bodyID = body._bodyID.GetIndexAndSequenceNumber();
            entryIO.value( bodyID );
            if ( entryIO.isReading() )
                body._bodyID = JPH::BodyID{ bodyID };
        } );
        io.list( _listPair, [&contactBody]( StateIO& entryIO, ContactTracker::SavedPair& pair )
        {
            contactBody( entryIO, pair._first );
            contactBody( entryIO, pair._second );
            entryIO.value( pair._point );
            entryIO.value( pair._normal );
            entryIO.value( pair._subContactCount );
            entryIO.value( pair._suspendedCount );
        } );
        io.list( _listConstraint, []( StateIO& entryIO, SavedConstraint& constraint )
        {
            entryIO.value( constraint._bodyIndexA );
            entryIO.value( constraint._bodyIndexB );
            entryIO.value( constraint._ordinal );
            entryIO.value( constraint._solveOrder );
            entryIO.value( constraint._bytes );
        } );
        io.list( _listCharacter, []( StateIO& entryIO, CharacterManager::SavedCharacter& character )
        {
            entryIO.value( character._userData );
            entryIO.value( character._ordinal );
            entryIO.value( character._velocity );
            entryIO.value( character._carriedVelocity );
            entryIO.value( character._groundYawRate );
            entryIO.value( character._bytes );
        } );
        io.list( _listSoftBody, []( StateIO& entryIO, SavedSoftBody& softBody )
        {
            entryIO.value( softBody._userData );
            entryIO.value( softBody._ordinal );
            entryIO.flag( softBody._bActive );
            entryIO.value( softBody._bytes );
        } );
        io.remainingBytes( _systemBytes );
    }

    vector<JoltPhysicsScene::SimulationState::LiveBody> JoltPhysicsScene::SimulationState::collectBodies( const BodyTable& bodies )
    {
        vector<LiveBody>              listBody;
        unordered_map<uint64, uint32> mapOrdinal;
        bodies.forEach( [&listBody, &mapOrdinal]( PhysicsBodyHandle body, const JoltBodyRecord& record )
        {
            if ( record.isInSimulationState() )
                listBody.push_back( LiveBody{ record._userData, mapOrdinal[record._userData]++, record._bodyID, body } );
        } );
        VectorUtil::sort( listBody, Ascending<&LiveBody::_userData, &LiveBody::_ordinal>{} );
        return listBody;
    }

    vector<JoltPhysicsScene::SimulationState::LiveConstraint> JoltPhysicsScene::SimulationState::collectConstraints( const JointTable& joints, const JoltVehicleManager& vehicles, const unordered_map<uint64, uint32>& mapBodyIndex )
    {
        vector<LiveConstraint>        listConstraint;
        unordered_map<uint64, uint32> mapOrdinal; // (A 자리, B 자리) → 다음 차례
        const auto                    findIndex = [&mapBodyIndex]( PhysicsBodyHandle body, uint32& outIndex )
        {
            if ( body.isValid() == false )
            {
                outIndex = ContactTracker::kNoBodyIndex; // 월드에 건 관절
                return true;
            }
            const unordered_map<uint64, uint32>::const_iterator iter = mapBodyIndex.find( body.getPacked() );
            outIndex                                                 = iter != mapBodyIndex.end() ? iter->second : 0u;
            return iter != mapBodyIndex.end();
        };
        const auto add = [&listConstraint, &mapOrdinal]( uint32 indexA, uint32 indexB, JPH::Constraint* pConstraint )
        {
            const uint64 pairKey = ( static_cast<uint64>( indexA ) << 32u ) | indexB;
            listConstraint.push_back( LiveConstraint{ indexA, indexB, mapOrdinal[pairKey]++, pConstraint } );
        };
        joints.forEachConstraint( [&findIndex, &add]( const JointTable::Bodies& joined, JPH::Constraint* pConstraint )
        {
            uint32 indexA = 0;
            uint32 indexB = 0;
            if ( findIndex( joined._bodyA, indexA ) && findIndex( joined._bodyB, indexB ) )
                add( indexA, indexB, pConstraint );
        } );
        vehicles.forEachConstraint( [&findIndex, &add]( PhysicsBodyHandle chassis, JPH::Constraint* pConstraint )
        {
            uint32 indexA = 0;
            if ( chassis.isValid() && findIndex( chassis, indexA ) )
                add( indexA, kVehicleBodyIndex, pConstraint );
        } );
        VectorUtil::sort( listConstraint, Ascending<&LiveConstraint::_bodyIndexA, &LiveConstraint::_bodyIndexB, &LiveConstraint::_ordinal>{} );
        return listConstraint;
    }

    vector<JoltPhysicsScene::SimulationState::LiveCharacter> JoltPhysicsScene::SimulationState::collectCharacters( const CharacterManager& characters )
    {
        vector<LiveCharacter>         listCharacter;
        unordered_map<uint64, uint32> mapOrdinal;
        characters.forEachCharacter( [&listCharacter, &mapOrdinal]( uint64 userData, PhysicsCharacterHandle character )
        { listCharacter.push_back( LiveCharacter{ userData, mapOrdinal[userData]++, character } ); } );
        VectorUtil::sort( listCharacter, Ascending<&LiveCharacter::_userData, &LiveCharacter::_ordinal>{} );
        return listCharacter;
    }

    vector<JoltPhysicsScene::SimulationState::LiveSoftBody> JoltPhysicsScene::SimulationState::collectSoftBodies( const JoltSoftBodyManager& softBodies )
    {
        vector<LiveSoftBody>          listSoftBody;
        unordered_map<uint64, uint32> mapOrdinal;
        softBodies.forEachBody( [&listSoftBody, &mapOrdinal]( uint64 userData, const JPH::BodyID& bodyID )
        { listSoftBody.push_back( LiveSoftBody{ userData, mapOrdinal[userData]++, bodyID } ); } );
        VectorUtil::sort( listSoftBody, Ascending<&LiveSoftBody::_userData, &LiveSoftBody::_ordinal>{} );
        return listSoftBody;
    }

    vector<uint32> JoltPhysicsScene::SimulationState::computeSolveOrder( const JPH::PhysicsSystem& system, const vector<LiveConstraint>& listConstraint )
    {
        const JPH::Constraints             listSystemConstraint = system.GetConstraints();
        unordered_map<const void*, uint32> mapSystemOrder;
        mapSystemOrder.reserve( listSystemConstraint.size() );
        for ( uint32 order = 0; order < static_cast<uint32>( listSystemConstraint.size() ); ++order )
        {
            mapSystemOrder[listSystemConstraint[order].GetPtr()] = order;
        }
        // 짝 표 구속은 모두 시스템에 들었다(`JointTable` · 바퀴 차가 넣는다). 시스템 차례를 0 부터 빈틈 없는 차례로 접는다.
        vector<uint32> listSystemOrder( listConstraint.size() );
        vector<uint32> listByOrder( listConstraint.size() );
        for ( uint32 index = 0; index < static_cast<uint32>( listConstraint.size() ); ++index )
        {
            const unordered_map<const void*, uint32>::const_iterator iter = mapSystemOrder.find( listConstraint[index]._pConstraint );
            listSystemOrder[index]                                        = iter != mapSystemOrder.end() ? iter->second : MathUtil::kMaxUInt32;
            listByOrder[index]                                            = index;
        }
        VectorUtil::sort( listByOrder, [&listSystemOrder]( uint32 lhs, uint32 rhs )
        { return listSystemOrder[lhs] != listSystemOrder[rhs] ? listSystemOrder[lhs] < listSystemOrder[rhs] : lhs < rhs; } );
        vector<uint32> listSolveOrder( listConstraint.size() );
        for ( uint32 position = 0; position < static_cast<uint32>( listByOrder.size() ); ++position )
        {
            listSolveOrder[listByOrder[position]] = position;
        }
        return listSolveOrder;
    }

    bool JoltPhysicsScene::SimulationState::matchBodies( const unordered_map<uint64, uint64>& mapUserData, const vector<LiveBody>& listLive, vector<uint32>& outListLiveIndex )
    {
        const uint32 savedCount = static_cast<uint32>( _listBody.size() );
        // 뜬 뒤에 선 바디(키를 찍은 프레임에 아직 짓지 않은 래그돌 · 몸)는 짝 없이 그대로 둔다. 뜬 실행도 그 바디를 다음 물리 프레임에 새로 지었다.
        // 뜬 바디가 빠진 씬만 거절한다.
        if ( listLive.size() < savedCount )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateBodyCount", "restoreSimulationState: the scene has %# bodies but the state has %# - bodies were removed since it was saved",
                             static_cast<uint32>( listLive.size() ), savedCount );
            return false;
        }
        // 짝 표의 사용자 값은 뜰 때의 오브젝트 id 다. 지금 id 로 옮겨 다시 정렬한 뒤 자리마다 산 바디와 견준다. 정렬 전 자리는 `_savedIndex` 가 기억한다.
        for ( uint32 index = 0; index < savedCount; ++index )
        {
            _listBody[index]._savedIndex = index;
        }
        if ( JoltPhysicsSceneInternal::tryRemapUserData( mapUserData, _listBody ) == false )
            return false;
        const size_t missingIndex = JoltPhysicsSceneInternal::matchSavedToLive( listLive, _listBody, outListLiveIndex );
        if ( missingIndex != _listBody.size() )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateBodyMissing", "restoreSimulationState: no body for user data %# (#%#) - the scene does not match the saved one", _listBody[missingIndex]._userData,
                             _listBody[missingIndex]._ordinal );
            return false;
        }
        return true;
    }

    bool JoltPhysicsScene::SimulationState::matchCharacters( const unordered_map<uint64, uint64>& mapUserData, const vector<LiveCharacter>& listLive, vector<uint32>& outListLiveIndex )
    {
        if ( _listCharacter.size() > listLive.size() )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateCharacterCount", "restoreSimulationState: the scene has %# characters but the state has %# - characters were removed since it was saved",
                             static_cast<uint32>( listLive.size() ), static_cast<uint32>( _listCharacter.size() ) );
            return false;
        }
        // 바디와 같은 까닭으로 옮긴 사용자 값으로 다시 정렬한 뒤 짝짓는다. 뜬 뒤에 선 캐릭터는 그대로 둔다.
        if ( JoltPhysicsSceneInternal::tryRemapUserData( mapUserData, _listCharacter ) == false )
            return false;
        const size_t missingIndex = JoltPhysicsSceneInternal::matchSavedToLive( listLive, _listCharacter, outListLiveIndex );
        if ( missingIndex != _listCharacter.size() )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateCharacterMissing", "restoreSimulationState: no character for user data %# (#%#) - the scene does not match the saved one",
                             _listCharacter[missingIndex]._userData, _listCharacter[missingIndex]._ordinal );
            return false;
        }
        return true;
    }

    bool JoltPhysicsScene::SimulationState::matchSoftBodies( const unordered_map<uint64, uint64>& mapUserData, const vector<LiveSoftBody>& listLive, vector<uint32>& outListLiveIndex )
    {
        if ( _listSoftBody.size() > listLive.size() )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateSoftBodyCount", "restoreSimulationState: the scene has %# soft bodies but the state has %# - they were removed since it was saved",
                             static_cast<uint32>( listLive.size() ), static_cast<uint32>( _listSoftBody.size() ) );
            return false;
        }
        // 바디와 같은 까닭으로 옮긴 사용자 값으로 다시 정렬한 뒤 짝짓는다. 뜬 뒤에 선 소프트 바디는 그대로 둔다.
        if ( JoltPhysicsSceneInternal::tryRemapUserData( mapUserData, _listSoftBody ) == false )
            return false;
        const size_t missingIndex = JoltPhysicsSceneInternal::matchSavedToLive( listLive, _listSoftBody, outListLiveIndex );
        if ( missingIndex != _listSoftBody.size() )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateSoftBodyMissing", "restoreSimulationState: no soft body for user data %# (#%#) - the scene does not match the saved one",
                             _listSoftBody[missingIndex]._userData, _listSoftBody[missingIndex]._ordinal );
            return false;
        }
        return true;
    }

    bool JoltPhysicsScene::SimulationState::matchConstraints( const vector<LiveConstraint>& listLive ) const
    {
        const uint32 savedCount = static_cast<uint32>( _listConstraint.size() );
        if ( _listConstraint.size() != listLive.size() )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateConstraintCount", "restoreSimulationState: the scene has %# joints and vehicles but the state has %# - they were added or removed since it was saved",
                             static_cast<uint32>( listLive.size() ), savedCount );
            return false;
        }
        // 뜰 때와 같은 열쇠(짝 표 자리) 순으로 정렬돼 있어 자리마다 견준다.
        vector<uint8> listOrderSeen( savedCount, uint8{ 0 } );
        for ( uint32 index = 0; index < savedCount; ++index )
        {
            const SavedConstraint& saved = _listConstraint[index];
            if ( saved._solveOrder >= savedCount || listOrderSeen[saved._solveOrder] != 0 )
            {
                SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateConstraintOrder", "restoreSimulationState: the solve order %# of joint or vehicle #%# is out of range or repeated - the state bytes are broken",
                                 saved._solveOrder, index );
                return false;
            }
            listOrderSeen[saved._solveOrder]      = 1;
            const LiveConstraint& live            = listLive[index];
            const bool            bSameConstraint = live._bodyIndexA == saved._bodyIndexA && live._bodyIndexB == saved._bodyIndexB && live._ordinal == saved._ordinal;
            if ( bSameConstraint == false )
            {
                SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateConstraintMissing", "restoreSimulationState: no joint or vehicle between bodies #%# and #%# (#%#) - the scene does not match the saved one",
                                 saved._bodyIndexA, saved._bodyIndexB, saved._ordinal );
                return false;
            }
        }
        return true;
    }

    /**
     * @brief 상태를 되돌릴 때 바디의 Jolt 번호를 저장된 것으로 맞춥니다(Jolt 는 상태를 번호로 짝짓는다). 저장된 번호를 받을 바디와 그 번호를 비켜 줄 바디를 올리고 `run` 을 한 번 부릅니다.
     * @details 바디는 모두 지운 뒤 다시 짓는다. 하나씩 바꾸면 아직 지우지 않은 바디가 저장된 번호를 쥐고 있을 수 있다. 핸들 · 사용자 값은 그대로다.
     *          중간에 지면 지은 것을 지우고 옛 번호에 그대로 되돌린다(언리얼 Chaos 되감기도 실패한 프레임을 버리고 앞 상태로 돌아간다).
     */
    class JoltPhysicsScene::BodyRebuild
    {
    public:
        BodyRebuild( JPH::PhysicsSystem& system, BodyTable& bodies, JointTable& joints )
            : _system{ system }
            , _bodies{ bodies }
            , _joints{ joints }
            , _listEntry{}
            , _listSettings{}
            , _uniqueTargetIndex{}
            , _listJoint{}
            , _listCreatedID{}
            , _attachedJointCount{ 0 }
        {
        }

        /** @brief @p body 를 저장된 번호 @p targetID 로 다시 짓게 올립니다. 관절 · 차가 걸린 바디는 올리지 않는다. */
        void addRebuild( PhysicsBodyHandle body, const JPH::BodyID& targetID )
        {
            _listEntry.push_back( Entry{ body, _bodies.findID( body ), targetID, {}, false, false } );
            _uniqueTargetIndex.insert( targetID.GetIndex() );
        }
        /** @brief @p body 를 Jolt 가 주는 새 번호로 비켜서게 올립니다. 관절은 옮긴 바디에 새로 짓는다. 바퀴 차의 차체는 올리지 않는다. */
        void addMove( PhysicsBodyHandle body ) { _listEntry.push_back( Entry{ body, _bodies.findID( body ), {}, {}, true, false } ); }
        /** @brief @p bodyID 의 자리를 다시 지을 바디가 받아야 하는지입니다. */
        bool isTargeted( const JPH::BodyID& bodyID ) const { return _uniqueTargetIndex.count( bodyID.GetIndex() ) != 0; }
        /** @brief 올린 바디를 다시 짓습니다. 지면 오류를 남기고 앞 상태로 되돌린 뒤 false 입니다. */
        [[nodiscard]] bool run();

    private:
        /** @brief 다시 지을 바디 하나입니다. 지우기 앞의 설정은 `_listSettings` 의 같은 자리에 있다. */
        struct Entry
        {
            PhysicsBodyHandle _body{};
            JPH::BodyID       _liveID{};   ///< 지우기 앞 번호(되돌릴 번호)
            JPH::BodyID       _targetID{}; ///< 받을 저장된 번호(`_bMove` 면 쓰지 않는다)
            vector<uint8>     _state{};    ///< 자세 · 속도(지은 프레임에 받은 명령까지)
            bool              _bMove{ false };
            bool              _bActive{ false };
        };

        /** @brief 저장된 번호를 지우지 않을 바디(캐릭터 속 바디 · 소프트 바디)가 쥐고 있으면 오류를 남기고 false 입니다. 바디를 지우기 전에 본다. */
        [[nodiscard]] bool areTargetsFree() const;
        /** @brief 비켜설 바디에 걸린 관절의 설정 · 상태를 떠 두고 뺍니다. */
        void               detachJoints();
        [[nodiscard]] bool attachJoint( const JointTable::Detached& detached );
        /** @brief 바디의 설정 · 상태를 떠 두고 Jolt 에서 지웁니다. */
        void takeBody( Entry& entry );
        void removeBody( const JPH::BodyID& bodyID );
        /** @brief 바디를 저장된 번호로 짓습니다. */
        [[nodiscard]] bool rebuildBody( const Entry& entry, const JPH::BodyCreationSettings& settings );
        /** @brief 바디를 새 번호로 짓고 떠 둔 자세 · 속도를 넣습니다. */
        [[nodiscard]] bool moveBody( const Entry& entry, const JPH::BodyCreationSettings& settings );
        /** @brief 지은 Jolt 바디를 @p handle 의 것으로 시스템에 넣습니다. */
        void addBody( JPH::Body& body, PhysicsBodyHandle handle, bool bActive );
        void rollBack();

    private:
        JPH::PhysicsSystem&                   _system;
        BodyTable&                            _bodies;
        JointTable&                           _joints;
        vector<Entry>                         _listEntry;
        JPH::Array<JPH::BodyCreationSettings> _listSettings; ///< 16 바이트 정렬 칸(RVec3 · Quat)이라 Jolt 할당자의 배열에 둔다. `_listEntry` 와 같은 차례다
        unordered_set<uint32>                 _uniqueTargetIndex;
        vector<JointTable::Detached>          _listJoint;
        vector<JPH::BodyID>                   _listCreatedID;      ///< 다시 지어 시스템에 넣은 바디의 새 번호
        size_t                                _attachedJointCount; ///< 다시 지어 시스템에 넣은 관절 수(`_listJoint` 앞쪽)
    };

    bool JoltPhysicsScene::BodyRebuild::run()
    {
        if ( areTargetsFree() == false )
            return false;
        detachJoints();
        _listSettings.reserve( _listEntry.size() );
        for ( Entry& entry : _listEntry )
        {
            takeBody( entry );
        }
        for ( size_t index = 0; index < _listEntry.size(); ++index )
        {
            const Entry& entry    = _listEntry[index];
            const bool   bCreated = entry._bMove ? moveBody( entry, _listSettings[index] ) : rebuildBody( entry, _listSettings[index] );
            if ( bCreated == false )
            {
                rollBack();
                return false;
            }
        }
        for ( const JointTable::Detached& joint : _listJoint )
        {
            if ( attachJoint( joint ) == false )
            {
                SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateJointNotMoved", "restoreSimulationState: the joint of a body moved off a saved id could not be rebuilt" );
                rollBack();
                return false;
            }
            ++_attachedJointCount;
        }
        return true;
    }

    bool JoltPhysicsScene::BodyRebuild::areTargetsFree() const
    {
        unordered_set<uint32> uniqueFreedIndex;
        for ( const Entry& entry : _listEntry )
        {
            uniqueFreedIndex.insert( entry._liveID.GetIndex() );
        }
        JPH::BodyIDVector listUsedID;
        _system.GetBodies( listUsedID );
        for ( const JPH::BodyID& usedID : listUsedID )
        {
            if ( isTargeted( usedID ) && uniqueFreedIndex.count( usedID.GetIndex() ) == 0 )
            {
                SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateBodyIDTaken", "restoreSimulationState: body id %# is taken - the scene was built in a different order than the saved one",
                                 usedID.GetIndexAndSequenceNumber() );
                return false;
            }
        }
        return true;
    }

    void JoltPhysicsScene::BodyRebuild::detachJoints()
    {
        unordered_set<uint64> uniqueMovedBody; // 관절마다 옮길 바디 목록을 훑지 않는다(관절 수 x 옮길 바디 수)
        for ( const Entry& entry : _listEntry )
        {
            if ( entry._bMove )
                uniqueMovedBody.insert( entry._body.getPacked() );
        }
        _joints.detachFrom( uniqueMovedBody, _listJoint );
    }

    bool JoltPhysicsScene::BodyRebuild::attachJoint( const JointTable::Detached& detached )
    {
        const JointTable::Bodies joined = _joints.findBodies( detached._joint );
        return _joints.attach( detached, _bodies.findID( joined._bodyA ), _bodies.findID( joined._bodyB ) );
    }

    void JoltPhysicsScene::BodyRebuild::takeBody( Entry& entry )
    {
        {
            const JPH::BodyLockRead lock( _system.GetBodyLockInterfaceNoLock(), entry._liveID );
            JPH::StateRecorderImpl  recorder;
            lock.GetBody().SaveState( recorder );
            _listSettings.push_back( lock.GetBody().GetBodyCreationSettings() );
            entry._state   = JoltPhysicsSceneInternal::copyRecorded( recorder );
            entry._bActive = lock.GetBody().IsActive();
        }
        removeBody( entry._liveID );
    }

    void JoltPhysicsScene::BodyRebuild::removeBody( const JPH::BodyID& bodyID )
    {
        JPH::BodyInterface& bodyInterface = _system.GetBodyInterface();
        bodyInterface.RemoveBody( bodyID );
        bodyInterface.DestroyBody( bodyID );
        _bodies.releaseID( bodyID );
    }

    bool JoltPhysicsScene::BodyRebuild::rebuildBody( const Entry& entry, const JPH::BodyCreationSettings& settings )
    {
        JPH::Body* const pBody = _system.GetBodyInterface().CreateBodyWithID( entry._targetID, settings );
        if ( pBody == nullptr )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateBodyIDTaken", "restoreSimulationState: body id %# is taken - the scene was built in a different order than the saved one", entry._targetID.GetIndexAndSequenceNumber() );
            return false;
        }
        addBody( *pBody, entry._body, false ); // 자세 · 깨어 있음은 상태 바이트가 정한다
        _listCreatedID.push_back( entry._targetID );
        return true;
    }

    bool JoltPhysicsScene::BodyRebuild::moveBody( const Entry& entry, const JPH::BodyCreationSettings& settings )
    {
        JPH::BodyInterface& bodyInterface = _system.GetBodyInterface();
        JPH::Body* const    pBody         = bodyInterface.CreateBody( settings );
        const bool          bRead         = pBody != nullptr && JoltPhysicsSceneInternal::restoreRecorded( *pBody, entry._state );
        if ( bRead == false )
        {
            if ( pBody != nullptr )
                bodyInterface.DestroyBody( pBody->GetID() ); // 아직 시스템에 넣지 않았다
            SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateBodyNotMoved", "restoreSimulationState: a body built after the save could not be moved off a saved id" );
            return false;
        }
        addBody( *pBody, entry._body, entry._bActive );
        _listCreatedID.push_back( pBody->GetID() );
        return true;
    }

    void JoltPhysicsScene::BodyRebuild::addBody( JPH::Body& body, PhysicsBodyHandle handle, bool bActive )
    {
        body.SetUserData( handle.getPacked() );
        _bodies.setID( handle, body.GetID() );
        _system.GetBodyInterface().AddBody( body.GetID(), bActive ? JPH::EActivation::Activate : JPH::EActivation::DontActivate );
    }

    void JoltPhysicsScene::BodyRebuild::rollBack()
    {
        for ( size_t index = 0; index < _attachedJointCount; ++index )
        {
            _joints.removeConstraint( _listJoint[index]._joint );
        }
        // 새 바디가 옛 번호를 쥐었을 수 있어 모두 지운 뒤에 되돌린다.
        for ( const JPH::BodyID& bodyID : _listCreatedID )
        {
            removeBody( bodyID );
        }
        for ( size_t index = 0; index < _listEntry.size(); ++index )
        {
            const Entry&     entry = _listEntry[index];
            JPH::Body* const pBody = _system.GetBodyInterface().CreateBodyWithID( entry._liveID, _listSettings[index] );
            if ( pBody == nullptr )
            {
                SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateRollbackLost", "restoreSimulationState: body id %# could not be put back after a failed rebuild - the body is gone",
                                 entry._liveID.GetIndexAndSequenceNumber() );
                continue;
            }
            // 이 바디에서 방금 뜬 바이트라 지지 않아야 한다. 지면 바디는 다시 넣되 지은 때의 자세로 선다.
            if ( JoltPhysicsSceneInternal::restoreRecorded( *pBody, entry._state ) == false )
            {
                SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateRollbackBodyState", "restoreSimulationState: body id %# was put back after a failed rebuild but its motion state could not be read back",
                                 entry._liveID.GetIndexAndSequenceNumber() );
            }
            addBody( *pBody, entry._body, entry._bActive );
        }
        for ( const JointTable::Detached& joint : _listJoint )
        {
            if ( attachJoint( joint ) == false )
                SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateRollbackJointLost", "restoreSimulationState: a joint could not be put back after a failed rebuild - the joint no longer acts" );
        }
    }

    void JoltPhysicsScene::collectJointedBodies( unordered_set<uint64>& outUniqueBody ) const
    {
        _joints.forEachConstraint( [&outUniqueBody]( const JointTable::Bodies& joined, const JPH::Constraint* /*constraint*/ )
        {
            outUniqueBody.insert( joined._bodyA.getPacked() );
            outUniqueBody.insert( joined._bodyB.getPacked() );
        } );
        _vehicles.forEachConstraint( [&outUniqueBody]( PhysicsBodyHandle chassis, const JPH::Constraint* /*constraint*/ )
        { outUniqueBody.insert( chassis.getPacked() ); } );
    }

    bool JoltPhysicsScene::saveSimulationState( vector<uint8>& outBytes ) const
    {
        using Internal = JoltPhysicsSceneInternal;
        outBytes.clear();
        SimulationState                         state;
        const vector<SimulationState::LiveBody> listBody = SimulationState::collectBodies( _bodies );
        unordered_map<uint64, uint32>           mapBodyIndex; // 핸들 → 짝 표 자리(접촉 쌍 · 구속이 자리로 바디를 적는다)
        mapBodyIndex.reserve( listBody.size() );
        state._listBody.reserve( listBody.size() );
        for ( uint32 index = 0; index < static_cast<uint32>( listBody.size() ); ++index )
        {
            const SimulationState::LiveBody& body = listBody[index];
            state._listBody.push_back( SimulationState::SavedBody{ body._userData, body._ordinal, index, body._bodyID } );
            mapBodyIndex[body._body.getPacked()] = index;
        }
        // 접촉 추적기의 닿은 쌍. 빠지면 되돌린 뒤 Jolt 캐시의 접촉은 유지로만 와서 추적기가 모르는 쌍이 되고, 떨어져도 끝이 나오지 않는다.
        _contactListener.getTracker().collectSavedPairs( state._listPair, [&mapBodyIndex]( PhysicsBodyHandle body )
        {
            const unordered_map<uint64, uint32>::const_iterator iter = mapBodyIndex.find( body.getPacked() );
            return iter != mapBodyIndex.end() ? iter->second : SimulationState::ContactTracker::kNoBodyIndex;
        } );
        // 관절 · 바퀴 차의 구속 상태(누적 충격량 · 모터 · 바퀴 회전)와 캐릭터. Jolt 의 SaveState 는 둘 다 싣지 않는다(캐릭터는 시스템 밖이다).
        const vector<SimulationState::LiveConstraint> listConstraint = SimulationState::collectConstraints( _joints, _vehicles, mapBodyIndex );
        const vector<uint32>                          listSolveOrder = SimulationState::computeSolveOrder( _system, listConstraint );
        state._listConstraint.reserve( listConstraint.size() );
        for ( size_t index = 0; index < listConstraint.size(); ++index )
        {
            const SimulationState::LiveConstraint& constraint = listConstraint[index];
            JPH::StateRecorderImpl                 constraintRecorder;
            constraint._pConstraint->SaveState( constraintRecorder );
            state._listConstraint.push_back(
                SimulationState::SavedConstraint{ constraint._bodyIndexA, constraint._bodyIndexB, constraint._ordinal, listSolveOrder[index], Internal::copyRecorded( constraintRecorder ) } );
        }
        const vector<SimulationState::LiveCharacter> listCharacter = SimulationState::collectCharacters( _characters );
        state._listCharacter.reserve( listCharacter.size() );
        for ( const SimulationState::LiveCharacter& character : listCharacter )
        {
            CharacterManager::SavedCharacter& saved = state._listCharacter.emplace_back();
            saved._userData                         = character._userData;
            saved._ordinal                          = character._ordinal;
            _characters.saveState( character._character, saved );
        }
        const vector<SimulationState::LiveSoftBody> listSoftBody = SimulationState::collectSoftBodies( _softBodies );
        state._listSoftBody.reserve( listSoftBody.size() );
        for ( const SimulationState::LiveSoftBody& softBody : listSoftBody )
        {
            const JPH::BodyLockRead lock( _system.GetBodyLockInterfaceNoLock(), softBody._bodyID );
            JPH::StateRecorderImpl  softBodyRecorder;
            lock.GetBody().SaveState( softBodyRecorder );
            state._listSoftBody.push_back( SimulationState::SavedSoftBody{ softBody._userData, softBody._ordinal, lock.GetBody().IsActive(), Internal::copyRecorded( softBodyRecorder ) } );
        }
        // 짝 표에 든 바디(와 그 바디끼리의 접촉)만 싣는다. 속 바디는 캐릭터가 다시 짓고, 소프트 바디는 위에서 몸마다 따로 떴다.
        class Filter final : public JPH::StateRecorderFilter
        {
        public:
            explicit Filter( const BodyTable& bodies )
                : _bodies{ bodies }
            {
            }
            bool ShouldSaveBody( const JPH::Body& body ) const override { return isSaved( body.GetID() ); }
            bool ShouldSaveContact( const JPH::BodyID& bodyA, const JPH::BodyID& bodyB ) const override { return isSaved( bodyA ) && isSaved( bodyB ); }

        private:
            bool isSaved( const JPH::BodyID& bodyID ) const
            {
                const JoltBodyRecord* const pRecord = _bodies.find( _bodies.findHandle( bodyID ) );
                return pRecord != nullptr && pRecord->isInSimulationState();
            }
            const BodyTable& _bodies;
        };
        const Filter           filter{ _bodies };
        JPH::StateRecorderImpl recorder;
        _system.SaveState( recorder, kSimulationStateParts, &filter );
        state._systemBytes = Internal::copyRecorded( recorder );
        Archive archive;
        state.writeState( archive );
        if ( archive.isError() )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateNotSaved", "saveSimulationState: 상태 목록이 상태 바이트에 담기지 않습니다" );
            return false;
        }
        outBytes = archive.releaseBytes();
        return true;
    }

    bool JoltPhysicsScene::restoreSimulationState( span<const uint8> bytes, const unordered_map<uint64, uint64>& mapUserData )
    {
        SimulationState state;
        Archive         archive( bytes.data(), bytes.size() );
        if ( state.readState( archive ) == false )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateTruncated", "restoreSimulationState: the state bytes are truncated" );
            return false;
        }
        const vector<SimulationState::LiveBody> listLive = SimulationState::collectBodies( _bodies );
        vector<uint32>                          listMatchedLive; // 정렬한 짝 표 자리 → 산 바디 자리
        if ( state.matchBodies( mapUserData, listLive, listMatchedLive ) == false )
            return false;
        const uint32          savedCount = static_cast<uint32>( state._listBody.size() );
        BodyRebuild           rebuild{ _system, _bodies, _joints };
        vector<uint32>        listLiveIndex( savedCount ); // 짝 표 자리 → 산 바디 자리
        vector<uint8>         listLiveMatched( listLive.size(), uint8{ 0 } );
        unordered_set<uint64> uniqueJointed; // 관절 · 차가 걸린 바디 — 바디마다 관절 표를 훑지 않는다
        collectJointedBodies( uniqueJointed );
        for ( uint32 index = 0; index < savedCount; ++index )
        {
            const SimulationState::SavedBody& saved = state._listBody[index];
            const SimulationState::LiveBody&  live  = listLive[listMatchedLive[index]];
            listLiveIndex[saved._savedIndex]        = listMatchedLive[index];
            listLiveMatched[listMatchedLive[index]] = 1;
            if ( live._bodyID == saved._bodyID )
                continue;
            if ( uniqueJointed.count( live._body.getPacked() ) != 0 )
            {
                SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateJointBody", "restoreSimulationState: body of user data %# got another id and has a joint or vehicle - it cannot be rebuilt with the saved id", saved._userData );
                return false;
            }
            rebuild.addRebuild( live._body, saved._bodyID );
        }
        // 짝 없는 바디가 다시 지을 번호를 쥐고 있으면 그 바디를 새 번호로 옮긴다(관절은 옮긴 바디에 새로 짓는다). 바퀴 차는 옮기지 못한다.
        // shortcut: 캐릭터 속 바디 · 소프트 바디는 짝 표 밖이라 옮기지 않는다. 그 번호를 쥐면 다시 짓기가 거절한다(`SimulationStateBodyIDTaken`). 그런 키가 나오면 같은 길로 옮긴다.
        for ( size_t index = 0; index < listLive.size(); ++index )
        {
            const SimulationState::LiveBody& live = listLive[index];
            if ( listLiveMatched[index] != 0 || rebuild.isTargeted( live._bodyID ) == false )
                continue;
            if ( _vehicles.isAttachedTo( live._body ) )
            {
                SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateVehicleBodyIDTaken", "restoreSimulationState: a vehicle body built after the save holds id %# that a saved body needs", live._bodyID.GetIndexAndSequenceNumber() );
                return false;
            }
            rebuild.addMove( live._body );
        }
        // 접촉 쌍은 바디를 다시 짓기 전에 사본으로 채우고, 모두 되돌린 뒤에만 바꿔 넣는다(`restoreSavedPairs` 는 지면 쌍을 비운다). 핸들은 다시 지어도 그대로라 지금 핸들로 채워도 된다.
        SimulationState::ContactTracker restoredTracker = _contactListener.getTracker();
        const bool                      bPairsRead      = restoredTracker.restoreSavedPairs( state._listPair, [&listLive, &listLiveIndex]( uint32 savedIndex, PhysicsContactBody& inoutBody )
        {
            if ( savedIndex >= listLiveIndex.size() )
                return false;
            const SimulationState::LiveBody& live = listLive[listLiveIndex[savedIndex]];
            inoutBody._body                       = live._body;
            inoutBody._userData                   = live._userData;
            return true;
        } );
        if ( bPairsRead == false )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateContactsUnread", "restoreSimulationState: the contact pairs of the state could not be read" );
            return false;
        }
        // 구속 · 캐릭터 칸도 바디를 다시 짓기 전에 모두 짝짓는다. 짝이 틀리면 바디를 건드리지 않고 진다.
        unordered_map<uint64, uint32> mapBodyIndex; // 산 바디 핸들 → 짝 표 자리(뜰 때 구속 열쇠가 쓴 자리)
        mapBodyIndex.reserve( savedCount );
        for ( uint32 savedIndex = 0; savedIndex < savedCount; ++savedIndex )
        {
            mapBodyIndex[listLive[listLiveIndex[savedIndex]]._body.getPacked()] = savedIndex;
        }
        const vector<SimulationState::LiveConstraint> listConstraint = SimulationState::collectConstraints( _joints, _vehicles, mapBodyIndex );
        if ( state.matchConstraints( listConstraint ) == false )
            return false;
        const vector<SimulationState::LiveCharacter> listCharacter = SimulationState::collectCharacters( _characters );
        vector<uint32>                               listCharacterLive; // 캐릭터 칸 자리 → 산 캐릭터 자리
        if ( state.matchCharacters( mapUserData, listCharacter, listCharacterLive ) == false )
            return false;
        const vector<SimulationState::LiveSoftBody> listSoftBody = SimulationState::collectSoftBodies( _softBodies );
        vector<uint32>                              listSoftBodyLive; // 소프트 바디 칸 자리 → 산 소프트 바디 자리
        if ( state.matchSoftBodies( mapUserData, listSoftBody, listSoftBodyLive ) == false )
            return false;
        if ( rebuild.run() == false )
            return false;
        // 아래 칸(Jolt · 구속 · 캐릭터 · 소프트 바디 바이트)이 깨졌는지는 되돌려 보아야 안다. 지금 상태를 떠 두고, 지면 그 상태로 되돌린 뒤 false 를 낸다.
        // 위에서 다시 지은 바디는 Jolt 번호만 바뀌었고 자세 · 속도 · 핸들은 그대로다.
        JPH::StateRecorderImpl rollbackRecorder;
        _system.SaveState( rollbackRecorder, kSimulationStateParts );
        vector<vector<uint8>> listConstraintRollback;
        listConstraintRollback.reserve( listConstraint.size() );
        for ( const SimulationState::LiveConstraint& constraint : listConstraint )
        {
            JPH::StateRecorderImpl constraintRecorder;
            constraint._pConstraint->SaveState( constraintRecorder );
            listConstraintRollback.push_back( JoltPhysicsSceneInternal::copyRecorded( constraintRecorder ) );
        }
        vector<CharacterManager::Checkpoint> listCharacterRollback;
        listCharacterRollback.reserve( listCharacterLive.size() );
        for ( const uint32 liveIndex : listCharacterLive )
        {
            listCharacterRollback.push_back( _characters.takeCheckpoint( listCharacter[liveIndex]._character ) );
        }
        const auto rollBack = [&]
        {
            rollbackRecorder.Rewind();
            // 방금 이 씬에서 뜬 바이트라 지지 않아야 한다. 지면 되돌릴 길이 없으므로 반쯤 되돌린 씬이라고 알린다.
            bool bRolledBack = _system.RestoreState( rollbackRecorder );
            for ( size_t index = 0; index < listConstraint.size(); ++index )
            {
                bRolledBack = JoltPhysicsSceneInternal::restoreRecorded( *listConstraint[index]._pConstraint, listConstraintRollback[index] ) && bRolledBack;
            }
            for ( const CharacterManager::Checkpoint& checkpoint : listCharacterRollback )
            {
                bRolledBack = _characters.rollBack( checkpoint ) && bRolledBack;
            }
            if ( bRolledBack == false )
                SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateRollbackFailed", "restoreSimulationState: the state taken before a failed restore could not be put back - the physics scene is left part restored" );
            return false;
        };
        JoltStateReader reader( span<const uint8>{ state._systemBytes.data(), state._systemBytes.size() } );
        if ( _system.RestoreState( reader ) == false || reader.IsFailed() )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateNotRestored", "restoreSimulationState: Jolt could not read the state bytes" );
            return rollBack();
        }
        // Jolt 는 섬 안의 구속을 시스템 안 차례로 푼다(`ConstraintManager::sSortConstraints`). 관절을 다른 차례로 다시 지은 씬은 그대로 두면 첫 스텝부터 갈려,
        // 뜰 때의 풀이 차례로 빼고 다시 넣는다. 짝 표 밖 구속(꺼진 바디)은 풀리지 않아 차례가 상관없다.
        vector<JPH::Constraint*> listBySolveOrder( listConstraint.size(), nullptr );
        for ( size_t index = 0; index < listConstraint.size(); ++index )
        {
            listBySolveOrder[state._listConstraint[index]._solveOrder] = listConstraint[index]._pConstraint;
        }
        for ( JPH::Constraint* const pConstraint : listBySolveOrder )
        {
            _system.RemoveConstraint( pConstraint );
        }
        for ( JPH::Constraint* const pConstraint : listBySolveOrder )
        {
            _system.AddConstraint( pConstraint );
        }
        for ( size_t index = 0; index < listConstraint.size(); ++index )
        {
            if ( JoltPhysicsSceneInternal::restoreRecorded( *listConstraint[index]._pConstraint, state._listConstraint[index]._bytes ) == false )
            {
                SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateConstraintNotRestored", "restoreSimulationState: Jolt could not read the state of a joint or vehicle" );
                return rollBack();
            }
        }
        for ( size_t index = 0; index < state._listCharacter.size(); ++index )
        {
            const CharacterManager::SavedCharacter& saved = state._listCharacter[index];
            if ( _characters.restoreState( listCharacter[listCharacterLive[index]]._character, saved ) == false )
            {
                SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateCharacterNotRestored", "restoreSimulationState: Jolt could not read the state of the character of user data %#", saved._userData );
                return rollBack();
            }
        }
        JPH::BodyInterface& bodyInterface = _system.GetBodyInterface();
        for ( size_t index = 0; index < state._listSoftBody.size(); ++index )
        {
            const SimulationState::SavedSoftBody& saved  = state._listSoftBody[index];
            const JPH::BodyID                     bodyID = listSoftBody[listSoftBodyLive[index]]._bodyID;
            bool                                  bRead  = false;
            {
                const JPH::BodyLockWrite lock( _system.GetBodyLockInterfaceNoLock(), bodyID );
                bRead = JoltPhysicsSceneInternal::restoreRecorded( lock.GetBody(), saved._bytes );
            }
            if ( bRead == false )
            {
                SW_LOG_ERROR_ID( "PhysicsScene.SimulationStateSoftBodyNotRestored", "restoreSimulationState: Jolt could not read the state of the soft body of user data %#", saved._userData );
                return rollBack();
            }
            // `Body::RestoreState` 는 경계만 다시 센다. 같은 자리로 옮겨 넓은 단계에 새 경계를 알린다(`applyWorldOffset` 과 같은 길).
            bodyInterface.SetPosition( bodyID, bodyInterface.GetPosition( bodyID ), JPH::EActivation::DontActivate );
            if ( saved._bActive )
                bodyInterface.ActivateBody( bodyID );
            else
                bodyInterface.DeactivateBody( bodyID );
        }
        _contactListener.setTracker( std::move( restoredTracker ) );
        return true;
    }

    void JoltPhysicsScene::destroySoftBody( PhysicsSoftBodyHandle softBody )
    {
        _softBodies.destroy( softBody );
    }

    bool JoltPhysicsScene::isSoftBodyValid( PhysicsSoftBodyHandle softBody ) const
    {
        return _softBodies.isValid( softBody );
    }

    bool JoltPhysicsScene::tryGetSoftBodyVertices( PhysicsSoftBodyHandle softBody, vector<float3>& outListPosition ) const
    {
        return _softBodies.tryGetVertices( softBody, outListPosition );
    }

    void JoltPhysicsScene::setSoftBodyPinnedTransform( PhysicsSoftBodyHandle softBody, const float3& position, const quaternion& rotation )
    {
        _softBodies.setPinnedTransform( softBody, position, rotation );
    }

    void JoltPhysicsScene::setSoftBodySkinningPose( PhysicsSoftBodyHandle softBody, const vector<float4x4>& listJointWorld, bool bHardSkinAll )
    {
        _softBodies.setSkinningPose( softBody, listJointWorld, bHardSkinAll );
    }

    void JoltPhysicsScene::setSoftBodyIterationCount( PhysicsSoftBodyHandle softBody, uint32 iterationCount )
    {
        _softBodies.setIterationCount( softBody, iterationCount );
    }

    void JoltPhysicsScene::setSoftBodyGravityFactor( PhysicsSoftBodyHandle softBody, float32 factor )
    {
        _softBodies.setGravityFactor( softBody, factor );
    }

    void JoltPhysicsScene::applySoftBodyWind( PhysicsSoftBodyHandle softBody, const float3& windVelocity, float32 dragDensity, float32 seconds )
    {
        _softBodies.applyWind( softBody, windVelocity, dragDensity, seconds );
    }

    // --- 관절 -------------------------------------------------------------------------------------------------------------

    PhysicsJointHandle JoltPhysicsScene::JointTable::create( const PhysicsJointDesc3D& desc, const JPH::BodyID& bodyIDA, const JPH::BodyID& bodyIDB )
    {
        JPH::BodyInterface&     bodyInterface = _system.GetBodyInterface();
        JPH::TwoBodyConstraint* pConstraint   = JoltPhysicsSceneInternal::createConstraint( bodyInterface, desc, bodyIDA, bodyIDB );
        if ( pConstraint == nullptr )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.CreateJointCouldNot", "createJoint: Jolt could not create the joint" );
            return PhysicsJointHandle{};
        }

        Record record;
        record._pConstraint            = pConstraint;
        record._bodies._bodyA          = desc._bodyA;
        record._bodies._bodyB          = desc._bodyB;
        record._bodies._bPairFilterSet = desc._bCollideConnectedBodies == false && desc._bodyB.isValid();
        record._type                   = desc._type;
        const bool bSingleLoadRope     = desc._type == PhysicsJointType::Pulley && bodyIDB.IsInvalid();
        if ( desc._type == PhysicsJointType::Distance || bSingleLoadRope )
        {
            // 현재 길이를 측정하려고 두 점을 각 바디의 로컬로 적어 둔다. 짐이 하나인 로프의 B 쪽 점은 바퀴 점(월드)이다.
            const JPH::Body& bodyA = *pConstraint->GetBody1();
            record._anchorA        = float3::transform( desc._anchor - JoltUtil::toEngine( bodyA.GetPosition() ), JoltUtil::toEngine( bodyA.GetRotation() ).inverse() );
            record._anchorB        = bSingleLoadRope ? desc._fixedPointA : desc._anchorB;
            if ( bodyIDB.IsInvalid() == false )
            {
                const JPH::Body& bodyB = *pConstraint->GetBody2();
                record._anchorB        = float3::transform( desc._anchorB - JoltUtil::toEngine( bodyB.GetPosition() ), JoltUtil::toEngine( bodyB.GetRotation() ).inverse() );
            }
        }
        JoltPhysicsSceneInternal::applyMotor( *pConstraint, desc._type, desc._motor );
        _system.AddConstraint( pConstraint );
        bodyInterface.ActivateConstraint( pConstraint );
        return PhysicsJointHandle::fromSlot( _joints.insert( std::move( record ) ) );
    }

    void JoltPhysicsScene::JointTable::destroy( PhysicsJointHandle joint )
    {
        Record record;
        if ( _joints.take( joint.getSlot(), record ) )
            removeConstraint( record );
    }

    void JoltPhysicsScene::JointTable::clear()
    {
        _joints.forEach( [this]( Record& record )
        { removeConstraint( record ); } );
        _joints.clear();
    }

    JoltPhysicsScene::JointTable::Bodies JoltPhysicsScene::JointTable::findBodies( PhysicsJointHandle joint ) const
    {
        const Record* const pRecord = _joints.find( joint.getSlot() );
        return pRecord != nullptr ? pRecord->_bodies : Bodies{};
    }

    void JoltPhysicsScene::JointTable::collectAttachedTo( const unordered_set<uint64>& uniqueBody, vector<PhysicsJointHandle>& outListJoint ) const
    {
        // 관절마다 집합 조회 둘이다 — 지우는 바디 수만큼 관절을 다시 훑지 않는다.
        _joints.forEachHandle( [&uniqueBody, &outListJoint]( SlotHandle slot, const Record& record )
        {
            if ( record._bodies.isAttachedTo( uniqueBody ) )
                outListJoint.push_back( PhysicsJointHandle::fromSlot( slot ) );
        } );
    }

    const JoltPhysicsScene::JointTable::Record* JoltPhysicsScene::JointTable::findAttached( PhysicsJointHandle joint ) const
    {
        const Record* const pRecord = _joints.find( joint.getSlot() );
        return pRecord != nullptr && pRecord->_pConstraint != nullptr ? pRecord : nullptr;
    }

    void JoltPhysicsScene::JointTable::removeConstraint( Record& record )
    {
        // 뺀 구속을 쥐고 있지 않는다 — Jolt 5.7.0 은 이미 뺀 구속을 다시 빼면 무효 색인으로 구속 목록을 고친다.
        // 출처: https://raw.githubusercontent.com/jrouwe/JoltPhysics/v5.7.0/Jolt/Physics/Constraints/ConstraintManager.cpp (`Remove`)
        if ( record._pConstraint != nullptr )
            _system.RemoveConstraint( record._pConstraint.GetPtr() );
        record._pConstraint = nullptr;
    }

    void JoltPhysicsScene::JointTable::removeConstraint( PhysicsJointHandle joint )
    {
        Record* const pRecord = findAttached( joint );
        if ( pRecord != nullptr )
            removeConstraint( *pRecord );
    }

    void JoltPhysicsScene::JointTable::detachFrom( const unordered_set<uint64>& uniqueBody, vector<Detached>& outListDetached )
    {
        if ( uniqueBody.empty() )
            return;
        _joints.forEachHandle( [this, &uniqueBody, &outListDetached]( SlotHandle slot, Record& record )
        {
            if ( record._pConstraint == nullptr || record._bodies.isAttachedTo( uniqueBody ) == false )
                return;
            JPH::StateRecorderImpl recorder;
            record._pConstraint->SaveState( recorder );
            outListDetached.push_back( Detached{ PhysicsJointHandle::fromSlot( slot ), record._pConstraint->GetConstraintSettings(), JoltPhysicsSceneInternal::copyRecorded( recorder ) } );
            removeConstraint( record );
        } );
    }

    bool JoltPhysicsScene::JointTable::attach( const Detached& detached, const JPH::BodyID& bodyIDA, const JPH::BodyID& bodyIDB )
    {
        Record* const pRecord = _joints.find( detached._joint.getSlot() );
        SW_ASSERT( pRecord != nullptr && pRecord->_pConstraint == nullptr );
        const JPH::TwoBodyConstraintSettings&  settings    = *static_cast<const JPH::TwoBodyConstraintSettings*>( detached._pSettings.GetPtr() );
        const JPH::Ref<JPH::TwoBodyConstraint> pConstraint = _system.GetBodyInterface().CreateConstraint( &settings, bodyIDA, bodyIDB );
        if ( pConstraint == nullptr || JoltPhysicsSceneInternal::restoreRecorded( *pConstraint, detached._state ) == false )
            return false;
        pRecord->_pConstraint = pConstraint;
        _system.AddConstraint( pConstraint.GetPtr() );
        return true;
    }

    bool JoltPhysicsScene::JointTable::setMotor( PhysicsJointHandle joint, const PhysicsJointMotor& motor )
    {
        Record* const pRecord = findAttached( joint );
        if ( pRecord == nullptr )
            return false;
        JoltPhysicsSceneInternal::applyMotor( *pRecord->_pConstraint, pRecord->_type, motor );
        return true;
    }

    bool JoltPhysicsScene::JointTable::setPulleyLength( PhysicsJointHandle joint, float32 maxLength )
    {
        Record* const pRecord = findAttached( joint );
        if ( pRecord == nullptr || pRecord->_type != PhysicsJointType::Pulley )
            return false;
        const float32 length = MathUtil::max( maxLength, 0.0f );
        if ( MathUtil::isFinite( length ) == false )
            return false;
        JPH::DistanceConstraint* const pRope = JoltPhysicsSceneInternal::findSingleLoadRope( *pRecord->_pConstraint );
        if ( pRope != nullptr )
        {
            if ( pRope->GetMaxDistance() == length )
                return false;
            pRope->SetDistance( MathUtil::min( pRope->GetMinDistance(), length ), length );
            return true;
        }
        JPH::PulleyConstraint& pulley = *static_cast<JPH::PulleyConstraint*>( pRecord->_pConstraint.GetPtr() );
        if ( pulley.GetMaxLength() == length )
            return false;
        pulley.SetLength( MathUtil::min( pulley.GetMinLength(), length ), length );
        return true;
    }

    bool JoltPhysicsScene::JointTable::driveToRotation( PhysicsJointHandle joint, const quaternion& targetRotationA, const quaternion& targetRotationB, float32 maxTorque )
    {
        Record* const pRecord = findAttached( joint );
        if ( pRecord == nullptr )
            return false;
        if ( pRecord->_type != PhysicsJointType::Cone )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.DriveJointToRotationDrivesConeJoints", "driveJointToRotation drives Cone joints only - this joint is not one" );
            return false;
        }
        JPH::SwingTwistConstraint& constraint = *static_cast<JPH::SwingTwistConstraint*>( pRecord->_pConstraint.GetPtr() );
        if ( maxTorque <= 0.0f )
        {
            constraint.SetSwingMotorState( JPH::EMotorState::Off );
            constraint.SetTwistMotorState( JPH::EMotorState::Off );
            return false;
        }
        // 바디 기준 목표 — B 의 자세를 A 의 자세로 나눈 상대 회전(Jolt 의 열-벡터 순서: qB = qA × q상대). 관절 프레임으로 옮기는 것은 Jolt 가 한다(`SetTargetOrientationBS`).
        const JPH::Quat relative = ( JoltUtil::toJolt( targetRotationA ).Conjugated() * JoltUtil::toJolt( targetRotationB ) ).Normalized();
        constraint.GetSwingMotorSettings().SetTorqueLimit( maxTorque );
        constraint.GetTwistMotorSettings().SetTorqueLimit( maxTorque );
        constraint.SetSwingMotorState( JPH::EMotorState::Position );
        constraint.SetTwistMotorState( JPH::EMotorState::Position );
        constraint.SetTargetOrientationBS( relative );
        return true;
    }

    float32 JoltPhysicsScene::JointTable::getPosition( PhysicsJointHandle joint ) const
    {
        const Record* const pRecord = findAttached( joint );
        if ( pRecord == nullptr )
            return 0.0f;
        switch ( pRecord->_type )
        {
            case PhysicsJointType::Hinge:
            {
                return static_cast<const JPH::HingeConstraint*>( pRecord->_pConstraint.GetPtr() )->GetCurrentAngle();
            }
            case PhysicsJointType::Slider:
            {
                return static_cast<const JPH::SliderConstraint*>( pRecord->_pConstraint.GetPtr() )->GetCurrentPosition();
            }
            case PhysicsJointType::Distance:
            {
                return computeAnchorDistance( *pRecord );
            }
            case PhysicsJointType::Pulley:
            {
                if ( JoltPhysicsSceneInternal::findSingleLoadRope( *pRecord->_pConstraint ) != nullptr )
                    return computeAnchorDistance( *pRecord );
                return static_cast<const JPH::PulleyConstraint*>( pRecord->_pConstraint.GetPtr() )->GetCurrentLength();
            }
            case PhysicsJointType::Fixed:
            case PhysicsJointType::Cone:
            {
                return 0.0f;
            }
        }
        return 0.0f;
    }

    float32 JoltPhysicsScene::JointTable::computeAnchorDistance( const Record& record )
    {
        const JPH::Body& bodyA  = *record._pConstraint->GetBody1();
        const float3     pointA = JoltUtil::toEngine( bodyA.GetPosition() ) + float3::transform( record._anchorA, JoltUtil::toEngine( bodyA.GetRotation() ) );
        float3           pointB = record._anchorB;
        if ( record._bodies._bodyB.isValid() )
        {
            const JPH::Body& bodyB = *record._pConstraint->GetBody2();
            pointB                 = JoltUtil::toEngine( bodyB.GetPosition() ) + float3::transform( record._anchorB, JoltUtil::toEngine( bodyB.GetRotation() ) );
        }
        return float3::getDistance( pointA, pointB );
    }

    void JoltPhysicsScene::JointTable::applyWorldOffset( const float3& delta )
    {
        const JPH::Vec3 offset = JoltUtil::toJolt( delta );
        _joints.forEach( [this, &delta, &offset]( Record& record )
        {
            if ( record._pConstraint == nullptr )
                return;
            if ( record._bodies._bodyB.isValid() == false )
            {
                // B 가 월드면 Jolt 는 그 점을 `sFixedToWorld`(원점 · 무효 BodyID)의 로컬로 둔다. 셰이프 원점 이동 알림이 그 점을 옮긴다.
                record._pConstraint->NotifyShapeChanged( JPH::BodyID{}, -offset );
                record._anchorB += delta; // 거리 · 윈치의 현재 길이를 재는 월드 점
                return;
            }
            if ( record._type == PhysicsJointType::Pulley )
                movePulleyWheels( record, offset );
        } );
    }

    void JoltPhysicsScene::JointTable::movePulleyWheels( Record& record, const JPH::Vec3& offset )
    {
        // Jolt 5.7.0 `PulleyConstraint` 는 바퀴 점(월드)을 바꾸는 함수가 없어 지금 설정으로 새로 짓고 풀이 상태(람다 · 법선)를 옮긴다.
        JPH::TwoBodyConstraint* const           pOld      = record._pConstraint.GetPtr();
        const JPH::Ref<JPH::ConstraintSettings> pSettings = pOld->GetConstraintSettings();
        JPH::PulleyConstraintSettings&          settings  = *static_cast<JPH::PulleyConstraintSettings*>( pSettings.GetPtr() );
        settings.mFixedPoint1 += offset;
        settings.mFixedPoint2 += offset;
        JPH::StateRecorderImpl recorder;
        pOld->SaveState( recorder );
        const JPH::Ref<JPH::TwoBodyConstraint> pMoved    = settings.Create( *pOld->GetBody1(), *pOld->GetBody2() );
        const bool                             bRestored = JoltPhysicsSceneInternal::restoreRecorded( *pMoved, JoltPhysicsSceneInternal::copyRecorded( recorder ) );
        SW_ASSERT( bRestored );
        removeConstraint( record );
        _system.AddConstraint( pMoved.GetPtr() );
        record._pConstraint = pMoved;
    }

    PhysicsJointHandle JoltPhysicsScene::createJointImpl( const PhysicsJointDesc3D& desc )
    {
        const JoltBodyRecord* pRecordA    = findBody( desc._bodyA );
        const JoltBodyRecord* pRecordB    = desc._bodyB.isValid() ? findBody( desc._bodyB ) : nullptr;
        const bool            bBodyBStale = desc._bodyB.isValid() && pRecordB == nullptr;
        if ( pRecordA == nullptr || bBodyBStale )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.CreateJointBodyHandleStale", "createJoint: a body handle is stale" );
            return PhysicsJointHandle{};
        }
        // 도르래의 짐이 정적 바디면 Jolt 가 채우지 않은 칸을 읽는다(`findSingleLoadRope`). 고정할 쪽은 짐을 두지 않는다(B 가 월드인 윈치).
        const bool bStaticLoad = pRecordA->_type == PhysicsBodyType::Static || ( pRecordB != nullptr && pRecordB->_type == PhysicsBodyType::Static );
        if ( desc._type == PhysicsJointType::Pulley && bStaticLoad )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.JointPulleyStaticLoad", "createJoint: 도르래의 짐은 움직이는 바디여야 한다 - 정적 바디를 짐으로 달 수 없다(고정할 쪽은 짐 없이 둔다)" );
            return PhysicsJointHandle{};
        }
        const PhysicsJointHandle joint = _joints.create( desc, pRecordA->_bodyID, pRecordB != nullptr ? pRecordB->_bodyID : JPH::BodyID{} );
        if ( _joints.findBodies( joint )._bPairFilterSet )
            _contactListener.setPairCollisionEnabled( desc._bodyA, desc._bodyB, false );
        return joint;
    }

    void JoltPhysicsScene::destroyJoint( PhysicsJointHandle joint )
    {
        const JointTable::Bodies joined = _joints.findBodies( joint );
        _joints.destroy( joint );
        wakeJointBodies( joined ); // 깨워서 남은 바디가 그 위치에 떠 있지 않게 한다
        if ( joined._bPairFilterSet )
            _contactListener.setPairCollisionEnabled( joined._bodyA, joined._bodyB, true );
    }

    void JoltPhysicsScene::wakeJointBodies( const JointTable::Bodies& bodies )
    {
        wakeBody( bodies._bodyA );
        wakeBody( bodies._bodyB );
    }

    bool JoltPhysicsScene::isJointValid( PhysicsJointHandle joint ) const
    {
        return _joints.isValid( joint );
    }

    void JoltPhysicsScene::setJointMotor( PhysicsJointHandle joint, const PhysicsJointMotor& motor )
    {
        if ( _joints.setMotor( joint, motor ) )
            wakeJointBodies( _joints.findBodies( joint ) );
    }

    void JoltPhysicsScene::driveJointToRotation( PhysicsJointHandle joint, const quaternion& targetRotationA, const quaternion& targetRotationB, float32 maxTorque )
    {
        if ( _joints.driveToRotation( joint, targetRotationA, targetRotationB, maxTorque ) )
            wakeJointBodies( _joints.findBodies( joint ) );
    }

    float32 JoltPhysicsScene::getJointPosition( PhysicsJointHandle joint ) const
    {
        return _joints.getPosition( joint );
    }

    void JoltPhysicsScene::setPulleyLength( PhysicsJointHandle joint, float32 maxLength )
    {
        if ( _joints.setPulleyLength( joint, maxLength ) )
            wakeJointBodies( _joints.findBodies( joint ) );
    }

    // --- 캐릭터 -----------------------------------------------------------------------------------------------------------

    JoltPhysicsScene::CharacterManager::CharacterManager( JPH::PhysicsSystem& system, JPH::TempAllocator& tempAllocator, const PhysicsSettings& settings,
                                                          const JoltPhysicsScene::ObjectLayerPairFilter& layerFilter, const BodyTable& bodies )
        : _system{ system }
        , _tempAllocator{ tempAllocator }
        , _settings{ settings }
        , _bodies{ bodies }
        , _snapshot{ layerFilter }
        , _contactListener{}
        , _records{}
        , _listChunkAllocator{}
        , _listMoveJob{}
        , _moveDeltaTime{ 0.0f }
        , _moveChunkCount{ 0 }
        , _batchSequence{ 0 }
    {
    }

    PhysicsShapeDesc3D JoltPhysicsScene::CharacterManager::makeShapeDesc( float32 radius, float32 halfHeight )
    {
        PhysicsShapeDesc3D capsuleDesc;
        capsuleDesc._type          = PhysicsShapeType3D::Capsule;
        capsuleDesc._radius        = radius;
        capsuleDesc._halfHeight    = halfHeight;
        capsuleDesc._localPosition = float3{ 0.0f, halfHeight + radius, 0.0f };
        return capsuleDesc;
    }

    PhysicsCharacterHandle JoltPhysicsScene::CharacterManager::create( const PhysicsCharacterDesc3D& desc )
    {
        const JPH::RefConst<JPH::Shape> pShape = JoltPhysicsSceneInternal::createCharacterShape( desc._radius, desc._halfHeight );
        if ( pShape == nullptr )
            return PhysicsCharacterHandle{};

        JPH::CharacterVirtualSettings settings;
        settings.SetEmbedded();
        settings.mShape         = pShape;
        settings.mMaxSlopeAngle = desc._maxSlopeAngle;
        settings.mMass          = desc._mass;
        settings.mMaxStrength   = desc._maxStrength;
        // 캡슐 아래 반구에서 닿은 것만 디딤으로 본다(옆구리에 닿은 턱은 바닥이 아니다).
        settings.mSupportingVolume = JPH::Plane{ JPH::Vec3::sAxisY(), -desc._radius };
        // 속 바디 — 천(소프트 바디)과 센서가 캐릭터를 몸으로 느낀다(`PhysicsCharacterDesc::_bInnerBody`). Jolt 가 캐릭터 갱신 끝마다 그 자리로 옮기고 캐릭터와 함께 지운다.
        if ( desc._bInnerBody )
        {
            settings.mInnerBodyShape = pShape;
            settings.mInnerBodyLayer = JoltPhysicsScene::LayerUtil::makeObjectLayer( desc._layer, true );
        }

        Record record;
        record._pCharacter      = JoltUtil::createObject<JPH::CharacterVirtual>( &settings, JoltUtil::toJolt( desc._position ), JPH::Quat::sIdentity(), desc._userData,
                                                                                 &_system );
        record._desc            = desc;
        record._state._position = desc._position;
        if ( desc._bInnerBody && record._pCharacter->GetInnerBodyID().IsInvalid() )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.CreateCharacterOutOfBodies", "createCharacter: Jolt is out of bodies for the inner body" );
            return PhysicsCharacterHandle{};
        }
        // 다른 캐릭터가 보는 사본 — 같은 셰이프 · 패딩 · id(접촉의 상대 id 가 캐릭터의 것이 된다), 속 바디는 없다(감사 S-8).
        JPH::CharacterVirtualSettings mirrorSettings = settings;
        mirrorSettings.mInnerBodyShape               = nullptr;
        JPH::Ref<JPH::CharacterVirtual> pMirror      = JoltUtil::createObject<JPH::CharacterVirtual>( &mirrorSettings, JoltUtil::toJolt( desc._position ), JPH::Quat::sIdentity(), desc._userData, &_system );
        // 캐릭터끼리 막는다(감사 S-7). 실패해 돌아가는 길 뒤에 올린다 — 목록은 날 포인터라 지운 캐릭터를 남기면 안 된다.
        _snapshot.add( record._pCharacter.GetPtr(), std::move( pMirror ), desc._layer );
        record._pCharacter->SetCharacterVsCharacterCollision( &_snapshot );
        record._pCharacter->SetListener( &_contactListener );
        return PhysicsCharacterHandle::fromSlot( _records.insert( std::move( record ) ) );
    }

    void JoltPhysicsScene::CharacterManager::destroy( PhysicsCharacterHandle character )
    {
        Record record;
        if ( _records.take( character.getSlot(), record ) )
            _snapshot.remove( record._pCharacter.GetPtr() );
        // `record` 가 여기서 소멸하며 Jolt 가 속 바디를 지운다.
    }

    void JoltPhysicsScene::CharacterManager::clear()
    {
        _snapshot.clear();
        _records.clear();
    }

    JoltPhysicsScene::CharacterManager::Record* JoltPhysicsScene::CharacterManager::findRecord( PhysicsCharacterHandle character )
    {
        return _records.find( character.getSlot() );
    }

    const JoltPhysicsScene::CharacterManager::Record* JoltPhysicsScene::CharacterManager::findRecord( PhysicsCharacterHandle character ) const
    {
        return _records.find( character.getSlot() );
    }

    JPH::BodyID JoltPhysicsScene::CharacterManager::findInnerBodyID( PhysicsCharacterHandle character ) const
    {
        const Record* const pRecord = findRecord( character );
        return pRecord != nullptr ? pRecord->_pCharacter->GetInnerBodyID() : JPH::BodyID{};
    }

    PhysicsBodyHandle JoltPhysicsScene::CharacterManager::findInnerBody( PhysicsCharacterHandle character ) const
    {
        const Record* const pRecord = findRecord( character );
        return pRecord != nullptr ? pRecord->_innerBody : PhysicsBodyHandle{};
    }

    void JoltPhysicsScene::CharacterManager::setInnerBody( PhysicsCharacterHandle character, PhysicsBodyHandle innerBody )
    {
        Record* const pRecord = findRecord( character );
        SW_ASSERT( pRecord != nullptr );
        pRecord->_innerBody = innerBody;
    }

    PhysicsCharacterState3D JoltPhysicsScene::CharacterManager::move( PhysicsCharacterHandle character, const float3& velocity, float32 deltaTime, bool bPushBodies )
    {
        Record* const pRecord = findRecord( character );
        if ( pRecord == nullptr )
            return PhysicsCharacterState3D{};
        // 일괄 이동과 같은 두 단계를 바로 잇는다 — 다음 캐릭터는 이 캐릭터의 새 자리를 본다.
        runMove( *pRecord, velocity, deltaTime, _tempAllocator );
        commitMove( *pRecord, deltaTime, bPushBodies );
        return pRecord->_state;
    }

    void JoltPhysicsScene::CharacterManager::runMove( Record& record, const float3& velocity, float32 deltaTime, JPH::TempAllocator& allocator ) const
    {
        sweepMove( record, velocity, deltaTime, allocator );
        recordState( record, deltaTime );
    }

    void JoltPhysicsScene::CharacterManager::sweepMove( Record& record, const float3& velocity, float32 deltaTime, JPH::TempAllocator& allocator ) const
    {
        JPH::CharacterVirtual& virtualCharacter = *record._pCharacter;
        // 결정: 움직이는 바닥의 속도는 호출하는 쪽이 아니라 여기서 더한다 — 호출 쪽이 빠뜨릴 수 없다. 직전 스텝에 디딘 바닥(`OnGround`)의 선속도와
        // 회전이 발 밑에 만드는 속도를 합친 값(`GetGroundVelocity`)이다. 바닥이 직전 스텝 뒤에 속도를 바꿨을 수 있어 먼저 새로 읽는다(충돌 검사는 하지 않는다).
        // 바닥의 위 축 각속도(`_groundYawRate`)도 함께 내보낸다 — 캐릭터 방향을 돌리는 일은 트랜스폼을 쓰는 컴포넌트의 몫이다.
        record._carriedVelocity = float3{};
        record._groundYawRate   = 0.0f;
        record._movedVelocity   = velocity;
        record._moveStart       = JoltUtil::toEngine( virtualCharacter.GetPosition() );
        record._rest._bRested   = false;
        if ( deltaTime <= 0.0f )
            return;
        // 서 있는 캐릭터 — 지난 이동이 같은 요청으로 정적 바닥 위 제자리에서 끝났고 그 바닥과 둘레가 그대로면 Jolt 이동의 답도 같다. 스윕 여러 번을 건너뛴다
        // (load/character_move 에서 캐릭터 하나에 20 ~ 24 µs 였고 서 있어도 같은 길을 돈다). 언리얼 `UCharacterMovementComponent::FindFloor` 도 움직이지 않았고 바닥이
        // 정적이면 바닥 스윕을 건너뛴다(`bAlwaysCheckFloor` 가 꺼진 기본값. 기억에 의존). `recordState` 는 그대로 돌아 같은 상태를 다시 적는다.
        const JPH::Vec3 requestVelocity = JoltUtil::toJolt( velocity );
        record._rest._bRested           = isResting( record, requestVelocity, deltaTime );
        if ( record._rest._bRested )
            return;
        record._rest._position         = virtualCharacter.GetPosition();
        record._rest._velocity         = requestVelocity;
        record._rest._deltaTime        = deltaTime;
        record._rest._snapshotRevision = _snapshot.getRevision();
        // 순간이동(`setCharacterPosition`)이 `_groundBody` 를 비우므로, 옮긴 직후 한 스텝은 옛 바닥의 속도를 싣지 않는다.
        // 정적 바닥의 속도는 늘 0 이라 읽지 않는다 — 읽으면 캐릭터마다 바디 잠금 둘이다.
        const JoltBodyRecord* const pGround       = _bodies.find( record._state._groundBody );
        const bool                  bStaticGround = pGround != nullptr && pGround->_type == PhysicsBodyType::Static;
        const bool                  bCanCarry     = bStaticGround == false && record._state._groundBody.isValid();
        if ( bCanCarry && virtualCharacter.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround )
        {
            virtualCharacter.UpdateGroundVelocity();
            record._carriedVelocity = JoltUtil::toEngine( virtualCharacter.GetGroundVelocity() );
            // 청크가 도는 동안의 쓰기는 속 바디 옮기기뿐이고 속 바디는 바닥이 되지 않는다(`CharacterBodyFilter`) — 잠그지 않고 읽는다.
            record._groundYawRate = _system.GetBodyInterfaceNoLock().GetAngularVelocity( virtualCharacter.GetGroundBodyID() ).Dot( virtualCharacter.GetUp() );
        }
        record._movedVelocity = velocity + record._carriedVelocity;
        virtualCharacter.SetLinearVelocity( JoltUtil::toJolt( record._movedVelocity ) );
        JPH::CharacterVirtual::ExtendedUpdateSettings updateSettings;
        updateSettings.mWalkStairsStepUp                                = record._desc._stepHeight * virtualCharacter.GetUp();
        updateSettings.mStickToFloorStepDown                            = -record._desc._stepHeight * virtualCharacter.GetUp();
        const JPH::ObjectLayer                              objectLayer = JoltPhysicsScene::LayerUtil::makeObjectLayer( record._desc._layer, true );
        const JoltPhysicsSceneInternal::CharacterBodyFilter bodyFilter{ _bodies };
        const JPH::ShapeFilter                              shapeFilter;
        // 중력 0 — Jolt 가 그것으로 디딘 바디를 누르는 쓰기를 막는다(누르기는 `commitMove`). 캐릭터 낙하는 요청 속도에 이미 들었다.
        virtualCharacter.ExtendedUpdate( deltaTime, JPH::Vec3::sZero(), updateSettings, _system.GetDefaultBroadPhaseLayerFilter( objectLayer ),
                                         _system.GetDefaultLayerFilter( objectLayer ), bodyFilter, shapeFilter, allocator );
    }

    bool JoltPhysicsScene::CharacterManager::isResting( const Record& record, JPH::Vec3Arg velocity, float32 deltaTime ) const
    {
        const Rest&                  rest             = record._rest;
        const JPH::CharacterVirtual& virtualCharacter = *record._pCharacter;
        const JPH::Vec3              up               = virtualCharacter.GetUp();
        // 수평 요청이 없을 때만 쉰다 — 벽 · 다른 캐릭터로 걸어 들어가 멈춘 캐릭터는 한 스텝 제자리였다는 것이 다음 스텝도 제자리라는 뜻이 아니다.
        const bool bStanding    = ( velocity - velocity.Dot( up ) * up ).IsNearZero();
        const bool bSameRequest = rest._velocity == velocity && rest._deltaTime == deltaTime;
        const bool bSamePose    = virtualCharacter.GetPosition() == rest._position && up == rest._up && virtualCharacter.GetShape() == rest._pShape.GetPtr();
        const bool bSameInput   = rest._bStill && bStanding && bSameRequest && bSamePose;
        if ( bSameInput == false )
            return false;
        JPH::AABox bounds;
        uint64     staticDigest = 0;
        if ( tryScanSurroundings( record, bounds, staticDigest ) == false || staticDigest != rest._staticDigest )
            return false;
        // 그 이동 뒤에 자리를 옮긴 다른 캐릭터도 없다 — 걸어온 캐릭터가 이 캐릭터를 미는지는 Jolt 이동이 정한다.
        return _snapshot.hasMovedNeighbor( virtualCharacter, bounds, rest._snapshotRevision ) == false;
    }

    bool JoltPhysicsScene::CharacterManager::tryScanSurroundings( const Record& record, JPH::AABox& outBounds, uint64& outStaticDigest ) const
    {
        const JPH::CharacterVirtual& virtualCharacter = *record._pCharacter;
        outBounds                                     = virtualCharacter.GetShape()->GetWorldSpaceBounds( virtualCharacter.GetCenterOfMassTransform().ToMat44(), JPH::Vec3::sOne() );
        outBounds.ExpandBy( JPH::Vec3::sReplicate( JoltPhysicsSceneInternal::kCharacterRestReach + record._desc._stepHeight ) );
        const JPH::ObjectLayer objectLayer = JoltPhysicsScene::LayerUtil::makeObjectLayer( record._desc._layer, true );
        // 청크가 도는 동안 속 바디 말고는 바디를 고치는 쪽이 없고 속 바디는 세지 않아 잠그지 않는다.
        JoltPhysicsSceneInternal::SurroundingsCollector collector{ _bodies, _system.GetBodyLockInterfaceNoLock() };
        _system.GetBroadPhaseQuery().CollideAABox( outBounds, collector, _system.GetDefaultBroadPhaseLayerFilter( objectLayer ), _system.GetDefaultLayerFilter( objectLayer ) );
        outStaticDigest = collector.getStaticDigest();
        return collector.hasActive() == false;
    }

    void JoltPhysicsScene::CharacterManager::recordState( Record& record, float32 deltaTime ) const
    {
        const JPH::CharacterVirtual& virtualCharacter = *record._pCharacter;
        const JPH::BodyInterface&    bodyInterface    = _system.GetBodyInterfaceNoLock();
        // 힘을 줄 바디가 있는지만 여기서 본다 — 대부분의 캐릭터는 정적 바닥만 디뎌 확정(게임 스레드)이 접촉 목록을 다시 훑지 않는다. 판정은 `commitMove` 가 바디마다 다시 한다.
        record._bTouchesDynamic = bodyInterface.GetMotionType( virtualCharacter.GetGroundBodyID() ) == JPH::EMotionType::Dynamic;
        for ( const JPH::CharacterContact& contact : virtualCharacter.GetActiveContacts() )
        {
            record._bTouchesDynamic = record._bTouchesDynamic || ( contact.mBodyB.IsInvalid() == false && contact.mMotionTypeB == JPH::EMotionType::Dynamic );
        }

        PhysicsCharacterState3D& state          = record._state;
        const PhysicsBodyHandle  previousGround = state._bGrounded ? state._groundBody : PhysicsBodyHandle{};
        state._position                         = JoltUtil::toEngine( virtualCharacter.GetPosition() );
        // Jolt 의 선속도는 준 요청 그대로라(`CharacterVirtual::Update` 는 고치지 않는다) 서 있어도 중력 한 스텝, 벽에 막혀도 걷는 속도가 남는다 — 옮겨진 거리로 셈한다(2D 와 같다).
        state._velocity        = deltaTime > 0.0f ? ( state._position - record._moveStart ) * ( 1.0f / deltaTime ) - record._carriedVelocity : float3{};
        state._carriedVelocity = record._carriedVelocity;
        state._groundYawRate   = record._groundYawRate;
        state._bGrounded       = virtualCharacter.GetGroundState() == JPH::CharacterBase::EGroundState::OnGround;
        state._groundNormal    = state._bGrounded ? JoltUtil::toEngine( virtualCharacter.GetGroundNormal() ) : float3{};
        state._groundBody      = state._bGrounded ? _bodies.findHandle( virtualCharacter.GetGroundBodyID() ) : PhysicsBodyHandle{};
        // 다음 이동이 Jolt 를 건너뛸 수 있는지 적는다(`isResting`): 이동 앞과 같은 정적 바디를 디디고 발 자리가 그대로다. 되돌리기 · 접촉 새로 찾기(스텝 길이 0)는 쉬는 것으로 세지 않는다.
        Rest&      rest        = record._rest;
        const bool bSameGround = state._groundBody.isValid() && state._groundBody == previousGround;
        const bool bStill      = deltaTime > 0.0f && virtualCharacter.GetPosition() == rest._position;
        rest._bStill           = false;
        if ( bSameGround == false || bStill == false )
            return;
        const JPH::BodyLockRead lock{ _system.GetBodyLockInterfaceNoLock(), virtualCharacter.GetGroundBodyID() };
        if ( lock.SucceededAndIsInBroadPhase() == false || lock.GetBody().IsStatic() == false )
            return;
        // 쉰 이동은 다이제스트를 방금 견줬다 — Jolt 를 돈 이동만 다시 살핀다. 깨어 있는 바디가 곁에 있으면 다음 이동도 Jolt 가 돈다.
        // 뒤의 확정이 바디를 밀어 깨우는 것은 다음 이동의 `isResting` 이 다시 살펴 잡는다.
        JPH::AABox bounds;
        if ( rest._bRested == false && tryScanSurroundings( record, bounds, rest._staticDigest ) == false )
            return;
        rest._pShape = virtualCharacter.GetShape();
        rest._up     = virtualCharacter.GetUp();
        rest._bStill = true;
    }

    void JoltPhysicsScene::CharacterManager::commitMove( const Record& record, float32 deltaTime, bool bPushBodies )
    {
        const JPH::CharacterVirtual& virtualCharacter = *record._pCharacter;
        const bool                   bHasImpulse      = deltaTime > 0.0f && record._bTouchesDynamic;
        if ( bPushBodies && bHasImpulse )
        {
            // 닿은 동적 바디를 민다 — Jolt 5.6.0 `CharacterVirtual::HandleContact` 의 셈 그대로(속도 차를 감쇠, 겹침을 덜고, 힘 상한으로 자르고, 아래로는 밀지 않는다).
            // 원본과 다른 곳 하나: 해석 중 닿는 순간의 속도 대신 이동 뒤 접촉 · 이번 이동에 준 속도로 셈한다 — 청크 사이 바디 쓰기를 끝으로 미뤄 차례를 고정하려는 것이다.
            // 게임 스레드, 청크가 모두 끝난 뒤(스텝 밖)라 바디를 고치는 쪽이 여기뿐이다 — 잠그지 않는 창구를 쓴다(`readBodyStates` 와 같은 계약).
            JPH::BodyInterface& bodyInterface = _system.GetBodyInterfaceNoLock();
            const JPH::Vec3     up            = virtualCharacter.GetUp();
            const JPH::Vec3     movedVelocity = JoltUtil::toJolt( record._movedVelocity );
            const float32       maxImpulse    = virtualCharacter.GetMaxStrength() * deltaTime;
            for ( const JPH::CharacterContact& contact : virtualCharacter.GetActiveContacts() )
            {
                const bool bNoSolidBody = contact.mHadCollision == false || contact.mWasDiscarded || contact.mIsSensorB || contact.mBodyB.IsInvalid();
                if ( bNoSolidBody || contact.mMotionTypeB != JPH::EMotionType::Dynamic )
                    continue;
                const float32 projectedVelocity = ( movedVelocity - contact.mLinearVelocity ).Dot( contact.mContactNormal );
                const float32 deltaVelocity     = -projectedVelocity * JoltPhysicsSceneInternal::kCharacterPushDamping -
                                                  MathUtil::min( contact.mDistance, 0.0f ) * JoltPhysicsSceneInternal::kCharacterPushPenetrationResolution / deltaTime;
                if ( deltaVelocity < 0.0f )
                    continue; // 떨어지는 중이다
                JPH::Vec3 worldImpulse = JPH::Vec3::sZero();
                {
                    const JPH::BodyLockRead lock{ _system.GetBodyLockInterfaceNoLock(), contact.mBodyB };
                    // Jolt 는 접촉 때 본 운동 종류를 믿는다 — 여기는 이동 뒤라 그 사이 바뀌었을 수 있어 다시 본다(`GetInverseMass` 는 동적만 된다).
                    if ( lock.SucceededAndIsInBroadPhase() == false || lock.GetBody().IsDynamic() == false )
                        continue;
                    const JPH::Body& body                 = lock.GetBody();
                    const JPH::Vec3  jacobian             = JPH::Vec3( contact.mPosition - body.GetCenterOfMassPosition() ).Cross( contact.mContactNormal );
                    const float32    inverseEffectiveMass = body.GetInverseInertia().Multiply3x3( jacobian ).Dot( jacobian ) + body.GetMotionProperties()->GetInverseMass();
                    worldImpulse                          = -MathUtil::min( deltaVelocity / inverseEffectiveMass, maxImpulse ) * contact.mContactNormal;
                }
                const float32 upImpulse = worldImpulse.Dot( up );
                if ( upImpulse < 0.0f )
                    worldImpulse -= upImpulse * up; // 아래로 미는 몫은 아래 무게가 준다
                bodyInterface.AddImpulse( contact.mBodyB, worldImpulse, contact.mPosition );
            }
            // 디딘 바디를 캐릭터 무게로 누른다 — Jolt 5.6.0 `Update` 끝의 셈 그대로(P = M g dt 의 바닥 법선 몫, 동적이 아니면 `AddImpulse` 가 버린다).
            const JPH::BodyID groundBodyID = virtualCharacter.GetGroundBodyID();
            const JPH::Vec3   gravity      = _system.GetGravity();
            if ( groundBodyID.IsInvalid() == false && virtualCharacter.GetMass() > 0.0f )
            {
                const float32 normalDotGravity = virtualCharacter.GetGroundNormal().Dot( gravity );
                if ( normalDotGravity < 0.0f )
                {
                    bodyInterface.AddImpulse( groundBodyID, -( virtualCharacter.GetMass() * normalDotGravity / gravity.Length() * deltaTime ) * gravity,
                                              virtualCharacter.GetGroundPosition() );
                }
            }
        }
        // 다른 캐릭터가 이제 이 자리를 본다.
        _snapshot.commitPose( virtualCharacter );
    }

    void JoltPhysicsScene::CharacterManager::moveBatch( span<const PhysicsCharacterMove3D> listMove, float32 deltaTime )
    {
        // 결정(감사 S-8, 유니티 DOTS Character Controller 잡 · Jolt CharacterVirtual 병렬 갱신의 모양): 청크로 나눠 Jolt 이동과 엔진 상태 적기(질의 · 제 상태만 쓴다)를 돌리고,
        // 바디 쓰기(미는 · 누르는 충격량)와 사본 옮기기는 모두 끝난 뒤 게임 스레드가 목록 차례로 한다. 캐릭터는 단계 앞 사본만 보므로 결과는 청크 수와 관계없다.
        if ( ++_batchSequence == 0 )
            ++_batchSequence;
        _listMoveJob.clear();
        for ( const PhysicsCharacterMove3D& move : listMove )
        {
            Record* const pRecord = findRecord( move._character );
            if ( pRecord == nullptr )
                continue;
            if ( pRecord->_moveSequence == _batchSequence )
            {
                // 두 청크가 한 캐릭터를 함께 옮기면 경합이다 — 두 번째 칸은 버린다.
                SW_LOG_ERROR_ID( "PhysicsScene.MoveCharactersDuplicate", "moveCharacters: the same character is listed twice in one batch - the later entry is skipped" );
                continue;
            }
            pRecord->_moveSequence = _batchSequence;
            _listMoveJob.push_back( MoveJob{ pRecord, move._velocity } );
        }
        const uint32 count = static_cast<uint32>( _listMoveJob.size() );
        if ( count == 0 )
            return;
        SW_PROFILE_COUNT( "Physics.Character.moved", count );
        _moveDeltaTime  = deltaTime;
        _moveChunkCount = MathUtil::min( _settings._characterChunkCount, count );
        while ( _listChunkAllocator.size() < _moveChunkCount )
        {
            _listChunkAllocator.push_back( make_unique<JoltPhysicsScene::TempAllocator>( _settings._characterChunkTempBytes ) );
        }
        {
            SW_PROFILE_SCOPE( "GT.Physics.moveCharacters.sweep" ); // 병렬 몫(Jolt 이동 · 속 바디 옮기기)과 합류 대기
            EngineThreadAccess::parallelFor( _moveChunkCount, ParallelSchedule::serialBelow( JoltPhysicsSceneInternal::kCharacterChunkSerialThreshold ),
                                             SW_DELEGATE_METHOD( ParallelBlockDelegate, &JoltPhysicsScene::CharacterManager::runChunks, this ) );
        }
        {
            SW_PROFILE_SCOPE( "GT.Physics.moveCharacters.commit" ); // 직렬 몫(충격량 · 사본 옮기기)
            uint32 restedCount = 0;
            for ( const MoveJob& job : _listMoveJob )
            {
                restedCount += job._pRecord->_rest._bRested ? 1u : 0u;
                commitMove( *job._pRecord, deltaTime, true );
            }
            SW_PROFILE_COUNT( "Physics.Character.rested", restedCount ); // `Physics.Character.moved` 가운데 Jolt 이동을 건너뛴 수(`isResting`)
        }
        _listMoveJob.clear();
    }

    void JoltPhysicsScene::CharacterManager::runChunks( uint32 chunkStart, uint32 chunkEnd )
    {
        // 병렬 구간 — 목록은 const 로만 읽는다(청크마다 자기 할당자 · 자기 캐릭터만 쓴다, 컨테이너 자체는 단계 앞에서 다 지었다).
        const vector<MoveJob>&                                     listJob       = _listMoveJob;
        const vector<unique_ptr<JoltPhysicsScene::TempAllocator>>& listAllocator = _listChunkAllocator;
        const size_t                                               count         = listJob.size();
        // 워커마다 연 구간의 합(스레드 합)이다 — 벽시계 `GT.Physics.moveCharacters.sweep` 로 나누면 병렬로 얻은 배수가 나오고, 워커 수보다 한참 작으면 합류 대기 · 나누기 비용이 크다.
        SW_PROFILE_SCOPE( "Task.Physics.moveCharacters.chunks" );
        for ( uint32 chunk = chunkStart; chunk < chunkEnd; ++chunk )
        {
            // 청크 수만큼 건너뛰며 고른다 — 이어진 구간이면 모여 선 캐릭터(목록에서 이웃)가 한 청크에 몰려 그 청크가 벽시계 시간을 정한다.
            JoltPhysicsScene::TempAllocator& allocator = *listAllocator[chunk];
            for ( size_t index = chunk; index < count; index += _moveChunkCount )
            {
                const MoveJob& job = listJob[index];
                runMove( *job._pRecord, job._velocity, _moveDeltaTime, allocator );
            }
        }
    }

    bool JoltPhysicsScene::CharacterManager::setSize( PhysicsCharacterHandle character, float32 radius, float32 halfHeight )
    {
        Record* const pRecord = findRecord( character );
        if ( pRecord == nullptr )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.SetCharacterSizeStaleCharacter", "setCharacterSize: the character handle is stale" );
            return false;
        }
        const JPH::RefConst<JPH::Shape> pShape = JoltPhysicsSceneInternal::createCharacterShape( radius, halfHeight );
        if ( pShape == nullptr )
            return false;
        // 겹침 한도 없이 바꾼다(FLT_MAX) — 커진 캡슐이 벽에 묻혀도 다음 이동이 밀어낸다(언리얼 `SetCapsuleSize` 도 막지 않는다).
        const JPH::ObjectLayer                              objectLayer = JoltPhysicsScene::LayerUtil::makeObjectLayer( pRecord->_desc._layer, true );
        const JoltPhysicsSceneInternal::CharacterBodyFilter bodyFilter{ _bodies };
        const JPH::ShapeFilter                              shapeFilter;
        JPH::CharacterVirtual&                              virtualCharacter = *pRecord->_pCharacter;
        (void)virtualCharacter.SetShape( pShape.GetPtr(), FLT_MAX, _system.GetDefaultBroadPhaseLayerFilter( objectLayer ), _system.GetDefaultLayerFilter( objectLayer ),
                                         bodyFilter, shapeFilter, _tempAllocator );
        _snapshot.commitShape( virtualCharacter, _system.GetDefaultBroadPhaseLayerFilter( objectLayer ), _system.GetDefaultLayerFilter( objectLayer ), bodyFilter,
                               shapeFilter, _tempAllocator );
        pRecord->_desc._radius     = radius;
        pRecord->_desc._halfHeight = halfHeight;
        if ( pRecord->_innerBody.isValid() )
            virtualCharacter.SetInnerBodyShape( pShape.GetPtr() );
        return true;
    }

    void JoltPhysicsScene::CharacterManager::setPosition( PhysicsCharacterHandle character, const float3& position )
    {
        Record* const pRecord = findRecord( character );
        if ( pRecord == nullptr )
            return;
        pRecord->_pCharacter->SetPosition( JoltUtil::toJolt( position ) );
        _snapshot.setPosition( *pRecord->_pCharacter, JoltUtil::toJolt( position ) );
        pRecord->_state._position   = position;
        pRecord->_state._groundBody = PhysicsBodyHandle{};
    }

    void JoltPhysicsScene::CharacterManager::setUp( PhysicsCharacterHandle character, const float3& up )
    {
        Record* const pRecord = findRecord( character );
        if ( pRecord == nullptr )
            return;
        JPH::CharacterVirtual& virtualCharacter = *pRecord->_pCharacter;
        const JPH::Vec3        joltUp           = JoltUtil::toJolt( up );
        if ( virtualCharacter.GetUp() == joltUp )
            return;
        virtualCharacter.SetUp( joltUp );
        virtualCharacter.SetRotation( JPH::Quat::sFromTo( JPH::Vec3::sAxisY(), joltUp ) ); // 캡슐은 발(원점) 둘레로 눕는다. 다른 캐릭터가 보는 사본은 확정 때 따라간다
    }

    void JoltPhysicsScene::CharacterManager::refreshContacts( PhysicsCharacterHandle character )
    {
        Record* const pRecord = findRecord( character );
        if ( pRecord == nullptr )
            return;
        // 속도를 먼저 지운다 — 접촉 찾기는 속도의 방향을 보므로, 남아 있으면 같은 자리의 접촉이 앞 이동에 따라 갈린다.
        pRecord->_pCharacter->SetLinearVelocity( JPH::Vec3::sZero() );
        pRecord->_movedVelocity                                         = float3{};
        pRecord->_carriedVelocity                                       = float3{};
        pRecord->_groundYawRate                                         = 0.0f;
        const JPH::ObjectLayer                              objectLayer = JoltPhysicsScene::LayerUtil::makeObjectLayer( pRecord->_desc._layer, true );
        const JoltPhysicsSceneInternal::CharacterBodyFilter bodyFilter{ _bodies };
        const JPH::ShapeFilter                              shapeFilter;
        pRecord->_pCharacter->RefreshContacts( _system.GetDefaultBroadPhaseLayerFilter( objectLayer ), _system.GetDefaultLayerFilter( objectLayer ), bodyFilter, shapeFilter,
                                               _tempAllocator );
        recordState( *pRecord, 0.0f );
        commitMove( *pRecord, 0.0f, false );
    }

    void JoltPhysicsScene::CharacterManager::applyWorldOffset( const float3& delta )
    {
        // CharacterVirtual 은 시스템 밖이라 씬이 바디를 옮길 때 따라오지 않는다. 속 바디만 옮기면 캐릭터와 어긋나므로 캐릭터 · 다른 캐릭터가 보는 사본 · 상태 자리를 함께 옮긴다.
        const JPH::Vec3 offset = JoltUtil::toJolt( delta );
        _records.forEach( [this, &delta, &offset]( Record& record )
        {
            const JPH::RVec3 position = record._pCharacter->GetPosition() + offset;
            record._pCharacter->SetPosition( position );
            _snapshot.setPosition( *record._pCharacter, position );
            record._state._position += delta;
        } );
    }

    void JoltPhysicsScene::CharacterManager::wakeResting()
    {
        _records.forEach( []( Record& record )
        { record._rest._bStill = false; } );
    }

    const PhysicsCharacterState3D* JoltPhysicsScene::CharacterManager::findState( PhysicsCharacterHandle character ) const
    {
        const Record* const pRecord = findRecord( character );
        return pRecord != nullptr ? &pRecord->_state : nullptr;
    }

    void JoltPhysicsScene::CharacterManager::drawDebug( IPhysicsDebugRenderer& renderer ) const
    {
        _records.forEachHandle( [&renderer]( SlotHandle /*slot*/, const Record& record )
        {
            IPhysicsDebugRenderer::drawShape3D( renderer, makeShapeDesc( record._desc._radius, record._desc._halfHeight ), record._state._position, quaternion{},
                                                JoltPhysicsSceneInternal::kCharacterShapeColor );
        } );
    }

    void JoltPhysicsScene::CharacterManager::consumeChunkUsage( size_t& outPeakBytes, uint32& outFallbackCount )
    {
        outPeakBytes     = 0;
        outFallbackCount = 0;
        for ( const unique_ptr<JoltPhysicsScene::TempAllocator>& pChunk : _listChunkAllocator )
        {
            outPeakBytes = MathUtil::max( outPeakBytes, pChunk->consumePeakBytes() );
            outFallbackCount += pChunk->consumeFallbackCount();
        }
    }

    void JoltPhysicsScene::CharacterManager::saveState( PhysicsCharacterHandle character, SavedCharacter& outSaved ) const
    {
        const Record&          record = *findRecord( character );
        JPH::StateRecorderImpl recorder;
        record._pCharacter->SaveState( recorder );
        // 엔진 상태 가운데 Jolt 캐릭터에서 다시 셀 수 없는 몫(옮겨진 거리로 센 속도, 바닥이 실어 준 속도 · 요 속도)이다.
        outSaved._velocity        = record._state._velocity;
        outSaved._carriedVelocity = record._state._carriedVelocity;
        outSaved._groundYawRate   = record._state._groundYawRate;
        outSaved._bytes           = JoltPhysicsSceneInternal::copyRecorded( recorder );
    }

    bool JoltPhysicsScene::CharacterManager::restoreState( PhysicsCharacterHandle character, const SavedCharacter& saved )
    {
        Record&                record           = *findRecord( character );
        JPH::CharacterVirtual& virtualCharacter = *record._pCharacter;
        if ( JoltPhysicsSceneInternal::restoreRecorded( virtualCharacter, saved._bytes ) == false )
            return false;
        // shortcut: 캐릭터끼리의 접촉은 Jolt CharacterID(프로세스마다 새로 매긴다)로 적혀 다른 실행에서는 짝이 없다. 캐릭터끼리 닿은 키를 다른 프로세스에서 되돌리면
        // 그 접촉이 새 접촉으로 다시 잡힌다. 캐릭터 id 를 사용자 값에서 매기게 되면 고친다.
        virtualCharacter.SetPosition( virtualCharacter.GetPosition() ); // 속 바디는 캐릭터 상태 밖이라 되돌린 자리로 옮긴다
        record._carriedVelocity = saved._carriedVelocity;
        record._groundYawRate   = saved._groundYawRate;
        recordState( record, 0.0f ); // 디딤 · 바닥 핸들 · 다른 캐릭터가 보는 사본을 되돌린 Jolt 상태에서 다시 센다
        commitMove( record, 0.0f, false );
        record._state._velocity = saved._velocity;
        return true;
    }

    JoltPhysicsScene::CharacterManager::Checkpoint JoltPhysicsScene::CharacterManager::takeCheckpoint( PhysicsCharacterHandle character ) const
    {
        const Record&          record = *findRecord( character );
        JPH::StateRecorderImpl recorder;
        record._pCharacter->SaveState( recorder );
        return Checkpoint{ character, JoltPhysicsSceneInternal::copyRecorded( recorder ), record._state, record._carriedVelocity, record._groundYawRate };
    }

    bool JoltPhysicsScene::CharacterManager::rollBack( const Checkpoint& checkpoint )
    {
        Record&    record = *findRecord( checkpoint._character );
        const bool bRead  = JoltPhysicsSceneInternal::restoreRecorded( *record._pCharacter, checkpoint._bytes );
        record._pCharacter->SetPosition( record._pCharacter->GetPosition() );
        recordState( record, 0.0f );
        commitMove( record, 0.0f, false );
        record._state           = checkpoint._state;
        record._carriedVelocity = checkpoint._carriedVelocity;
        record._groundYawRate   = checkpoint._groundYawRate;
        return bRead;
    }

    PhysicsCharacterHandle JoltPhysicsScene::createCharacterImpl( const PhysicsCharacterDesc3D& desc )
    {
        const PhysicsCharacterHandle character = _characters.create( desc );
        if ( character.isValid() == false || desc._bInnerBody == false )
            return character;
        // 속 바디도 엔진 바디 표에 올린다 — Jolt 는 속 바디의 사용자 값으로 캐릭터의 것(오브젝트 id)을 넣는데, 접촉 알림 · 질의 거르기는 Jolt 사용자 값을
        // 엔진 핸들로 읽는다. 핸들을 넣어야 닿음 · 이벤트가 캐릭터 오브젝트로 풀리고 `_ignoreUserData` 가 제 속 바디를 거른다.
        JoltBodyRecord inner;
        inner._pListShape                 = make_shared<const ShapeDescList>( ShapeDescList{ JoltPhysicsScene::CharacterManager::makeShapeDesc( desc._radius, desc._halfHeight ) } );
        inner._userData                   = desc._userData;
        inner._bodyID                     = _characters.findInnerBodyID( character );
        inner._type                       = PhysicsBodyType::Kinematic;
        inner._layer                      = desc._layer;
        inner._bCharacterInner            = true;
        const JPH::BodyID       bodyID    = inner._bodyID;
        const PhysicsBodyHandle innerBody = _bodies.insert( std::move( inner ) );
        _system.GetBodyInterface().SetUserData( bodyID, innerBody.getPacked() );
        _characters.setInnerBody( character, innerBody );
        return character;
    }

    void JoltPhysicsScene::destroyCharacter( PhysicsCharacterHandle character )
    {
        const PhysicsBodyHandle innerBody = _characters.findInnerBody( character );
        JoltBodyRecord          inner;
        if ( innerBody.isValid() && _bodies.take( innerBody, inner ) )
            _contactListener.removeBodies( span<const PhysicsBodyHandle>{ &innerBody, 1 } );
        _characters.destroy( character );
    }

    PhysicsCharacterState3D JoltPhysicsScene::moveCharacter( PhysicsCharacterHandle character, const float3& velocity, float32 deltaTime, CharacterMotionPass pass )
    {
        return _characters.move( character, velocity, deltaTime, pass == CharacterMotionPass::Live );
    }

    void JoltPhysicsScene::moveCharacters( span<const PhysicsCharacterMove3D> listMove, float32 deltaTime )
    {
        _characters.moveBatch( listMove, deltaTime );
    }

    bool JoltPhysicsScene::setCharacterSizeImpl( PhysicsCharacterHandle character, float32 radius, float32 halfHeight )
    {
        if ( _characters.setSize( character, radius, halfHeight ) == false )
            return false;
        // 속 바디는 같은 바디에 셰이프만 간다 — 핸들이 그대로라 접촉 쌍도 이어진다(`setBodyShape` 와 같다).
        JoltBodyRecord* const pInner = findBody( _characters.findInnerBody( character ) );
        if ( pInner != nullptr )
            pInner->_pListShape = make_shared<const ShapeDescList>( ShapeDescList{ JoltPhysicsScene::CharacterManager::makeShapeDesc( radius, halfHeight ) } );
        return true;
    }

    void JoltPhysicsScene::setCharacterPosition( PhysicsCharacterHandle character, const float3& position )
    {
        _characters.setPosition( character, position );
    }

    void JoltPhysicsScene::setCharacterUp( PhysicsCharacterHandle character, const float3& up )
    {
        _characters.setUp( character, up );
    }

    void JoltPhysicsScene::refreshCharacterContacts( PhysicsCharacterHandle character )
    {
        _characters.refreshContacts( character );
    }

    const PhysicsCharacterState3D* JoltPhysicsScene::findCharacterState( PhysicsCharacterHandle character ) const
    {
        return _characters.findState( character );
    }

    // --- 질의 -------------------------------------------------------------------------------------------------------------

    bool JoltPhysicsScene::raycast( const float3& origin, const float3& direction, float32 maxDistance, const PhysicsQueryFilter& filter, PhysicsCastHit3D& outHit ) const
    {
        const JoltPhysicsSceneInternal::QueryFilters filters{ *this, _bodies.findID( filter._ignoreBody ), filter };
        const JPH::RRayCast                          ray{ JoltUtil::toJolt( origin ), JoltUtil::toJolt( direction ) * maxDistance };
        JPH::RayCastResult                           hit;
        if ( _system.GetNarrowPhaseQuery().CastRay( ray, hit, JPH::BroadPhaseLayerFilter{}, filters._layer, filters._body ) == false )
            return false;
        makeRayHit( ray, hit, maxDistance, outHit );
        return true;
    }

    uint32 JoltPhysicsScene::raycastSegments( span<const PhysicsSegment3D> listSegment, const PhysicsQueryFilter& filter, span<PhysicsSegmentHit3D> outListHit ) const
    {
        SW_ASSERT( outListHit.size() >= listSegment.size() );
        if ( listSegment.empty() )
            return 0;
        JPH::AABox bounds;
        for ( const PhysicsSegment3D& segment : listSegment )
        {
            bounds.Encapsulate( JPH::Vec3{ JoltUtil::toJolt( segment._from ) } );
            bounds.Encapsulate( JPH::Vec3{ JoltUtil::toJolt( segment._to ) } );
        }
        const JoltPhysicsSceneInternal::QueryFilters        filters{ *this, _bodies.findID( filter._ignoreBody ), filter };
        JoltPhysicsSceneInternal::SegmentCandidateCollector candidates{ _system.GetBodyLockInterface(), filters._body };
        _system.GetBroadPhaseQuery().CollideAABox( bounds, candidates, JPH::BroadPhaseLayerFilter{}, filters._layer );
        if ( candidates.isEmpty() )
            return 0;

        uint32 hitCount = 0;
        for ( uint32 segmentIndex = 0; segmentIndex < static_cast<uint32>( listSegment.size() ); ++segmentIndex )
        {
            const PhysicsSegment3D& segment = listSegment[segmentIndex];
            const float3            path    = segment._to - segment._from;
            const float32           length  = path.getLength();
            if ( length <= MathUtil::kEpsilon )
                continue;
            const JPH::RRayCast ray{ JoltUtil::toJolt( segment._from ), JoltUtil::toJolt( path ) };
            JPH::RayCastResult  hit;
            const bool          bHit = candidates.isOverLimit() ? _system.GetNarrowPhaseQuery().CastRay( ray, hit, JPH::BroadPhaseLayerFilter{}, filters._layer, filters._body )
                                                                : candidates.castRay( ray, hit );
            if ( bHit == false )
                continue;
            PhysicsSegmentHit3D& result = outListHit[hitCount];
            result._segmentIndex        = segmentIndex;
            makeRayHit( ray, hit, length, result._hit );
            ++hitCount;
        }
        return hitCount;
    }

    uint32 JoltPhysicsScene::raycastAll( const float3& origin, const float3& direction, float32 maxDistance, const PhysicsQueryFilter& filter,
                                         vector<PhysicsCastHit3D>& outListHit ) const
    {
        const JoltPhysicsSceneInternal::QueryFilters filters{ *this, _bodies.findID( filter._ignoreBody ), filter };
        const JPH::RRayCast                          ray{ JoltUtil::toJolt( origin ), JoltUtil::toJolt( direction ) * maxDistance };
        // `raycast`(CastRay 의 가장 가까운 닿음)와 같은 판정이 되도록 볼록 셰이프를 속이 찬 것으로 보고, 메시는 뒷면을 버린다(Jolt 기본값).
        JPH::RayCastSettings                                 settings;
        JPH::AllHitCollisionCollector<JPH::CastRayCollector> collector;
        _system.GetNarrowPhaseQuery().CastRay( ray, settings, collector, JPH::BroadPhaseLayerFilter{}, filters._layer, filters._body );
        const size_t firstIndex = outListHit.size();
        for ( const JPH::RayCastResult& hit : collector.mHits )
        {
            PhysicsCastHit3D result;
            makeRayHit( ray, hit, maxDistance, result );
            if ( result._body.isValid() )
                outListHit.push_back( result );
        }
        return PhysicsCastHit3D::keepNearestPerBody( outListHit, firstIndex );
    }

    uint32 JoltPhysicsScene::shapeCastAll( const PhysicsShapeDesc3D& shape, const float3& position, const quaternion& rotation, const float3& direction,
                                           float32 maxDistance, const PhysicsQueryFilter& filter, vector<PhysicsCastHit3D>& outListHit ) const
    {
        const JPH::RefConst<JPH::Shape> pShape = _shapes.createJoltShape( span<const PhysicsShapeDesc3D>{ &shape, 1 }, hashed_string{}, false );
        if ( pShape == nullptr )
            return 0;
        const JoltPhysicsSceneInternal::QueryFilters           filters{ *this, _bodies.findID( filter._ignoreBody ), filter };
        const JPH::RMat44                                      start = JPH::RMat44::sRotationTranslation( JoltUtil::toJolt( rotation ), JoltUtil::toJolt( position ) );
        const JPH::RShapeCast                                  cast  = JPH::RShapeCast::sFromWorldTransform( pShape.GetPtr(), JPH::Vec3::sReplicate( 1.0f ), start, JoltUtil::toJolt( direction ) * maxDistance );
        JPH::ShapeCastSettings                                 settings;
        JPH::AllHitCollisionCollector<JPH::CastShapeCollector> collector;
        _system.GetNarrowPhaseQuery().CastShape( cast, settings, JPH::RVec3::sZero(), collector, JPH::BroadPhaseLayerFilter{}, filters._layer, filters._body );
        const size_t firstIndex = outListHit.size();
        for ( const JPH::ShapeCastResult& hit : collector.mHits )
        {
            PhysicsCastHit3D result;
            makeShapeCastHit( hit, maxDistance, result );
            if ( result._body.isValid() )
                outListHit.push_back( result );
        }
        return PhysicsCastHit3D::keepNearestPerBody( outListHit, firstIndex );
    }

    void JoltPhysicsScene::makeRayHit( const JPH::RRayCast& ray, const JPH::RayCastResult& hit, float32 maxDistance, PhysicsCastHit3D& outHit ) const
    {
        const JPH::RVec3 point = ray.GetPointOnRay( hit.mFraction );
        outHit                 = PhysicsCastHit3D{}; // 호출자가 다시 쓰는 결과에 옛 재질 · 법선이 남지 않게
        outHit._body           = _bodies.findHandle( hit.mBodyID );
        outHit._userData       = getBodyUserData( outHit._body );
        outHit._point          = JoltUtil::toEngine( point );
        outHit._fraction       = hit.mFraction;
        outHit._distance       = hit.mFraction * maxDistance;
        const JPH::BodyLockRead lock{ _system.GetBodyLockInterface(), hit.mBodyID };
        if ( lock.Succeeded() )
        {
            outHit._normal                  = JoltUtil::toEngine( lock.GetBody().GetWorldSpaceSurfaceNormal( hit.mSubShapeID2, point ) );
            const Material* const pMaterial = Material::find( lock.GetBody().GetShape()->GetMaterial( hit.mSubShapeID2 ) );
            if ( pMaterial != nullptr )
                outHit._material = pMaterial->getName(); // 기본 재질이면 이름이 비어 있다
        }
    }

    void JoltPhysicsScene::makeShapeCastHit( const JPH::ShapeCastResult& hit, float32 maxDistance, PhysicsCastHit3D& outHit ) const
    {
        outHit           = PhysicsCastHit3D{}; // 호출자가 다시 쓰는 결과에 옛 재질 이름이 남지 않게
        outHit._body     = _bodies.findHandle( hit.mBodyID2 );
        outHit._userData = getBodyUserData( outHit._body );
        outHit._point    = JoltUtil::toEngine( hit.mContactPointOn2 );
        outHit._normal   = JoltUtil::toEngine( -hit.mPenetrationAxis.NormalizedOr( JPH::Vec3::sZero() ) );
        outHit._fraction = hit.mFraction;
        outHit._distance = hit.mFraction * maxDistance;
    }

    bool JoltPhysicsScene::shapeCast( const PhysicsShapeDesc3D& shape, const float3& position, const quaternion& rotation, const float3& direction, float32 maxDistance,
                                      const PhysicsQueryFilter& filter, PhysicsCastHit3D& outHit ) const
    {
        const JPH::RefConst<JPH::Shape> pShape = _shapes.createJoltShape( span<const PhysicsShapeDesc3D>{ &shape, 1 }, hashed_string{}, false );
        if ( pShape == nullptr )
            return false;
        const JoltPhysicsSceneInternal::QueryFilters               filters{ *this, _bodies.findID( filter._ignoreBody ), filter };
        const JPH::RMat44                                          start = JPH::RMat44::sRotationTranslation( JoltUtil::toJolt( rotation ), JoltUtil::toJolt( position ) );
        const JPH::RShapeCast                                      cast  = JPH::RShapeCast::sFromWorldTransform( pShape.GetPtr(), JPH::Vec3::sReplicate( 1.0f ), start, JoltUtil::toJolt( direction ) * maxDistance );
        JPH::ShapeCastSettings                                     settings;
        JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> collector;
        _system.GetNarrowPhaseQuery().CastShape( cast, settings, JPH::RVec3::sZero(), collector, JPH::BroadPhaseLayerFilter{}, filters._layer, filters._body );
        if ( collector.HadHit() == false )
            return false;
        makeShapeCastHit( collector.mHit, maxDistance, outHit );
        return true;
    }

    uint32 JoltPhysicsScene::overlapShape( const PhysicsShapeDesc3D& shape, const float3& position, const quaternion& rotation, const PhysicsQueryFilter& filter,
                                           vector<PhysicsBodyHandle>& outListBody ) const
    {
        const JPH::RefConst<JPH::Shape> pShape = _shapes.createJoltShape( span<const PhysicsShapeDesc3D>{ &shape, 1 }, hashed_string{}, false );
        if ( pShape == nullptr )
            return 0;
        const JoltPhysicsSceneInternal::QueryFilters              filters{ *this, _bodies.findID( filter._ignoreBody ), filter };
        const JPH::RMat44                                         transform = JPH::RMat44::sRotationTranslation( JoltUtil::toJolt( rotation ), JoltUtil::toJolt( position ) ) *
                                                                              JPH::Mat44::sTranslation( pShape->GetCenterOfMass() );
        JPH::CollideShapeSettings                                 settings;
        JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
        _system.GetNarrowPhaseQuery().CollideShape( pShape.GetPtr(), JPH::Vec3::sReplicate( 1.0f ), transform, settings, JPH::RVec3::sZero(), collector,
                                                    JPH::BroadPhaseLayerFilter{}, filters._layer, filters._body );
        // 같은 바디의 여러 서브 셰이프가 따로 잡힌다. 출력 끝에 바로 붙이고 그 구간만 바디 순으로 정렬해 한 번씩 남긴다(임시 버퍼를 할당하지 않는다).
        const size_t firstIndex = outListBody.size();
        for ( const JPH::CollideShapeResult& hit : collector.mHits )
        {
            const PhysicsBodyHandle body = _bodies.findHandle( hit.mBodyID2 );
            if ( body.isValid() )
                outListBody.push_back( body );
        }
        const vector<PhysicsBodyHandle>::iterator first = outListBody.begin() + static_cast<ptrdiff_t>( firstIndex );
        VectorUtil::sortRange( first, outListBody.end() );
        outListBody.erase( std::unique( first, outListBody.end() ), outListBody.end() );
        return static_cast<uint32>( outListBody.size() - firstIndex );
    }
} // namespace sw
