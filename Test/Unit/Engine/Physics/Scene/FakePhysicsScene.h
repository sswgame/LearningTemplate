/**
 * @file FakePhysicsScene.h
 * @brief 백엔드 없이 도는 가짜 물리 씬입니다. 씬을 받는 엔진 코드(래그돌 빌더 · 소리 가림 · 라이트 프로브 굽기 · 배치)를 단위 테스트에서 본다.
 * @details `IPhysicsScene` 의 순수 가상을 모두 거절 결과(무효 핸들, false, 0, 아무것도 하지 않음)로 구현한다. 테스트는 이것을 상속해 보는 함수만 덮어쓴다.
 *          인터페이스가 바뀌면 이 헤더가 컴파일되지 않는 것이 의도다(`FakeRHIDevice` 와 같은 모양). 배포 구성은 `Test/` 를 짓지 않으므로 여기 둔다.
 */
#pragma once
#include "Engine/Physics/Collision/CollisionLayers.h"
#include "Engine/Physics/IPhysicsScene.h"

namespace sw
{
    /** @brief 두 차원 공통 함수의 거절 구현입니다. 3D 는 3D 만의 함수까지 거절하는 `FakePhysicsScene3D` 를 쓴다. */
    template <typename TDimension>
    class FakePhysicsScene : public TDimension::Scene
    {
    public:
        using Base           = typename TDimension::Scene;
        using Vector         = typename Base::Vector;
        using Rotation       = typename Base::Rotation;
        using Angular        = typename Base::Angular;
        using ShapeDesc      = typename Base::ShapeDesc;
        using BodyDesc       = typename Base::BodyDesc;
        using BodyState      = typename Base::BodyState;
        using JointDesc      = typename Base::JointDesc;
        using CharacterDesc  = typename Base::CharacterDesc;
        using CharacterState = typename Base::CharacterState;
        using CharacterMove  = typename Base::CharacterMove;
        using CastHit        = typename Base::CastHit;
        using ContactEvent   = typename Base::ContactEvent;

        void                        step( float32 ) override {}
        const vector<ContactEvent>& getContactEvents() const override { return _listContactEvent; }
        void                        setContactStayListener( uint64, bool ) override {}
        void                        setGravity( const Vector& ) override {}
        Vector                      getGravity() const override { return Vector{}; }
        void                        setLayerCollision( const CollisionLayers& ) override {}
        const CollisionLayers&      getLayerCollision() const override { return _layers; }
        void                        drawDebug( IPhysicsDebugRenderer& ) const override {}

        void destroyShape( PhysicsShapeHandle ) override {}

        void                             destroyBody( PhysicsBodyHandle ) override {}
        void                             destroyBodies( span<const PhysicsBodyHandle> ) override {}
        bool                             isBodyValid( PhysicsBodyHandle ) const override { return false; }
        uint32                           getBodyCount() const override { return 0; }
        void                             setBodyEnabled( PhysicsBodyHandle, bool ) override {}
        bool                             isBodyEnabled( PhysicsBodyHandle ) const override { return false; }
        const vector<PhysicsBodyHandle>& getMovedBodies() const override { return _listMovedBody; }
        bool                             getBodyTransform( PhysicsBodyHandle, Vector&, Rotation& ) const override { return false; }
        void                             readBodyStates( span<const PhysicsBodyHandle>, span<BodyState> ) const override {}
        void                             setBodyTransform( PhysicsBodyHandle, const Vector&, const Rotation& ) override {}
        void                             shiftOrigin( const Vector& ) override {}
        void                             moveKinematic( PhysicsBodyHandle, const Vector&, const Rotation&, float32 ) override {}
        Vector                           getLinearVelocity( PhysicsBodyHandle ) const override { return Vector{}; }
        void                             setLinearVelocity( PhysicsBodyHandle, const Vector& ) override {}
        Angular                          getAngularVelocity( PhysicsBodyHandle ) const override { return Angular{}; }
        void                             setAngularVelocity( PhysicsBodyHandle, const Angular& ) override {}
        void                             addForce( PhysicsBodyHandle, const Vector& ) override {}
        void                             addImpulse( PhysicsBodyHandle, const Vector& ) override {}
        void                             addImpulseAtPoint( PhysicsBodyHandle, const Vector&, const Vector& ) override {}
        void                             addTorque( PhysicsBodyHandle, const Angular& ) override {}
        void                             setBodyType( PhysicsBodyHandle, PhysicsBodyType ) override {}
        PhysicsBodyType                  getBodyType( PhysicsBodyHandle ) const override { return PhysicsBodyType::Static; }
        void                             setBodyLayer( PhysicsBodyHandle, uint8 ) override {}
        uint8                            getBodyLayer( PhysicsBodyHandle ) const override { return 0; }
        void                             setGravityFactor( PhysicsBodyHandle, float32 ) override {}
        float32                          getBodyMass( PhysicsBodyHandle ) const override { return 0.0f; }
        bool                             isBodySleeping( PhysicsBodyHandle ) const override { return false; }
        void                             wakeBody( PhysicsBodyHandle ) override {}
        uint64                           getBodyUserData( PhysicsBodyHandle ) const override { return 0; }
        bool                             isBodyTrigger( PhysicsBodyHandle ) const override { return false; }
        void                             setPairCollision( PhysicsBodyHandle, PhysicsBodyHandle, bool ) override {}
        bool                             drawBodyDebug( PhysicsBodyHandle, IPhysicsDebugRenderer& ) const override { return false; }

        void    destroyJoint( PhysicsJointHandle ) override {}
        bool    isJointValid( PhysicsJointHandle ) const override { return false; }
        void    setJointMotor( PhysicsJointHandle, const PhysicsJointMotor& ) override {}
        float32 getJointPosition( PhysicsJointHandle ) const override { return 0.0f; }
        void    driveJointToRotation( PhysicsJointHandle, const Rotation&, const Rotation&, float32 ) override {}

        void           destroyCharacter( PhysicsCharacterHandle ) override {}
        CharacterState moveCharacter( PhysicsCharacterHandle, const Vector&, float32 ) override { return CharacterState{}; }
        void           moveCharacters( span<const CharacterMove>, float32 ) override {}
        CharacterState replayCharacterMove( PhysicsCharacterHandle, const Vector&, float32 ) override { return CharacterState{}; }
        void           setCharacterPosition( PhysicsCharacterHandle, const Vector& ) override {}
        void           refreshCharacterContacts( PhysicsCharacterHandle ) override {}
        bool           getCharacterState( PhysicsCharacterHandle, CharacterState& ) const override { return false; }

        bool   raycast( const Vector&, const Vector&, float32, const PhysicsQueryFilter&, CastHit& ) const override { return false; }
        bool   shapeCast( const ShapeDesc&, const Vector&, const Rotation&, const Vector&, float32, const PhysicsQueryFilter&, CastHit& ) const override { return false; }
        uint32 raycastAll( const Vector&, const Vector&, float32, const PhysicsQueryFilter&, vector<CastHit>& ) const override { return 0; }
        uint32 shapeCastAll( const ShapeDesc&, const Vector&, const Rotation&, const Vector&, float32, const PhysicsQueryFilter&, vector<CastHit>& ) const override { return 0; }
        uint32 overlapShape( const ShapeDesc&, const Vector&, const Rotation&, const PhysicsQueryFilter&, vector<PhysicsBodyHandle>& ) const override { return 0; }

    protected:
        PhysicsShapeHandle     createValidShape( span<const ShapeDesc>, const hashed_string& ) override { return PhysicsShapeHandle{}; }
        PhysicsShapeHandle     createValidCompoundShape( span<const PhysicsShapeHandle> ) override { return PhysicsShapeHandle{}; }
        PhysicsBodyHandle      createValidBody( const BodyDesc& ) override { return PhysicsBodyHandle{}; }
        void                   createValidBodies( span<const BodyDesc>, vector<PhysicsBodyHandle>& ) override {}
        bool                   setValidBodyShape( PhysicsBodyHandle, span<const ShapeDesc>, const hashed_string&, float32 ) override { return false; }
        PhysicsJointHandle     createValidJoint( const JointDesc& ) override { return PhysicsJointHandle{}; }
        PhysicsCharacterHandle createValidCharacter( const CharacterDesc& ) override { return PhysicsCharacterHandle{}; }
        bool                   setValidCharacterSize( PhysicsCharacterHandle, float32, float32 ) override { return false; }

    private:
        vector<ContactEvent>      _listContactEvent{};
        vector<PhysicsBodyHandle> _listMovedBody{};
        CollisionLayers           _layers{};
    };

    /** @brief 3D 가짜 씬입니다. 3D 만의 함수(바퀴 차 · 소프트 바디 · 부력 · 시뮬레이션 상태)도 거절한다. */
    class FakePhysicsScene3D : public FakePhysicsScene<PhysicsDimension3D>
    {
    public:
        void destroyVehicle( PhysicsVehicleHandle ) override {}
        bool isVehicleValid( PhysicsVehicleHandle ) const override { return false; }
        void setVehicleInput( PhysicsVehicleHandle, float32, float32, float32, float32 ) override {}
        bool getVehicleState( PhysicsVehicleHandle, PhysicsVehicleState& ) const override { return false; }

        void destroySoftBody( PhysicsSoftBodyHandle ) override {}
        bool isSoftBodyValid( PhysicsSoftBodyHandle ) const override { return false; }
        bool getSoftBodyVertices( PhysicsSoftBodyHandle, vector<float3>& ) const override { return false; }
        void setSoftBodyPinnedTransform( PhysicsSoftBodyHandle, const float3&, const quaternion& ) override {}
        void setSoftBodySkinningPose( PhysicsSoftBodyHandle, const vector<float4x4>&, bool ) override {}
        void setSoftBodyIterationCount( PhysicsSoftBodyHandle, uint32 ) override {}
        void applySoftBodyWind( PhysicsSoftBodyHandle, const float3&, float32, float32 ) override {}

        [[nodiscard]] bool applyBuoyancy( PhysicsBodyHandle, const PhysicsBuoyancyDesc&, float32 ) override { return false; }

    protected:
        PhysicsVehicleHandle  createValidWheeledVehicle( PhysicsBodyHandle, const PhysicsWheeledVehicleDesc& ) override { return PhysicsVehicleHandle{}; }
        PhysicsSoftBodyHandle createValidSoftBody( const PhysicsSoftBodyDesc& ) override { return PhysicsSoftBodyHandle{}; }
        bool                  saveValidSimulationState( vector<uint8>& ) const override { return false; }
        bool                  restoreValidSimulationState( span<const uint8>, const unordered_map<uint64, uint64>& ) override { return false; }
    };

    using FakePhysicsScene2D = FakePhysicsScene<PhysicsDimension2D>;
} // namespace sw
