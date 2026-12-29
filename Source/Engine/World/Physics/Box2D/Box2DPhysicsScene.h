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
#include "Core/Container/SlotHandleTable.h"
#include "Core/Container/map.h"
#include "Core/Container/span.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/World/Physics/Collision/PhysicsContactTracker.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsSettings.h"

#include <box2d/box2d.h>

namespace sw
{
    class Box2DWorkerPool;
    class ThreadCreationKey;

    /** @class Box2DPhysicsScene @brief Box2D 로 도는 2D 물리 씬입니다. 파일 머리말 참고. */
    class Box2DPhysicsScene final : public IPhysicsScene2D
    {
    public:
        /** @brief @p threadKey 는 워커(`_workerCount2D` 가 2 이상)를 띄울 때 쓴다 — `PhysicsBackend::createScene2D` 만 만든다. */
        Box2DPhysicsScene( PhysicsSettings settings, const ThreadCreationKey& threadKey );
        ~Box2DPhysicsScene() override;

        Box2DPhysicsScene( const Box2DPhysicsScene& )            = delete;
        Box2DPhysicsScene& operator=( const Box2DPhysicsScene& ) = delete;

        void                                 step( float32 fixedDeltaTime ) override;
        void                                 beginPartialStep( const IPhysicsStepFilter& filter ) override;
        void                                 endPartialStep() override;
        const vector<PhysicsContactEvent2D>& getContactEvents() const override { return _listContactEvent; }
        void                                 setContactStayListener( uint64 userData, bool bListen ) override { _contactTracker.setStayListener( userData, bListen ); }
        float2                               getGravity() const override;
        void                                 setLayerCollision( const CollisionLayers& layers ) override;
        const CollisionLayers&               getLayerCollision() const override { return _layers; }
        void                                 drawDebug( IPhysicsDebugRenderer& renderer ) const override;

        void destroyShape( PhysicsShapeHandle shape ) override;

        void   destroyBody( PhysicsBodyHandle body ) override;
        void   destroyBodies( span<const PhysicsBodyHandle> listBody ) override;
        uint32 getBodyCount() const override;
        void   setBodyEnabled( PhysicsBodyHandle body, bool bEnabled ) override;

        const vector<PhysicsBodyHandle>& getMovedBodies() const override { return _listMovedBody; }
        bool                             tryGetBodyTransform( PhysicsBodyHandle body, float2& outPosition, float32& outRotation ) const override;
        void                             readBodyStates( span<const PhysicsBodyHandle> listBody, span<PhysicsBodyState2D> outListState ) const override;
        void                             setBodyTransform( PhysicsBodyHandle body, const float2& position, const float32& rotation ) override;
        void                             applyWorldOffset( const float2& delta ) override;
        void                             moveKinematic( PhysicsBodyHandle body, const float2& targetPosition, const float32& targetRotation, float32 deltaTime ) override;

        float2  getLinearVelocity( PhysicsBodyHandle body ) const override;
        void    setLinearVelocity( PhysicsBodyHandle body, const float2& velocity ) override;
        float32 getAngularVelocity( PhysicsBodyHandle body ) const override;
        void    setAngularVelocity( PhysicsBodyHandle body, const float32& velocity ) override;
        void    setBodySurfaceVelocity( PhysicsBodyHandle body, const float2& velocity ) override;
        void    addForce( PhysicsBodyHandle body, const float2& force ) override;
        void    addImpulse( PhysicsBodyHandle body, const float2& impulse ) override;
        void    addImpulseAtPoint( PhysicsBodyHandle body, const float2& impulse, const float2& point ) override;
        void    addTorque( PhysicsBodyHandle body, const float32& torque ) override;

        void    setBodyType( PhysicsBodyHandle body, PhysicsBodyType type ) override;
        void    setGravityFactor( PhysicsBodyHandle body, float32 factor ) override;
        float32 getBodyMass( PhysicsBodyHandle body ) const override;
        bool    isBodySleeping( PhysicsBodyHandle body ) const override;
        void    wakeBody( PhysicsBodyHandle body ) override;
        void    setPairCollisionEnabled( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB, bool bCollide ) override;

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

    private:
        // 공통 입구(`createBody` 등)가 서술자 검증을 마친 뒤에만 부른다.
        PhysicsShapeHandle     createShapeImpl( span<const PhysicsShapeDesc2D> listShape, const hashed_string& material ) override;
        PhysicsShapeHandle     createCompoundShapeImpl( span<const PhysicsShapeHandle> listChild ) override;
        PhysicsBodyHandle      createBodyImpl( const PhysicsBodyDesc2D& desc ) override;
        void                   createBodiesImpl( span<const PhysicsBodyDesc2D> listDesc, vector<PhysicsBodyHandle>& outListBody ) override;
        bool                   setBodyShapeImpl( PhysicsBodyHandle body, span<const PhysicsShapeDesc2D> listShape, const hashed_string& material, float32 mass ) override;
        PhysicsJointHandle     createJointImpl( const PhysicsJointDesc2D& desc ) override;
        PhysicsCharacterHandle createCharacterImpl( const PhysicsCharacterDesc2D& desc ) override;
        bool                   setCharacterSizeImpl( PhysicsCharacterHandle character, float32 radius, float32 halfHeight ) override;

        using ShapeDescList = vector<PhysicsShapeDesc2D>;

        /** @brief 센서가 아닌 셰이프의 마스크에만 있는 비트입니다(`makeFilter`). 레이어 비트(0..31) 밖입니다. */
        static constexpr uint64 kSolidShapeBit = static_cast<uint64>( 1 ) << 63;

        struct BodyRecord : PhysicsBodyRecord<PhysicsDimension2D>
        {
            vector<b2ShapeId> _listShapeID;
            vector<b2ChainId> _listChainID;
            b2BodyId          _bodyID{};
            float32           _mass{ 0.0f };          ///< 지정한 질량(kg)이다. 0 이면 셰이프로 센 값. Box2D 는 종류를 바꾸면 셰이프로 다시 세므로 기록해 둔다.
            bool              _bOverlapOnly{ false }; ///< 트리거가 아닌 센서다(`PhysicsBodyDesc::_bOverlapOnly`)

            /** @brief Box2D 센서 셰이프로 만드는지입니다(트리거이거나 겹침 전용). */
            bool isSensor() const { return _bTrigger || _bOverlapOnly; }
        };

        struct JointRecord
        {
            b2JointId         _jointID{};
            PhysicsBodyHandle _bodyA{};
            PhysicsBodyHandle _bodyB{};
            b2Vec2            _wheelA{}; ///< Pulley 의 A 쪽 바퀴 점이다(지면 바디의 지역 자리 — 원점을 옮기면 지면 바디와 함께 간다). 아래 셋과 함께 짐이 둘인 도르래만 쓴다.
            b2Vec2            _wheelB{};
            float32           _minRopeLength{ 0.0f };
            float32           _maxRopeLength{ 0.0f };
            PhysicsJointType  _type{ PhysicsJointType::Fixed };

            /** @brief 짐이 둘인 도르래입니다(제약을 `applyPulleyForces` 가 푼다). 짐이 하나면 바퀴 점까지의 거리 관절이라 Box2D 가 푼다. */
            bool isTwoLoadPulley() const { return _type == PhysicsJointType::Pulley && _bodyB.isValid(); }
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

        /** @brief 일부만 흐르는 걸음에서 세운 바디 하나의 걸음 앞 상태입니다. */
        struct FrozenBody
        {
            b2BodyId    _bodyID{};
            b2Transform _transform{};
            b2MassData  _massData{};
            b2Vec2      _linearVelocity{};
            float32     _angularVelocity{ 0.0f };
            float32     _gravityScale{ 1.0f };
            bool        _bAwake{ false };
        };
        /** @brief 도르래 로프의 한쪽입니다 — 짐에 묶인 점, 바퀴에서 그 점으로 가는 방향(길이의 기울기), 길이. */
        struct RopeSide
        {
            b2Vec2  _anchor{};
            b2Vec2  _direction{};
            float32 _length{ 0.0f };
        };
        /** @brief 짐이 둘인 도르래 @p record 의 A · B 쪽 로프를 지금 자세에서 셉니다. */
        void computeRopeSides( const JointRecord& record, RopeSide& outSideA, RopeSide& outSideB ) const;
        /** @brief 짐이 둘인 도르래 @p record 의 두 로프의 합입니다. */
        float32 computeRopeLength( const JointRecord& record ) const;
        /**
         * @brief 짐이 둘인 도르래마다 두 로프의 합을 한계 안에 두는 장력을 이번 스텝의 힘으로 겁니다. `b2World_Step` 바로 앞에서 부른다.
         * @details Box2D 3.2 에는 도르래 관절이 없다(2.x 의 `b2PulleyJoint` 는 3.0 에서 빠졌다). 스텝 끝의 속도(중력 · 감쇠 포함)를 내다보고 순차 충격량으로 풀어,
         *          충격량이 아니라 힘으로 건다 — 서브 스텝마다 중력과 함께 적분돼 매달린 짐이 스텝 안에서 출렁이지 않는다.
         * @see https://github.com/erincatto/box2d/blob/v3.2.0/src/solver.c (`b2IntegrateVelocitiesTask` — 힘은 서브 스텝마다 h 만큼 더한다)
         */
        void applyPulleyForces( float32 fixedDeltaTime );
        /** @brief 일부만 흐르는 걸음에서 두 바디의 유지가 나는가입니다. 온전한 걸음이면 늘 참입니다. */
        bool isContactStepped( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB ) const;
        /** @brief 셰이프 하나를 바디에 붙입니다. 셰이프 id(체인이면 선분들)를 기록에 더합니다. */
        [[nodiscard]] bool attachShape( BodyRecord& record, const PhysicsShapeDesc2D& shape, const hashed_string& defaultMaterial, PhysicsBodyHandle handle );
        /** @brief 체인 셰이프(점 4 개 이상)를 바디에 붙이고 선분들을 기록에 더합니다. */
        [[nodiscard]] bool attachChain( BodyRecord& record, const PhysicsShapeDesc2D& shape, const PhysicsMaterialDef& material, PhysicsBodyHandle handle );
        /** @brief 레이 · 셰이프 캐스트 · 겹침 질의의 필터입니다. 막는 셰이프 비트는 무버 전용이라 카테고리에서 빼 셰이프 마스크가 레이어 행렬만으로 거르게 합니다. */
        static b2QueryFilter makeQueryFilter( const PhysicsQueryFilter& filter );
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
        static bool                    filterShapePair( b2ShapeId shapeA, b2ShapeId shapeB, void* pContext );
        void                           applyFilter( const BodyRecord& record );
        const BodyRecord*              findBody( PhysicsBodyHandle body ) const override;
        BodyRecord*                    findBody( PhysicsBodyHandle body );
        const PhysicsCharacterState2D* findCharacterState( PhysicsCharacterHandle character ) const override;
        PhysicsBodyHandle              findHandleOfShape( b2ShapeId shapeID ) const;
        /** @brief 셰이프 @p shapeID 의 바디와 재질입니다(맵 조회 한 번). 모르는 셰이프면 nullptr 입니다. */
        const ShapeOwner* findShapeOwner( b2ShapeId shapeID ) const;
        /** @brief 이번 스텝의 고체 시작 · 유지 사건에 두 바디의 상대 속도(접점 · 중심)를 채웁니다. */
        void fillContactVelocity();
        /** @brief 쌍 예외 필터 관절 테이블에서 @p uniqueBody(`PhysicsBodyHandle::packed`)의 바디가 포함된 것을 지웁니다(바디를 지우면 Box2D 가 관절도 지웁니다). 한 번 훑는다. */
        void removePairJoints( const unordered_set<uint64>& uniqueBody );
        /** @brief 스텝이 낸 Box2D 이벤트를 추적기에 넣고 충격량을 채웁니다. */
        void flushEvents();
        /** @brief 두 바디 사이 접촉이 이번 스텝에 받은 법선 충격량입니다(마지막 서브 스텝 × 서브 스텝 수). */
        float32 computePairImpulse( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB ) const;
        /** @brief 캐릭터의 셰이프입니다 — 발(바디 원점) 위에 선 캡슐. 속 바디와 디버그 선이 함께 씁니다. */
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
        map<PhysicsBodyPairKey, b2JointId>        _mapPairToJoint;     ///< 충돌을 끈 바디 쌍에서 필터 관절로 가는 맵이다.
        mutable vector<b2ContactData>             _listContactScratch; ///< 충격량을 읽을 때 쓰는 버퍼다(할당을 재사용한다).
        PhysicsContactTracker<PhysicsDimension2D> _contactTracker;
        vector<PhysicsContactEvent2D>             _listContactEvent;
        vector<PhysicsBodyHandle>                 _listMovedBody;            ///< 마지막 스텝에 풀린 바디(이동 이벤트, `getMovedBodies`, 핸들 순)
        unordered_set<uint64>                     _uniqueDestroyScratch;     ///< `destroyBodies` 가 지울 바디를 모으는 집합(용량을 다시 쓴다)
        vector<PhysicsBodyHandle>                 _listDestroyedScratch;     ///< `destroyBodies` 가 실제로 꺼낸 바디(용량을 다시 쓴다)
        vector<BodyRecord>                        _listDestroyRecordScratch; ///< `destroyBodies` 가 꺼낸 기록 — 끝에서 비운다
        vector<FrozenBody>                        _listFrozenBody;           ///< 일부만 흐르는 걸음에서 세운 바디(`endPartialStep` 이 비운다)
        const IPhysicsStepFilter*                 _pStepFilter{ nullptr };   ///< 일부만 흐르는 걸음 중이면 그 거름, 아니면 nullptr
    };
} // namespace sw
