/**
 * @file IPhysicsBodyScene.h
 * @brief 물리 씬의 셰이프와 바디 쪽 인터페이스입니다(`IPhysicsBodyScene3D`, `IPhysicsBodyScene2D`).
 * @details 바디를 만들고, 옮기고, 힘을 주는 코드(강체 컴포넌트, 파괴, 래그돌)는 씬 전체가 아니라 이 인터페이스만 받는다.
 *          언리얼 Chaos 의 `FPhysicsInterface`(액터 · 바디 인스턴스), 유니티의 `Rigidbody`, Jolt 의 `BodyInterface` 에 해당한다.
 *          핸들 · 스레드 · 단위 규칙은 `IPhysicsScene.h` 머리말과 같다.
 *          만드는 함수(`createShape` · `createCompoundShape` · `createBody` · `createBodies` · `setBodyShape`)는 비가상 입구다. 서술자 검증(`PhysicsBodyDesc::validate`)을
 *          여기 한 곳에서 하고 통과한 것만 백엔드의 private 가상(`createValid*` · `setValidBodyShape`)에 넘긴다. 백엔드를 바꿔도 거절 규칙 · 로그 id 가 같다.
 */
#pragma once
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Physics/PhysicsBodyDesc.h"
#include "Engine/Physics/PhysicsBodyType.h"

namespace sw
{
    class IPhysicsDebugRenderer;

    /** @brief 스텝 뒤 바디 하나의 자세 · 속도입니다(`IPhysicsBodyScene::readBodyStates`). */
    template <typename TDimension>
    struct PhysicsBodyState
    {
        typename TDimension::Vector   _position{};
        typename TDimension::Rotation _rotation{};
        typename TDimension::Vector   _linearVelocity{};
        typename TDimension::Angular  _angularVelocity{};
    };

    /** @brief 셰이프와 바디를 다룹니다. 차원 트레이트(`PhysicsDimension3D`, `PhysicsDimension2D`)만 다르고 함수는 같습니다. */
    template <typename TDimension>
    class IPhysicsBodyScene
    {
    public:
        using Vector    = typename TDimension::Vector;
        using Rotation  = typename TDimension::Rotation;
        using Angular   = typename TDimension::Angular;
        using ShapeDesc = typename TDimension::ShapeDesc;
        using BodyDesc  = PhysicsBodyDesc<TDimension>;
        using BodyState = PhysicsBodyState<TDimension>;

        virtual ~IPhysicsBodyScene() = default;

        // --- 셰이프 -----------------------------------------------------------------------------------------------------

        /**
         * @brief 셰이프 여럿을 미리 만들어 둡니다(둘 이상이면 컴파운드). 바디 서술자의 `_sharedShape` 로 여러 바디가 나눠 씁니다.
         * @details 같은 형태의 바디를 대량으로 만들 때(파편, 탄피) 볼록 껍질과 메시를 바디마다 다시 만들지 않게 한다. 셰이프를 지운 뒤에도 그것을 쓰는
         *          바디는 그대로 살아 있다(백엔드가 참조를 센다). @p material 은 셰이프가 재질을 지정하지 않았을 때의 재질 이름이다. 목록이 비면 오류를 남기고 무효 핸들이다.
         */
        PhysicsShapeHandle createShape( span<const ShapeDesc> listShape, const hashed_string& material )
        {
            return BodyDesc::validateShapes( listShape ) ? createValidShape( listShape, material ) : PhysicsShapeHandle{};
        }
        /**
         * @brief 이미 만든 셰이프 여럿을 바디 원점에 그대로 묶은 컴파운드를 만듭니다(자식의 로컬 위치와 재질은 자식의 것을 씁니다).
         * @details 자식의 볼록 껍질을 다시 만들지 않는다. 파괴 조각처럼 잎 셰이프를 미리 만들어 두고, 갈라지는 덩어리마다 묶을 때 쓴다.
         *          자식이 없거나, 무효이거나 지운 자식이 있으면 오류를 남기고 무효 핸들을 반환한다. 자식을 지워도 컴파운드는 그대로 살아 있다.
         */
        PhysicsShapeHandle createCompoundShape( span<const PhysicsShapeHandle> listChild )
        {
            return BodyDesc::validateCompoundChildren( listChild ) ? createValidCompoundShape( listChild ) : PhysicsShapeHandle{};
        }
        virtual void destroyShape( PhysicsShapeHandle shape ) = 0;

        // --- 바디 -------------------------------------------------------------------------------------------------------

        /** @brief 바디 하나를 만들어 시뮬레이션에 넣습니다. 셰이프가 없거나 만들 수 없으면 오류를 남기고 무효 핸들입니다. */
        PhysicsBodyHandle createBody( const BodyDesc& desc ) { return desc.validate() ? createValidBody( desc ) : PhysicsBodyHandle{}; }
        /**
         * @brief 바디 여럿을 한 번에 만듭니다. @p outListBody 에 서술자 순서대로 핸들을 붙입니다(실패한 항목은 무효 핸들).
         * @details 백엔드가 묶어서 넣는다(Jolt `AddBodiesPrepare/Finalize`, 넓은 단계 트리를 한 번만 고친다). 파괴나 래그돌처럼 수십에서 수천 개를 한
         *          프레임에 만들 때 쓴다.
         */
        void         createBodies( span<const BodyDesc> listDesc, vector<PhysicsBodyHandle>& outListBody );
        virtual void destroyBody( PhysicsBodyHandle body ) = 0;
        /** @brief 바디 여럿을 한 번에 지웁니다. 그 바디들의 접촉은 다음 이벤트 배치에서 끝납니다. 붙은 관절도 함께 지웁니다. */
        virtual void   destroyBodies( span<const PhysicsBodyHandle> listBody ) = 0;
        virtual bool   isBodyValid( PhysicsBodyHandle body ) const             = 0;
        virtual uint32 getBodyCount() const                                    = 0;
        /**
         * @brief 바디를 지우지 않고 셰이프를 @p listShape 로 바꿉니다 — 핸들 · 자세 · 속도 · 관절이 그대로이고, 새 셰이프로도 닿아 있는 쌍은 접촉이 이어집니다.
         * @details 배율이 바뀐 콜라이더가 쓴다(바디를 다시 지으면 핸들이 바뀌어 닿아 있던 쌍마다 끝 → 시작 한 쌍이 난다, 감사 S-4). 떨어진 쌍만 다음 step 에
         *          끝난다. 질량은 새 셰이프로 다시 센다(@p mass 가 0 보다 크면 그 질량). @p material 은 셰이프가 재질을 지정하지 않았을 때의 재질이다.
         *          Jolt `BodyInterface::SetShape`, Godot `PhysicsServer3D::body_set_shape`, 언리얼 `FBodyInstance::UpdateBodyScale` 자리다.
         *          지을 수 없는 셰이프(빈 목록, 동적 바디의 삼각 메시, 없는 재질, 껍질이 없는 다각형)면 오류를 남기고 false 다 — 그 바디는 옛 셰이프이거나
         *          일부만 붙었을 수 있으니 부르는 쪽이 바디를 놓는다.
         */
        [[nodiscard]] bool setBodyShape( PhysicsBodyHandle body, span<const ShapeDesc> listShape, const hashed_string& material, float32 mass )
        {
            return BodyDesc::validateShapes( listShape ) && setValidBodyShape( body, listShape, material, mass );
        }
        /** @brief 바디를 시뮬레이션에서 빼거나 다시 넣습니다. 지우지는 않으며, 풀에 넣어 둔 파편을 다시 쓸 때 씁니다. 뺀 바디는 질의와 접촉에서 제외됩니다. */
        virtual void setBodyEnabled( PhysicsBodyHandle body, bool bEnabled ) = 0;
        virtual bool isBodyEnabled( PhysicsBodyHandle body ) const           = 0;

        /**
         * @brief 마지막 `step` 동안 깨어 있던(움직였을 수 있는) 바디입니다. 핸들 순서이고 다음 `step` 까지 그대로입니다.
         * @details 스텝 앞이나 뒤에 깨어 있던 바디를 모두 든다 — 이 스텝에 잠든 바디(마지막으로 조금 움직였다)와 이 스텝에 깨어난 바디가 빠지지 않는다.
         *          정적 바디와 내내 잠든 바디는 들지 않는다. 바디 자세를 읽는 쪽(`ScenePhysicsSubsystem`)은 이 목록만 돌아 잠든 · 정적 바디마다 스텝마다
         *          백엔드를 부르지 않는다(Jolt `GetActiveBodies`, Box2D 바디 이동 이벤트, 유니티 · 언리얼의 활성 바디 목록과 같은 자리).
         */
        virtual const vector<PhysicsBodyHandle>& getMovedBodies() const                                                                       = 0;
        virtual bool                             getBodyTransform( PhysicsBodyHandle body, Vector& outPosition, Rotation& outRotation ) const = 0;
        /**
         * @brief 바디 @p listBody 의 자세 · 속도를 같은 자리의 @p outListState 에 씁니다(두 길이가 같아야 한다).
         * @details 스텝이 끝난 뒤 씬을 고치는 호출이 없는 동안 여러 스레드가 겹치지 않는 구간을 동시에 불러도 된다 — 바디마다 잠그거나 백엔드를 세 번
         *          부르지 않는다(Jolt `GetBodyLockInterfaceNoLock`, 언리얼 Chaos 결과 버퍼 · 유니티 물리 결과의 일괄 읽기 자리). 없는 바디는 호출자의
         *          오류다 — 움직인 바디 목록(`getMovedBodies`)에서 주인이 확인한 핸들만 넘긴다.
         */
        virtual void readBodyStates( span<const PhysicsBodyHandle> listBody, span<BodyState> outListState ) const = 0;
        /** @brief 바디를 그 위치로 옮깁니다(순간이동). 그 사이를 쓸지 않고 바디를 깨웁니다. */
        virtual void setBodyTransform( PhysicsBodyHandle body, const Vector& position, const Rotation& rotation ) = 0;
        /**
         * @brief 모든 바디를 @p delta 만큼 옮깁니다(월드 원점 이동 — 스텝 밖에서 부른다). 깨우지 않고 속도 · 접촉은 그대로입니다.
         * @details 컴포넌트가 주인이 아닌 바디(래그돌 · 파편 · 천 · 지형 청크)도 함께 옮는다. 컴포넌트의 순간이동은 뒤에 같은 자리를 다시 적을 뿐이다. PhysX `PxScene::shiftOrigin` 자리.
         */
        virtual void shiftOrigin( const Vector& delta ) = 0;
        /** @brief 키네마틱 바디가 @p deltaTime 뒤에 목표 자세에 닿도록 속도를 줍니다(밀린 동적 바디가 그 속도를 받는다). */
        virtual void moveKinematic( PhysicsBodyHandle body, const Vector& targetPosition, const Rotation& targetRotation, float32 deltaTime ) = 0;

        virtual Vector  getLinearVelocity( PhysicsBodyHandle body ) const                     = 0;
        virtual void    setLinearVelocity( PhysicsBodyHandle body, const Vector& velocity )   = 0;
        virtual Angular getAngularVelocity( PhysicsBodyHandle body ) const                    = 0;
        virtual void    setAngularVelocity( PhysicsBodyHandle body, const Angular& velocity ) = 0;
        /** @brief 다음 스텝 동안 힘을 줍니다(무게 중심, 뉴턴). */
        virtual void addForce( PhysicsBodyHandle body, const Vector& force ) = 0;
        /** @brief 충격량을 바로 줍니다(무게 중심, 뉴턴초). */
        virtual void addImpulse( PhysicsBodyHandle body, const Vector& impulse ) = 0;
        /** @brief 충격량을 월드 점 @p point 에 줍니다(회전도 생긴다). */
        virtual void addImpulseAtPoint( PhysicsBodyHandle body, const Vector& impulse, const Vector& point ) = 0;
        virtual void addTorque( PhysicsBodyHandle body, const Angular& torque )                              = 0;

        virtual void            setBodyType( PhysicsBodyHandle body, PhysicsBodyType type ) = 0;
        virtual PhysicsBodyType getBodyType( PhysicsBodyHandle body ) const                 = 0;
        virtual void            setBodyLayer( PhysicsBodyHandle body, uint8 layer )         = 0;
        virtual uint8           getBodyLayer( PhysicsBodyHandle body ) const                = 0;
        virtual void            setGravityFactor( PhysicsBodyHandle body, float32 factor )  = 0;
        virtual float32         getBodyMass( PhysicsBodyHandle body ) const                 = 0;
        virtual bool            isBodySleeping( PhysicsBodyHandle body ) const              = 0;
        virtual void            wakeBody( PhysicsBodyHandle body )                          = 0;
        virtual uint64          getBodyUserData( PhysicsBodyHandle body ) const             = 0;
        /** @brief 바디가 트리거(`PhysicsBodyDesc::_bTrigger`)로 만들어졌으면 true 입니다. 겹침 전용 바디(`_bOverlapOnly`)는 트리거가 아닙니다. 없는 바디는 false 입니다. */
        virtual bool isBodyTrigger( PhysicsBodyHandle body ) const = 0;
        /** @brief 두 바디의 충돌을 켜거나 끕니다(`PhysicsPairFilter`). 레이어 테이블보다 좁은 예외입니다. */
        virtual void setPairCollision( PhysicsBodyHandle bodyA, PhysicsBodyHandle bodyB, bool bCollide ) = 0;

        /**
         * @brief 바디 하나의 셰이프를 지금 자세로 선으로 냅니다(색은 씬 전체 `drawDebug` 와 같다). 무효 핸들이면 아무것도 내지 않고 false 입니다.
         * @details 선을 목록으로 받으려면 `PhysicsDebugLineCollector` 를 넘긴다. 시뮬레이션 전(에디터 편집 중)에는 바디가 없으므로, 컴포넌트의 셰이프 서술자와
         *          트랜스폼을 `IPhysicsDebugRenderer::drawShape3D` · `drawShape2D` 에 바로 넘긴다 — 둘 다 같은 선을 낸다.
         */
        virtual bool drawBodyDebug( PhysicsBodyHandle body, IPhysicsDebugRenderer& renderer ) const = 0;

    private:
        // 아래는 공통 입구가 서술자 검증을 마친 뒤에만 부른다. 핸들 · 재질 · 백엔드 고유 실패만 오류를 남기고 무효(false)다.
        virtual PhysicsShapeHandle createValidShape( span<const ShapeDesc> listShape, const hashed_string& material )                                        = 0;
        virtual PhysicsShapeHandle createValidCompoundShape( span<const PhysicsShapeHandle> listChild )                                                      = 0;
        virtual PhysicsBodyHandle  createValidBody( const BodyDesc& desc )                                                                                   = 0;
        virtual void               createValidBodies( span<const BodyDesc> listDesc, vector<PhysicsBodyHandle>& outListBody )                                = 0;
        virtual bool               setValidBodyShape( PhysicsBodyHandle body, span<const ShapeDesc> listShape, const hashed_string& material, float32 mass ) = 0;
    };

    template <typename TDimension>
    void IPhysicsBodyScene<TDimension>::createBodies( span<const BodyDesc> listDesc, vector<PhysicsBodyHandle>& outListBody )
    {
        size_t firstInvalid = 0;
        while ( firstInvalid < listDesc.size() && listDesc[firstInvalid].validate() )
            ++firstInvalid;
        if ( firstInvalid == listDesc.size() )
        {
            createValidBodies( listDesc, outListBody );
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
        createValidBodies( span<const BodyDesc>{ listValidDesc.data(), listValidDesc.size() }, listCreated );
        outListBody.reserve( outListBody.size() + listDesc.size() );
        size_t createdIndex = 0;
        for ( const uint8 bValid : listValid )
        {
            outListBody.push_back( bValid != SW_FALSE ? listCreated[createdIndex++] : PhysicsBodyHandle{} );
        }
    }

    using IPhysicsBodyScene3D = IPhysicsBodyScene<PhysicsDimension3D>;
    using IPhysicsBodyScene2D = IPhysicsBodyScene<PhysicsDimension2D>;
    using PhysicsBodyState3D  = PhysicsBodyState<PhysicsDimension3D>;
    using PhysicsBodyState2D  = PhysicsBodyState<PhysicsDimension2D>;
} // namespace sw
