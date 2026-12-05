/**
 * @file Box2DPhysicsScene.h
 * @brief `IPhysicsScene2D` 의 Box2D v3 구현입니다. Box2D 헤더를 include 하므로 `Physics/Box2D` 밖에서는 보지 않습니다.
 * @details
 *  - 레이어. 엔진 레이어 n 은 셰이프 필터의 카테고리 비트 1 << n 이고, 마스크는 레이어 테이블의 그 행이다. 테이블을 바꾸면 모든 셰이프의 필터를 다시 쓴다.
 *  - 쌍 예외. 두 바디의 충돌을 끄는 것은 Box2D 의 필터 관절(`b2CreateFilterJoint`)이다. 관절로 연결된 두 바디는 관절의 `collideConnected` 가 막는다.
 *  - 이벤트. 접촉 시작과 끝(`b2World_GetContactEvents`), 센서 시작과 끝(`b2World_GetSensorEvents`)을 셰이프에서 바디로 가는 테이블로 찾아 추적기에 넣는다.
 *    충격량 중 시작은 부딪힘 이벤트(`b2ContactHitEvent`, 다가온 속도가 1 m/s 를 넘을 때)의 속도 × 유효 질량 × (1 + 반발)이다. Box2D 의 시작은
 *    투기적 접촉(아직 떨어져 있다)에서도 발생하고 그 매니폴드는 풀기 전이라, 매니폴드로는 부딪힘을 측정할 수 없다. 유지는 그 스텝에 푼 접촉 충격량
 *    (마지막 서브 스텝의 `normalImpulse` × 서브 스텝 수)이다. `totalNormalImpulse` 는 이완 반복까지 더해서 약 두 배가 된다.
 *  - 월드에 붙는 관절. 바디 B 가 없으면 씬이 가진 정적 바디(원점) 하나에 붙인다.
 *  - 위치 모터. Box2D 의 관절 스프링(목표 각, 거리)으로 구현한다. 속도 모터는 Box2D 모터를 그대로 쓴다.
 *  - 스레드. `PhysicsSettings::_workerCount2D` 가 2 이상이면 씬마다 전용 워커(`Box2DWorkerPool`)를 붙인다. 소유 규칙 · 잠금 순서 · 결정성은 그 헤더에 있다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/thread.h"
#include "Core/Container/SlotHandleTable.h"
#include "Core/Container/map.h"
#include "Core/Container/pair.h"
#include "Core/Container/span.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/Physics/Collision/PhysicsContactTracker.h"
#include "Engine/Physics/IPhysicsScene.h"
#include "Engine/Physics/PhysicsSettings.h"

#include <box2d/box2d.h>

namespace sw
{
    class Box2DWorkerPool;

    /** @class Box2DPhysicsScene @brief Box2D 로 도는 2D 물리 씬입니다. 파일 머리말 참고. */
    class Box2DPhysicsScene final : public IPhysicsScene2D
    {
    public:
        /** @brief @p threadKey 는 워커(`_workerCount2D` 가 2 이상)를 띄울 때 쓴다 — `PhysicsBackend::createScene2D` 만 만든다. */
        Box2DPhysicsScene( const PhysicsSettings& settings, const ThreadCreationKey& threadKey );
        ~Box2DPhysicsScene() override;

        Box2DPhysicsScene( const Box2DPhysicsScene& )            = delete;
        Box2DPhysicsScene& operator=( const Box2DPhysicsScene& ) = delete;

        void                                 step( float32 fixedDeltaTime ) override;
        const vector<PhysicsContactEvent2D>& getContactEvents() const override { return _listContactEvent; }
        void                                 setContactStayListener( uint64 userData, bool bListen ) override { _contactTracker.setStayListener( userData, bListen ); }
        void                                 setGravity( const float2& gravity ) override;
        float2                               getGravity() const override;
        void                                 setLayerCollision( const CollisionLayers& layers ) override;
        const CollisionLayers&               getLayerCollision() const override { return _layers; }
        void                                 drawDebug( IPhysicsDebugRenderer& renderer ) const override;

        void destroyShape( PhysicsShapeHandle shape ) override;

        void   destroyBody( PhysicsBodyHandle body ) override;
        void   destroyBodies( span<const PhysicsBodyHandle> listBody ) override;
        bool   isBodyValid( PhysicsBodyHandle body ) const override;
        uint32 getBodyCount() const override;
        void   setBodyEnabled( PhysicsBodyHandle body, bool bEnabled ) override;
        bool   isBodyEnabled( PhysicsBodyHandle body ) const override;

        const vector<PhysicsBodyHandle>& getMovedBodies() const override { return _listMovedBody; }
        bool                             getBodyTransform( PhysicsBodyHandle body, float2& outPosition, float32& outRotation ) const override;
        void                             readBodyStates( span<const PhysicsBodyHandle> listBody, span<PhysicsBodyState2D> outListState ) const override;
        void                             setBodyTransform( PhysicsBodyHandle body, const float2& position, const float32& rotation ) override;
        void                             shiftOrigin( const float2& delta ) override;
        void                             moveKinematic( PhysicsBodyHandle body, const float2& targetPosition, const float32& targetRotation, float32 deltaTime ) override;

        float2  getLinearVelocity( PhysicsBodyHandle body ) const override;
        void    setLinearVelocity( PhysicsBodyHandle body, const float2& velocity ) override;
        float32 getAngularVelocity( PhysicsBodyHandle body ) const override;
        void    setAngularVelocity( PhysicsBodyHandle body, const float32& velocity ) override;
        void    addForce( PhysicsBodyHandle body, const float2& force ) override;
        void    addImpulse( PhysicsBodyHandle body, const float2& impulse ) override;
        void    addImpulseAtPoint( PhysicsBodyHandle body, const float2& impulse, const float2& point ) override;
        void    addTorque( PhysicsBodyHandle body, const float32& torque ) override;

        void            setBodyType( PhysicsBodyHandle body, PhysicsBodyType type ) override;
        PhysicsBodyType getBodyType( PhysicsBodyHandle body ) const override;
        void            setBodyLayer( PhysicsBodyHandle body, uint8 layer ) override;
        uint8           getBodyLayer( PhysicsBodyHandle body ) const override;
        void            setGravityFactor( PhysicsBodyHandle body, float32 factor ) override;
        float32         getBodyMass( PhysicsBodyHandle body ) const override;
        bool            isBodySleeping( PhysicsBodyHandle body ) const override;
        void            wakeBody( PhysicsBodyHandle body ) override;
        uint64          getBodyUserData( PhysicsBodyHandle body ) const override;
        bool            isBodyTrigger( PhysicsBodyHandle body ) const override;
        void            setPairCollision( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB, bool bCollide ) override;
        bool            drawBodyDebug( PhysicsBodyHandle body, IPhysicsDebugRenderer& renderer ) const override;

        void    destroyJoint( PhysicsJointHandle joint ) override;
        bool    isJointValid( PhysicsJointHandle joint ) const override;
        void    setJointMotor( PhysicsJointHandle joint, const PhysicsJointMotor& motor ) override;
        float32 getJointPosition( PhysicsJointHandle joint ) const override;
        /** @brief 평면에는 Cone 관절이 없다 — 늘 오류다(회전 관절은 `setJointMotor` 의 각 목표로 끈다). */
        void driveJointToRotation( PhysicsJointHandle joint, const float32& targetRotationA, const float32& targetRotationB, float32 maxTorque ) override;

        void                    destroyCharacter( PhysicsCharacterHandle character ) override;
        PhysicsCharacterState2D moveCharacter( PhysicsCharacterHandle character, const float2& velocity, float32 deltaTime ) override;
        void                    moveCharacters( span<const PhysicsCharacterMove2D> listMove, float32 deltaTime ) override;
        PhysicsCharacterState2D replayCharacterMove( PhysicsCharacterHandle character, const float2& velocity, float32 deltaTime ) override;
        void                    setCharacterPosition( PhysicsCharacterHandle character, const float2& position ) override;
        void                    refreshCharacterContacts( PhysicsCharacterHandle character ) override;
        bool                    getCharacterState( PhysicsCharacterHandle character, PhysicsCharacterState2D& outState ) const override;

        /** @brief Box2D 바디 사용자 데이터(칸 번호 + 1)의 엔진 핸들입니다. 엔진 바디가 없는 Box2D 바디(바닥)면 무효 핸들입니다. 질의 콜백도 부른다. */
        PhysicsBodyHandle findHandleOfUserData( void* pUserData ) const;

        bool   raycast( const float2& origin, const float2& direction, float32 maxDistance, const PhysicsQueryFilter& filter, PhysicsCastHit2D& outHit ) const override;
        bool   shapeCast( const PhysicsShapeDesc2D& shape, const float2& position, const float32& rotation, const float2& direction, float32 maxDistance,
                          const PhysicsQueryFilter& filter, PhysicsCastHit2D& outHit ) const override;
        uint32 raycastAll( const float2& origin, const float2& direction, float32 maxDistance, const PhysicsQueryFilter& filter,
                           vector<PhysicsCastHit2D>& outListHit ) const override;
        uint32 shapeCastAll( const PhysicsShapeDesc2D& shape, const float2& position, const float32& rotation, const float2& direction, float32 maxDistance,
                             const PhysicsQueryFilter& filter, vector<PhysicsCastHit2D>& outListHit ) const override;
        uint32 overlapShape( const PhysicsShapeDesc2D& shape, const float2& position, const float32& rotation, const PhysicsQueryFilter& filter,
                             vector<PhysicsBodyHandle>& outListBody ) const override;

        // --- 2D 에 없는 선택 기능(`supportsVehicle` · `supportsSoftBody` · `supportsBuoyancy` 가 거짓) — 거절 결과만 낸다 ----------
        static_assert( supportsVehicle() == false && supportsSoftBody() == false && supportsBuoyancy() == false, "2D 차원이 선택 기능을 갖게 되면 아래 거절을 실제 구현으로 바꾼다" );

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

    private:
        // 만드는 입구(`createWheeledVehicle` · `createSoftBody`)는 2D 에서 컴파일 오류라 아래 둘은 불리지 않는다.
        PhysicsVehicleHandle  createValidWheeledVehicle( PhysicsBodyHandle, const PhysicsWheeledVehicleDesc& ) override { return PhysicsVehicleHandle{}; }
        PhysicsSoftBodyHandle createValidSoftBody( const PhysicsSoftBodyDesc& ) override { return PhysicsSoftBodyHandle{}; }
        // 시뮬레이션 상태 입구도 2D 에서 컴파일 오류다(`supportsSimulationState`).
        bool saveValidSimulationState( vector<uint8>& ) const override { return false; }
        bool restoreValidSimulationState( span<const uint8>, const unordered_map<uint64, uint64>& ) override { return false; }

        // 공통 입구(`createBody` 등)가 서술자 검증을 마친 뒤에만 부른다.
        PhysicsShapeHandle     createValidShape( span<const PhysicsShapeDesc2D> listShape, const hashed_string& material ) override;
        PhysicsShapeHandle     createValidCompoundShape( span<const PhysicsShapeHandle> listChild ) override;
        PhysicsBodyHandle      createValidBody( const PhysicsBodyDesc2D& desc ) override;
        void                   createValidBodies( span<const PhysicsBodyDesc2D> listDesc, vector<PhysicsBodyHandle>& outListBody ) override;
        bool                   setValidBodyShape( PhysicsBodyHandle body, span<const PhysicsShapeDesc2D> listShape, const hashed_string& material, float32 mass ) override;
        PhysicsJointHandle     createValidJoint( const PhysicsJointDesc2D& desc ) override;
        PhysicsCharacterHandle createValidCharacter( const PhysicsCharacterDesc2D& desc ) override;
        bool                   setValidCharacterSize( PhysicsCharacterHandle character, float32 radius, float32 halfHeight ) override;

        using ShapeDescList = vector<PhysicsShapeDesc2D>;

        /** @brief 센서가 아닌 셰이프의 마스크에만 있는 비트입니다(`makeFilter`). 레이어 비트(0..31) 밖입니다. */
        static constexpr uint64 kSolidShapeBit = static_cast<uint64>( 1 ) << 63;

        struct BodyRecord
        {
            shared_ptr<const ShapeDescList> _pListShape;
            vector<b2ShapeId>               _listShapeID;
            vector<b2ChainId>               _listChainID;
            uint64                          _userData{ 0 };
            b2BodyId                        _bodyID{};
            PhysicsBodyType                 _type{ PhysicsBodyType::Dynamic };
            uint8                           _layer{ 0 };
            bool                            _bTrigger{ false };
            bool                            _bOverlapOnly{ false }; ///< 트리거가 아닌 센서다(`PhysicsBodyDesc::_bOverlapOnly`)
            bool                            _bEnabled{ SW_TRUE };

            /** @brief Box2D 센서 셰이프로 만드는지입니다(트리거이거나 겹침 전용). */
            bool isSensor() const { return _bTrigger || _bOverlapOnly; }
        };

        struct JointRecord
        {
            b2JointId         _jointID{};
            PhysicsBodyHandle _bodyA{};
            PhysicsBodyHandle _bodyB{};
            PhysicsJointType  _type{ PhysicsJointType::Fixed };
        };

        struct CharacterRecord
        {
            PhysicsCharacterDesc2D  _desc{};
            PhysicsCharacterState2D _state{};
            PhysicsBodyHandle       _innerBody{}; ///< 속 바디의 핸들이다(없으면 무효). 사용자 값은 캐릭터의 것이다.
        };

        struct ShapeRecord
        {
            shared_ptr<const ShapeDescList> _pListShape;
            hashed_string                   _material{};
        };

        /** @brief Box2D 셰이프 하나의 주인 바디와 재질 이름입니다(접촉 사건이 표면 종류를 싣는다). */
        struct ShapeOwner
        {
            PhysicsBodyHandle _body{};
            hashed_string     _material{};
        };

        /** @brief 셰이프 하나를 바디에 붙입니다. 셰이프 id(체인이면 선분들)를 기록에 더합니다. */
        [[nodiscard]] bool attachShape( BodyRecord& record, const PhysicsShapeDesc2D& shape, const hashed_string& defaultMaterial, PhysicsBodyHandle handle );
        /** @brief 체인 셰이프(점 4 개 이상)를 바디에 붙이고 선분들을 기록에 더합니다. */
        [[nodiscard]] bool attachChain( BodyRecord& record, const PhysicsShapeDesc2D& shape, const PhysicsMaterialDef& material, PhysicsBodyHandle handle );
        /** @brief 재질 이름을 풉니다. 이름을 적지 않았으면 설정의 `_defaultMaterial` 이고, 적은 이름이 설정에 없으면 오류를 남기고 nullptr 입니다(다른 재질로 만들지 않는다). */
        [[nodiscard]] const PhysicsMaterialDef* resolveMaterial( const hashed_string& name, const hashed_string& fallback ) const;
        /** @brief 재질 이름의 설정 테이블 번호를 반환합니다(셰이프의 `userMaterialId` 이며, 질의가 이름으로 되돌립니다). 없으면 비어 있습니다(첫 재질로 바꾸지 않는다 — 부르는 쪽이 오류로 멈춘다). */
        [[nodiscard]] optional<int32> findMaterialIndex( const hashed_string& name ) const;
        /** @brief 설정 테이블 번호의 재질 이름을 반환합니다. 범위 밖이면 빈 이름입니다. */
        hashed_string findMaterialName( int32 materialIndex ) const;
        /**
         * @brief 셰이프 필터입니다. 센서가 아닌 셰이프는 마스크에 막는 셰이프 비트(`kSolidShapeBit`)를 더합니다.
         * @details 무버 캐스트(`b2World_CastMover`)는 센서를 거르지 않는다 — 무버 질의의 카테고리를 그 비트 하나로 두어 센서(트리거 · 겹침 전용 콜라이더)에 걸리지 않게 한다.
         *          레이어 비트는 0..31 이라 그 비트를 카테고리로 가진 셰이프가 없으므로 셰이프끼리의 충돌은 바뀌지 않는다.
         */
        b2Filter makeFilter( uint8 layer, bool bSensor ) const;
        /**
         * @brief Box2D 사용자 거름(`b2World_SetCustomFilterCallback`)입니다 — 두 막는 셰이프의 응답이 겹침(Overlap)이면 접촉을 만들지 않는다(밀어내지 않는다).
         * @details 마스크는 겹침 쌍도 남긴다 — 센서(트리거)가 그 상대를 봐야 하므로 마스크에서 빼지 않는다. Box2D 는 막는 셰이프끼리 겹침 이벤트를 내지 못한다(센서만 낸다):
         *          2D 에서 겹침 이벤트를 받으려면 한쪽이 트리거여야 한다(유니티 2D 와 같다).
         */
        static bool       filterShapePair( b2ShapeId shapeA, b2ShapeId shapeB, void* pContext );
        void              applyFilter( const BodyRecord& record );
        const BodyRecord* findBody( PhysicsBodyHandle body ) const;
        BodyRecord*       findBody( PhysicsBodyHandle body );
        /** @brief 켜진 바디 하나의 셰이프를 지금 자세로 선으로 냅니다(`drawDebug` 와 `drawBodyDebug` 가 나눠 쓴다). */
        void              drawBodyRecord( const BodyRecord& record, IPhysicsDebugRenderer& renderer ) const;
        PhysicsBodyHandle findHandleOfShape( b2ShapeId shapeID ) const;
        /** @brief 셰이프 @p shapeID 의 바디와 재질입니다(맵 조회 한 번). 모르는 셰이프면 nullptr 입니다. */
        const ShapeOwner* findShapeOwner( b2ShapeId shapeID ) const;
        /** @brief 이번 스텝의 고체 시작 · 유지 사건에 두 바디의 상대 속도(접점 · 중심)를 채웁니다. */
        void fillContactVelocity();
        /** @brief 쌍 예외 필터 관절 테이블에서 @p body 가 포함된 것을 지웁니다(바디를 지우면 Box2D 가 관절도 지웁니다). */
        void removePairJoints( PhysicsBodyHandle body );
        /** @brief 스텝이 낸 Box2D 이벤트를 추적기에 넣고 충격량을 채웁니다. */
        void flushEvents();
        /** @brief 두 바디 사이 접촉이 이번 스텝에 받은 법선 충격량입니다(마지막 서브 스텝 × 서브 스텝 수). */
        float32 computePairImpulse( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB ) const;
        /** @brief 속 바디의 셰이프입니다 — 발(바디 원점) 위에 선 캡슐. */
        static PhysicsShapeDesc2D makeInnerShape( const PhysicsCharacterDesc2D& desc );
        /** @brief 무버 캡슐(월드)입니다. */
        b2Capsule makeMoverCapsule( const CharacterRecord& record, const float2& position ) const;

    private:
        PhysicsSettings                           _settings;
        CollisionLayers                           _layers;
        unique_ptr<Box2DWorkerPool>               _pWorkerPool; ///< `_workerCount2D` 가 2 이상일 때만 있다. 월드보다 늦게 사라진다(소멸자가 월드를 먼저 지운다).
        b2WorldId                                 _worldID;
        b2BodyId                                  _groundBodyID; ///< 월드에 붙는 관절의 상대(정적, 원점)
        SlotHandleTable<BodyRecord>               _bodies;
        SlotHandleTable<JointRecord>              _joints;
        SlotHandleTable<CharacterRecord>          _characters;
        SlotHandleTable<ShapeRecord>              _shapes;
        unordered_map<uint64, ShapeOwner>         _mapShapeToBody;     ///< 셰이프 id(인덱스 | 세대 << 32)에서 바디 · 재질로 가는 맵이다. 지워진 셰이프의 끝 이벤트도 찾는다.
        map<pair<uint64, uint64>, b2JointId>      _mapPairToJoint;     ///< 충돌을 끈 바디 쌍(작은 핸들 먼저)에서 필터 관절로 가는 맵이다.
        mutable vector<b2ContactData>             _listContactScratch; ///< 충격량을 읽을 때 쓰는 버퍼다(할당을 재사용한다).
        PhysicsContactTracker<PhysicsDimension2D> _contactTracker;
        vector<PhysicsContactEvent2D>             _listContactEvent;
        vector<PhysicsBodyHandle>                 _listMovedBody; ///< 마지막 스텝에 풀린 바디(이동 이벤트, `getMovedBodies`, 핸들 순)
    };
} // namespace sw
