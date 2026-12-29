/**
 * @file IPhysicsScene.h
 * @brief 물리 씬 인터페이스입니다(`IPhysicsScene3D`, `IPhysicsScene2D`). 두 차원이 같은 월드(고정 스텝, 중력, 레이어, 접촉 이벤트), 셰이프 · 바디, 관절, 캐릭터, 질의는
 *        `IPhysicsScene<TDimension>` 하나에 두고, 3D 만의 기능(바퀴 차, 소프트 바디, 부력, 시뮬레이션 상태)은 그것을 넓힌 `IPhysicsScene3D` 에만 둡니다.
 * @details 엔진 코드는 이 인터페이스만 본다. 구현은 백엔드 폴더(`Physics/<백엔드>`) 안에 있고, 라이브러리 헤더는 거기서만
 *          include 한다(어느 백엔드인지는 아래 `PhysicsBackend` 설명 한 곳에만 적는다). 백엔드를 바꾸려면 이 인터페이스를 구현한 씬 하나를 만들고 `PhysicsBackend` 를 정의하는 .cpp 를 그 백엔드 것으로 바꾼다
 *          (`PhysicsSubsystem` 은 백엔드 이름을 모른다. `NavMeshBackend` 와 같은 모양).
 *          언리얼 `FPhysScene` · Godot `PhysicsServer3D` 처럼 서버 인터페이스 하나다. 구현이 Jolt(3D) · Box2D(2D) 둘이라 가상 인터페이스를 둔다.
 *
 *          3D 만의 기능. Godot 의 `PhysicsServer2D` 에 소프트 바디 함수가 없는 것처럼 2D 씬에는 그 선언이 없다. 2D 에서 부르면 컴파일 오류이고,
 *          Box2D 구현이 거절 스텁을 들 일이 없다. 상속은 한 줄(`IPhysicsScene3D` → `IPhysicsScene<PhysicsDimension3D>`)이라 vtable 은 하나다.
 *
 *          스레드. 씬 하나는 한 스레드(게임 스레드)에서 다룬다. `step` 안에서만 백엔드가 작업을 나눠 돌린다. step 중에 다른 스레드가 바디를
 *          만들거나 지우면 안 된다. 스텝 밖에서 워커가 읽기만 함께 할 때는 `ScenePhysicsSubsystem::openReadScope` 의 읽기 창(`const IPhysicsScene*`)을 쓰고,
 *          닫아 받은 증표(`WorkerIdleKey`)가 스텝을 연다. const 함수는 씬을 고치지 않으므로 여러 워커가 함께 불러도 된다.
 *
 *          핸들. 무효 핸들이나 지워진 핸들을 받은 함수는 아무것도 하지 않고 false, 0, 기본값을 반환한다(세대가 다르면 지워진 핸들이다).
 *
 *          단위. 미터, 킬로그램, 초, 라디안을 쓴다. 3D 는 +Y 가 위이고, 2D 는 XY 평면에서 각이 Z 축 둘레(반시계가 +)다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Physics/Collision/PhysicsCastHit.h"
#include "Engine/World/Physics/Collision/PhysicsContactTracker.h"
#include "Engine/World/Physics/IPhysicsSceneFwd.h"
#include "Engine/World/Physics/PhysicsBodyDesc.h"
#include "Engine/World/Physics/PhysicsBodyType.h"

namespace sw
{
    class CollisionLayers;
    class IPhysicsDebugRenderer;

    /** @brief 물리 장면 구현이 요구하는 정렬(3D 백엔드 장면의 SIMD 수학 칸, 16 바이트)입니다. 기반 `IPhysicsScene` 이 선언한다(아래 주석). */
    inline constexpr size_t kPhysicsSceneAlignment = 16;

    /**
     * @brief 백엔드가 바디마다 드는 기록의 공통 칸입니다. 백엔드는 이것을 넓혀 자기 바디 id 를 더한다.
     * @details 이 값만 읽는 질의(`getBodyType` · `getBodyLayer` …)와 디버그 선(`IPhysicsDebugRenderer::drawBody`)은 백엔드마다 다시 적지 않는다.
     */
    template <typename TDimension>
    struct PhysicsBodyRecord
    {
        shared_ptr<const vector<typename TDimension::ShapeDesc>> _pListShape;
        uint64                                                   _userData{ 0 };
        PhysicsBodyType                                          _type{ PhysicsBodyType::Dynamic };
        uint8                                                    _layer{ 0 };
        bool                                                     _bTrigger{ false };
        bool                                                     _bEnabled{ SW_TRUE };
    };

    /**
     * @class IPhysicsStepFilter
     * @brief 일부만 흐르는 고정 걸음(`IPhysicsScene::beginPartialStep`)에서 시간이 흐르는 바디를 고릅니다.
     * @details 규칙: 다른 시간의 바디끼리 닿으면, 그 걸음에 시간이 흐르지 않는 쪽은 속도 0 으로 서 있는 벽이고 받은 반작용은 버립니다(1 배속 기준이 없는 상황).
     */
    class IPhysicsStepFilter
    {
    public:
        virtual ~IPhysicsStepFilter() = default;
        /** @brief 사용자 값(소유 오브젝트 id) @p userData 의 바디에 이번 걸음의 시간이 흐르는가입니다. */
        virtual bool isStepped( uint64 userData ) const = 0;
        /**
         * @brief 두 바디 쌍의 접촉이 이번 걸음에 갱신되는가입니다. 한쪽만 흐르면, 흐르는 쪽이 정적이 아니고 (흐르는 쪽이 동적이거나 서 있는 쪽이 동적이 아닐) 때입니다.
         * @details 빠른 캐릭터의 속 바디는 서 있는 트리거를 그 걸음에 밟는다. 흐르는 쪽이 정적이면 백엔드가 쌍을 보지 않으므로(서 있는 바디는 잠든다) 접촉을 떠 두었다가 되돌린다.
         */
        bool isPairStepped( uint64 userDataA, PhysicsBodyType typeA, uint64 userDataB, PhysicsBodyType typeB ) const
        {
            const bool bSteppedA = isStepped( userDataA );
            const bool bSteppedB = isStepped( userDataB );
            if ( bSteppedA == bSteppedB )
                return bSteppedA;
            const PhysicsBodyType steppedType  = bSteppedA ? typeA : typeB;
            const PhysicsBodyType standingType = bSteppedA ? typeB : typeA;
            const bool            bCanReach    = steppedType == PhysicsBodyType::Dynamic || standingType != PhysicsBodyType::Dynamic;
            return steppedType != PhysicsBodyType::Static && bCanReach;
        }
    };

    /**
     * @brief 물리 씬 하나입니다. 차원 트레이트(`PhysicsDimension3D`, `PhysicsDimension2D`)만 다르고 함수는 같습니다.
     * @details 만드는 함수(`createShape` · `createCompoundShape` · `createBody` · `createBodies` · `setBodyShape` · `createJoint` · `createCharacter` ·
     *          `setCharacterSize` · `createWheeledVehicle` · `createSoftBody`)는 비가상 입구다. 서술자 검증(`validate`)을 여기 한 곳에서 하고 통과한 것만
     *          백엔드의 private 가상(`createValid*` · `setValid*`)에 넘긴다. 백엔드를 바꿔도 거절 규칙 · 로그 id 가 같다.
     *          `alignas( 16 )`: 구현(3D 백엔드 장면의 SIMD 수학 칸)이 16 바이트 정렬이다. 기반 포인터(`unique_ptr<IPhysicsScene3D>`)로 지우므로 기반이 같은 정렬을 선언해야
     *          할당 · 해제가 같은 기준(`kUsesAlignedAllocation`)을 본다. wasm32 는 기본 new 정렬이 16 보다 작아 그렇지 않으면 정렬 할당 블록을 일반 해제로 풀었다.
     */
    template <typename TDimension>
    class alignas( kPhysicsSceneAlignment ) IPhysicsScene
    {
    public:
        using Vector         = typename TDimension::Vector;
        using Rotation       = typename TDimension::Rotation;
        using Angular        = typename TDimension::Angular;
        using ShapeDesc      = typename TDimension::ShapeDesc;
        using BodyDesc       = PhysicsBodyDesc<TDimension>;
        using BodyState      = PhysicsBodyState<TDimension>;
        using JointDesc      = PhysicsJointDesc<TDimension>;
        using CharacterDesc  = PhysicsCharacterDesc<TDimension>;
        using CharacterState = PhysicsCharacterState<TDimension>;
        using CharacterMove  = PhysicsCharacterMove<TDimension>;
        using CastHit        = PhysicsCastHit<TDimension>;
        using ContactEvent   = PhysicsContactEvent<TDimension>;

        virtual ~IPhysicsScene() = default;

        /** @brief 이 차원이 시뮬레이션 상태를 뜨고 되돌리는지입니다(Jolt `PhysicsSystem::SaveState`). 2D 는 거짓이다(Box2D v3 에 없다). 차원을 모르는 코드가 리플레이 키에 접촉이 실리는지 물을 때 쓴다. */
        static constexpr bool supportsSimulationState() { return TDimension::kSupportsSimulationState; }

        // --- 시뮬레이션 ---------------------------------------------------------------------------------------------------

        /**
         * @brief 고정 스텝 하나를 진행합니다. 접촉 이벤트는 이 스텝의 것으로 바뀝니다(`getContactEvents`).
         * @details 가변 프레임 시간은 호출하는 쪽이 `FixedStepTimer` 로 고정 스텝 수로 바꾼다. 같은 스텝 크기와 같은 입력이면 같은 결과가 나온다.
         */
        virtual void step( float32 fixedDeltaTime ) = 0;
        /**
         * @brief 다음 `step` 하나를 일부만 흐르게 합니다. `endPartialStep` 까지 @p filter 가 흐르지 않는다고 한 바디는 속도 0 으로 서고, 끝에 자세 · 속도 · 접촉 상태가 되돌아옵니다.
         * @details 객체 시계가 세계보다 빠를 때 그 객체만 추가 걸음을 받게 하는 자리입니다. @p filter 는 `endPartialStep` 까지 살아야 합니다. 바디에 힘을 거는 훅보다 먼저 부릅니다.
         */
        virtual void beginPartialStep( const IPhysicsStepFilter& filter ) = 0;
        /** @brief 서 있던 바디를 `beginPartialStep` 때의 상태로 되돌립니다. 그 사이에 받은 힘 · 충격은 버립니다. */
        virtual void endPartialStep() = 0;
        /** @brief 마지막 `step` 이 낸 접촉과 트리거 이벤트를 반환합니다(결정적 순서, `PhysicsContactTracker`). 다음 `step` 까지 그대로입니다. */
        virtual const vector<ContactEvent>& getContactEvents() const = 0;
        /**
         * @brief 사용자 값 @p userData 를 실은 바디가 낀 쌍이 유지 이벤트를 낼지 정합니다. 처음에는 아무도 듣지 않아 유지가 나오지 않습니다(시작 · 끝은 늘 나온다).
         * @details 언리얼 `bNotifyRigidBodyCollision` · Godot `contact_monitor` 처럼 켠 쪽만 알린다. 듣지 않는 쌍은 유지 값(충격량 어림)도 구하지 않는다(감사 S-1).
         *          바디가 아니라 사용자 값에 걸어 같은 값으로 다시 지은 바디도 따라간다. step 사이에 부릅니다.
         */
        virtual void   setContactStayListener( uint64 userData, bool bListen ) = 0;
        virtual void   setGravity( const Vector& gravity )                     = 0;
        virtual Vector getGravity() const                                      = 0;
        /** @brief 레이어끼리의 충돌 행렬을 바꿉니다(`PhysicsSettings::makeCollisionLayers`). 이미 있는 바디에도 다음 스텝부터 적용됩니다. */
        virtual void setLayerCollision( const CollisionLayers& layers ) = 0;
        /** @brief 지금 쓰는 레이어 충돌 행렬입니다(`setLayerCollision` 이 마지막으로 준 것, 처음에는 설정 표의 것). */
        virtual const CollisionLayers& getLayerCollision() const = 0;
        /** @brief 바디마다 셰이프를 선으로 냅니다(`IPhysicsDebugRenderer`). */
        virtual void drawDebug( IPhysicsDebugRenderer& renderer ) const = 0;

        // --- 셰이프 — Jolt `BodyInterface`, 언리얼 Chaos `FPhysicsInterface` 자리 -------------------------------------------------

        /**
         * @brief 셰이프 여럿을 미리 만들어 둡니다(둘 이상이면 컴파운드). 바디 서술자의 `_sharedShape` 로 여러 바디가 나눠 씁니다.
         * @details 같은 형태의 바디를 대량으로 만들 때(파편, 탄피) 볼록 껍질과 메시를 바디마다 다시 만들지 않게 한다. 셰이프를 지운 뒤에도 그것을 쓰는
         *          바디는 그대로 살아 있다(백엔드가 참조를 센다). @p material 은 셰이프가 재질을 지정하지 않았을 때의 재질 이름이다. 목록이 비면 오류를 남기고 무효 핸들이다.
         */
        PhysicsShapeHandle createShape( span<const ShapeDesc> listShape, const hashed_string& material )
        {
            return BodyDesc::validateShapes( listShape ) ? createShapeImpl( listShape, material ) : PhysicsShapeHandle{};
        }
        /**
         * @brief 이미 만든 셰이프 여럿을 바디 원점에 그대로 묶은 컴파운드를 만듭니다(자식의 로컬 위치와 재질은 자식의 것을 씁니다).
         * @details 자식의 볼록 껍질을 다시 만들지 않는다. 파괴 조각처럼 잎 셰이프를 미리 만들어 두고, 갈라지는 덩어리마다 묶을 때 쓴다.
         *          자식이 없거나, 무효이거나 지운 자식이 있으면 오류를 남기고 무효 핸들을 반환한다. 자식을 지워도 컴파운드는 그대로 살아 있다.
         */
        PhysicsShapeHandle createCompoundShape( span<const PhysicsShapeHandle> listChild )
        {
            return BodyDesc::validateCompoundChildren( listChild ) ? createCompoundShapeImpl( listChild ) : PhysicsShapeHandle{};
        }
        virtual void destroyShape( PhysicsShapeHandle shape ) = 0;

        // --- 바디 — 유니티 `Rigidbody` 자리 ----------------------------------------------------------------------------------

        /** @brief 바디 하나를 만들어 시뮬레이션에 넣습니다. 셰이프가 없거나 만들 수 없으면 오류를 남기고 무효 핸들입니다. */
        PhysicsBodyHandle createBody( const BodyDesc& desc ) { return desc.validate() ? createBodyImpl( desc ) : PhysicsBodyHandle{}; }
        /**
         * @brief 바디 여럿을 한 번에 만듭니다. @p outListBody 에 서술자 순서대로 핸들을 붙입니다(실패한 항목은 무효 핸들).
         * @details 백엔드가 묶어서 넣는다(Jolt `AddBodiesPrepare/Finalize`, 넓은 단계 트리를 한 번만 고친다). 파괴나 래그돌처럼 수십에서 수천 개를 한
         *          프레임에 만들 때 쓴다.
         */
        void         createBodies( span<const BodyDesc> listDesc, vector<PhysicsBodyHandle>& outListBody );
        virtual void destroyBody( PhysicsBodyHandle body ) = 0;
        /** @brief 바디 여럿을 한 번에 지웁니다. 그 바디들의 접촉은 다음 이벤트 배치에서 끝납니다. 붙은 관절도 함께 지웁니다. */
        virtual void   destroyBodies( span<const PhysicsBodyHandle> listBody ) = 0;
        bool           isBodyValid( PhysicsBodyHandle body ) const { return findBody( body ) != nullptr; }
        virtual uint32 getBodyCount() const = 0;
        /** @brief 바디의 공통 기록입니다. 없는 바디면 nullptr 이고, 다음에 바디를 만들거나 지울 때까지만 씁니다. */
        virtual const PhysicsBodyRecord<TDimension>* findBody( PhysicsBodyHandle body ) const = 0;
        /**
         * @brief 바디를 지우지 않고 셰이프를 @p listShape 로 바꿉니다. 핸들 · 자세 · 속도 · 관절이 그대로이고, 새 셰이프로도 닿아 있는 쌍은 접촉이 이어집니다.
         * @details 배율이 바뀐 콜라이더가 쓴다(바디를 다시 지으면 핸들이 바뀌어 닿아 있던 쌍마다 끝 → 시작 한 쌍이 난다, 감사 S-4). 떨어진 쌍만 다음 step 에
         *          끝난다. 질량은 새 셰이프로 다시 센다(@p mass 가 0 보다 크면 그 질량). @p material 은 셰이프가 재질을 지정하지 않았을 때의 재질이다.
         *          Jolt `BodyInterface::SetShape`, Godot `PhysicsServer3D::body_set_shape`, 언리얼 `FBodyInstance::UpdateBodyScale` 자리다.
         *          지을 수 없는 셰이프(빈 목록, 동적 바디의 삼각 메시, 없는 재질, 껍질이 없는 다각형)면 오류를 남기고 false 다. 그 바디는 옛 셰이프이거나
         *          일부만 붙었을 수 있으니 부르는 쪽이 바디를 놓는다.
         */
        [[nodiscard]] bool setBodyShape( PhysicsBodyHandle body, span<const ShapeDesc> listShape, const hashed_string& material, float32 mass )
        {
            return BodyDesc::validateShapes( listShape ) && setBodyShapeImpl( body, listShape, material, mass );
        }
        /** @brief 바디를 시뮬레이션에서 빼거나 다시 넣습니다. 지우지는 않으며, 풀에 넣어 둔 파편을 다시 쓸 때 씁니다. 뺀 바디는 질의와 접촉에서 제외됩니다. */
        virtual void setBodyEnabled( PhysicsBodyHandle body, bool bEnabled ) = 0;
        bool         isBodyEnabled( PhysicsBodyHandle body ) const
        {
            const PhysicsBodyRecord<TDimension>* const pRecord = findBody( body );
            return pRecord != nullptr && pRecord->_bEnabled;
        }

        /**
         * @brief 마지막 `step` 동안 깨어 있던(움직였을 수 있는) 바디입니다. 핸들 순서이고 다음 `step` 까지 그대로입니다.
         * @details 스텝 앞이나 뒤에 깨어 있던 바디를 모두 든다. 이 스텝에 잠든 바디(마지막으로 조금 움직였다)와 이 스텝에 깨어난 바디가 빠지지 않는다.
         *          정적 바디와 내내 잠든 바디는 들지 않는다. 바디 자세를 읽는 쪽(`ScenePhysicsSubsystem`)은 이 목록만 돌아 잠든 · 정적 바디마다 스텝마다
         *          백엔드를 부르지 않는다(Jolt `GetActiveBodies`, Box2D 바디 이동 이벤트, 유니티 · 언리얼의 활성 바디 목록과 같은 자리).
         */
        virtual const vector<PhysicsBodyHandle>& getMovedBodies() const                                                                          = 0;
        virtual bool                             tryGetBodyTransform( PhysicsBodyHandle body, Vector& outPosition, Rotation& outRotation ) const = 0;
        /**
         * @brief 바디 @p listBody 의 자세 · 속도를 같은 자리의 @p outListState 에 씁니다(두 길이가 같아야 한다).
         * @details 스텝이 끝난 뒤 씬을 고치는 호출이 없는 동안 여러 스레드가 겹치지 않는 구간을 동시에 불러도 된다. 바디마다 잠그거나 백엔드를 세 번
         *          부르지 않는다(Jolt `GetBodyLockInterfaceNoLock`, 언리얼 Chaos 결과 버퍼 · 유니티 물리 결과의 일괄 읽기 자리). 없는 바디는 호출자의
         *          오류다. 움직인 바디 목록(`getMovedBodies`)에서 주인이 확인한 핸들만 넘긴다.
         */
        virtual void readBodyStates( span<const PhysicsBodyHandle> listBody, span<BodyState> outListState ) const = 0;
        /** @brief 바디를 그 위치로 옮깁니다(순간이동). 그 사이를 쓸지 않고 바디를 깨웁니다. */
        virtual void setBodyTransform( PhysicsBodyHandle body, const Vector& position, const Rotation& rotation ) = 0;
        /**
         * @brief 모든 바디 · 캐릭터 · 소프트 바디를 @p delta 만큼 옮깁니다(월드 원점 이동, 스텝 밖에서 부른다). 깨우지 않고 속도 · 접촉은 그대로입니다.
         * @details 컴포넌트가 주인이 아닌 바디(래그돌 · 파편 · 천 · 지형 청크)도 함께 옮는다. 컴포넌트의 순간이동은 뒤에 같은 자리를 다시 적을 뿐이다. PhysX `PxScene::applyWorldOffset` 자리.
         */
        virtual void applyWorldOffset( const Vector& delta ) = 0;
        /** @brief 키네마틱 바디가 @p deltaTime 뒤에 목표 자세에 닿도록 속도를 줍니다(밀린 동적 바디가 그 속도를 받는다). */
        virtual void moveKinematic( PhysicsBodyHandle body, const Vector& targetPosition, const Rotation& targetRotation, float32 deltaTime ) = 0;

        virtual Vector  getLinearVelocity( PhysicsBodyHandle body ) const                     = 0;
        virtual void    setLinearVelocity( PhysicsBodyHandle body, const Vector& velocity )   = 0;
        virtual Angular getAngularVelocity( PhysicsBodyHandle body ) const                    = 0;
        virtual void    setAngularVelocity( PhysicsBodyHandle body, const Angular& velocity ) = 0;
        /**
         * @brief 바디 표면이 @p velocity(월드, m/s)로 흐르는 것처럼 접촉 마찰을 풉니다(컨베이어 — Jolt `ContactSettings::mRelativeLinearSurfaceVelocity`,
         *        Box2D `b2SurfaceMaterial::tangentSpeed`, Godot `constant_linear_velocity`). 바디는 움직이지 않고, 0 이면 끕니다. 잠든 상대는 깨우지 않는다.
         */
        virtual void setBodySurfaceVelocity( PhysicsBodyHandle body, const Vector& velocity ) = 0;
        /** @brief 다음 스텝 동안 힘을 줍니다(무게 중심, 뉴턴). */
        virtual void addForce( PhysicsBodyHandle body, const Vector& force ) = 0;
        /** @brief 충격량을 바로 줍니다(무게 중심, 뉴턴초). */
        virtual void addImpulse( PhysicsBodyHandle body, const Vector& impulse ) = 0;
        /** @brief 충격량을 월드 점 @p point 에 줍니다(회전도 생긴다). */
        virtual void addImpulseAtPoint( PhysicsBodyHandle body, const Vector& impulse, const Vector& point ) = 0;
        virtual void addTorque( PhysicsBodyHandle body, const Angular& torque )                              = 0;

        virtual void    setBodyType( PhysicsBodyHandle body, PhysicsBodyType type ) = 0;
        PhysicsBodyType getBodyType( PhysicsBodyHandle body ) const
        {
            const PhysicsBodyRecord<TDimension>* const pRecord = findBody( body );
            return pRecord != nullptr ? pRecord->_type : PhysicsBodyType::Static;
        }
        virtual void setBodyLayer( PhysicsBodyHandle body, uint8 layer ) = 0;
        uint8        getBodyLayer( PhysicsBodyHandle body ) const
        {
            const PhysicsBodyRecord<TDimension>* const pRecord = findBody( body );
            return pRecord != nullptr ? pRecord->_layer : 0;
        }
        virtual void    setGravityFactor( PhysicsBodyHandle body, float32 factor ) = 0;
        virtual float32 getBodyMass( PhysicsBodyHandle body ) const                = 0;
        virtual bool    isBodySleeping( PhysicsBodyHandle body ) const             = 0;
        virtual void    wakeBody( PhysicsBodyHandle body )                         = 0;
        uint64          getBodyUserData( PhysicsBodyHandle body ) const
        {
            const PhysicsBodyRecord<TDimension>* const pRecord = findBody( body );
            return pRecord != nullptr ? pRecord->_userData : 0;
        }
        /** @brief 바디가 트리거(`PhysicsBodyDesc::_bTrigger`)로 만들어졌으면 true 입니다. 겹침 전용 바디(`_bOverlapOnly`)는 트리거가 아닙니다. 없는 바디는 false 입니다. */
        bool isBodyTrigger( PhysicsBodyHandle body ) const
        {
            const PhysicsBodyRecord<TDimension>* const pRecord = findBody( body );
            return pRecord != nullptr && pRecord->_bTrigger;
        }
        /** @brief 두 바디의 충돌을 켜거나 끕니다(`PhysicsPairFilter`). 레이어 테이블보다 좁은 예외입니다. */
        virtual void setPairCollisionEnabled( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB, bool bCollide ) = 0;

        // --- 관절 — 언리얼 Chaos 의 구속(`FConstraintInstance`), 유니티의 `Joint` 자리 ----------------------------------------

        /**
         * @brief 이 차원이 @p type 관절을 만들 수 있는지 봅니다(차원 트레이트가 정한다. 2D 는 Cone 을 만들지 않는다).
         * @details `createJoint` 의 계약이다. 구현은 이 질의가 참인 종류를 모두 만들어야 하고, 거짓인 종류만 거절할 수 있다.
         */
        static constexpr bool supportsJoint( PhysicsJointType type ) { return TDimension::supportsJoint( type ); }
        /** @brief 관절을 만듭니다. `supportsJoint` 가 거짓인 종류(`PhysicsJointDesc::validate`)거나 바디가 무효면 오류를 남기고 무효 핸들입니다. */
        PhysicsJointHandle createJoint( const JointDesc& desc ) { return desc.validate() ? createJointImpl( desc ) : PhysicsJointHandle{}; }
        virtual void       destroyJoint( PhysicsJointHandle joint )       = 0;
        virtual bool       isJointValid( PhysicsJointHandle joint ) const = 0;
        /** @brief 모터를 바꿉니다(Hinge, Slider, Distance). */
        virtual void setJointMotor( PhysicsJointHandle joint, const PhysicsJointMotor& motor ) = 0;
        /** @brief Hinge 면 현재 각(라디안), Slider 면 현재 거리, Distance 면 현재 길이를 반환합니다. 나머지는 0 입니다. */
        virtual float32 getJointPosition( PhysicsJointHandle joint ) const = 0;
        /**
         * @brief Cone 관절의 스윙 · 비틀림 모터로 두 바디의 상대 자세를 목표(@p targetRotationA 에 대한 @p targetRotationB, 둘 다 월드)로 끕니다(파워드 래그돌).
         * @details 언리얼 Physical Animation 의 각 구동 · 유니티 ConfigurableJoint 의 targetRotation 자리다. 상대 자세만 쓰므로 몸 전체의 자리는 중력 · 충돌이 정한다.
         *          @p maxTorque(뉴턴미터)가 0 이하면 모터를 끈다(축 늘어진 래그돌). Cone 이 아닌 관절이면 오류를 남기고 아무것도 하지 않는다(2D 에는 Cone 이 없다).
         */
        virtual void driveJointToRotation( PhysicsJointHandle joint, const Rotation& targetRotationA, const Rotation& targetRotationB, float32 maxTorque ) = 0;

        // --- 캐릭터 — 언리얼 `UCharacterMovementComponent` 의 쓸기 이동, 유니티 `CharacterController` 자리 ------------------------

        /** @brief 캐릭터를 만듭니다. 캡슐을 지을 수 없으면(`PhysicsCharacterDesc::validate`) 오류를 남기고 무효 핸들입니다. */
        PhysicsCharacterHandle createCharacter( const CharacterDesc& desc ) { return desc.validate() ? createCharacterImpl( desc ) : PhysicsCharacterHandle{}; }
        virtual void           destroyCharacter( PhysicsCharacterHandle character ) = 0;
        /**
         * @brief 캐릭터를 @p velocity 로 @p deltaTime 만큼 움직입니다. 벽에서 미끄러지고, 턱(`_stepHeight`)을 오르고, 가파른 비탈(`_maxSlopeAngle`)은
         *        벽처럼 막습니다. 중력은 넣지 않으므로 호출하는 쪽이 속도에 더해야 합니다. 스텝을 기다리지 않고 바로 움직입니다.
         * @details 움직이는 바닥(Kinematic · 동적 바디) 위에 서 있으면 그 바닥의 속도(선속도와 회전이 발 밑에 만드는 속도)를 구현이 알아서 더하므로
         *          @p velocity 는 바닥 기준 속도다. 딛고 선 바디는 상태의 `_groundBody` 로 나간다.
         */
        virtual CharacterState moveCharacter( PhysicsCharacterHandle character, const Vector& velocity, float32 deltaTime ) = 0;
        /**
         * @brief 캐릭터 여럿을 한 번에 @p deltaTime 만큼 움직입니다. 밀기 · 상태 확정은 목록 차례입니다. 결과는 `tryGetCharacterState` 로 읽습니다. 없는 캐릭터의 칸은 건너뜁니다.
         * @details 씬이 스텝마다 캐릭터 이동을 모아 한 번 부른다(`ScenePhysicsSubsystem::queueCharacterMove`, 감사 S-8). 유니티 DOTS 캐릭터 컨트롤러 잡 · 언리얼 Mover 의
         *          일괄 갱신 자리다. Jolt 는 청크로 나눠 병렬로 옮기므로 캐릭터끼리는 부르기 전 자리를 본다(`moveCharacter` 를 차례로 부른 것과 다르다). Box2D 는 차례로 돈다.
         */
        virtual void moveCharacters( span<const CharacterMove> listMove, float32 deltaTime ) = 0;
        /**
         * @brief `moveCharacter` 와 같은 이동이되 닿은 동적 바디를 밀거나 디딘 바디를 누르지 않습니다. 되감은 입력을 다시 돌리는 이동(네트워크 예측)이 세계를 여러 번 밀지 않게 한다.
         * @details 언리얼 `UCharacterMovementComponent` 가 저장한 이동을 다시 돌리는 동안(`bClientUpdating`) 물리 충격을 주지 않는 자리다.
         */
        virtual CharacterState replayCharacterMove( PhysicsCharacterHandle character, const Vector& velocity, float32 deltaTime ) = 0;
        virtual void           setCharacterPosition( PhysicsCharacterHandle character, const Vector& position )                   = 0;
        /**
         * @brief 지금 자리에서 닿은 것 · 디딘 바닥을 새로 찾고 속도를 지웁니다(옮기지 않는다). `setCharacterPosition` 뒤에 부르면 그 자리의 상태가 (자리, 세계)만의 함수가 된다.
         * @details 이동은 직전 이동의 접촉(디딤)을 이어 쓰므로, 상태를 되돌린 뒤 이것을 불러야 "되감아 다시 돌리기 = 이어 돌리기" 다(Jolt `CharacterVirtual::RefreshContacts`).
         */
        virtual void refreshCharacterContacts( PhysicsCharacterHandle character ) = 0;
        /**
         * @brief 캐릭터를 지우지 않고 캡슐 크기를 바꿉니다. 자리 · 디딘 바닥 · 속 바디(`_bInnerBody`)의 핸들과 접촉이 이어집니다.
         * @details 배율이 바뀐 컨트롤러가 쓴다(다시 만들면 속 바디의 쌍마다 끝 → 시작이 난다, 감사 S-4). 커진 캡슐이 벽에 묻혀도 바꾼다. 다음 이동이 밀어낸다.
         *          언리얼 `UCapsuleComponent::SetCapsuleSize`, 유니티 `CharacterController.radius` · `height`, Jolt `CharacterVirtual::SetShape` 자리다.
         *          지을 수 없는 크기(0 이하)거나 없는 캐릭터면 오류를 남기고 false 이고, 부르는 쪽이 캐릭터를 놓는다.
         */
        [[nodiscard]] bool setCharacterSize( PhysicsCharacterHandle character, float32 radius, float32 halfHeight )
        {
            return CharacterDesc::validateCapsule( radius, halfHeight ) && setCharacterSizeImpl( character, radius, halfHeight );
        }
        bool tryGetCharacterState( PhysicsCharacterHandle character, CharacterState& outState ) const
        {
            const CharacterState* const pState = findCharacterState( character );
            if ( pState == nullptr )
                return false;
            outState = *pState;
            return true;
        }

        // --- 질의 — 유니티 `Physics.Raycast` · `Physics2D.Raycast`, 언리얼 `UWorld::LineTraceSingleByChannel` 자리 ---------------

        /** @brief @p origin 에서 @p direction(정규화)으로 @p maxDistance 까지 처음 닿는 바디입니다. */
        virtual bool raycast( const Vector& origin, const Vector& direction, float32 maxDistance, const PhysicsQueryFilter& filter, CastHit& outHit ) const = 0;
        /** @brief 셰이프를 @p position, @p rotation 에서 @p direction 으로 @p maxDistance 까지 쓸어 처음 닿는 바디를 찾습니다. */
        virtual bool shapeCast( const ShapeDesc& shape, const Vector& position, const Rotation& rotation, const Vector& direction, float32 maxDistance,
                                const PhysicsQueryFilter& filter, CastHit& outHit ) const = 0;
        /**
         * @brief `raycast` 와 같은 광선이 닿는 바디를 모두 @p outListHit 끝에 붙이고 그 수를 돌려줍니다.
         * @details 바디마다 가장 가까운 닿음 하나이고(컴파운드의 서브 셰이프가 여럿 닿아도 하나), 가까운 순서다(`PhysicsCastHit::keepNearestPerBody`).
         *          관통 사격, 시야를 가린 것 모두 찾기에 쓴다. 언리얼 `LineTraceMultiByChannel`(막는 닿음에서 멈추지 않는 형태), 유니티 `RaycastAll` 에 해당한다.
         *          재질 이름은 `raycast` 처럼 채운다.
         *          @p outListHit 는 지우지 않고 끝에 붙이기만 한다(구현은 들어온 크기를 `firstIndex` 로 잡고 그 뒤만 정리한다). 틱마다 부르는 쪽은 지역 벡터를 만들지 말고
         *          멤버 같은 스크래치 벡터를 쥐고 부르기 전에 `clear` 한다 — 용량이 이어져 닿음이 있는 호출마다 할당하지 않는다. `shapeCastAll` 도 같다.
         */
        virtual uint32 raycastAll( const Vector& origin, const Vector& direction, float32 maxDistance, const PhysicsQueryFilter& filter,
                                   vector<CastHit>& outListHit ) const = 0;
        /**
         * @brief `shapeCast` 와 같은 스윕이 닿는 바디를 모두 @p outListHit 끝에 붙이고 그 수를 돌려줍니다(바디마다 가장 가까운 하나, 가까운 순서).
         * @details 출발점에서 이미 겹친 바디는 `_fraction = 0` 으로 들어온다(언리얼 `SweepMulti` 의 초기 겹침과 같다). 재질 이름은 비어 있다.
         */
        virtual uint32 shapeCastAll( const ShapeDesc& shape, const Vector& position, const Rotation& rotation, const Vector& direction, float32 maxDistance,
                                     const PhysicsQueryFilter& filter, vector<CastHit>& outListHit ) const = 0;
        /** @brief 셰이프와 겹치는 바디들을 @p outListBody 에 붙이고 그 수를 돌려줍니다(같은 바디는 한 번). */
        virtual uint32 overlapShape( const ShapeDesc& shape, const Vector& position, const Rotation& rotation, const PhysicsQueryFilter& filter,
                                     vector<PhysicsBodyHandle>& outListBody ) const = 0;

    private:
        /** @brief 캐릭터의 지금 상태입니다. 없는 캐릭터면 nullptr 입니다. */
        virtual const CharacterState* findCharacterState( PhysicsCharacterHandle character ) const = 0;

        // 아래는 공통 입구가 서술자 검증을 마친 뒤에만 부른다. 핸들 · 재질 · 백엔드 고유 실패만 오류를 남기고 무효(false)다.
        virtual PhysicsShapeHandle     createShapeImpl( span<const ShapeDesc> listShape, const hashed_string& material )                                        = 0;
        virtual PhysicsShapeHandle     createCompoundShapeImpl( span<const PhysicsShapeHandle> listChild )                                                      = 0;
        virtual PhysicsBodyHandle      createBodyImpl( const BodyDesc& desc )                                                                                   = 0;
        virtual void                   createBodiesImpl( span<const BodyDesc> listDesc, vector<PhysicsBodyHandle>& outListBody )                                = 0;
        virtual bool                   setBodyShapeImpl( PhysicsBodyHandle body, span<const ShapeDesc> listShape, const hashed_string& material, float32 mass ) = 0;
        virtual PhysicsJointHandle     createJointImpl( const JointDesc& desc )                                                                                 = 0;
        virtual PhysicsCharacterHandle createCharacterImpl( const CharacterDesc& desc )                                                                         = 0;
        virtual bool                   setCharacterSizeImpl( PhysicsCharacterHandle character, float32 radius, float32 halfHeight )                             = 0;
    };

    template <typename TDimension>
    void IPhysicsScene<TDimension>::createBodies( span<const BodyDesc> listDesc, vector<PhysicsBodyHandle>& outListBody )
    {
        size_t firstInvalid = 0;
        while ( firstInvalid < listDesc.size() && listDesc[firstInvalid].validate() )
        {
            ++firstInvalid;
        }
        if ( firstInvalid == listDesc.size() )
        {
            createBodiesImpl( listDesc, outListBody );
            return;
        }
        // 드문 길: 맞는 서술만 모아 한 번에 만들고, 틀린 자리에는 무효 핸들을 끼운다. 검증은 서술마다 한 번(오류도 한 번)이다.
        vector<uint8> listValid( listDesc.size(), SW_TRUE );
        listValid[firstInvalid] = SW_FALSE;
        vector<BodyDesc> listValidDesc( listDesc.begin(), listDesc.begin() + firstInvalid );
        for ( size_t index = firstInvalid + 1; index < listDesc.size(); ++index )
        {
            listValid[index] = listDesc[index].validate() ? SW_TRUE : SW_FALSE;
            if ( listValid[index] != SW_FALSE )
                listValidDesc.push_back( listDesc[index] );
        }
        vector<PhysicsBodyHandle> listCreated;
        createBodiesImpl( span<const BodyDesc>{ listValidDesc.data(), listValidDesc.size() }, listCreated );
        size_t createdIndex = 0;
        for ( const uint8 bValid : listValid )
        {
            outListBody.push_back( bValid != SW_FALSE ? listCreated[createdIndex++] : PhysicsBodyHandle{} );
        }
    }

    /**
     * @class IPhysicsScene3D
     * @brief 3D 물리 씬입니다. 두 차원 공통(`IPhysicsScene<PhysicsDimension3D>`)에 3D 만의 기능(바퀴 차, 소프트 바디, 부력, 시뮬레이션 상태)을 더합니다.
     * @details 만드는 함수(`createWheeledVehicle` · `createSoftBody`)는 공통 입구와 같이 비가상이다. 서술자 검증을 여기서 하고 통과한 것만 private 가상에 넘긴다.
     */
    class IPhysicsScene3D : public IPhysicsScene<PhysicsDimension3D>
    {
    public:
        /**
         * @brief 스텝이 바꾸는 상태(바디 자세 · 속도 · 잠 · 접촉 캐시와 웜스타트 충격량)를 @p outBytes 에 뜹니다. 스텝 밖에서 부릅니다.
         * @details 리플레이 키가 싣는다. 키로 되돌린 뒤 다음 스텝이 기록과 같으려면 자세만이 아니라 접촉 캐시까지 같아야 한다(Jolt Docs/Architecture.md
         *          "Rolling Back a Simulation"). 바디는 (사용자 값, 같은 사용자 값 안의 핸들 차례)로 짝짓는다. 닿아 있는 바디 쌍(`PhysicsContactTracker`)도 싣는다.
         *          관절 · 바퀴 차의 구속 상태는 두 바디의 짝으로, 캐릭터는 바디와 같은 (사용자 값, 차례)로 짝지어 싣는다. 소프트 바디는 싣지 않는다.
         *          뜰 수 없으면(구현 고유 실패) 오류를 남기고 false 입니다.
         */
        [[nodiscard]] virtual bool saveSimulationState( vector<uint8>& outBytes ) const = 0;
        /**
         * @brief `saveSimulationState` 가 뜬 상태로 되돌립니다. 같은 바디(사용자 값 · 차례)가 이미 다시 서 있어야 합니다. 스텝 밖에서 부릅니다.
         * @param mapUserData 뜰 때의 사용자 값 → 지금 사용자 값. 다른 실행에서 되돌리면 오브젝트 id 가 새로 매겨진다. 씬 스냅숏 복원이 내는 표를 그대로 넘긴다
         *        (`GameStateSnapshot::readEnvelope`). 같은 값이면 제 값으로 가는 칸을 넣는다. 표에 없는 사용자 값이 있으면 오류다.
         * @details 바디 번호가 뜰 때와 다르면 그 바디를 같은 번호로 다시 짓는다(Jolt `BodyInterface::CreateBodyWithID`). 상태 바이트와 접촉 캐시가 바디 번호로 짝짓기 때문이다.
         *          엔진 핸들은 그대로다. 뜬 뒤에 선 바디 · 캐릭터(키를 찍은 프레임에 아직 짓지 않은 래그돌 등)는 짝 없이 그대로 두고, 그 바디가 다시 지을 번호를 쥐고 있으면
         *          관절과 함께 새 번호로 옮긴다. 뜬 바디 · 관절 · 캐릭터가 빠졌거나, 관절이 걸린 바디의 번호가 다르거나, 바이트가 깨졌으면 오류를 남기고 false 입니다.
         *          false 면 씬의 자세 · 속도 · 접촉 쌍 · 캐릭터는 부르기 전 그대로다(다시 지은 바디의 Jolt 번호만 바뀌어 있을 수 있다).
         */
        [[nodiscard]] virtual bool restoreSimulationState( span<const uint8> bytes, const unordered_map<uint64, uint64>& mapUserData ) = 0;

        /**
         * @brief 캐릭터의 위 방향(단위 벡터)을 바꿉니다. 캡슐 · 바닥 판정 · 계단 · 경사 한계가 이 축을 따릅니다. 없는 캐릭터는 아무 일도 하지 않습니다.
         * @details 걸음마다 그 캐릭터를 옮기기 전에 부른다(행성 중력). 서로 다른 캐릭터는 함께 불러도 된다.
         */
        virtual void setCharacterUp( PhysicsCharacterHandle character, const float3& up ) = 0;

        /**
         * @brief 도르래(`Pulley`) 관절의 로프 최대 길이를 바꿉니다(윈치가 감고 풀기). 다른 종류 · 죽은 핸들은 아무 일도 하지 않습니다.
         * @details 길이는 구속 상태(`saveSimulationState`)에 들지 않아 감는 쪽이 자기 상태에서 매 걸음 다시 준다.
         */
        virtual void setPulleyLength( PhysicsJointHandle joint, float32 maxLength ) = 0;

        // --- 바퀴 차(언리얼 Chaos Vehicle, 유니티 `WheelCollider`) -------------------------------------------------------------

        /**
         * @brief 바퀴 차를 만듭니다. 이미 만든 동적 차체 바디 @p chassis 에 바퀴, 엔진, 변속을 붙입니다. 차체 바디를 지우면 함께 지워집니다.
         * @details 차는 스텝마다 바퀴 충돌, 서스펜션, 마찰을 푸는 구속이다. 서술이 틀리거나(`PhysicsWheeledVehicleDesc::validate`) 차체가 동적 바디가 아니면 오류를 남기고 무효 핸들이다.
         */
        PhysicsVehicleHandle createWheeledVehicle( PhysicsBodyHandle chassis, const PhysicsWheeledVehicleDesc& desc )
        {
            return desc.validate() ? createWheeledVehicleImpl( chassis, desc ) : PhysicsVehicleHandle{};
        }
        virtual void destroyVehicle( PhysicsVehicleHandle vehicle )       = 0;
        virtual bool isVehicleValid( PhysicsVehicleHandle vehicle ) const = 0;
        /** @brief 운전 입력입니다(앞 -1..1, 오른쪽 -1..1, 브레이크 0..1, 핸드브레이크 0..1). 다음 스텝에 적용하고, 자고 있는 차체를 깨웁니다. */
        virtual void setVehicleInput( PhysicsVehicleHandle vehicle, float32 forward, float32 right, float32 brake, float32 handBrake ) = 0;
        virtual bool tryGetVehicleState( PhysicsVehicleHandle vehicle, PhysicsVehicleState& outState ) const                           = 0;

        // --- 소프트 바디(언리얼 Chaos Cloth, 유니티 `Cloth`) — 정점은 씬 스텝이 함께 푼다 -------------------------------------------

        /**
         * @brief 소프트 바디를 만듭니다. 서술이 틀리면(`PhysicsSoftBodyDesc::validate`) 오류를 남기고 무효 핸들을 반환합니다.
         * @details 검증은 여기 한 곳에서 하고 백엔드는 통과한 서술만 받는다. 백엔드를 바꿔도 거절 규칙 · 로그 id 가 같다.
         */
        PhysicsSoftBodyHandle createSoftBody( const PhysicsSoftBodyDesc& desc ) { return desc.validate() ? createSoftBodyImpl( desc ) : PhysicsSoftBodyHandle{}; }
        virtual void          destroySoftBody( PhysicsSoftBodyHandle softBody )       = 0;
        virtual bool          isSoftBodyValid( PhysicsSoftBodyHandle softBody ) const = 0;
        /** @brief 정점의 지금 월드 위치를 만든 순서대로 채웁니다(비우고 채웁니다). 무효 핸들이면 false 입니다. */
        virtual bool tryGetSoftBodyVertices( PhysicsSoftBodyHandle softBody, vector<float3>& outListPosition ) const = 0;
        /**
         * @brief 고정 정점을 새 자세에 둡니다. 고정 정점 하나하나가 서술자의 로컬 위치를 이 자세로 옮긴 곳에 놓입니다. 나머지 정점은 구속을 따라 끌려옵니다.
         * @details 천을 단 오브젝트가 움직일 때 프레임마다 부른다(유니티 Cloth 가 트랜스폼을 따르는 것과 같다). 자는 바디는 깨운다.
         */
        virtual void setSoftBodyPinnedTransform( PhysicsSoftBodyHandle softBody, const float3& position, const quaternion& rotation ) = 0;
        /**
         * @brief 스킨 구속 정점(`PhysicsSoftBodyDesc::_listSkinnedVertex`)이 따를 뼈 자세를 줍니다. @p listJointWorld 는 뼈마다 월드 행렬이고 `_listInverseBind` 와 같은 순서 · 수입니다.
         * @details 다음 스텝이 정점을 스킨 위치(뼈 가중 합)에서 정점마다의 최대 거리 안으로 끌어당긴다.
         *          @p bHardSkinAll 이면 모든 스킨 정점을 스킨 위치에 바로 둔다(순간이동 · 처음 프레임). 수가 다르면 오류를 남기고 아무것도 하지 않는다. 자는 바디는 깨운다.
         */
        virtual void setSoftBodySkinningPose( PhysicsSoftBodyHandle softBody, const vector<float4x4>& listJointWorld, bool bHardSkinAll ) = 0;
        /**
         * @brief 스텝마다 구속을 푸는 반복 수를 바꿉니다(천 LOD). 1 이상이어야 합니다. 0 이거나 무효 핸들이면 오류를 남기고 아무것도 하지 않습니다.
         * @details 정점 · 구속은 그대로 두고 다음 스텝부터 반복 수만 바뀐다. 다시 만들지 않으므로 튀지 않는다.
         */
        virtual void setSoftBodyIterationCount( PhysicsSoftBodyHandle softBody, uint32 iterationCount ) = 0;
        /** @brief 중력 배율(`PhysicsSoftBodyDesc::_gravityFactor` 자리)을 바꿉니다. 값이 바뀔 때만 자는 바디를 깨웁니다. 무효 핸들이면 아무것도 하지 않습니다. */
        virtual void setSoftBodyGravityFactor( PhysicsSoftBodyHandle softBody, float32 factor ) = 0;
        /**
         * @brief 한 스텝(@p seconds)의 바람을 면마다 겁니다. 면에 대한 공기의 상대 속도가 면 법선 쪽으로 미는 힘을 세 정점의 속도에 더합니다. 무효 핸들이면 아무것도 하지 않습니다.
         * @details 힘은 ½ · @p dragDensity · 넓이 · |v·n| · (v·n) · n 이다(언리얼 Chaos Cloth 의 Drag 자리). 한 정점이 한 스텝에 받는 속도 변화는 공기에 대한 상대 속도를 넘지 않는다
         *          (가벼운 천이 바람보다 빨리 튀지 않게). 자는 바디는 깨운다.
         * @param dragDensity 공기 밀도 × 항력 계수(kg/m³)입니다.
         */
        virtual void applySoftBodyWind( PhysicsSoftBodyHandle softBody, const float3& windVelocity, float32 dragDensity, float32 seconds ) = 0;

        // --- 부력(언리얼 Water `BuoyancyComponent`) -----------------------------------------------------------------------------

        /**
         * @brief 바디 하나에 고정 스텝 @p deltaSeconds 의 부력과 끌림을 겁니다. 움직이는(Dynamic) 바디만 받습니다.
         * @details 수면은 평면 하나(점 + 법선)이고, 잠긴 부피만큼 위로 밀고 잠긴 몫에 끌림을 건다(Jolt `Body::ApplyBuoyancyImpulse`). 고정 스텝마다 부른다.
         *          물 위에 띄우는 컴포넌트는 `BuoyancyComponent`(폰툰) 하나다. 셰이프 그대로의 잠긴 부피가 필요해지면 그 컴포넌트가 이 함수를 고른다.
         * @return 바디가 수면 아래에 조금이라도 잠겼으면 true 입니다. 무효 핸들 · 움직이지 않는 바디 · 잠기지 않은 바디는 false 입니다.
         */
        [[nodiscard]] virtual bool applyBuoyancy( PhysicsBodyHandle body, const PhysicsBuoyancyDesc& desc, float32 deltaSeconds ) = 0;

    private:
        /** @brief 차체가 없거나 동적 바디가 아니면 오류를 남기고 무효 핸들입니다. */
        virtual PhysicsVehicleHandle createWheeledVehicleImpl( PhysicsBodyHandle chassis, const PhysicsWheeledVehicleDesc& desc ) = 0;
        /** @brief 백엔드 고유 실패(바디 수 상한 등)만 오류를 남기고 무효 핸들입니다. */
        virtual PhysicsSoftBodyHandle createSoftBodyImpl( const PhysicsSoftBodyDesc& desc ) = 0;
    };

    struct PhysicsSettings;

    /**
     * @struct PhysicsBackend
     * @brief 쓰는 물리 백엔드를 고르는 곳입니다. 3D 는 Jolt(`Physics/Jolt/JoltPhysicsBackend.cpp`), 2D 는 Box2D(`Physics/Box2D/Box2DPhysicsScene.cpp`)가 정의합니다.
     * @details `PhysicsSubsystem` 만 부른다. 바꾸려면 이 선언을 정의하는 .cpp 를 바꾼다(언리얼이 Chaos 를 `FPhysicsInterface` 뒤에, Godot 가 서버를 `PhysicsServer3D` 뒤에 두는 자리).
     */
    struct SW_API PhysicsBackend
    {
        /**
         * @brief 3D 백엔드의 전역 상태(할당자, 로그 · 단언, 셰이프 타입 등록, 잡 시스템)를 올립니다. 헤더와 라이브러리의 빌드 설정이 다르면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool initialize3D();
        /** @brief 3D 백엔드의 전역 상태를 내립니다. 모든 3D 씬이 먼저 사라져 있어야 합니다. */
        static void shutdown3D();
        /** @brief 설정(중력, 레이어 테이블, 재질)으로 3D 씬 하나를 만듭니다. 올라와 있지 않으면 nullptr 입니다. */
        static unique_ptr<IPhysicsScene3D> createScene3D( const PhysicsSettings& settings );
        /** @brief 2D 백엔드의 할당을 엔진 할당기로 돌립니다. 첫 2D 씬보다 먼저 부릅니다(씬이 있는 동안 바꾸면 남의 힙을 푼다). 다른 전역 상태는 없어 내릴 것이 없다. */
        static void initialize2D();
        /** @brief 설정(중력, 레이어 테이블, 재질, 서브 스텝)으로 2D 씬 하나를 만듭니다. */
        static unique_ptr<IPhysicsScene2D> createScene2D( const PhysicsSettings& settings );
    };
} // namespace sw
