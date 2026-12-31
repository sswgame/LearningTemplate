/**
 * @file Box2DPhysicsScene.cpp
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
#include "pch.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/SlotHandleTable.h"
#include "Core/Container/map.h"
#include "Core/Container/span.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/World/Physics/Box2D/Box2DWorkerPool.h"
#include "Engine/World/Physics/Collision/PhysicsContactTracker.h"
#include "Engine/World/Physics/IPhysicsDebugRenderer.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsBodyType.h"
#include "Engine/World/Physics/PhysicsSettings.h"

#include <box2d/box2d.h>

namespace sw
{
    /** @brief 변환 도우미입니다. */
    struct Box2DUtil
    {
        static b2Vec2 toBox2D( const float2& value ) { return b2Vec2{ value._x, value._y }; }
        static float2 toEngine( b2Vec2 value ) { return float2{ value.x, value.y }; }

        /**
         * @brief 바디의 칸 번호 + 1 을 Box2D 사용자 데이터(포인터 크기 값)에 싣습니다. 0(null)은 엔진 바디가 없는 Box2D 바디(바닥)입니다.
         * @details 핸들 전체(세대 << 32 | 칸)는 32 비트 대상(웹 · armv7)의 포인터에 들어가지 않아 세대를 싣지 않는다. 읽는 쪽은 `findHandleOfUserData` 가 `_bodies` 의 지금 세대로 되찾는다.
         *          Box2D 바디는 엔진 칸을 비울 때 함께 지우므로(`destroyBodies`) 칸 번호가 가리키는 칸은 늘 그 바디의 것이다.
         */
        static void* toUserData( PhysicsBodyHandle body ) { return reinterpret_cast<void*>( static_cast<uintptr_t>( body.getSlot().index() ) + 1u ); }

        /** @brief 셰이프 id 를 테이블의 키로 묶습니다(인덱스 | 세대 << 32). 같은 월드 안에서만 씁니다. */
        static uint64 makeShapeKey( b2ShapeId shapeID )
        {
            return static_cast<uint64>( static_cast<uint32>( shapeID.index1 ) ) | ( static_cast<uint64>( shapeID.generation ) << 32 );
        }
    };

    namespace
    {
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
            PhysicsCharacterState2D moveCharacter( PhysicsCharacterHandle character, const float2& velocity, float32 deltaTime, CharacterMotionPass pass ) override;
            void                    moveCharacters( span<const PhysicsCharacterMove2D> listMove, float32 deltaTime ) override;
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
             * @brief 정적 바디 @p bodyID 에 닿아 있거나 경계가 겹치는 바디를 깨웁니다 — Box2D 는 정적 바디를 옮기거나 셰이프를 바꿔도 자는 바디를 깨우지 않는다.
             *        바꾸기 앞(받침을 잃는 바디) · 뒤(묻히는 바디)에 한 번씩 부른다(3D `setBodyTransform` 과 같다).
             */
            void wakeAroundStaticBody( b2BodyId bodyID ) const;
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

        struct Box2DPhysicsSceneInternal
        {
            static constexpr float4 kCharacterShapeColor = float4{ 0.9f, 0.4f, 1.0f, 1.0f };

            static void* allocate( size_t size, int32 alignment ) { return Memory::allocateAligned( size, static_cast<size_t>( alignment ) ); }
            static void  free( void* pBlock, size_t /*size*/ ) { Memory::free( pBlock ); }

            /** @brief 동적 바디의 질량을 @p mass 로 맞춥니다(관성은 같은 비로). 셰이프로 센 질량을 그대로 두려면 0 이하를 넘긴다. */
            static void overrideMass( b2BodyId bodyID, PhysicsBodyType type, float32 mass )
            {
                if ( mass <= 0.0f || type != PhysicsBodyType::Dynamic )
                    return;
                b2MassData    massData = b2Body_GetMassData( bodyID );
                const float32 scale    = massData.mass > 0.0f ? mass / massData.mass : 1.0f;
                massData.rotationalInertia *= scale;
                massData.mass = mass;
                b2Body_SetMassData( bodyID, massData );
            }

            static constexpr auto kArrBodyType = EnumArray<PhysicsBodyType, b2BodyType>::makeKeyed( {
                {   PhysicsBodyType::Static,    b2_staticBody},
                {PhysicsBodyType::Kinematic, b2_kinematicBody},
                {  PhysicsBodyType::Dynamic,   b2_dynamicBody},
            } );

            static b2BodyType toBodyType( PhysicsBodyType type ) { return kArrBodyType[type]; }

            /** @brief 위치 모터(관절 스프링)의 세기입니다. 목표에 1/5 초 안팎으로 붙습니다. */
            static constexpr float32 kPositionMotorHertz        = 5.0f;
            static constexpr float32 kPositionMotorDampingRatio = 0.7f;
            /** @brief 거리 관절의 길이 하한(m)입니다 — Box2D 는 0 이하를 거절한다. 힘을 내지 않는 도르래의 묶음 관절도 이 검사를 지난다. */
            static constexpr float32 kMinJointLength = 0.005f;
            /** @brief 한 스텝에 되돌리는 로프 오차의 몫입니다. 짐 위에 얹힌 바디의 무게는 이 몫으로 버틴다 — 같은 무게를 얹으면 60 Hz 에서 약 5 mm 늘어난다. */
            static constexpr float32 kRopeCorrection = 0.5f;
            /** @brief 도르래 장력의 반복 수입니다. 도르래 둘이 한 짐을 나눠 들 때만 두 번째부터가 뜻이 있다. */
            static constexpr uint32 kRopeIterationCount = 8;

            /** @brief 도르래에 매달린 바디 하나의 스텝 끝 예상 속도와 역질량입니다. */
            struct RopeLoad
            {
                b2BodyId _bodyID{};
                b2Vec2   _center{};
                b2Vec2   _linearVelocity{};
                float32  _angularVelocity{ 0.0f };
                float32  _inverseMass{ 0.0f };
                float32  _inverseInertia{ 0.0f };

                void applyImpulse( const b2Vec2& impulse, const b2Vec2& point )
                {
                    _linearVelocity = b2MulAdd( _linearVelocity, _inverseMass, impulse );
                    _angularVelocity += _inverseInertia * b2Cross( b2Sub( point, _center ), impulse );
                }
                b2Vec2 computePointVelocity( const b2Vec2& point ) const { return b2Add( _linearVelocity, b2CrossSV( _angularVelocity, b2Sub( point, _center ) ) ); }
                /** @brief @p point 를 @p direction 으로 미는 단위 충격량이 그 점을 그 방향으로 얼마나 빠르게 하는지입니다. */
                float32 computeResponse( const b2Vec2& point, const b2Vec2& direction ) const
                {
                    const float32 lever = b2Cross( b2Sub( point, _center ), direction );
                    return _inverseMass * b2Dot( direction, direction ) + _inverseInertia * lever * lever;
                }
            };

            /** @brief @p bodyID 의 칸을 찾고, 없으면 지금 상태와 이번 스텝의 중력 · 감쇠로 채워 더합니다. 칸 번호를 돌려준다. */
            static size_t getOrCreateRopeLoad( vector<RopeLoad>& listLoad, b2BodyId bodyID, const b2Vec2& gravity, float32 deltaTime )
            {
                for ( size_t index = 0; index < listLoad.size(); ++index )
                {
                    if ( B2_ID_EQUALS( listLoad[index]._bodyID, bodyID ) )
                        return index;
                }
                RopeLoad load;
                load._bodyID           = bodyID;
                load._center           = b2Body_GetWorldCenter( bodyID );
                load._linearVelocity   = b2Body_GetLinearVelocity( bodyID );
                load._angularVelocity  = b2Body_GetAngularVelocity( bodyID );
                const float32 mass     = b2Body_GetMass( bodyID );
                const float32 inertia  = b2Body_GetRotationalInertia( bodyID );
                const bool    bDynamic = b2Body_GetType( bodyID ) == b2_dynamicBody && mass > 0.0f; // 일부만 흐르는 걸음에 세운 바디는 질량이 0 이다
                if ( bDynamic )
                {
                    load._inverseMass    = 1.0f / mass;
                    load._inverseInertia = inertia > 0.0f && b2Body_GetMotionLocks( bodyID ).angularZ == false ? 1.0f / inertia : 0.0f;
                    load._linearVelocity = b2MulSV( 1.0f / ( 1.0f + deltaTime * b2Body_GetLinearDamping( bodyID ) ), load._linearVelocity );
                    load._linearVelocity = b2MulAdd( load._linearVelocity, deltaTime * b2Body_GetGravityScale( bodyID ), gravity );
                    load._angularVelocity /= 1.0f + deltaTime * b2Body_GetAngularDamping( bodyID );
                }
                listLoad.push_back( load );
                return listLoad.size() - 1;
            }
            /** @brief 무버 반복 수와 "더 움직이지 않는다" 로 볼 거리입니다(Box2D 무버 예제의 값). */
            static constexpr int32   kMoverIterationCount = 5;
            static constexpr float32 kMoverTolerance      = 0.01f;
            static constexpr int32   kMaxMoverPlaneCount  = 16;
            /** @brief 디딤면을 찾으려고 캡슐을 내려 보는 거리입니다. */
            static constexpr float32 kGroundProbeDistance = 0.05f;

            /** @brief 질의 하나의 필터와 가장 가까운 결과입니다(콜백 컨텍스트). */
            struct CastContext
            {
                const Box2DPhysicsScene*  _pScene{ nullptr };
                const PhysicsQueryFilter* _pFilter{ nullptr };
                b2ShapeId                 _shapeID{};
                b2Vec2                    _point{};
                b2Vec2                    _normal{};
                float32                   _fraction{ 1.0f };
                bool                      _bHit{ false };
            };

            /** @brief 닿는 것을 모두 모으는 질의의 콜백 컨텍스트입니다. 결과를 출력 끝에 바로 붙입니다. */
            struct CastAllContext
            {
                const Box2DPhysicsScene*          _pScene{ nullptr };
                const PhysicsQueryFilter*         _pFilter{ nullptr };
                const vector<PhysicsMaterialDef>* _pListMaterial{ nullptr }; ///< 레이 캐스트만 준다(재질 이름을 채운다)
                vector<PhysicsCastHit2D>*         _pListHit{ nullptr };
                float32                           _maxDistance{ 0.0f };
            };

            struct OverlapContext
            {
                const Box2DPhysicsScene*   _pScene{ nullptr };
                const PhysicsQueryFilter*  _pFilter{ nullptr };
                vector<PhysicsBodyHandle>* _pListBody{ nullptr };
            };

            struct MoverContext
            {
                b2CollisionPlane* _pPlane{ nullptr };
                b2ShapeId*        _pShape{ nullptr }; ///< `_pPlane` 과 같은 순서로, 면을 만든 셰이프다(딛고 선 바디를 찾는 데 쓴다).
                int32             _planeCount{ 0 };
            };

            static bool canAcceptShape( const Box2DPhysicsScene& scene, b2ShapeId shapeID, const PhysicsQueryFilter& filter )
            {
                // 센서 여부가 아니라 바디의 뜻(트리거)으로 거른다 — 겹침 전용 센서(막는 2D 콜라이더, `_bOverlapOnly`)는 막는 것으로 보인다.
                const PhysicsBodyHandle body = scene.findHandleOfUserData( b2Body_GetUserData( b2Shape_GetBody( shapeID ) ) );
                if ( filter._bIncludeTriggers == false && scene.isBodyTrigger( body ) )
                    return false;
                if ( body == filter._ignoreBody )
                    return false;
                return filter._ignoreUserData == 0 || scene.getBodyUserData( body ) != filter._ignoreUserData;
            }

            static float32 castResult( b2ShapeId shapeID, b2Vec2 point, b2Vec2 normal, float32 fraction, void* pContext )
            {
                CastContext& context = *static_cast<CastContext*>( pContext );
                if ( canAcceptShape( *context._pScene, shapeID, *context._pFilter ) == false )
                    return -1.0f; // 이 셰이프는 없는 것으로 친다
                context._shapeID  = shapeID;
                context._point    = point;
                context._normal   = normal;
                context._fraction = fraction;
                context._bHit     = true;
                return fraction; // 더 가까운 것만 찾는다
            }

            /** @brief 캐스트 결과 하나를 채웁니다. 재질 이름은 @p pListMaterial 을 준 레이 캐스트만 채웁니다(번호가 표 밖이면 빈 이름). */
            static void fillHit( const Box2DPhysicsScene& scene, b2ShapeId shapeID, b2Vec2 point, b2Vec2 normal, float32 fraction, float32 maxDistance,
                                 const vector<PhysicsMaterialDef>* pListMaterial, PhysicsCastHit2D& outHit )
            {
                outHit           = PhysicsCastHit2D{}; // 호출자가 다시 쓰는 결과에 옛 재질 이름이 남지 않게
                outHit._body     = scene.findHandleOfUserData( b2Body_GetUserData( b2Shape_GetBody( shapeID ) ) );
                outHit._userData = scene.getBodyUserData( outHit._body );
                outHit._point    = Box2DUtil::toEngine( point );
                outHit._normal   = Box2DUtil::toEngine( normal );
                outHit._fraction = fraction;
                outHit._distance = fraction * maxDistance;
                if ( pListMaterial == nullptr )
                    return;
                const uint64 materialIndex = b2Shape_GetUserMaterial( shapeID );
                if ( materialIndex < pListMaterial->size() )
                    outHit._material = ( *pListMaterial )[static_cast<size_t>( materialIndex )]._name;
            }

            static float32 castAllResult( b2ShapeId shapeID, b2Vec2 point, b2Vec2 normal, float32 fraction, void* pContext )
            {
                CastAllContext& context = *static_cast<CastAllContext*>( pContext );
                if ( canAcceptShape( *context._pScene, shapeID, *context._pFilter ) == false )
                    return -1.0f; // 이 셰이프는 없는 것으로 친다
                PhysicsCastHit2D hit;
                fillHit( *context._pScene, shapeID, point, normal, fraction, context._maxDistance, context._pListMaterial, hit );
                context._pListHit->push_back( hit );
                return 1.0f; // 광선을 줄이지 않고 계속 찾는다
            }

            /** @brief 엔진 점들에 @p transform 을 곱해 Box2D 점으로 바꿉니다. */
            static vector<b2Vec2> toBox2DPoints( const vector<float2>& listPoint, const b2Transform& transform )
            {
                vector<b2Vec2> listOut;
                listOut.reserve( listPoint.size() );
                for ( const float2& point : listPoint )
                {
                    listOut.push_back( b2TransformPoint( transform, Box2DUtil::toBox2D( point ) ) );
                }
                return listOut;
            }

            static bool overlapResult( b2ShapeId shapeID, void* pContext )
            {
                OverlapContext& context = *static_cast<OverlapContext*>( pContext );
                if ( canAcceptShape( *context._pScene, shapeID, *context._pFilter ) )
                    context._pListBody->push_back( context._pScene->findHandleOfUserData( b2Body_GetUserData( b2Shape_GetBody( shapeID ) ) ) );
                return true;
            }

            /** @brief 겹침 질의에 걸린 셰이프의 바디를 깨웁니다(정적 바디는 Box2D 가 무시한다). */
            static bool wakeOverlapped( b2ShapeId shapeID, [[maybe_unused]] void* pContext )
            {
                b2Body_SetAwake( b2Shape_GetBody( shapeID ), true );
                return true;
            }

            [[nodiscard]] static bool collectPlane( b2ShapeId shapeID, const b2PlaneResult* pPlane, void* pContext )
            {
                MoverContext& context    = *static_cast<MoverContext*>( pContext );
                const bool    bSkipPlane = pPlane->hit == false || b2Shape_IsSensor( shapeID ) || context._planeCount >= kMaxMoverPlaneCount;
                if ( bSkipPlane )
                    return true;
                context._pPlane[context._planeCount] = b2CollisionPlane{ pPlane->plane, FLT_MAX, 0.0f, true };
                context._pShape[context._planeCount] = shapeID;
                ++context._planeCount;
                return true;
            }

            /** @brief 셰이프 서술자를 질의 프록시(점 + 반지름, 월드)로 바꿉니다. 체인은 질의 셰이프가 될 수 없습니다. */
            static bool tryMakeProxy( const PhysicsShapeDesc2D& shape, const float2& position, float32 rotation, b2ShapeProxy& outProxy )
            {
                const b2Transform body{ Box2DUtil::toBox2D( position ), b2MakeRot( rotation ) };
                const b2Transform local{ Box2DUtil::toBox2D( shape._localPosition ), b2MakeRot( shape._localAngle.radians() ) };
                const b2Transform world = b2MulTransforms( body, local );
                switch ( shape._type )
                {
                    case PhysicsShapeType2D::Box:
                    {
                        const b2Vec2 arrPoint[4] = {
                            b2Vec2{-shape._halfExtents._x, -shape._halfExtents._y},
                            b2Vec2{ shape._halfExtents._x, -shape._halfExtents._y},
                            b2Vec2{ shape._halfExtents._x,  shape._halfExtents._y},
                            b2Vec2{-shape._halfExtents._x,  shape._halfExtents._y}
                        };
                        outProxy = b2MakeOffsetProxy( arrPoint, 4, 0.0f, world.p, world.q );
                        return true;
                    }
                    case PhysicsShapeType2D::Circle:
                    {
                        const b2Vec2 center{ 0.0f, 0.0f };
                        outProxy = b2MakeOffsetProxy( &center, 1, shape._radius, world.p, world.q );
                        return true;
                    }
                    case PhysicsShapeType2D::Capsule:
                    {
                        const b2Vec2 arrPoint[2] = {
                            b2Vec2{0.0f, -shape._halfHeight},
                            b2Vec2{0.0f,  shape._halfHeight}
                        };
                        outProxy = b2MakeOffsetProxy( arrPoint, 2, shape._radius, world.p, world.q );
                        return true;
                    }
                    case PhysicsShapeType2D::Polygon:
                    {
                        const vector<b2Vec2> listPoint = toBox2DPoints( shape._listPoint, b2Transform_identity );
                        static_assert( PhysicsShapeDesc2D::kMaxPolygonPointCount == B2_MAX_POLYGON_VERTICES, "polygon point limit follows Box2D" );
                        // 질의 셰이프는 `validateShapes` 를 지나지 않고, Box2D 는 넘는 점을 말없이 버린다.
                        const bool bBadCount = listPoint.empty() || PhysicsShapeDesc2D::kMaxPolygonPointCount < listPoint.size();
                        if ( bBadCount )
                            return false;
                        outProxy = b2MakeOffsetProxy( listPoint.data(), static_cast<int32>( listPoint.size() ), 0.0f, world.p, world.q );
                        return true;
                    }
                    case PhysicsShapeType2D::Chain:
                    {
                        return false;
                    }
                }
                return false;
            }

            /**
             * @brief 관절의 몸체 · 지역 프레임을 월드 앵커와 월드 회전 @p worldRotation 에서 채웁니다.
             * @details 만들 때 두 프레임의 월드 회전이 같으므로 관절 각 0 은 만든 순간의 상대 자세다.
             */
            static void setJointBase( b2JointDef& outBase, const PhysicsJointDesc2D& desc, b2BodyId bodyIDA, b2BodyId bodyIDB, b2Vec2 anchorA, b2Vec2 anchorB, b2Rot worldRotation )
            {
                outBase.bodyIdA          = bodyIDA;
                outBase.bodyIdB          = bodyIDB;
                outBase.localFrameA      = b2Transform{ b2Body_GetLocalPoint( bodyIDA, anchorA ), b2InvMulRot( b2Body_GetRotation( bodyIDA ), worldRotation ) };
                outBase.localFrameB      = b2Transform{ b2Body_GetLocalPoint( bodyIDB, anchorB ), b2InvMulRot( b2Body_GetRotation( bodyIDB ), worldRotation ) };
                outBase.collideConnected = desc._bCollideConnectedBodies;
            }

            /** @brief 도르래 로프의 최소 길이입니다. 한계를 끄면 0 이다(당기기만 한다 — Jolt 씬과 같다). */
            static float32 computeMinRopeLength( const PhysicsJointDesc2D& desc ) { return desc._bLimitsEnabled ? desc._minLimit : 0.0f; }

            /** @brief 도르래 로프의 최대 길이입니다. 한계를 끄면 지을 때 길이다. */
            static float32 computeMaxRopeLength( const PhysicsJointDesc2D& desc )
            {
                return desc._bLimitsEnabled ? desc._maxLimit : ( desc._anchor - desc._fixedPointA ).getLength() + ( desc._anchorB - desc._fixedPointB ).getLength();
            }

            /** @brief 관절 종류에 맞는 Box2D 관절을 만듭니다. 만들지 못하는 종류(Cone)면 널 관절입니다. */
            static b2JointId createJointOfType( b2WorldId worldID, const PhysicsJointDesc2D& desc, b2BodyId bodyIDA, b2BodyId bodyIDB, const b2Vec2& anchor )
            {
                b2JointId jointID = b2_nullJointId;
                switch ( desc._type )
                {
                    case PhysicsJointType::Fixed:
                    {
                        b2WeldJointDef jointDef = b2DefaultWeldJointDef();
                        setJointBase( jointDef.base, desc, bodyIDA, bodyIDB, anchor, anchor, b2Rot_identity );
                        jointID = b2CreateWeldJoint( worldID, &jointDef );
                        break;
                    }
                    case PhysicsJointType::Hinge:
                    {
                        b2RevoluteJointDef jointDef = b2DefaultRevoluteJointDef();
                        setJointBase( jointDef.base, desc, bodyIDA, bodyIDB, anchor, anchor, b2Rot_identity );
                        jointDef.enableLimit = desc._bLimitsEnabled;
                        // Box2D 는 한계를 끈 관절의 값도 단언한다 — 끈 한계는 기본값(0)을 넘긴다.
                        jointDef.lowerAngle = desc._bLimitsEnabled ? desc._minLimit : 0.0f;
                        jointDef.upperAngle = desc._bLimitsEnabled ? desc._maxLimit : 0.0f;
                        jointID             = b2CreateRevoluteJoint( worldID, &jointDef );
                        break;
                    }
                    case PhysicsJointType::Cone:
                    {
                        break; // createJoint 첫머리의 supportsJoint 가 이미 걸렀다
                    }
                    case PhysicsJointType::Pulley:
                    {
                        // 짐이 하나면(윈치) 바퀴 점까지의 최대 거리와 같은 식이라 거리 관절이 그대로 로프다. 짐이 둘이면 장력은 `applyPulleyForces` 가 걸고,
                        // 이 관절은 힘 없이(스프링 0 Hz · 한계 없음) 두 짐을 한 섬으로 묶고(함께 자고 깬다) 충돌 여부를 든다.
                        const bool         bSingleLoad = desc._bodyB.isValid() == false;
                        const b2Vec2       anchorB     = Box2DUtil::toBox2D( bSingleLoad ? desc._fixedPointA : desc._anchorB );
                        b2DistanceJointDef jointDef    = b2DefaultDistanceJointDef();
                        setJointBase( jointDef.base, desc, bodyIDA, bodyIDB, anchor, anchorB, b2Rot_identity );
                        jointDef.length       = b2MaxFloat( b2Distance( anchor, anchorB ), kMinJointLength );
                        jointDef.enableSpring = true;
                        jointDef.hertz        = 0.0f;
                        jointDef.enableLimit  = bSingleLoad;
                        if ( bSingleLoad )
                        {
                            jointDef.minLength = computeMinRopeLength( desc );
                            jointDef.maxLength = computeMaxRopeLength( desc );
                        }
                        jointID = b2CreateDistanceJoint( worldID, &jointDef );
                        break;
                    }
                    case PhysicsJointType::Distance:
                    {
                        const b2Vec2       anchorB  = Box2DUtil::toBox2D( desc._anchorB );
                        b2DistanceJointDef jointDef = b2DefaultDistanceJointDef();
                        setJointBase( jointDef.base, desc, bodyIDA, bodyIDB, anchor, anchorB, b2Rot_identity );
                        jointDef.length      = b2Distance( anchor, anchorB );
                        jointDef.enableLimit = desc._bLimitsEnabled;
                        jointDef.minLength   = desc._minLimit;
                        jointDef.maxLength   = desc._maxLimit;
                        if ( desc._bLimitsEnabled )
                        {
                            // 범위가 있으면 막대가 아니라 줄이다. 범위 안에서는 자유롭다.
                            jointDef.enableSpring = true;
                            jointDef.hertz        = 0.0f;
                        }
                        jointID = b2CreateDistanceJoint( worldID, &jointDef );
                        break;
                    }
                    case PhysicsJointType::Slider:
                    {
                        b2PrismaticJointDef jointDef = b2DefaultPrismaticJointDef();
                        // 이동축은 관절 프레임의 x 축이다.
                        setJointBase( jointDef.base, desc, bodyIDA, bodyIDB, anchor, anchor, b2MakeRotFromUnitVector( b2Normalize( Box2DUtil::toBox2D( desc._axis ) ) ) );
                        jointDef.enableLimit      = desc._bLimitsEnabled;
                        jointDef.lowerTranslation = desc._bLimitsEnabled ? desc._minLimit : 0.0f;
                        jointDef.upperTranslation = desc._bLimitsEnabled ? desc._maxLimit : 0.0f;
                        jointID                   = b2CreatePrismaticJoint( worldID, &jointDef );
                        break;
                    }
                }
                return jointID;
            }
        };
    } // namespace

    Box2DPhysicsScene::Box2DPhysicsScene( PhysicsSettings settings, const ThreadCreationKey& threadKey )
        : _settings{ std::move( settings ) }
        , _layers{}
        , _pWorkerPool{}
        , _worldID{}
        , _groundBodyID{}
        , _bodies{}
        , _joints{}
        , _characters{}
        , _shapes{}
        , _mapShapeToBody{}
        , _mapPairToJoint{}
        , _listContactScratch{}
        , _contactTracker{}
        , _listContactEvent{}
        , _listMovedBody{}
        , _uniqueDestroyScratch{}
        , _listDestroyedScratch{}
        , _listDestroyRecordScratch{}
        , _listFrozenBody{}
        , _pStepFilter{ nullptr }
    {
        _layers = _settings.makeCollisionLayers();

        b2WorldDef worldDef = b2DefaultWorldDef();
        worldDef.gravity    = Box2DUtil::toBox2D( _settings._gravity2D );
        if ( _settings._workerCount2D > 1 )
        {
            _pWorkerPool             = make_unique<Box2DWorkerPool>( _settings._workerCount2D, threadKey );
            worldDef.workerCount     = static_cast<int32>( _pWorkerPool->getWorkerCount() );
            worldDef.enqueueTask     = &Box2DWorkerPool::enqueueTask;
            worldDef.finishTask      = &Box2DWorkerPool::finishTask;
            worldDef.userTaskContext = _pWorkerPool.get();
        }
        _worldID = b2CreateWorld( &worldDef );
        b2World_SetCustomFilterCallback( _worldID, &Box2DPhysicsScene::filterShapePair, this );
        // 접촉 재사용(3.2 기본 5 cm)은 재질을 다시 읽지 않아, 서 있던 벨트가 돌아도 그 위의 상자가 옛 `tangentSpeed` 0 으로 남는다(`setBodySurfaceVelocity`).
        // 바디별 스위치는 이미 있는 접촉에 닿지 않아 월드에서 끈다. 출처: https://github.com/erincatto/box2d/blob/v3.2.0/docs/release_notes_v320.md ("Contact recycling is on by default")
        b2World_SetContactRecycleDistance( _worldID, 0.0f );

        b2BodyDef groundDef = b2DefaultBodyDef();
        groundDef.type      = b2_staticBody;
        _groundBodyID       = b2CreateBody( _worldID, &groundDef );
    }

    Box2DPhysicsScene::~Box2DPhysicsScene()
    {
        // 월드를 지우면 바디, 셰이프, 관절이 함께 사라진다.
        b2DestroyWorld( _worldID );
        _bodies.clear();
        _joints.clear();
        _characters.clear();
        _shapes.clear();
    }

    // --- 시뮬레이션 ---------------------------------------------------------------------------------------------------------

    void Box2DPhysicsScene::step( float32 fixedDeltaTime )
    {
        _listContactEvent.clear();
        _listMovedBody.clear();
        if ( fixedDeltaTime > 0.0f )
        {
            applyPulleyForces( fixedDeltaTime );
            b2World_Step( _worldID, fixedDeltaTime, static_cast<int32>( _settings._subStepCount2D ) );
            // 이동 이벤트는 이 스텝에 풀린 바디마다 하나다 — 이 스텝에 잠든 바디(`fellAsleep`)도 든다. 바닥 바디처럼 사용자 값이 없으면 무효 핸들이다.
            const b2BodyEvents events = b2World_GetBodyEvents( _worldID );
            for ( int32 eventIndex = 0; eventIndex < events.moveCount; ++eventIndex )
            {
                const PhysicsBodyHandle body = findHandleOfUserData( events.moveEvents[eventIndex].userData );
                if ( body.isValid() == false )
                    continue;
                // 세운 바디는 겹침 해소로 조금 밀려도 움직인 바디가 아니다(끝에 되돌아간다).
                const BodyRecord* const pRecord   = findBody( body );
                const bool              bStanding = _pStepFilter != nullptr && pRecord != nullptr && _pStepFilter->isStepped( pRecord->_userData ) == false;
                if ( bStanding == false )
                    _listMovedBody.push_back( body );
            }
            VectorUtil::sortUnique( _listMovedBody ); // 이벤트 순서는 일꾼 수를 따를 수 있다 — 핸들 순으로 고정한다
        }
        flushEvents();
    }

    void Box2DPhysicsScene::computeRopeSides( const JointRecord& record, RopeSide& outSideA, RopeSide& outSideB ) const
    {
        const auto makeSide = [this]( b2BodyId bodyID, const b2Transform& localFrame, const b2Vec2& wheel )
        {
            RopeSide side;
            side._anchor    = b2Body_GetWorldPoint( bodyID, localFrame.p );
            side._direction = b2GetLengthAndNormalize( &side._length, b2Sub( side._anchor, b2Body_GetWorldPoint( _groundBodyID, wheel ) ) );
            return side;
        };
        outSideA = makeSide( b2Joint_GetBodyA( record._jointID ), b2Joint_GetLocalFrameA( record._jointID ), record._wheelA );
        outSideB = makeSide( b2Joint_GetBodyB( record._jointID ), b2Joint_GetLocalFrameB( record._jointID ), record._wheelB );
    }

    float32 Box2DPhysicsScene::computeRopeLength( const JointRecord& record ) const
    {
        RopeSide sideA{};
        RopeSide sideB{};
        computeRopeSides( record, sideA, sideB );
        return sideA._length + sideB._length;
    }

    void Box2DPhysicsScene::applyPulleyForces( float32 fixedDeltaTime )
    {
        using Internal = Box2DPhysicsSceneInternal;
        /** @brief 도르래 하나의 풀이 값이다. 장력 하나가 두 짐을 저마다의 바퀴 쪽으로 당긴다. */
        struct RopeRow
        {
            RopeSide _sideA{};
            RopeSide _sideB{};
            size_t   _loadA{ 0 };
            size_t   _loadB{ 0 };
            float32  _response{ 0.0f }; ///< 단위 장력 충격량이 로프 합의 변화 속도를 줄이는 양
            float32  _maxSpeed{ 0.0f }; ///< 최대 길이를 지키는 로프 합의 변화 속도 상한
            float32  _minSpeed{ 0.0f }; ///< 최소 길이를 지키는 하한
            float32  _pullImpulse{ 0.0f };
            float32  _pushImpulse{ 0.0f }; ///< 최소 길이가 있는 로프(막대처럼 버틴다)만 0 이 아니다
        };
        vector<Internal::RopeLoad> listLoad;
        vector<RopeRow>            listRow;
        const b2Vec2               gravity = b2World_GetGravity( _worldID );
        _joints.forEach( [&]( const JointRecord& record )
        {
            if ( record.isTwoLoadPulley() == false )
                return;
            const b2BodyId bodyIDA      = b2Joint_GetBodyA( record._jointID );
            const b2BodyId bodyIDB      = b2Joint_GetBodyB( record._jointID );
            const bool     bAwake       = b2Body_IsAwake( bodyIDA ) || b2Body_IsAwake( bodyIDB );
            const bool     bBothEnabled = b2Body_IsEnabled( bodyIDA ) && b2Body_IsEnabled( bodyIDB );
            if ( bAwake == false || bBothEnabled == false )
                return;
            RopeRow row;
            computeRopeSides( record, row._sideA, row._sideB );
            row._loadA           = Internal::getOrCreateRopeLoad( listLoad, bodyIDA, gravity, fixedDeltaTime );
            row._loadB           = Internal::getOrCreateRopeLoad( listLoad, bodyIDB, gravity, fixedDeltaTime );
            row._response        = listLoad[row._loadA].computeResponse( row._sideA._anchor, row._sideA._direction ) + listLoad[row._loadB].computeResponse( row._sideB._anchor, row._sideB._direction );
            const float32 length = row._sideA._length + row._sideB._length;
            // 넘친 길이는 몫만큼 되돌리고, 남은 길이는 이번 스텝에 다 써도 된다(Box2D 거리 한계의 speculative 와 같다).
            const float32 slack = record._maxRopeLength - length;
            const float32 spare = length - record._minRopeLength;
            row._maxSpeed       = ( slack < 0.0f ? slack * Internal::kRopeCorrection : slack ) / fixedDeltaTime;
            row._minSpeed       = -( spare < 0.0f ? spare * Internal::kRopeCorrection : spare ) / fixedDeltaTime;
            if ( row._response > 0.0f )
                listRow.push_back( row );
        } );
        for ( uint32 iteration = 0; iteration < Internal::kRopeIterationCount; ++iteration )
        {
            for ( RopeRow& row : listRow )
            {
                Internal::RopeLoad& loadA      = listLoad[row._loadA];
                Internal::RopeLoad& loadB      = listLoad[row._loadB];
                const float32       oldTension = row._pullImpulse - row._pushImpulse;
                const float32       ropeSpeed  = b2Dot( loadA.computePointVelocity( row._sideA._anchor ), row._sideA._direction ) + b2Dot( loadB.computePointVelocity( row._sideB._anchor ), row._sideB._direction );
                row._pullImpulse               = b2MaxFloat( row._pullImpulse + ( ropeSpeed - row._maxSpeed ) / row._response, 0.0f );
                row._pushImpulse               = b2MaxFloat( row._pushImpulse + ( row._minSpeed - ropeSpeed ) / row._response, 0.0f );
                const float32 tensionDelta     = row._pullImpulse - row._pushImpulse - oldTension;
                loadA.applyImpulse( b2MulSV( -tensionDelta, row._sideA._direction ), row._sideA._anchor );
                loadB.applyImpulse( b2MulSV( -tensionDelta, row._sideB._direction ), row._sideB._anchor );
            }
        }
        for ( const RopeRow& row : listRow )
        {
            const float32 tension = ( row._pullImpulse - row._pushImpulse ) / fixedDeltaTime;
            if ( tension == 0.0f )
                continue;
            b2Body_ApplyForce( listLoad[row._loadA]._bodyID, b2MulSV( -tension, row._sideA._direction ), row._sideA._anchor, true );
            b2Body_ApplyForce( listLoad[row._loadB]._bodyID, b2MulSV( -tension, row._sideB._direction ), row._sideB._anchor, true );
        }
    }

    // shortcut: Box2D v3.1 에는 상태를 뜨는 API 가 없어 선 섬은 재워 충격량을 지키고, 흐르는 바디와 같은 섬의 선 바디는 자세 · 속도만 되돌린다.
    // 깨울 때 접촉의 푸는 차례가 바뀌고 잠듦 타이머가 0 이 돼, 빠른 2D 바디가 도는 동안 세계의 2D 더미는 비트까지 같지 않고 잠들지 않는다.
    // Box2D 가 상태 저장 API 를 내면 3D 처럼 떠서 되돌린다.
    void Box2DPhysicsScene::beginPartialStep( const IPhysicsStepFilter& filter )
    {
        SW_ASSERT( _pStepFilter == nullptr );
        _pStepFilter = &filter;
        _listFrozenBody.clear();
        vector<FrozenBody> listSteppedAwake; // 섬째 잠들 수 있어 흐르는 바디의 속도도 든다
        _bodies.forEach( [this, &filter, &listSteppedAwake]( BodyRecord& record )
        {
            if ( record._bEnabled == false || b2Body_GetType( record._bodyID ) == b2_staticBody )
                return;
            FrozenBody state{};
            state._bodyID          = record._bodyID;
            state._transform       = b2Body_GetTransform( record._bodyID );
            state._massData        = b2Body_GetMassData( record._bodyID );
            state._linearVelocity  = b2Body_GetLinearVelocity( record._bodyID );
            state._angularVelocity = b2Body_GetAngularVelocity( record._bodyID );
            state._gravityScale    = b2Body_GetGravityScale( record._bodyID );
            state._bAwake          = b2Body_IsAwake( record._bodyID );
            if ( filter.isStepped( record._userData ) == false )
                _listFrozenBody.push_back( state );
            else if ( state._bAwake )
                listSteppedAwake.push_back( state );
        } );
        for ( const FrozenBody& frozen : _listFrozenBody )
        {
            if ( frozen._bAwake )
                b2Body_SetAwake( frozen._bodyID, false );
        }
        for ( const FrozenBody& stepped : listSteppedAwake )
        {
            b2Body_SetAwake( stepped._bodyID, true );
            b2Body_SetLinearVelocity( stepped._bodyID, stepped._linearVelocity );
            b2Body_SetAngularVelocity( stepped._bodyID, stepped._angularVelocity );
        }
        // 흐르는 바디가 선 섬을 깨워도 선 바디는 질량 없는 벽이고 중력을 받지 않는다.
        for ( const FrozenBody& frozen : _listFrozenBody )
        {
            b2Body_SetLinearVelocity( frozen._bodyID, b2Vec2{ 0.0f, 0.0f } );
            b2Body_SetAngularVelocity( frozen._bodyID, 0.0f );
            b2Body_SetGravityScale( frozen._bodyID, 0.0f );
            if ( b2Body_GetType( frozen._bodyID ) == b2_dynamicBody )
                b2Body_SetMassData( frozen._bodyID, b2MassData{ 0.0f, frozen._massData.center, 0.0f } );
        }
    }

    void Box2DPhysicsScene::endPartialStep()
    {
        for ( const FrozenBody& frozen : _listFrozenBody )
        {
            if ( b2Body_IsValid( frozen._bodyID ) == false )
                continue; // 걸음 사이에 지워진 바디
            if ( b2Body_GetType( frozen._bodyID ) == b2_dynamicBody )
                b2Body_SetMassData( frozen._bodyID, frozen._massData );
            b2Body_SetGravityScale( frozen._bodyID, frozen._gravityScale );
            if ( frozen._bAwake )
                b2Body_SetAwake( frozen._bodyID, true );
            const b2Transform current = b2Body_GetTransform( frozen._bodyID );
            const bool        bMoved  = current.p.x != frozen._transform.p.x || current.p.y != frozen._transform.p.y || current.q.c != frozen._transform.q.c ||
                                        current.q.s != frozen._transform.q.s;
            if ( bMoved )
                b2Body_SetTransform( frozen._bodyID, frozen._transform.p, frozen._transform.q );
            if ( frozen._bAwake )
            {
                b2Body_SetLinearVelocity( frozen._bodyID, frozen._linearVelocity );
                b2Body_SetAngularVelocity( frozen._bodyID, frozen._angularVelocity );
            }
        }
        _listFrozenBody.clear();
        _pStepFilter = nullptr;
    }

    bool Box2DPhysicsScene::isContactStepped( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB ) const
    {
        if ( _pStepFilter == nullptr )
            return true;
        const BodyRecord* const pRecordA = findBody( bodyA );
        const BodyRecord* const pRecordB = findBody( bodyB );
        if ( pRecordA == nullptr || pRecordB == nullptr )
            return true; // 지운 바디의 쌍은 끝을 낸다
        return _pStepFilter->isPairStepped( pRecordA->_userData, pRecordA->_type, pRecordB->_userData, pRecordB->_type );
    }

    float2 Box2DPhysicsScene::getGravity() const
    {
        return Box2DUtil::toEngine( b2World_GetGravity( _worldID ) );
    }

    void Box2DPhysicsScene::setLayerCollision( const CollisionLayers& layers )
    {
        _layers = layers;
        _bodies.forEach( [this]( BodyRecord& record )
        { applyFilter( record ); } );
    }

    void Box2DPhysicsScene::drawDebug( IPhysicsDebugRenderer& renderer ) const
    {
        _bodies.forEachHandle( [&]( SlotHandle slot, const BodyRecord& )
        { IPhysicsDebugRenderer::drawBody( renderer, *this, PhysicsBodyHandle::fromSlot( slot ) ); } );
        _characters.forEachHandle( [&]( SlotHandle, const CharacterRecord& record )
        { IPhysicsDebugRenderer::drawShape2D( renderer, makeInnerShape( record._desc ), record._state._position, 0.0f, Box2DPhysicsSceneInternal::kCharacterShapeColor ); } );
    }

    // --- 셰이프와 필터 ----------------------------------------------------------------------------------------------------

    b2Filter Box2DPhysicsScene::makeFilter( uint8 layer, bool bSensor ) const
    {
        b2Filter filter     = b2DefaultFilter();
        filter.categoryBits = static_cast<uint64_t>( 1 ) << layer;
        filter.maskBits     = static_cast<uint64_t>( _layers.getLayerMask( layer ) );
        if ( bSensor == false )
            filter.maskBits |= kSolidShapeBit;
        return filter;
    }

    bool Box2DPhysicsScene::filterShapePair( b2ShapeId shapeA, b2ShapeId shapeB, void* pContext )
    {
        // Box2D 3.2 는 센서 겹침에도 이 거름을 부른다 — 겹침 응답은 접촉만 빼고 센서 알림은 남긴다.
        if ( b2Shape_IsSensor( shapeA ) || b2Shape_IsSensor( shapeB ) )
            return true;
        const Box2DPhysicsScene& scene     = *static_cast<const Box2DPhysicsScene*>( pContext );
        const auto               findLayer = []( b2ShapeId shapeID )
        {
            const uint64 categoryBits = static_cast<uint64>( b2Shape_GetFilter( shapeID ).categoryBits );
            for ( uint8 layer = 0; layer < CollisionLayers::kLayerCount; ++layer )
            {
                if ( ( categoryBits >> layer ) & 1u )
                    return layer;
            }
            return static_cast<uint8>( CollisionLayers::kLayerCount ); // 레이어 없는 셰이프(땅 바디) — 응답은 무시로 읽혀 아래가 막지 않는다
        };
        const uint8 layerA = findLayer( shapeA );
        const uint8 layerB = findLayer( shapeB );
        if ( layerA >= CollisionLayers::kLayerCount || layerB >= CollisionLayers::kLayerCount )
            return true; // 마스크가 이미 짝을 정했다 — 사용자 거름은 겹침 응답만 뺀다
        return scene._layers.getResponse( layerA, layerB ) != CollisionResponse::Overlap;
    }

    void Box2DPhysicsScene::applyFilter( const BodyRecord& record )
    {
        const b2Filter filter = makeFilter( record._layer, record.isSensor() );
        for ( const b2ShapeId& shapeID : record._listShapeID )
        {
            if ( b2Shape_IsValid( shapeID ) )
                b2Shape_SetFilter( shapeID, filter );
        }
    }

    b2QueryFilter Box2DPhysicsScene::makeQueryFilter( const PhysicsQueryFilter& filter )
    {
        b2QueryFilter queryFilter = b2DefaultQueryFilter();
        queryFilter.categoryBits  = ~kSolidShapeBit;
        queryFilter.maskBits      = static_cast<uint64_t>( filter._layerMask.getBits() );
        return queryFilter;
    }

    void Box2DPhysicsScene::wakeAroundStaticBody( b2BodyId bodyID ) const
    {
        b2Body_WakeTouching( bodyID );
        const b2QueryFilter everyLayer = makeQueryFilter( PhysicsQueryFilter{ PhysicsLayerMask::makeAll() } );
        b2World_OverlapAABB( _worldID, b2Pos_zero, b2Body_ComputeBounds( bodyID ), everyLayer, &Box2DPhysicsSceneInternal::wakeOverlapped, nullptr );
    }

    bool Box2DPhysicsScene::attachChain( BodyRecord& record, const PhysicsShapeDesc2D& shape, const PhysicsMaterialDef& material, PhysicsBodyHandle handle )
    {
        const b2Vec2 center    = Box2DUtil::toBox2D( shape._localPosition );
        const b2Rot  rotation  = b2MakeRot( shape._localAngle.radians() );
        void* const  pUserData = Box2DUtil::toUserData( handle );
        if ( shape._listPoint.size() < 4 )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.ChainShapeNeedsLeast", "A chain shape needs at least 4 points (Box2D)" );
            return false;
        }
        const vector<b2Vec2> listPoint = Box2DPhysicsSceneInternal::toBox2DPoints( shape._listPoint, b2Transform{ center, rotation } );
        b2SurfaceMaterial    surface   = b2DefaultSurfaceMaterial();
        surface.friction               = material._friction;
        surface.restitution            = material._restitution;
        // `userMaterialId` 는 설정 표 번호다(질의가 이름으로 되돌린다). `material` 은 `resolveMaterial` 이 그 표에서 고른 칸이다.
        surface.userMaterialId = static_cast<uint64>( &material - _settings._listMaterial.data() );
        b2ChainDef chainDef    = b2DefaultChainDef();
        // 열린 체인의 첫 점 · 끝 점은 충돌이 없는 이웃점(ghost)이다 — 셰이프 데이터의 뜻(점 n 개, 선분 n - 3 개)을 그대로 지킨다. 고리는 모든 점이 선분이다.
        const size_t ghostCount     = shape._bLoop ? 0u : 1u;
        chainDef.points             = listPoint.data() + ghostCount;
        chainDef.pointCount         = static_cast<int32>( listPoint.size() - ghostCount * 2 );
        chainDef.ghost1             = listPoint.front();
        chainDef.ghost2             = listPoint.back();
        chainDef.materials          = &surface;
        chainDef.materialCount      = 1;
        chainDef.filter             = makeFilter( record._layer, false ); // 체인은 센서가 될 수 없다
        chainDef.isLoop             = shape._bLoop;
        chainDef.enableSensorEvents = true;
        chainDef.userData           = pUserData;
        const b2ChainId chainID     = b2CreateChain( record._bodyID, &chainDef );
        record._listChainID.push_back( chainID );
        const int32       segmentCount = b2Chain_GetSegmentCount( chainID );
        vector<b2ShapeId> listSegment( static_cast<size_t>( segmentCount ) );
        b2Chain_GetSegments( chainID, listSegment.data(), segmentCount );
        for ( const b2ShapeId& segment : listSegment )
        {
            record._listShapeID.push_back( segment );
            _mapShapeToBody[Box2DUtil::makeShapeKey( segment )] = ShapeOwner{ handle, material._name };
        }
        return true;
    }

    bool Box2DPhysicsScene::attachShape( BodyRecord& record, const PhysicsShapeDesc2D& shape, const hashed_string& defaultMaterial, PhysicsBodyHandle handle )
    {
        const PhysicsMaterialDef* pMaterial = _settings.resolveMaterial( shape._material, defaultMaterial );
        if ( pMaterial == nullptr )
            return false;
        const PhysicsMaterialDef& material  = *pMaterial;
        const b2Vec2              center    = Box2DUtil::toBox2D( shape._localPosition );
        const b2Rot               rotation  = b2MakeRot( shape._localAngle.radians() );
        void* const               pUserData = Box2DUtil::toUserData( handle );

        if ( shape._type == PhysicsShapeType2D::Chain )
            return attachChain( record, shape, material, handle );

        b2ShapeDef shapeDef              = b2DefaultShapeDef();
        shapeDef.userData                = pUserData;
        shapeDef.material.friction       = material._friction;
        shapeDef.material.restitution    = material._restitution;
        shapeDef.material.userMaterialId = static_cast<uint64>( pMaterial - _settings._listMaterial.data() );
        shapeDef.density                 = material._density;
        shapeDef.filter                  = makeFilter( record._layer, record.isSensor() );
        shapeDef.isSensor                = record.isSensor();
        // 사용자 거름(`filterShapePair`)은 두 셰이프 중 하나라도 이 깃발이 켜진 짝에만 불린다. 체인에는 깃발이 없지만 상대 셰이프가 켜져 있다.
        shapeDef.enableCustomFiltering = true;
        shapeDef.enableSensorEvents    = true;
        shapeDef.enableContactEvents   = true;
        shapeDef.enableHitEvents       = true;

        b2ShapeId shapeID = b2_nullShapeId;
        switch ( shape._type )
        {
            case PhysicsShapeType2D::Box:
            {
                const b2Polygon box = b2MakeOffsetBox( shape._halfExtents._x, shape._halfExtents._y, center, rotation );
                shapeID             = b2CreatePolygonShape( record._bodyID, &shapeDef, &box );
                break;
            }
            case PhysicsShapeType2D::Circle:
            {
                const b2Circle circle{ center, shape._radius };
                shapeID = b2CreateCircleShape( record._bodyID, &shapeDef, &circle );
                break;
            }
            case PhysicsShapeType2D::Capsule:
            {
                const b2Transform local{ center, rotation };
                const b2Capsule   capsule{ b2TransformPoint( local, b2Vec2{ 0.0f, -shape._halfHeight } ), b2TransformPoint( local, b2Vec2{ 0.0f, shape._halfHeight } ),
                                           shape._radius };
                shapeID = b2CreateCapsuleShape( record._bodyID, &shapeDef, &capsule );
                break;
            }
            case PhysicsShapeType2D::Polygon:
            {
                const vector<b2Vec2> listPoint = Box2DPhysicsSceneInternal::toBox2DPoints( shape._listPoint, b2Transform_identity );
                const b2Hull         hull      = b2ComputeHull( listPoint.data(), static_cast<int32>( listPoint.size() ) );
                if ( hull.count == 0 )
                {
                    SW_LOG_ERROR_ID( "PhysicsScene.PolygonShapeNoValid", "A polygon shape has no valid convex hull (needs 3..8 points that are not collinear)" );
                    return false;
                }
                const b2Polygon polygon = b2MakeOffsetPolygon( &hull, center, rotation );
                shapeID                 = b2CreatePolygonShape( record._bodyID, &shapeDef, &polygon );
                break;
            }
            case PhysicsShapeType2D::Chain:
            {
                break;
            }
        }
        if ( B2_IS_NULL( shapeID ) )
            return false;
        record._listShapeID.push_back( shapeID );
        _mapShapeToBody[Box2DUtil::makeShapeKey( shapeID )] = ShapeOwner{ handle, material._name };
        return true;
    }

    PhysicsShapeHandle Box2DPhysicsScene::createShapeImpl( span<const PhysicsShapeDesc2D> listShape, const hashed_string& material )
    {
        ShapeRecord record;
        record._pListShape = make_shared<const ShapeDescList>( listShape.begin(), listShape.end() );
        record._material   = material;
        return PhysicsShapeHandle::fromSlot( _shapes.insert( std::move( record ) ) );
    }

    PhysicsShapeHandle Box2DPhysicsScene::createCompoundShapeImpl( span<const PhysicsShapeHandle> listChild )
    {
        // Box2D 바디는 셰이프를 여럿 붙일 수 있으므로 자식 서술자를 이어 붙인다. 재질을 지정하지 않은 자식 셰이프에는 그 자식의 재질을 적어 둔다.
        ShapeDescList listDesc;
        for ( const PhysicsShapeHandle& child : listChild )
        {
            const ShapeRecord* pChild = _shapes.find( child.getSlot() );
            if ( pChild == nullptr )
            {
                SW_LOG_ERROR_ID( "PhysicsScene.CreateCompoundShapeChildShapeHandle", "createCompoundShape: a child shape handle is stale" );
                return PhysicsShapeHandle{};
            }
            for ( PhysicsShapeDesc2D shape : *pChild->_pListShape )
            {
                if ( shape._material.empty() )
                    shape._material = pChild->_material;
                listDesc.push_back( std::move( shape ) );
            }
        }
        ShapeRecord record;
        record._material   = _shapes.find( listChild[0].getSlot() )->_material;
        record._pListShape = make_shared<const ShapeDescList>( std::move( listDesc ) );
        return PhysicsShapeHandle::fromSlot( _shapes.insert( std::move( record ) ) );
    }

    void Box2DPhysicsScene::destroyShape( PhysicsShapeHandle shape )
    {
        _shapes.erase( shape.getSlot() );
    }

    // --- 바디 -------------------------------------------------------------------------------------------------------------

    const Box2DPhysicsScene::BodyRecord* Box2DPhysicsScene::findBody( PhysicsBodyHandle body ) const
    {
        return _bodies.find( body.getSlot() );
    }

    Box2DPhysicsScene::BodyRecord* Box2DPhysicsScene::findBody( PhysicsBodyHandle body )
    {
        return _bodies.find( body.getSlot() );
    }

    PhysicsBodyHandle Box2DPhysicsScene::findHandleOfShape( b2ShapeId shapeID ) const
    {
        const ShapeOwner* const pOwner = findShapeOwner( shapeID );
        return pOwner != nullptr ? pOwner->_body : PhysicsBodyHandle{};
    }

    const Box2DPhysicsScene::ShapeOwner* Box2DPhysicsScene::findShapeOwner( b2ShapeId shapeID ) const
    {
        const unordered_map<uint64, ShapeOwner>::const_iterator iter = _mapShapeToBody.find( Box2DUtil::makeShapeKey( shapeID ) );
        return iter != _mapShapeToBody.end() ? &iter->second : nullptr;
    }

    PhysicsBodyHandle Box2DPhysicsScene::createBodyImpl( const PhysicsBodyDesc2D& desc )
    {
        PhysicsBodyHandle               handle{};
        shared_ptr<const ShapeDescList> pListShape;
        hashed_string                   defaultMaterial = desc._material;
        if ( desc._sharedShape.isValid() )
        {
            const ShapeRecord* pShapeRecord = _shapes.find( desc._sharedShape.getSlot() );
            if ( pShapeRecord == nullptr )
            {
                SW_LOG_ERROR_ID( "PhysicsScene.CreateBodySharedShapeHandle", "createBody: the shared shape handle is stale" );
                return handle;
            }
            pListShape = pShapeRecord->_pListShape;
            if ( defaultMaterial.empty() )
                defaultMaterial = pShapeRecord->_material;
        }
        else
        {
            pListShape = make_shared<const ShapeDescList>( desc._listShape );
        }

        b2BodyDef bodyDef            = b2DefaultBodyDef();
        bodyDef.type                 = Box2DPhysicsSceneInternal::toBodyType( desc._type );
        bodyDef.position             = Box2DUtil::toBox2D( desc._position );
        bodyDef.rotation             = b2MakeRot( desc._rotation );
        bodyDef.linearVelocity       = Box2DUtil::toBox2D( desc._linearVelocity );
        bodyDef.angularVelocity      = desc._angularVelocity;
        bodyDef.linearDamping        = desc._linearDamping;
        bodyDef.angularDamping       = desc._angularDamping;
        bodyDef.gravityScale         = desc._gravityFactor;
        bodyDef.enableSleep          = desc._bAllowSleep;
        bodyDef.isBullet             = desc._bContinuous;
        bodyDef.motionLocks.angularZ = desc._bLockRotation;

        BodyRecord record;
        record._pListShape    = pListShape;
        record._bodyID        = b2CreateBody( _worldID, &bodyDef );
        record._userData      = desc._userData;
        record._type          = desc._type;
        record._layer         = desc._layer;
        record._bTrigger      = desc._bTrigger;
        record._bOverlapOnly  = desc._bOverlapOnly;
        record._bEnabled      = SW_TRUE;
        record._mass          = desc._mass;
        const b2BodyId bodyID = record._bodyID;
        handle                = PhysicsBodyHandle::fromSlot( _bodies.insert( std::move( record ) ) );
        BodyRecord& stored    = *findBody( handle );
        b2Body_SetUserData( bodyID, Box2DUtil::toUserData( handle ) );
        for ( const PhysicsShapeDesc2D& shape : *pListShape )
        {
            if ( attachShape( stored, shape, defaultMaterial, handle ) == false )
            {
                destroyBody( handle );
                handle = PhysicsBodyHandle{};
                return handle;
            }
        }
        Box2DPhysicsSceneInternal::overrideMass( bodyID, desc._type, desc._mass );
        return handle;
    }

    void Box2DPhysicsScene::createBodiesImpl( span<const PhysicsBodyDesc2D> listDesc, vector<PhysicsBodyHandle>& outListBody )
    {
        // Box2D 는 바디를 넣을 때 넓은 단계 트리를 항상 고치므로 배치 경로가 따로 없다. 하나씩 만든다.
        for ( const PhysicsBodyDesc2D& desc : listDesc )
        {
            outListBody.push_back( createBodyImpl( desc ) ); // 공통 입구(`createBodies`)가 서술마다 검증했다
        }
    }

    bool Box2DPhysicsScene::setBodyShapeImpl( PhysicsBodyHandle body, span<const PhysicsShapeDesc2D> listShape, const hashed_string& material, float32 mass )
    {
        BodyRecord* pRecord = findBody( body );
        if ( pRecord == nullptr )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.SetBodyShapeStaleBody", "setBodyShape: the body handle is stale" );
            return false;
        }
        // 옛 셰이프를 떼며 셰이프 → 바디 표에서 먼저 뺀다 — 뗄 때 Box2D 가 내는 옛 셰이프의 끝 알림은 바디를 찾지 못해 버려지고, 추적기는 이 바디가 낀 쌍의
        // 셰이프 쌍 수를 0 으로 돌린다. 새 셰이프가 다음 step 에 다시 닿으면 쌍이 이어지고(끝 · 시작 없음), 닿지 않으면 끝난다. 사슬 조각은 사슬과 함께 지운다.
        const bool bStatic = pRecord->_type == PhysicsBodyType::Static;
        if ( bStatic )
            wakeAroundStaticBody( pRecord->_bodyID );
        for ( const b2ShapeId& shapeID : pRecord->_listShapeID )
        {
            _mapShapeToBody.erase( Box2DUtil::makeShapeKey( shapeID ) );
            if ( B2_IS_NULL( b2Shape_GetParentChain( shapeID ) ) )
                b2DestroyShape( shapeID, false );
        }
        for ( const b2ChainId& chainID : pRecord->_listChainID )
        {
            b2DestroyChain( chainID );
        }
        pRecord->_listShapeID.clear();
        pRecord->_listChainID.clear();
        _contactTracker.resetSubContacts( body );
        pRecord->_pListShape = make_shared<const ShapeDescList>( listShape.begin(), listShape.end() );
        pRecord->_mass       = mass;
        for ( const PhysicsShapeDesc2D& shape : listShape )
        {
            if ( attachShape( *pRecord, shape, material, body ) == false )
                return false;
        }
        b2Body_UpdateMassFromShapes( pRecord->_bodyID ); // 옛 셰이프는 질량 갱신 없이 뗐다 — 새 셰이프로 한 번 다시 센다
        Box2DPhysicsSceneInternal::overrideMass( pRecord->_bodyID, pRecord->_type, mass );
        if ( bStatic )
            wakeAroundStaticBody( pRecord->_bodyID );
        return true;
    }

    void Box2DPhysicsScene::destroyBody( PhysicsBodyHandle body )
    {
        destroyBodies( span<const PhysicsBodyHandle>{ &body, 1 } );
    }

    void Box2DPhysicsScene::removePairJoints( const unordered_set<uint64>& uniqueBody )
    {
        ContainerUtil::removeIf( _mapPairToJoint, [&uniqueBody]( const auto& entry )
        { return uniqueBody.count( entry.first._first ) != 0 || uniqueBody.count( entry.first._second ) != 0; } );
    }

    void Box2DPhysicsScene::destroyBodies( span<const PhysicsBodyHandle> listBody )
    {
        // 바디를 먼저 모두 꺼내고 관절 표 둘을 한 번씩만 훑는다(바디마다 훑으면 파괴 조각 수 × 관절 수).
        vector<PhysicsBodyHandle>& listDestroyed = _listDestroyedScratch;
        vector<BodyRecord>&        listRecord    = _listDestroyRecordScratch;
        listDestroyed.clear();
        listRecord.clear();
        _uniqueDestroyScratch.clear();
        for ( const PhysicsBodyHandle& body : listBody )
        {
            BodyRecord record;
            if ( _bodies.take( body.getSlot(), record ) == false )
                continue;
            listDestroyed.push_back( body );
            listRecord.push_back( std::move( record ) );
            _uniqueDestroyScratch.insert( body.getPacked() );
        }
        // Box2D 가 바디에 붙은 관절을 함께 지운다. 엔진 쪽 관절 기록도 지운다. 관절이 없으면 표를 훑지 않는다(바디 하나씩 지우는 길이 바디 수만큼 부른다).
        if ( _joints.empty() == false )
        {
            vector<PhysicsJointHandle> listPendingDestroy;
            _joints.forEachHandle( [&]( SlotHandle slot, const JointRecord& joint )
            {
                if ( _uniqueDestroyScratch.count( joint._bodyA.getPacked() ) != 0 || _uniqueDestroyScratch.count( joint._bodyB.getPacked() ) != 0 )
                    listPendingDestroy.push_back( PhysicsJointHandle::fromSlot( slot ) );
            } );
            for ( const PhysicsJointHandle& joint : listPendingDestroy )
            {
                _joints.erase( joint.getSlot() );
            }
        }
        if ( _mapPairToJoint.empty() == false )
            removePairJoints( _uniqueDestroyScratch );
        for ( const BodyRecord& record : listRecord )
        {
            for ( const b2ShapeId& shapeID : record._listShapeID )
            {
                _mapShapeToBody.erase( Box2DUtil::makeShapeKey( shapeID ) );
            }
            b2DestroyBody( record._bodyID );
        }
        _contactTracker.removeBodies( span<const PhysicsBodyHandle>{ listDestroyed.data(), listDestroyed.size() } );
        listRecord.clear(); // 기록이 쥔 목록을 놓는다(용량만 남는다)
    }

    uint32 Box2DPhysicsScene::getBodyCount() const
    {
        return _bodies.size(); // 따로 센 수는 만들다 진 바디(셰이프 붙이기 실패)를 지울 때 어긋난다
    }

    PhysicsBodyHandle Box2DPhysicsScene::findHandleOfUserData( void* pUserData ) const
    {
        const uintptr_t value = reinterpret_cast<uintptr_t>( pUserData );
        return value != 0 ? PhysicsBodyHandle::fromSlot( _bodies.findHandle( static_cast<uint32>( value - 1u ) ) ) : PhysicsBodyHandle{};
    }

    void Box2DPhysicsScene::setBodyEnabled( PhysicsBodyHandle body, bool bEnabled )
    {
        BodyRecord* pRecord = findBody( body );
        if ( pRecord == nullptr || pRecord->_bEnabled == bEnabled )
            return;
        if ( bEnabled )
        {
            b2Body_Enable( pRecord->_bodyID );
        }
        else
        {
            b2Body_Disable( pRecord->_bodyID );
            _contactTracker.removeBodies( span<const PhysicsBodyHandle>{ &body, 1 } );
        }
        pRecord->_bEnabled = bEnabled;
    }

    bool Box2DPhysicsScene::tryGetBodyTransform( PhysicsBodyHandle body, float2& outPosition, float32& outRotation ) const
    {
        const BodyRecord* pRecord = findBody( body );
        if ( pRecord == nullptr )
            return false;
        const b2Transform transform = b2Body_GetTransform( pRecord->_bodyID );
        outPosition                 = Box2DUtil::toEngine( transform.p );
        outRotation                 = b2Rot_GetAngle( transform.q );
        return true;
    }

    void Box2DPhysicsScene::readBodyStates( span<const PhysicsBodyHandle> listBody, span<PhysicsBodyState2D> outListState ) const
    {
        SW_ASSERT( listBody.size() == outListState.size() );
        // Box2D 의 바디 읽기는 월드를 고치지 않는다 — 스텝 밖에서 겹치지 않는 구간을 여러 스레드가 함께 읽어도 된다(계약).
        for ( size_t index = 0; index < listBody.size(); ++index )
        {
            const BodyRecord* pRecord = findBody( listBody[index] );
            if ( pRecord == nullptr )
                FatalFormat::reportFatalError( "Box2DPhysicsScene::readBodyStates: the body handle is not live (pass only moved bodies whose owner matched)" );
            const b2Transform   transform = b2Body_GetTransform( pRecord->_bodyID );
            PhysicsBodyState2D& state     = outListState[index];
            state._position               = Box2DUtil::toEngine( transform.p );
            state._rotation               = b2Rot_GetAngle( transform.q );
            state._linearVelocity         = Box2DUtil::toEngine( b2Body_GetLinearVelocity( pRecord->_bodyID ) );
            state._angularVelocity        = b2Body_GetAngularVelocity( pRecord->_bodyID );
        }
    }

    void Box2DPhysicsScene::setBodyTransform( PhysicsBodyHandle body, const float2& position, const float32& rotation )
    {
        const BodyRecord* pRecord = findBody( body );
        if ( pRecord == nullptr )
            return;
        const bool bStatic = pRecord->_type == PhysicsBodyType::Static;
        if ( bStatic )
            wakeAroundStaticBody( pRecord->_bodyID );
        b2Body_SetTransform( pRecord->_bodyID, Box2DUtil::toBox2D( position ), b2MakeRot( rotation ) );
        if ( bStatic )
            wakeAroundStaticBody( pRecord->_bodyID );
        else
            b2Body_SetAwake( pRecord->_bodyID, true );
    }

    void Box2DPhysicsScene::applyWorldOffset( const float2& delta )
    {
        const b2Vec2 offset = Box2DUtil::toBox2D( delta );
        _bodies.forEach( [&offset]( BodyRecord& record )
        { b2Body_SetTransform( record._bodyID, b2Add( b2Body_GetPosition( record._bodyID ), offset ), b2Body_GetRotation( record._bodyID ) ); } );
        // 무버 캐릭터는 바디가 아니라 상태의 자리가 원본이다. 속 바디는 위에서 옮겼다.
        _characters.forEach( [&delta]( CharacterRecord& record )
        { record._state._position += delta; } );
        // 월드에 묶인 관절의 B 는 지면 바디다. 옮기지 않으면 관절이 바디를 옛 자리로 끌어당긴다.
        b2Body_SetTransform( _groundBodyID, b2Add( b2Body_GetPosition( _groundBodyID ), offset ), b2Rot_identity );
    }

    void Box2DPhysicsScene::moveKinematic( PhysicsBodyHandle body, const float2& targetPosition, const float32& targetRotation, float32 deltaTime )
    {
        const BodyRecord* pRecord             = findBody( body );
        const bool        bNotKinematicTarget = pRecord == nullptr || pRecord->_type != PhysicsBodyType::Kinematic || deltaTime <= 0.0f;
        if ( bNotKinematicTarget )
            return;
        b2Body_SetTargetTransform( pRecord->_bodyID, b2Transform{ Box2DUtil::toBox2D( targetPosition ), b2MakeRot( targetRotation ) }, deltaTime, true );
    }

    float2 Box2DPhysicsScene::getLinearVelocity( PhysicsBodyHandle body ) const
    {
        const BodyRecord* pRecord = findBody( body );
        return pRecord != nullptr ? Box2DUtil::toEngine( b2Body_GetLinearVelocity( pRecord->_bodyID ) ) : float2{};
    }

    void Box2DPhysicsScene::setLinearVelocity( PhysicsBodyHandle body, const float2& velocity )
    {
        const BodyRecord* pRecord = findBody( body );
        if ( pRecord != nullptr )
            b2Body_SetLinearVelocity( pRecord->_bodyID, Box2DUtil::toBox2D( velocity ) );
    }

    void Box2DPhysicsScene::setBodySurfaceVelocity( PhysicsBodyHandle body, const float2& velocity )
    {
        const BodyRecord* pRecord = findBody( body );
        if ( pRecord == nullptr )
            return;
        // Box2D 의 `tangentSpeed` 는 셰이프 바깥 법선의 오른수직 방향 속력이다 — 윗면에서는 바디의 X 축이라 속도를 그 축에 내린다. 접촉은 스텝마다 셰이프 값을 다시 읽는다.
        // 출처: https://github.com/erincatto/box2d/blob/v3.2.0/src/contact_solver.c (`vtc = dot(vB - vA, rightPerp(normal)) - tangentSpeed`)
        // shortcut: 셰이프마다 스칼라 하나라 바디 X 축 성분만 난다(수직 벨트 · 옆면은 못 옮긴다). 그런 벨트가 생기면 pre-solve 콜백으로 올린다.
        const b2Rot   rotation     = b2Body_GetRotation( pRecord->_bodyID );
        const float32 tangentSpeed = velocity._x * rotation.c + velocity._y * rotation.s;
        for ( const b2ShapeId& shapeID : pRecord->_listShapeID )
        {
            b2SurfaceMaterial material = b2Shape_GetSurfaceMaterial( shapeID );
            material.tangentSpeed      = tangentSpeed;
            b2Shape_SetSurfaceMaterial( shapeID, &material );
        }
    }

    float32 Box2DPhysicsScene::getAngularVelocity( PhysicsBodyHandle body ) const
    {
        const BodyRecord* pRecord = findBody( body );
        return pRecord != nullptr ? b2Body_GetAngularVelocity( pRecord->_bodyID ) : 0.0f;
    }

    void Box2DPhysicsScene::setAngularVelocity( PhysicsBodyHandle body, const float32& velocity )
    {
        const BodyRecord* pRecord = findBody( body );
        if ( pRecord != nullptr )
            b2Body_SetAngularVelocity( pRecord->_bodyID, velocity );
    }

    void Box2DPhysicsScene::addForce( PhysicsBodyHandle body, const float2& force )
    {
        const BodyRecord* pRecord = findBody( body );
        if ( pRecord != nullptr )
            b2Body_ApplyForceToCenter( pRecord->_bodyID, Box2DUtil::toBox2D( force ), true );
    }

    void Box2DPhysicsScene::addImpulse( PhysicsBodyHandle body, const float2& impulse )
    {
        const BodyRecord* pRecord = findBody( body );
        if ( pRecord != nullptr )
            b2Body_ApplyLinearImpulseToCenter( pRecord->_bodyID, Box2DUtil::toBox2D( impulse ), true );
    }

    void Box2DPhysicsScene::addImpulseAtPoint( PhysicsBodyHandle body, const float2& impulse, const float2& point )
    {
        const BodyRecord* pRecord = findBody( body );
        if ( pRecord != nullptr )
            b2Body_ApplyLinearImpulse( pRecord->_bodyID, Box2DUtil::toBox2D( impulse ), Box2DUtil::toBox2D( point ), true );
    }

    void Box2DPhysicsScene::addTorque( PhysicsBodyHandle body, const float32& torque )
    {
        const BodyRecord* pRecord = findBody( body );
        if ( pRecord != nullptr )
            b2Body_ApplyTorque( pRecord->_bodyID, torque, true );
    }

    void Box2DPhysicsScene::setBodyType( PhysicsBodyHandle body, PhysicsBodyType type )
    {
        BodyRecord* pRecord = findBody( body );
        if ( pRecord == nullptr || pRecord->_type == type )
            return;
        b2Body_SetType( pRecord->_bodyID, Box2DPhysicsSceneInternal::toBodyType( type ) );
        pRecord->_type = type;
        Box2DPhysicsSceneInternal::overrideMass( pRecord->_bodyID, type, pRecord->_mass ); // Box2D 가 셰이프로 다시 셌다
    }

    void Box2DPhysicsScene::setGravityFactor( PhysicsBodyHandle body, float32 factor )
    {
        const BodyRecord* pRecord = findBody( body );
        if ( pRecord != nullptr )
            b2Body_SetGravityScale( pRecord->_bodyID, factor );
    }

    float32 Box2DPhysicsScene::getBodyMass( PhysicsBodyHandle body ) const
    {
        const BodyRecord* pRecord = findBody( body );
        return pRecord != nullptr ? b2Body_GetMass( pRecord->_bodyID ) : 0.0f;
    }

    bool Box2DPhysicsScene::isBodySleeping( PhysicsBodyHandle body ) const
    {
        const BodyRecord* pRecord = findBody( body );
        return pRecord != nullptr && pRecord->_type != PhysicsBodyType::Static && b2Body_IsAwake( pRecord->_bodyID ) == false;
    }

    void Box2DPhysicsScene::wakeBody( PhysicsBodyHandle body )
    {
        const BodyRecord* pRecord = findBody( body );
        if ( pRecord != nullptr && pRecord->_type != PhysicsBodyType::Static )
            b2Body_SetAwake( pRecord->_bodyID, true );
    }

    void Box2DPhysicsScene::setPairCollisionEnabled( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB, bool bCollide )
    {
        const BodyRecord* pRecordA            = findBody( bodyA );
        const BodyRecord* pRecordB            = findBody( bodyB );
        const bool        bInvalidJointBodies = pRecordA == nullptr || pRecordB == nullptr || bodyA == bodyB;
        if ( bInvalidJointBodies )
            return;
        const PhysicsBodyPairKey                           key  = PhysicsBodyPairKey::make( bodyA, bodyB );
        const map<PhysicsBodyPairKey, b2JointId>::iterator iter = _mapPairToJoint.find( key );
        if ( bCollide )
        {
            if ( iter == _mapPairToJoint.end() )
                return;
            if ( b2Joint_IsValid( iter->second ) )
                b2DestroyJoint( iter->second );
            _mapPairToJoint.erase( iter );
            return;
        }
        if ( iter != _mapPairToJoint.end() )
            return;
        // 필터 관절은 힘을 내지 않고 두 바디의 충돌만 끈다(Box2D 의 "null joint").
        b2FilterJointDef jointDef = b2DefaultFilterJointDef();
        jointDef.base.bodyIdA     = pRecordA->_bodyID;
        jointDef.base.bodyIdB     = pRecordB->_bodyID;
        _mapPairToJoint[key]      = b2CreateFilterJoint( _worldID, &jointDef );
    }

    // --- 이벤트 -----------------------------------------------------------------------------------------------------------

    float32 Box2DPhysicsScene::computePairImpulse( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB ) const
    {
        const BodyRecord* pRecordA = findBody( bodyA );
        const BodyRecord* pRecordB = findBody( bodyB );
        if ( pRecordA == nullptr || pRecordB == nullptr )
            return 0.0f;
        // 쌍의 접촉은 두 바디 어느 쪽 목록에도 있다 — 접촉이 적은 쪽을 훑는다(핸들이 작은 쪽이 바닥이면 유지마다 바닥의 접촉 전부를 훑어 쌍 수의 제곱이 된다).
        const int32 capacityA = b2Body_GetContactCapacity( pRecordA->_bodyID );
        const int32 capacityB = b2Body_GetContactCapacity( pRecordB->_bodyID );
        const bool  bScanB    = capacityB < capacityA;
        const int32 capacity  = bScanB ? capacityB : capacityA;
        if ( capacity <= 0 )
            return 0.0f;
        _listContactScratch.resize( static_cast<size_t>( capacity ) );
        const int32 count   = b2Body_GetContactData( ( bScanB ? pRecordB : pRecordA )->_bodyID, _listContactScratch.data(), capacity );
        float32     impulse = 0.0f;
        for ( int32 contactIndex = 0; contactIndex < count; ++contactIndex )
        {
            const b2ContactData&    contact = _listContactScratch[static_cast<size_t>( contactIndex )];
            const PhysicsBodyHandle bodyOfA = findHandleOfShape( contact.shapeIdA );
            const PhysicsBodyHandle bodyOfB = findHandleOfShape( contact.shapeIdB );
            const bool              bPair   = ( bodyOfA == bodyA && bodyOfB == bodyB ) || ( bodyOfA == bodyB && bodyOfB == bodyA );
            if ( bPair == false )
                continue;
            for ( int32 pointIndex = 0; pointIndex < contact.manifold.pointCount; ++pointIndex )
            {
                impulse += contact.manifold.points[pointIndex].normalImpulse;
            }
        }
        // `normalImpulse` 는 마지막 서브 스텝의 값이다. 한 스텝의 충격량은 서브 스텝 수를 곱한 값이다(`totalNormalImpulse` 는 이완 반복까지 더해서 약 두 배가 된다).
        return impulse * static_cast<float32>( _settings._subStepCount2D );
    }

    void Box2DPhysicsScene::flushEvents()
    {
        const b2ContactEvents contactEvents = b2World_GetContactEvents( _worldID );
        for ( int32 eventIndex = 0; eventIndex < contactEvents.beginCount; ++eventIndex )
        {
            const b2ContactBeginTouchEvent& event    = contactEvents.beginEvents[eventIndex];
            const ShapeOwner* const         pOwnerA  = findShapeOwner( event.shapeIdA );
            const ShapeOwner* const         pOwnerB  = findShapeOwner( event.shapeIdB );
            const BodyRecord*               pRecordA = pOwnerA != nullptr ? findBody( pOwnerA->_body ) : nullptr;
            const BodyRecord*               pRecordB = pOwnerB != nullptr ? findBody( pOwnerB->_body ) : nullptr;
            if ( pRecordA == nullptr || pRecordB == nullptr )
                continue;
            // 시작 알림은 접촉 id 만 싣는다 — 매니폴드는 접촉에서 읽고, 월드 접점은 A 의 질량 중심 + anchorA 다.
            float2 point{};
            float2 normal{};
            if ( b2Contact_IsValid( event.contactId ) )
            {
                const b2Manifold manifold = b2Contact_GetData( event.contactId ).manifold;
                normal                    = Box2DUtil::toEngine( manifold.normal );
                if ( manifold.pointCount > 0 )
                    point = Box2DUtil::toEngine( b2Add( b2Body_GetWorldCenter( pRecordA->_bodyID ), manifold.points[0].anchorA ) );
            }
            _contactTracker.beginSubContact( PhysicsContactBody{ pOwnerA->_body, pRecordA->_userData, false, false, pOwnerA->_material },
                                             PhysicsContactBody{ pOwnerB->_body, pRecordB->_userData, false, false, pOwnerB->_material }, point, normal, 0.0f );
        }
        for ( int32 eventIndex = 0; eventIndex < contactEvents.endCount; ++eventIndex )
        {
            const b2ContactEndTouchEvent& event = contactEvents.endEvents[eventIndex];
            _contactTracker.endSubContact( findHandleOfShape( event.shapeIdA ), findHandleOfShape( event.shapeIdB ) );
        }
        // 부딪힘(hit): 다가오던 속도로 충격량을 어림한다. 유효 질량 × 속도 × (1 + 반발)이며, Jolt 의 `EstimateCollisionResponse` 에 해당한다. Box2D 의 시작은
        // 투기적 접촉(아직 떨어져 있다)에서도 발생하고 그 매니폴드는 풀기 전이라, 충돌의 크기는 이 이벤트가 가장 정확하다.
        for ( int32 eventIndex = 0; eventIndex < contactEvents.hitCount; ++eventIndex )
        {
            const b2ContactHitEvent& event    = contactEvents.hitEvents[eventIndex];
            const PhysicsBodyHandle  bodyA    = findHandleOfShape( event.shapeIdA );
            const PhysicsBodyHandle  bodyB    = findHandleOfShape( event.shapeIdB );
            const BodyRecord*        pRecordA = findBody( bodyA );
            const BodyRecord*        pRecordB = findBody( bodyB );
            if ( pRecordA == nullptr || pRecordB == nullptr )
                continue;
            const float32 massA        = b2Body_GetMass( pRecordA->_bodyID );
            const float32 massB        = b2Body_GetMass( pRecordB->_bodyID );
            const float32 inverseMass  = ( massA > 0.0f ? 1.0f / massA : 0.0f ) + ( massB > 0.0f ? 1.0f / massB : 0.0f );
            const float32 restitutionA = b2Shape_IsValid( event.shapeIdA ) ? b2Shape_GetRestitution( event.shapeIdA ) : 0.0f;
            const float32 restitutionB = b2Shape_IsValid( event.shapeIdB ) ? b2Shape_GetRestitution( event.shapeIdB ) : 0.0f;
            const float32 restitution  = restitutionA > restitutionB ? restitutionA : restitutionB;
            const float32 impulse      = inverseMass > 0.0f ? event.approachSpeed * ( 1.0f + restitution ) / inverseMass : 0.0f;
            _contactTracker.persistSubContact( bodyA, bodyB, Box2DUtil::toEngine( event.point ), Box2DUtil::toEngine( event.normal ), impulse );
        }

        const b2SensorEvents sensorEvents = b2World_GetSensorEvents( _worldID );
        for ( int32 eventIndex = 0; eventIndex < sensorEvents.beginCount; ++eventIndex )
        {
            const b2SensorBeginTouchEvent& event    = sensorEvents.beginEvents[eventIndex];
            const PhysicsBodyHandle        sensor   = findHandleOfShape( event.sensorShapeId );
            const PhysicsBodyHandle        visitor  = findHandleOfShape( event.visitorShapeId );
            const BodyRecord*              pSensor  = findBody( sensor );
            const BodyRecord*              pVisitor = findBody( visitor );
            if ( pSensor == nullptr || pVisitor == nullptr )
                continue;
            // 트리거 표시는 바디의 뜻(`_bTrigger`)을 싣는다 — 겹침 전용 센서(막는 2D 콜라이더)는 트리거가 아니다. 센서끼리는 서로를 보므로 쌍 하나가 셰이프 쌍 둘이다
            // (추적기가 바디 쌍 하나로 센다).
            _contactTracker.beginSubContact( PhysicsContactBody{ sensor, pSensor->_userData, pSensor->_bTrigger, pSensor->_bOverlapOnly },
                                             PhysicsContactBody{ visitor, pVisitor->_userData, pVisitor->_bTrigger, pVisitor->_bOverlapOnly }, float2{}, float2{}, 0.0f );
        }
        for ( int32 eventIndex = 0; eventIndex < sensorEvents.endCount; ++eventIndex )
        {
            const b2SensorEndTouchEvent& event = sensorEvents.endEvents[eventIndex];
            _contactTracker.endSubContact( findHandleOfShape( event.sensorShapeId ), findHandleOfShape( event.visitorShapeId ) );
        }

        // 시작 · 끝은 거르지 않는다 — Box2D 는 상태가 바뀔 때만 알려, 버리면 추적기가 Box2D 와 어긋난다.
        _contactTracker.flushEvents( _listContactEvent, [this]( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB )
        { return isContactStepped( bodyA, bodyB ); } );
        // 유지의 충격량은 그 스텝에 푼 접촉 충격량이다(쉬는 상자는 무게 × 스텝). 3D(Jolt 의 유지 어림값)와 같은 의미다.
        for ( PhysicsContactEvent2D& event : _listContactEvent )
        {
            if ( event._phase == PhysicsContactPhase::Stay && event.isOverlap() == false )
                event._impulse = computePairImpulse( event._bodyA, event._bodyB );
        }
        fillContactVelocity();
    }

    void Box2DPhysicsScene::fillContactVelocity()
    {
        // 접점 속도 = 선속도 + 각속도 × (접점 − 질량 중심). 2D 의 각속도는 z 축 스칼라라 ω × r = ( −ω r.y, ω r.x ) 다.
        const auto computePointVelocity = [this]( PhysicsBodyHandle body, const float2& point, float2& outLinear ) -> float2
        {
            const BodyRecord* const pRecord = findBody( body );
            if ( pRecord == nullptr || B2_IS_NULL( pRecord->_bodyID ) )
            {
                outLinear = float2{};
                return float2{};
            }
            outLinear             = Box2DUtil::toEngine( b2Body_GetLinearVelocity( pRecord->_bodyID ) );
            const float32 angular = b2Body_GetAngularVelocity( pRecord->_bodyID );
            const float2  arm     = point - Box2DUtil::toEngine( b2Body_GetWorldCenter( pRecord->_bodyID ) );
            return outLinear + float2{ -angular * arm._y, angular * arm._x };
        };
        for ( PhysicsContactEvent2D& event : _listContactEvent )
        {
            if ( event.isOverlap() || event._phase == PhysicsContactPhase::End )
                continue;
            float2       linearA{};
            float2       linearB{};
            const float2 pointA           = computePointVelocity( event._bodyA, event._point, linearA );
            const float2 pointB           = computePointVelocity( event._bodyB, event._point, linearB );
            event._relativeVelocity       = pointB - pointA;
            event._relativeLinearVelocity = linearB - linearA;
        }
    }

    // 출처: https://github.com/erincatto/box2d/blob/v3.2.0/include/box2d/base.h (`b2SetAllocator` — "These should be set during application startup")
    void PhysicsBackend::initialize2D()
    {
        b2SetAllocator( &Box2DPhysicsSceneInternal::allocate, &Box2DPhysicsSceneInternal::free );
    }

    // 2D 백엔드(Box2D v3)의 입구. 월드마다 상태가 따로라 전역에서 할 일은 할당기 걸기(`initialize2D`) 하나다. 월드는 기본으로 한 스레드로 돈다.
    // Box2D 의 솔버 태스크는 워커들이 동시에 돌며 바쁘게 기다리므로(스테이지 동기화), 엔진의 공유 작업 풀에 넘기면 다른 일을 할 워커가 묶인다. 바디가 수천이면 설정(`PhysicsSettings::_workerCount2D`)으로 씬마다 전용 워커를 붙인다(`Box2DWorkerPool`).
    unique_ptr<IPhysicsScene2D> PhysicsBackend::createScene2D( const PhysicsSettings& settings )
    {
        return make_unique<Box2DPhysicsScene>( settings, EngineThreadAccess::getKey() );
    }

    // --- 관절 -------------------------------------------------------------------------------------------------------------

    PhysicsJointHandle Box2DPhysicsScene::createJointImpl( const PhysicsJointDesc2D& desc )
    {
        const BodyRecord* pRecordA    = findBody( desc._bodyA );
        const BodyRecord* pRecordB    = desc._bodyB.isValid() ? findBody( desc._bodyB ) : nullptr;
        const bool        bBodyBStale = desc._bodyB.isValid() && pRecordB == nullptr;
        if ( pRecordA == nullptr || bBodyBStale )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.CreateJointBodyHandleStale", "createJoint: a body handle is stale" );
            return PhysicsJointHandle{};
        }
        const b2BodyId bodyIDA = pRecordA->_bodyID;
        const b2BodyId bodyIDB = pRecordB != nullptr ? pRecordB->_bodyID : _groundBodyID;
        const b2Vec2   anchor  = Box2DUtil::toBox2D( desc._anchor );

        const b2JointId jointID = Box2DPhysicsSceneInternal::createJointOfType( _worldID, desc, bodyIDA, bodyIDB, anchor );
        if ( B2_IS_NULL( jointID ) )
            return PhysicsJointHandle{};
        JointRecord record;
        record._jointID = jointID;
        record._bodyA   = desc._bodyA;
        record._bodyB   = desc._bodyB;
        record._type    = desc._type;
        if ( record.isTwoLoadPulley() )
        {
            record._wheelA        = b2Body_GetLocalPoint( _groundBodyID, Box2DUtil::toBox2D( desc._fixedPointA ) );
            record._wheelB        = b2Body_GetLocalPoint( _groundBodyID, Box2DUtil::toBox2D( desc._fixedPointB ) );
            record._minRopeLength = Box2DPhysicsSceneInternal::computeMinRopeLength( desc );
            record._maxRopeLength = Box2DPhysicsSceneInternal::computeMaxRopeLength( desc );
        }
        const PhysicsJointHandle handle = PhysicsJointHandle::fromSlot( _joints.insert( record ) );
        setJointMotor( handle, desc._motor );
        return handle;
    }

    void Box2DPhysicsScene::destroyJoint( PhysicsJointHandle joint )
    {
        JointRecord record;
        if ( _joints.take( joint.getSlot(), record ) == false )
            return;
        if ( b2Joint_IsValid( record._jointID ) )
        {
            b2Joint_WakeBodies( record._jointID );
            b2DestroyJoint( record._jointID );
        }
    }

    bool Box2DPhysicsScene::isJointValid( PhysicsJointHandle joint ) const
    {
        return _joints.find( joint.getSlot() ) != nullptr;
    }

    void Box2DPhysicsScene::setJointMotor( PhysicsJointHandle joint, const PhysicsJointMotor& motor )
    {
        const JointRecord* pRecord = _joints.find( joint.getSlot() );
        if ( pRecord == nullptr || b2Joint_IsValid( pRecord->_jointID ) == false )
            return;
        const b2JointId jointID   = pRecord->_jointID;
        const bool      bOff      = motor._mode == PhysicsMotorMode::Off || motor._maxForce <= 0.0f;
        const bool      bVelocity = bOff == false && motor._mode == PhysicsMotorMode::Velocity;
        const bool      bPosition = bOff == false && motor._mode == PhysicsMotorMode::Position;
        switch ( pRecord->_type )
        {
            case PhysicsJointType::Hinge:
            {
                b2RevoluteJoint_EnableMotor( jointID, bVelocity );
                b2RevoluteJoint_SetTargetMotorSpeed( jointID, bVelocity ? motor._target : 0.0f );
                b2RevoluteJoint_SetMaxMotorTorque( jointID, motor._maxForce );
                b2RevoluteJoint_EnableSpring( jointID, bPosition );
                b2RevoluteJoint_SetSpringHertz( jointID, Box2DPhysicsSceneInternal::kPositionMotorHertz );
                b2RevoluteJoint_SetSpringDampingRatio( jointID, Box2DPhysicsSceneInternal::kPositionMotorDampingRatio );
                if ( bPosition )
                    b2RevoluteJoint_SetTargetAngle( jointID, motor._target );
                break;
            }
            case PhysicsJointType::Slider:
            {
                b2PrismaticJoint_EnableMotor( jointID, bVelocity );
                b2PrismaticJoint_SetTargetMotorSpeed( jointID, bVelocity ? motor._target : 0.0f );
                b2PrismaticJoint_SetMaxMotorForce( jointID, motor._maxForce );
                b2PrismaticJoint_EnableSpring( jointID, bPosition );
                b2PrismaticJoint_SetSpringHertz( jointID, Box2DPhysicsSceneInternal::kPositionMotorHertz );
                b2PrismaticJoint_SetSpringDampingRatio( jointID, Box2DPhysicsSceneInternal::kPositionMotorDampingRatio );
                if ( bPosition )
                    b2PrismaticJoint_SetTargetTranslation( jointID, motor._target );
                break;
            }
            case PhysicsJointType::Distance:
            {
                b2DistanceJoint_EnableMotor( jointID, bVelocity );
                b2DistanceJoint_SetTargetMotorSpeed( jointID, bVelocity ? motor._target : 0.0f );
                b2DistanceJoint_SetMaxMotorForce( jointID, motor._maxForce );
                break;
            }
            case PhysicsJointType::Fixed:
            case PhysicsJointType::Cone:
            case PhysicsJointType::Pulley:
            {
                return;
            }
        }
        b2Joint_WakeBodies( jointID );
    }

    void Box2DPhysicsScene::driveJointToRotation( PhysicsJointHandle joint, const float32& /*targetRotationA*/, const float32& /*targetRotationB*/, float32 /*maxTorque*/ )
    {
        SW_LOG_ERROR_ID( "PhysicsScene.DriveJointToRotationDrivesConeJoints", "driveJointToRotation drives Cone joints, which 2D physics does not have (joint slot %#) - use setJointMotor on the revolute joint",
                         joint.getSlot().index() );
    }

    float32 Box2DPhysicsScene::getJointPosition( PhysicsJointHandle joint ) const
    {
        const JointRecord* pRecord = _joints.find( joint.getSlot() );
        if ( pRecord == nullptr || b2Joint_IsValid( pRecord->_jointID ) == false )
            return 0.0f;
        switch ( pRecord->_type )
        {
            case PhysicsJointType::Hinge:
                return b2RevoluteJoint_GetCurrentAngle( pRecord->_jointID );
            case PhysicsJointType::Slider:
                return b2PrismaticJoint_GetCurrentTranslation( pRecord->_jointID );
            case PhysicsJointType::Distance:
                return b2DistanceJoint_GetCurrentLength( pRecord->_jointID );
            case PhysicsJointType::Pulley:
                return pRecord->isTwoLoadPulley() ? computeRopeLength( *pRecord ) : b2DistanceJoint_GetCurrentLength( pRecord->_jointID );
            case PhysicsJointType::Fixed:
            case PhysicsJointType::Cone:
                return 0.0f;
        }
        return 0.0f;
    }

    // --- 캐릭터(무버) -----------------------------------------------------------------------------------------------------

    b2Capsule Box2DPhysicsScene::makeMoverCapsule( const CharacterRecord& record, const float2& position ) const
    {
        const PhysicsCharacterDesc2D& desc = record._desc;
        const b2Vec2                  feet = Box2DUtil::toBox2D( position );
        return b2Capsule{
            b2Vec2{feet.x,                           feet.y + desc._radius},
            b2Vec2{feet.x, feet.y + desc._radius + 2.0f * desc._halfHeight},
            desc._radius
        };
    }

    PhysicsCharacterHandle Box2DPhysicsScene::createCharacterImpl( const PhysicsCharacterDesc2D& desc )
    {
        CharacterRecord record;
        record._desc            = desc;
        record._state._position = desc._position;
        // 속 바디 — 트리거(센서)가 캐릭터를 몸으로 느낀다(3D Jolt 속 바디와 같은 자리). 겹침 전용 센서라 무버에 걸리지도, 동적 바디를 밀지도 않는다.
        if ( desc._bInnerBody )
        {
            PhysicsBodyDesc2D body;
            body._listShape.push_back( makeInnerShape( desc ) );
            body._position      = desc._position;
            body._userData      = desc._userData;
            body._type          = PhysicsBodyType::Kinematic;
            body._layer         = desc._layer;
            body._gravityFactor = 0.0f;
            body._bOverlapOnly  = true;
            body._bLockRotation = true;
            record._innerBody   = createBody( body );
        }
        return PhysicsCharacterHandle::fromSlot( _characters.insert( record ) );
    }

    bool Box2DPhysicsScene::setCharacterSizeImpl( PhysicsCharacterHandle character, float32 radius, float32 halfHeight )
    {
        CharacterRecord* pRecord = _characters.find( character.getSlot() );
        if ( pRecord == nullptr )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.SetCharacterSizeStaleCharacter", "setCharacterSize: the character handle is stale" );
            return false;
        }
        // 무버는 이동마다 캡슐을 서술자로 새로 만들므로(`makeMoverCapsule`) 서술자만 고치면 다음 이동부터 새 크기다. 속 바디는 셰이프만 갈아 핸들 · 접촉을 잇는다.
        pRecord->_desc._radius     = radius;
        pRecord->_desc._halfHeight = halfHeight;
        BodyRecord* pInner         = findBody( pRecord->_innerBody );
        if ( pInner == nullptr || pInner->_listShapeID.empty() )
            return true;
        const PhysicsShapeDesc2D shape = makeInnerShape( pRecord->_desc );
        const b2Capsule          capsule{
            b2Vec2{shape._localPosition._x, shape._localPosition._y - shape._halfHeight},
            b2Vec2{shape._localPosition._x, shape._localPosition._y + shape._halfHeight},
            shape._radius
        };
        b2Shape_SetCapsule( pInner->_listShapeID.front(), &capsule );
        pInner->_pListShape = make_shared<const ShapeDescList>( ShapeDescList{ shape } );
        return true;
    }

    PhysicsShapeDesc2D Box2DPhysicsScene::makeInnerShape( const PhysicsCharacterDesc2D& desc )
    {
        PhysicsShapeDesc2D shape;
        shape._type          = PhysicsShapeType2D::Capsule;
        shape._radius        = desc._radius;
        shape._halfHeight    = desc._halfHeight;
        shape._localPosition = float2{ 0.0f, desc._radius + desc._halfHeight };
        return shape;
    }

    void Box2DPhysicsScene::destroyCharacter( PhysicsCharacterHandle character )
    {
        const CharacterRecord* pRecord = _characters.find( character.getSlot() );
        if ( pRecord != nullptr && pRecord->_innerBody.isValid() )
            destroyBody( pRecord->_innerBody );
        _characters.erase( character.getSlot() );
    }

    void Box2DPhysicsScene::moveCharacters( span<const PhysicsCharacterMove2D> listMove, float32 deltaTime )
    {
        for ( const PhysicsCharacterMove2D& move : listMove )
        {
            (void)moveCharacter( move._character, move._velocity, deltaTime * static_cast<float32>( move._stepCount ), CharacterMotionPass::Live );
        }
    }

    // 걸음 종류를 가르지 않는다 — 무버는 바디를 밀지 않아(쓸기뿐이다) 다시 돌려도 세계가 바뀌지 않는다.
    PhysicsCharacterState2D Box2DPhysicsScene::moveCharacter( PhysicsCharacterHandle character, const float2& velocity, float32 deltaTime, CharacterMotionPass /*pass*/ )
    {
        CharacterRecord* pRecord = _characters.find( character.getSlot() );
        if ( pRecord == nullptr )
            return PhysicsCharacterState2D{};
        PhysicsCharacterState2D& state  = pRecord->_state;
        b2QueryFilter            filter = b2DefaultQueryFilter();
        // 카테고리는 막는 셰이프 비트 하나다 — 무버 캐스트는 센서를 거르지 않으므로 센서(트리거 · 겹침 전용 콜라이더)는 그 비트가 없어 걸리지 않는다(`makeFilter`).
        // 레이어는 마스크 쪽 한 방향으로만 거른다(레이어 행렬이 대칭이라 같은 답이다).
        filter.categoryBits = kSolidShapeBit;
        filter.maskBits     = static_cast<uint64_t>( _layers.getLayerMask( pRecord->_desc._layer ) );

        b2CollisionPlane                        arrPlane[Box2DPhysicsSceneInternal::kMaxMoverPlaneCount];
        b2ShapeId                               arrShape[Box2DPhysicsSceneInternal::kMaxMoverPlaneCount];
        Box2DPhysicsSceneInternal::MoverContext context{ arrPlane, arrShape, 0 };
        const float2                            start    = state._position;
        float2                                  position = start;
        // 결정: 움직이는 바닥의 속도는 호출하는 쪽이 아니라 여기서 더한다(3D 와 같다). 직전 스텝에 디딘 바디(`_groundBody`)의 발 밑 점 속도(선속도 + 회전)다.
        // 바디가 사라졌으면(`findBody` 가 null) 실을 것이 없다.
        float2            carriedVelocity{};
        float32           groundYawRate = 0.0f;
        const BodyRecord* pGround       = findBody( state._groundBody );
        if ( pGround != nullptr )
        {
            carriedVelocity = Box2DUtil::toEngine( b2Body_GetWorldPointVelocity( pGround->_bodyID, Box2DUtil::toBox2D( start ) ) );
            groundYawRate   = b2Body_GetAngularVelocity( pGround->_bodyID );
        }
        if ( deltaTime > 0.0f )
        {
            // Box2D 무버는 겹친 면을 모아(`b2World_CollideMover`) 그 면들을 지키는 이동을 풀고(`b2SolvePlanes`), 그만큼 쓸어(`b2World_CastMover`) 옮긴다.
            const float2 target = start + ( velocity + carriedVelocity ) * deltaTime;
            for ( int32 iteration = 0; iteration < Box2DPhysicsSceneInternal::kMoverIterationCount; ++iteration )
            {
                const b2Capsule mover = makeMoverCapsule( *pRecord, position );
                context._planeCount   = 0;
                // 질의 원점은 0 이다 — 무버 · 면 · 접점이 월드 좌표 그대로다.
                b2World_CollideMover( _worldID, b2Pos_zero, &mover, filter, &Box2DPhysicsSceneInternal::collectPlane, &context );
                const b2PlaneSolverResult result   = b2SolvePlanes( Box2DUtil::toBox2D( target - position ), arrPlane, context._planeCount );
                const float32             fraction = b2World_CastMover( _worldID, b2Pos_zero, &mover, result.delta, filter );
                const b2Vec2              delta    = b2MulSV( fraction, result.delta );
                position                           = position + Box2DUtil::toEngine( delta );
                if ( b2LengthSquared( delta ) < Box2DPhysicsSceneInternal::kMoverTolerance * Box2DPhysicsSceneInternal::kMoverTolerance )
                    break;
            }
        }
        // 디딤: 캡슐을 조금 내려 걸리는 면 가운데 걸을 수 있는 기울기가 있는지 본다.
        const b2Capsule probe = makeMoverCapsule( *pRecord, position - float2{ 0.0f, Box2DPhysicsSceneInternal::kGroundProbeDistance } );
        context._planeCount   = 0;
        b2World_CollideMover( _worldID, b2Pos_zero, &probe, filter, &Box2DPhysicsSceneInternal::collectPlane, &context );
        const float32 minGroundNormalY = MathUtil::cos( pRecord->_desc._maxSlopeAngle );
        state._bGrounded               = false;
        state._groundNormal            = float2{};
        state._groundBody              = PhysicsBodyHandle{};
        for ( int32 planeIndex = 0; planeIndex < context._planeCount; ++planeIndex )
        {
            const b2Vec2 normal = arrPlane[planeIndex].plane.normal;
            if ( normal.y >= minGroundNormalY )
            {
                state._bGrounded    = true;
                state._groundNormal = Box2DUtil::toEngine( normal );
                state._groundBody   = findHandleOfUserData( b2Body_GetUserData( b2Shape_GetBody( arrShape[planeIndex] ) ) );
                break;
            }
        }
        state._position        = position;
        state._velocity        = deltaTime > 0.0f ? ( position - start ) * ( 1.0f / deltaTime ) - carriedVelocity : float2{};
        state._carriedVelocity = deltaTime > 0.0f ? carriedVelocity : float2{};
        state._groundYawRate   = groundYawRate;
        if ( pRecord->_innerBody.isValid() )
            moveKinematic( pRecord->_innerBody, position, 0.0f, deltaTime ); // 이어지는 월드 스텝이 속 바디를 그 자리로 옮긴다
        return state;
    }

    void Box2DPhysicsScene::setCharacterPosition( PhysicsCharacterHandle character, const float2& position )
    {
        CharacterRecord* pRecord = _characters.find( character.getSlot() );
        if ( pRecord == nullptr )
            return;
        pRecord->_state._position   = position;
        pRecord->_state._groundBody = PhysicsBodyHandle{}; // 옮긴 직후 한 스텝은 옛 바닥의 속도를 싣지 않는다
        if ( pRecord->_innerBody.isValid() )
            setBodyTransform( pRecord->_innerBody, position, 0.0f );
    }

    void Box2DPhysicsScene::refreshCharacterContacts( PhysicsCharacterHandle character )
    {
        (void)moveCharacter( character, float2{}, 0.0f, CharacterMotionPass::Replay ); // 길이 0 의 이동은 자리를 두고 디딤만 다시 찾는다(무버는 접촉을 이어 쓰지 않는다)
    }

    const PhysicsCharacterState2D* Box2DPhysicsScene::findCharacterState( PhysicsCharacterHandle character ) const
    {
        const CharacterRecord* pRecord = _characters.find( character.getSlot() );
        return pRecord != nullptr ? &pRecord->_state : nullptr;
    }

    // --- 질의 -------------------------------------------------------------------------------------------------------------

    bool Box2DPhysicsScene::raycast( const float2& origin, const float2& direction, float32 maxDistance, const PhysicsQueryFilter& filter, PhysicsCastHit2D& outHit ) const
    {
        Box2DPhysicsSceneInternal::CastContext context;
        context._pScene  = this;
        context._pFilter = &filter;
        b2World_CastRay( _worldID, Box2DUtil::toBox2D( origin ), Box2DUtil::toBox2D( direction * maxDistance ), makeQueryFilter( filter ), &Box2DPhysicsSceneInternal::castResult,
                         &context );
        if ( context._bHit == false )
            return false;
        Box2DPhysicsSceneInternal::fillHit( *this, context._shapeID, context._point, context._normal, context._fraction, maxDistance, &_settings._listMaterial, outHit );
        return true;
    }

    bool Box2DPhysicsScene::shapeCast( const PhysicsShapeDesc2D& shape, const float2& position, const float32& rotation, const float2& direction, float32 maxDistance,
                                       const PhysicsQueryFilter& filter, PhysicsCastHit2D& outHit ) const
    {
        b2ShapeProxy proxy{};
        if ( Box2DPhysicsSceneInternal::tryMakeProxy( shape, position, rotation, proxy ) == false )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.ShapeCastChainCannotCast", "shapeCast: 체인이거나 점이 없거나 상한을 넘는 다각형은 쓸 수 없습니다" );
            return false;
        }
        Box2DPhysicsSceneInternal::CastContext context;
        context._pScene  = this;
        context._pFilter = &filter;
        b2World_CastShape( _worldID, b2Pos_zero, &proxy, Box2DUtil::toBox2D( direction * maxDistance ), makeQueryFilter( filter ), &Box2DPhysicsSceneInternal::castResult, &context );
        if ( context._bHit == false )
            return false;
        Box2DPhysicsSceneInternal::fillHit( *this, context._shapeID, context._point, context._normal, context._fraction, maxDistance, nullptr, outHit );
        return true;
    }

    uint32 Box2DPhysicsScene::raycastAll( const float2& origin, const float2& direction, float32 maxDistance, const PhysicsQueryFilter& filter,
                                          vector<PhysicsCastHit2D>& outListHit ) const
    {
        const size_t                              firstIndex = outListHit.size();
        Box2DPhysicsSceneInternal::CastAllContext context{ this, &filter, &_settings._listMaterial, &outListHit, maxDistance };
        b2World_CastRay( _worldID, Box2DUtil::toBox2D( origin ), Box2DUtil::toBox2D( direction * maxDistance ), makeQueryFilter( filter ),
                         &Box2DPhysicsSceneInternal::castAllResult, &context );
        return PhysicsCastHit2D::keepNearestPerBody( outListHit, firstIndex );
    }

    uint32 Box2DPhysicsScene::shapeCastAll( const PhysicsShapeDesc2D& shape, const float2& position, const float32& rotation, const float2& direction,
                                            float32 maxDistance, const PhysicsQueryFilter& filter, vector<PhysicsCastHit2D>& outListHit ) const
    {
        b2ShapeProxy proxy{};
        if ( Box2DPhysicsSceneInternal::tryMakeProxy( shape, position, rotation, proxy ) == false )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.ShapeCastAllChainCannotCast", "shapeCastAll: 체인이거나 점이 없거나 상한을 넘는 다각형은 쓸 수 없습니다" );
            return 0;
        }
        const size_t                              firstIndex = outListHit.size();
        Box2DPhysicsSceneInternal::CastAllContext context{ this, &filter, nullptr, &outListHit, maxDistance };
        b2World_CastShape( _worldID, b2Pos_zero, &proxy, Box2DUtil::toBox2D( direction * maxDistance ), makeQueryFilter( filter ), &Box2DPhysicsSceneInternal::castAllResult, &context );
        return PhysicsCastHit2D::keepNearestPerBody( outListHit, firstIndex );
    }

    uint32 Box2DPhysicsScene::overlapShape( const PhysicsShapeDesc2D& shape, const float2& position, const float32& rotation, const PhysicsQueryFilter& filter,
                                            vector<PhysicsBodyHandle>& outListBody ) const
    {
        b2ShapeProxy proxy{};
        if ( Box2DPhysicsSceneInternal::tryMakeProxy( shape, position, rotation, proxy ) == false )
        {
            SW_LOG_ERROR_ID( "PhysicsScene.OverlapShapeUnusable", "overlapShape: 체인이거나 점이 없거나 상한을 넘는 다각형은 쓸 수 없습니다" );
            return 0;
        }
        // 찾은 바디를 출력 끝에 바로 붙이고 그 구간만 정렬해 중복을 지운다(호출마다 임시 버퍼를 할당하지 않는다).
        const size_t                              firstIndex = outListBody.size();
        Box2DPhysicsSceneInternal::OverlapContext context{ this, &filter, &outListBody };
        b2World_OverlapShape( _worldID, b2Pos_zero, &proxy, makeQueryFilter( filter ), &Box2DPhysicsSceneInternal::overlapResult, &context );
        const vector<PhysicsBodyHandle>::iterator first = outListBody.begin() + static_cast<ptrdiff_t>( firstIndex );
        VectorUtil::sortRange( first, outListBody.end() );
        outListBody.erase( std::unique( first, outListBody.end() ), outListBody.end() );
        return static_cast<uint32>( outListBody.size() - firstIndex );
    }
} // namespace sw
