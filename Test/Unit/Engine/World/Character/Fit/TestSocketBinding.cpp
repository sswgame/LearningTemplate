#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/World/Character/Fit/AppearanceGeometry.h"
#include "Engine/World/Character/PoseModifier/CharacterPoseUtil.h"
#include "Engine/World/Character/Socket/ResolvedSocketTable.h"
#include "Engine/World/Character/Socket/SocketAnchorComponent.h"
#include "Engine/World/Character/Socket/SocketAttachmentComponent.h"
#include "Engine/World/Character/Socket/SocketPartPoolSubsystem.h"
#include "Engine/World/Character/Socket/SocketSet.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Core/Math/MatrixTestCompare.h"
#include "Unit/Engine/World/Physics/Component/PhysicsTestBodies.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestSocketBinding )

using namespace sw;

namespace
{
    /** @struct SocketAnchorComponentTestAccess @brief `SocketAnchorComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SocketAnchorComponentTestAccess
    {
        static constexpr const utf8* kSnapToSocket = "snapToSocket";

        static bool snapToSocket( SocketAnchorComponent& self ) { return test::ReflectedMethod<bool()>::call( self, kSnapToSocket ); }
    };

    /** @struct SocketAttachmentComponentTestAccess @brief `SocketAttachmentComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SocketAttachmentComponentTestAccess
    {
        static constexpr const utf8* kReturnToSocket = "returnToSocket";
        static constexpr const utf8* kGetReturnProgress = "getReturnProgress";

        static bool    returnToSocket( SocketAttachmentComponent& self ) { return test::ReflectedMethod<bool()>::call( self, kReturnToSocket ); }
        static float32 getReturnProgress( const SocketAttachmentComponent& self ) { return test::ReflectedMethod<float32()>::call( self, kGetReturnProgress ); }
    };
} // namespace

// 소켓 부착 컴포넌트 — 붙음 · 떼기(애니메이션 · 물리) · 되돌아가기 블렌드 · 주인 바꾸기, 쉬는 단위의 비용, 2D 소켓.

namespace
{
    /** @brief 부품 풀의 쉬는 목록을 칸으로 읽습니다(`PROPERTY( NoSave )` 개발 구성 칸). */
    struct SocketPartPoolTestAccess
    {
        static constexpr const utf8* kRestingField = "_mapResting";
        static constexpr const utf8* kManagerField = "_pManager";

        static uint32 getRestingCount( const SocketPartPoolSubsystem& pool, const hashed_string& assetPath )
        {
            const auto& mapResting = test::ReflectedFieldRead::readReference<unordered_map<hashed_string, vector<GameObjectHandle>>>( pool, kRestingField );
            GameObjectManager* const pManager = test::ReflectedFieldRead::readReference<GameObjectManager*>( pool, kManagerField );
            const auto found = mapResting.find( assetPath );
            uint32     count = 0;
            for ( size_t index = 0; found != mapResting.end() && index < found->second.size(); ++index )
            {
                const GameObject* pObject = pManager->resolveGameObject( found->second[index] );
                count += pObject != nullptr && pObject->isPendingDestroy() == false ? 1u : 0u;
            }
            return count;
        }
    };

    struct SocketBindingTestInternal
    {
        static constexpr uint32  kFallFrameCount = 30;   ///< 떨어지는 것을 보는 프레임 수(반 초)
        static constexpr float32 kFallSpeed      = 2.0f; ///< 물리로 뗄 때 아래로 주는 속도
        static constexpr float32 kFallDistance   = 1.0f; ///< 그동안 내려가는 거리(중력 없음)
        static constexpr float32 kFallTolerance  = 0.1f; ///< 감쇠와 한 프레임 보간만큼의 차이

        /** @brief 유닛의 루트 씬 컴포넌트가 무엇인지입니다. */
        enum class UnitRoot : uint8
        {
            Scene = 0, ///< 씬 컴포넌트(강체 없음)
            RigidBody, ///< 동적 강체(중력 없음)
        };

        /** @brief @p unit 에 중력을 받지 않는 동적 상자 강체를 답니다. */
        static RigidBodyComponent* addUnitBody( GameObject& unit )
        {
            RigidBodyComponent* pBody = test::PhysicsTestBodies::addBox( unit, float3{}, float3{ 0.1f, 0.1f, 0.1f }, PhysicsBodyType::Dynamic );
            pBody->setGravityFactor( 0.0f );
            return pBody;
        }

        /** @brief 소켓을 가진 쪽(캐릭터)과 붙을 단위(무기) 한 벌. */
        struct Fixture
        {
            GameObjectManager       _manager;
            GameObject*             _pHolder{ nullptr };
            GameObject*             _pUnit{ nullptr };
            SceneComponent*         _pHolderScene{ nullptr };
            SceneComponent*         _pUnitScene{ nullptr };
            RigidBodyComponent*     _pUnitBody{ nullptr }; ///< `UnitRoot::RigidBody` 일 때 `_pUnitScene` 과 같은 컴포넌트
            SocketAttachmentComponent* _pBinding{ nullptr };

            explicit Fixture( UnitRoot unitRoot = UnitRoot::Scene )
                : _pHolder{ _manager.createGameObject( hashed_string( "Holder" ) ) }
            {
                _pUnit        = _manager.createGameObject( hashed_string( "Sword" ) );
                _pHolderScene = _pHolder->addComponent<SceneComponent>();
                _pUnitBody    = unitRoot == UnitRoot::RigidBody ? addUnitBody( *_pUnit ) : nullptr;
                _pUnitScene   = _pUnitBody != nullptr ? _pUnitBody : _pUnit->addComponent<SceneComponent>();
                _pBinding     = _pUnit->addComponent<SocketAttachmentComponent>();
                _pHolderScene->setLocalPosition( float3( 1.0f, 2.0f, 3.0f ) );
                _pHolderScene->setLocalRotation( float3( 0.0f, MathUtil::kHalfPi, 0.0f ) );
                _manager.beginPlay();
            }
        };

        static float4x4 makeSocket() { return float4x4::makeTranslation( 0.0f, 1.0f, 0.5f ); }

        static bool isNear( const float4x4& expected, const float4x4& actual, float32 tolerance ) { return test::MatrixTestCompare::isNear( expected, actual, tolerance ); }

        static bool isNear( const float3& expected, const float3& actual, float32 tolerance ) { return float3::getDistance( expected, actual ) <= tolerance; }
    };
} // namespace

/**
 * @brief [SocketBindingTest] 붙으면 holder 를 따라가고 틱이 꺼져 있다(쉬는 단위는 비용 없음), 소켓 변환이 같으면 아무것도 안 한다
 */
SW_TEST_CASE( SocketBindingTest, BoundUnitFollowsHolderWithoutTicking )
{
    using Internal = SocketBindingTestInternal;
    Internal::Fixture fixture;
    SW_REQUIRE_TRUE( fixture._pBinding->attachToSocket( fixture._pHolder, hashed_string( "HandR" ), Internal::makeSocket() ) );
    SW_EXPECT_TRUE( fixture._pBinding->getState() == SocketBindingState::Attached );
    SW_EXPECT_FALSE( fixture._pBinding->canEverTick() );
    SW_EXPECT_TRUE( fixture._pUnitScene->getParent() == fixture._pHolderScene );
    SW_EXPECT_TRUE( Internal::isNear( Internal::makeSocket() * fixture._pHolderScene->getWorldMatrix(), fixture._pUnitScene->getWorldMatrix(), 1.0e-4f ) );

    fixture._pHolderScene->setLocalPosition( float3( -4.0f, 0.0f, 0.0f ) );
    fixture._manager.update( GameSeconds{ 0.016f } );
    SW_EXPECT_TRUE( Internal::isNear( Internal::makeSocket() * fixture._pHolderScene->getWorldMatrix(), fixture._pUnitScene->getWorldMatrix(), 1.0e-4f ) );
    SW_EXPECT_FALSE( fixture._pBinding->canEverTick() );

    // 본이 움직이면 애니메이션 시스템이 한 번 알린다.
    const float4x4 movedSocket = float4x4::makeTranslation( 0.2f, 1.0f, 0.5f );
    fixture._pBinding->updateSocketTransform( movedSocket );
    SW_EXPECT_TRUE( Internal::isNear( movedSocket * fixture._pHolderScene->getWorldMatrix(), fixture._pUnitScene->getWorldMatrix(), 1.0e-4f ) );
}

/**
 * @brief [SocketBindingTest] 떼어 애니메이션 — 뗀 직후의 월드는 붙어 있던 월드와 같고(튀지 않음) 이후 holder 를 따르지 않는다
 */
SW_TEST_CASE( SocketBindingTest, ReleaseKeepsBoundWorldTransform )
{
    using Internal = SocketBindingTestInternal;
    Internal::Fixture fixture;
    SW_REQUIRE_TRUE( fixture._pBinding->attachToSocket( fixture._pHolder, hashed_string( "HandR" ), Internal::makeSocket() ) );
    const float4x4 boundWorld = fixture._pUnitScene->getWorldMatrix();
    SW_EXPECT_FALSE( fixture._pBinding->release( SocketReleaseMode::Physics ) ); // 바디가 없으면 물리로 뗄 수 없다
    SW_REQUIRE_TRUE( fixture._pBinding->release( SocketReleaseMode::Animated ) );
    SW_EXPECT_TRUE( fixture._pBinding->getState() == SocketBindingState::ReleasedAnimated );
    SW_EXPECT_TRUE( fixture._pUnitScene->getParent() == nullptr );
    SW_EXPECT_TRUE( Internal::isNear( boundWorld, fixture._pUnitScene->getWorldMatrix(), 1.0e-4f ) );
    fixture._manager.update( GameSeconds{ 0.016f } );
    SW_EXPECT_TRUE( Internal::isNear( boundWorld, fixture._pUnitScene->getWorldMatrix(), 1.0e-4f ) );
    fixture._pHolderScene->setLocalPosition( float3( 9.0f, 0.0f, 0.0f ) );
    SW_EXPECT_TRUE( Internal::isNear( boundWorld, fixture._pUnitScene->getWorldMatrix(), 1.0e-4f ) );
    SW_EXPECT_FALSE( fixture._pBinding->release( SocketReleaseMode::Animated ) ); // 이미 뗐다
}

/**
 * @brief [SocketBindingTest] 떼어 물리 — 붙은 동안 키네마틱이던 강체가 붙어 있던 자리에서 동적으로 바뀌어 받은 속도로 움직이고, 되돌아가면 다시 키네마틱이다
 */
SW_TEST_CASE( SocketBindingTest, PhysicsReleaseStartsBodyAtBoundTransform )
{
    using Internal = SocketBindingTestInternal;
    Internal::Fixture fixture{ Internal::UnitRoot::RigidBody };
    SW_REQUIRE_TRUE( fixture._pBinding->attachToSocket( fixture._pHolder, hashed_string( "HandR" ), Internal::makeSocket() ) );
    SW_EXPECT_TRUE( fixture._pUnitBody->getBodyType() == PhysicsBodyType::Kinematic );
    test::PhysicsTestBodies::runFrames( fixture._manager, 2 );
    const float4x4 boundWorld = fixture._pUnitScene->getWorldMatrix();
    SW_EXPECT_TRUE( Internal::isNear( Internal::makeSocket() * fixture._pHolderScene->getWorldMatrix(), boundWorld, 1.0e-4f ) ); // 바디가 서도 손을 따른다

    SW_REQUIRE_TRUE( fixture._pBinding->release( SocketReleaseMode::Physics, float3( 0.0f, -Internal::kFallSpeed, 0.0f ) ) );
    SW_EXPECT_TRUE( fixture._pUnitBody->getBodyType() == PhysicsBodyType::Dynamic );
    SW_EXPECT_TRUE( Internal::isNear( boundWorld, fixture._pUnitScene->getWorldMatrix(), 1.0e-4f ) );
    SW_EXPECT_FALSE( fixture._pBinding->canEverTick() ); // 강체가 제 트랜스폼을 쓴다

    test::PhysicsTestBodies::runFrames( fixture._manager, Internal::kFallFrameCount );
    SW_EXPECT_TRUE( Internal::isNear( boundWorld.getTranslation() - float3( 0.0f, Internal::kFallDistance, 0.0f ), fixture._pUnitScene->getWorldPosition(), Internal::kFallTolerance ) );

    SW_REQUIRE_TRUE( SocketAttachmentComponentTestAccess::returnToSocket( *fixture._pBinding ) );
    SW_EXPECT_TRUE( fixture._pUnitBody->getBodyType() == PhysicsBodyType::Kinematic );
}

/**
 * @brief [SocketBindingTest] 시작(`onBeginPlay`) 전에 붙인 부품의 강체도 붙는 순간 키네마틱이다(외형은 부품을 스폰한 자리에서 바로 붙인다)
 */
SW_TEST_CASE( SocketBindingTest, AttachBeforeBeginPlayMakesTheBodyKinematic )
{
    using Internal = SocketBindingTestInternal;
    Internal::Fixture          fixture;
    GameObject*                pUnit    = fixture._manager.createGameObject( hashed_string( "Dagger" ) );
    RigidBodyComponent*        pBody    = Internal::addUnitBody( *pUnit );
    SocketAttachmentComponent* pBinding = pUnit->addComponent<SocketAttachmentComponent>();
    SW_REQUIRE_TRUE( pBinding->attachToSocket( fixture._pHolder, hashed_string( "HandL" ), Internal::makeSocket() ) );
    SW_EXPECT_TRUE( pBody->getBodyType() == PhysicsBodyType::Kinematic );
}

/**
 * @brief [SocketBindingTest] 강체가 루트의 자식이면 물리로 떼도 루트는 제자리이고 강체만 받은 속도로 떨어진다(루트를 바디로 끌면 자식이 또 옮겨져 이동이 불어난다)
 */
SW_TEST_CASE( SocketBindingTest, PhysicsReleaseOfChildBodyLeavesTheRootInPlace )
{
    using Internal = SocketBindingTestInternal;
    SW_EXPECT_LOG( "SocketBinding.RigidBodyNotRoot" );
    Internal::Fixture   fixture;
    RigidBodyComponent* pBody = Internal::addUnitBody( *fixture._pUnit );
    SW_REQUIRE_TRUE( fixture._pBinding->attachToSocket( fixture._pHolder, hashed_string( "HandR" ), Internal::makeSocket() ) );
    test::PhysicsTestBodies::runFrames( fixture._manager, 2 );
    const float3 boundPosition = fixture._pUnitScene->getWorldPosition();

    SW_REQUIRE_TRUE( fixture._pBinding->release( SocketReleaseMode::Physics, float3( 0.0f, -Internal::kFallSpeed, 0.0f ) ) );
    test::PhysicsTestBodies::runFrames( fixture._manager, Internal::kFallFrameCount );
    SW_EXPECT_TRUE( Internal::isNear( boundPosition, fixture._pUnitScene->getWorldPosition(), 1.0e-4f ) );
    SW_EXPECT_TRUE( Internal::isNear( boundPosition - float3( 0.0f, Internal::kFallDistance, 0.0f ), pBody->getWorldPosition(), Internal::kFallTolerance ) );
}

/**
 * @brief [SocketPartPoolTest] 쉬게 한 부품은 소켓에서 떨어져 꺼지고(주인을 지워도 살아남는다), 같은 에셋으로 꺼내면 켜진다. 물리로 떨어진 것 · 지울 예정인 것은 받지 않는다
 */
SW_TEST_CASE( SocketPartPoolTest, StoresDetachedInactivePartsAndRefusesDroppedOnes )
{
    using Internal = SocketBindingTestInternal;
    Internal::Fixture            fixture;
    SocketPartPoolSubsystem& pool = fixture._manager.getSubsystem<SocketPartPoolSubsystem>();
    const hashed_string      sword( "p/sword.prefab.xml" );
    SW_REQUIRE_TRUE( fixture._pBinding->attachToSocket( fixture._pHolder, hashed_string( "HandR" ), Internal::makeSocket() ) );
    const GameObjectHandle unit = fixture._pUnit->getHandle();

    SW_REQUIRE_TRUE( pool.storePart( *fixture._pUnit, sword ) );
    SW_EXPECT_TRUE( fixture._pBinding->getState() == SocketBindingState::ReleasedAnimated );
    SW_EXPECT_TRUE( fixture._pUnitScene->getParent() == nullptr );
    SW_EXPECT_FALSE( fixture._pUnit->isActiveSelf() );
    SW_EXPECT_EQUAL( 1u, SocketPartPoolTestAccess::getRestingCount( pool, sword ) );
    SW_EXPECT_EQUAL( 0u, SocketPartPoolTestAccess::getRestingCount( pool, hashed_string( "p/axe.prefab.xml" ) ) );

    // 앞 주인이 든 핸들은 쉬는 부품도 다음 주인의 부품도 가리키지 않는다. 옛 주인을 지워도 쉬는 부품은 자식이 아니라 남는다.
    SW_EXPECT_TRUE( fixture._manager.resolveGameObject( unit ) == nullptr );
    fixture._manager.destroyGameObject( fixture._pHolder );
    fixture._manager.update( GameSeconds{ 0.016f } );
    SW_REQUIRE_TRUE( fixture._manager.resolveGameObject( fixture._pUnit->getHandle() ) == fixture._pUnit );
    SW_EXPECT_TRUE( pool.takePart( hashed_string( "p/axe.prefab.xml" ) ) == nullptr );
    GameObject* pTaken = pool.takePart( sword );
    SW_REQUIRE_TRUE( pTaken == fixture._pUnit );
    SW_EXPECT_TRUE( fixture._manager.resolveGameObject( unit ) == nullptr );
    SW_EXPECT_TRUE( pTaken->isActiveSelf() );
    SW_EXPECT_TRUE( pool.takePart( sword ) == nullptr );
    SW_EXPECT_EQUAL( uint64{ 1 }, test::ReflectedFieldRead::readReference<DevCounter>( pool, "_storedCount" ).get() );
    SW_EXPECT_EQUAL( uint64{ 1 }, test::ReflectedFieldRead::readReference<DevCounter>( pool, "_takeHitCount" ).get() );
    SW_EXPECT_EQUAL( uint64{ 2 }, test::ReflectedFieldRead::readReference<DevCounter>( pool, "_takeMissCount" ).get() ); // 없는 에셋 하나 + 다 꺼낸 뒤 하나

    // 물리로 떨어진 부품(떨군 무기)은 받지 않는다 — 부르는 쪽이 지운다.
    Internal::Fixture dropRig{ Internal::UnitRoot::RigidBody };
    SW_REQUIRE_TRUE( dropRig._pBinding->attachToSocket( dropRig._pHolder, hashed_string( "HandR" ), Internal::makeSocket() ) );
    SW_REQUIRE_TRUE( dropRig._pBinding->release( SocketReleaseMode::Physics ) );
    SocketPartPoolSubsystem& dropPool = dropRig._manager.getSubsystem<SocketPartPoolSubsystem>();
    SW_EXPECT_FALSE( dropPool.storePart( *dropRig._pUnit, sword ) );
    SW_EXPECT_TRUE( dropRig._pUnit->isActiveSelf() );

    SW_EXPECT_EQUAL( 0u, SocketPartPoolTestAccess::getRestingCount( dropPool, sword ) );

    // 지울 예정인 부품도 받지 않는다(떼어 둔 상태여도).
    fixture._manager.destroyGameObject( pTaken );
    SW_EXPECT_FALSE( pool.storePart( *pTaken, sword ) );
    SW_EXPECT_EQUAL( 0u, SocketPartPoolTestAccess::getRestingCount( pool, sword ) );
}

/**
 * @brief [SocketBindingTest] 되돌아가기 — 지금 자리에서 출발해 곡선대로 섞고, 끝나면 붙고 틱이 꺼진다
 */
SW_TEST_CASE( SocketBindingTest, ReturnBlendsFromCurrentTransformToSocket )
{
    using Internal = SocketBindingTestInternal;
    Internal::Fixture fixture;
    BlendCurveDef blend;
    blend._curve    = BlendCurve::Linear;
    blend._duration = Duration::fromSeconds( 1 );
    fixture._pBinding->setReturnBlend( blend );
    SW_REQUIRE_TRUE( fixture._pBinding->attachToSocket( fixture._pHolder, hashed_string( "Back" ), Internal::makeSocket() ) );
    SW_REQUIRE_TRUE( fixture._pBinding->release( SocketReleaseMode::Animated ) );
    fixture._pUnitScene->setWorldPosition( float3( 5.0f, 0.0f, 0.0f ) );
    const float3 startPosition  = fixture._pUnitScene->getWorldPosition();
    const float3 socketPosition = ( Internal::makeSocket() * fixture._pHolderScene->getWorldMatrix() ).getTranslation();

    SW_REQUIRE_TRUE( SocketAttachmentComponentTestAccess::returnToSocket( *fixture._pBinding ) );
    SW_EXPECT_TRUE( fixture._pBinding->getState() == SocketBindingState::Returning );
    SW_EXPECT_TRUE( Internal::isNear( startPosition, fixture._pUnitScene->getWorldPosition(), 1.0e-5f ) ); // 켠 순간 튀지 않는다
    fixture._manager.update( GameSeconds{ 0.5f } );
    SW_EXPECT_NEAR( 0.5f, SocketAttachmentComponentTestAccess::getReturnProgress( *fixture._pBinding ), 1.0e-5f );
    SW_EXPECT_TRUE( Internal::isNear( float3::lerp( startPosition, socketPosition, 0.5f ), fixture._pUnitScene->getWorldPosition(), 1.0e-4f ) );
    fixture._manager.update( GameSeconds{ 0.6f } );
    SW_EXPECT_TRUE( fixture._pBinding->getState() == SocketBindingState::Attached );
    SW_EXPECT_TRUE( fixture._pUnitScene->getParent() == fixture._pHolderScene );
    SW_EXPECT_TRUE( Internal::isNear( socketPosition, fixture._pUnitScene->getWorldPosition(), 1.0e-4f ) );
    fixture._manager.update( GameSeconds{ 0.016f } ); // 틱 끄기는 틱 뒤로 미뤄진다
    SW_EXPECT_FALSE( fixture._pBinding->canEverTick() );

    // 되돌아가는 중에 길이를 0 으로 바꾸면 다음 틱에 붙는다(진행이 0 에 멈추지 않는다).
    SW_REQUIRE_TRUE( fixture._pBinding->release( SocketReleaseMode::Animated ) );
    SW_REQUIRE_TRUE( SocketAttachmentComponentTestAccess::returnToSocket( *fixture._pBinding ) );
    blend._duration = Duration::zero();
    fixture._pBinding->setReturnBlend( blend );
    fixture._manager.update( GameSeconds{ 0.016f } );
    SW_EXPECT_TRUE( fixture._pBinding->getState() == SocketBindingState::Attached );
}

/**
 * @brief [SocketBindingTest] 주인 바꾸기 — 다시 스폰하지 않고 줍기 오브젝트로 넘기고(바로), 다른 캐릭터로 넘긴다(블렌드)
 */
SW_TEST_CASE( SocketBindingTest, TransferHandsUnitToNewHolderWithoutRespawn )
{
    using Internal = SocketBindingTestInternal;
    Internal::Fixture   fixture;
    GameObject*     pPickup      = fixture._manager.createGameObject( hashed_string( "Pickup" ) );
    SceneComponent* pPickupScene = pPickup->addComponent<SceneComponent>();
    pPickupScene->setLocalPosition( float3( 20.0f, 0.0f, 0.0f ) );
    SW_REQUIRE_TRUE( fixture._pBinding->attachToSocket( fixture._pHolder, hashed_string( "HandR" ), Internal::makeSocket() ) );
    const uint64 unitID = fixture._pUnit->getHandle().objectID();

    SW_REQUIRE_TRUE( fixture._pBinding->transferTo( pPickup, hashed_string( "Rest" ), float4x4::Identity, false ) );
    SW_EXPECT_TRUE( fixture._pUnitScene->getParent() == pPickupScene );
    SW_EXPECT_TRUE( fixture._pBinding->getHolder() == pPickup->getHandle() );
    SW_EXPECT_TRUE( fixture._pBinding->getSocketName() == hashed_string( "Rest" ) );
    SW_EXPECT_TRUE( Internal::isNear( float3( 20.0f, 0.0f, 0.0f ), fixture._pUnitScene->getWorldPosition(), 1.0e-4f ) );
    SW_EXPECT_EQUAL( unitID, fixture._pUnit->getHandle().objectID() ); // 같은 오브젝트

    // 다시 캐릭터 손으로 — 지금 자리에서 블렌드.
    const float3 before = fixture._pUnitScene->getWorldPosition();
    SW_REQUIRE_TRUE( fixture._pBinding->transferTo( fixture._pHolder, hashed_string( "HandR" ), Internal::makeSocket(), true ) );
    SW_EXPECT_TRUE( fixture._pBinding->getState() == SocketBindingState::Returning );
    SW_EXPECT_TRUE( Internal::isNear( before, fixture._pUnitScene->getWorldPosition(), 1.0e-4f ) );
    fixture._manager.update( GameSeconds{ 1.0f } );
    SW_EXPECT_TRUE( fixture._pBinding->getState() == SocketBindingState::Attached );
    SW_EXPECT_TRUE( fixture._pUnitScene->getParent() == fixture._pHolderScene );
}

/**
 * @brief [Socket2DTest] 2D 본(Z 축 회전)의 소켓 — 같은 에셋 · 표 · 부착 컴포넌트가 평면 안에서 돈다
 */
SW_TEST_CASE( Socket2DTest, SocketOnSpriteBoneBindsInPlane )
{
    using Internal = SocketBindingTestInternal;
    CharacterBoneArray bones2D;
    const int32        root = bones2D.addBone( hashed_string( "root" ), -1, float4x4::Identity ).value();
    (void)bones2D.addBone( hashed_string( "arm" ), root, float4x4::makeRotationZ( MathUtil::kHalfPi ) * float4x4::makeTranslation( 1.0f, 0.0f, 0.0f ) );
    SocketTypeTable types;
    types.addType( hashed_string( "Attach" ) );
    SocketSet sockets;
    SW_REQUIRE_TRUE( sockets.loadFromDetachedText( "<SocketSet><Socket name='Tip' parent='arm' type='Attach' translation='0.5 0 0'/></SocketSet>", "hero2d.sockets.xml", types,
                                                   &bones2D ) );
    ResolvedSocketTable table;
    table.beginResolve();
    ValidationContext issues;
    SW_REQUIRE_TRUE( table.addUnit( hashed_string(), 0, sockets, bones2D, nullptr, issues ) );
    table.endResolve();
    float4x4 tipInUnit;
    SW_REQUIRE_TRUE( table.tryComputeUnitTransform( table.findSocket( hashed_string( "Tip" ) ), bones2D, tipInUnit ) );
    SW_EXPECT_TRUE( Internal::isNear( float3( 1.0f, 0.5f, 0.0f ), tipInUnit.getTranslation(), 1.0e-5f ) );

    // 2D 오브젝트 — 씬 컴포넌트가 X · Y 와 Z 축 회전만 쓴다.
    GameObjectManager       manager;
    GameObject*             pHero       = manager.createGameObject( hashed_string( "Hero2D" ) );
    GameObject*             pTorch      = manager.createGameObject( hashed_string( "Torch2D" ) );
    SceneComponent*         pHeroScene  = pHero->addComponent<SceneComponent>();
    SceneComponent*         pTorchScene = pTorch->addComponent<SceneComponent>();
    SocketAttachmentComponent* pBinding    = pTorch->addComponent<SocketAttachmentComponent>();
    pHeroScene->setLocalPosition( float3( 10.0f, 0.0f, 0.0f ) );
    pHeroScene->setLocalRotation( float3( 0.0f, 0.0f, MathUtil::kHalfPi ) );
    manager.beginPlay();

    const SocketID tipID = table.findSocket( hashed_string( "Tip" ) );
    SW_REQUIRE_TRUE( pBinding->attachToSocket( pHero, table.getSocketName( tipID ), tipInUnit ) );
    const float3 world = pTorchScene->getWorldPosition();
    SW_EXPECT_NEAR( 0.0f, world._z, 1.0e-5f );
    SW_EXPECT_TRUE( Internal::isNear( ( tipInUnit * pHeroScene->getWorldMatrix() ).getTranslation(), world, 1.0e-4f ) );
    SW_EXPECT_TRUE( Internal::isNear( float3( 9.5f, 1.0f, 0.0f ), world, 1.0e-4f ) );

    // 떼도 평면 안 그 자리.
    SW_REQUIRE_TRUE( pBinding->release( SocketReleaseMode::Animated ) );
    SW_EXPECT_TRUE( Internal::isNear( float3( 9.5f, 1.0f, 0.0f ), pTorchScene->getWorldPosition(), 1.0e-4f ) );
}

/** @brief [SocketBindingTest] 본 수와 루트 이름이 같은 다른 리그의 본 배열은 유닛의 바인드 본으로 다시 만든다 */
SW_TEST_CASE( SocketBindingTest, UnitPoseRebuildsBonesOfAnotherRig )
{
    const shared_ptr<Skeleton> skeleton = make_shared<Skeleton>();
    (void)skeleton->addBone( hashed_string( "root" ), -1, BoneTransform{} );
    (void)skeleton->addBone( hashed_string( "arm" ), 0, BoneTransform{} );
    GameObjectManager      manager;
    GameObject*            pObject = manager.createGameObject( hashed_string( "Unit" ) );
    SkeletalMeshComponent* pMesh   = pObject->addComponent<SkeletalMeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setSkeleton( skeleton );

    CharacterBoneArray bones;
    (void)bones.addBone( hashed_string( "root" ), -1, float4x4::Identity );
    (void)bones.addBone( hashed_string( "tail" ), 0, float4x4::Identity );
    (void)CharacterPoseUtil::copyUnitPose( *pMesh, bones );
    SW_REQUIRE_EQUAL( 2u, bones.getBoneCount() );
    SW_EXPECT_TRUE( bones._listName[1] == hashed_string( "arm" ) );
}

/** @brief [SocketBindingTest] 같은 스켈레톤으로 지은 본 배열에는 유닛의 모델 공간만 옮기고, 이름 · 부모가 같아도 내용(기준 포즈)이 바뀐 스켈레톤이나 손으로 붙인 본이 있으면 바인드 본을 다시 만든다 */
SW_TEST_CASE( SocketBindingTest, UnitPoseKeepsBonesOfTheSameSkeleton )
{
    const auto makeSkeleton = []( float32 armLength )
    {
        BoneTransform arm;
        arm._translation                    = float3{ armLength, 0.0f, 0.0f };
        const shared_ptr<Skeleton> skeleton = make_shared<Skeleton>();
        (void)skeleton->addBone( hashed_string( "root" ), -1, BoneTransform{} );
        (void)skeleton->addBone( hashed_string( "arm" ), 0, arm );
        return skeleton;
    };
    GameObjectManager      manager;
    GameObject*            pObject = manager.createGameObject( hashed_string( "Unit" ) );
    SkeletalMeshComponent* pMesh   = pObject->addComponent<SkeletalMeshComponent>();
    SW_REQUIRE_NOT_NULL( pMesh );
    pMesh->setSkeleton( makeSkeleton( 1.0f ) );

    CharacterBoneArray bones;
    CharacterPoseUtil::makeBindBones( pMesh->getSkeleton(), bones );
    BoneTransform moved;
    moved._translation = float3{ 3.0f, 0.0f, 0.0f };
    pMesh->getLocalPose().setBoneTransform( 1, moved );
    pMesh->applyExternalPose();
    SW_REQUIRE_TRUE( CharacterPoseUtil::copyUnitPose( *pMesh, bones ) );
    SW_EXPECT_NEAR( 3.0f, bones._listModel[1].getTranslation()._x, 1.0e-5f );
    SW_EXPECT_NEAR( 1.0f, bones._listLocal[1].getTranslation()._x, 1.0e-5f ); // 바인드 로컬은 그대로다

    pMesh->setSkeleton( makeSkeleton( 2.0f ) );
    SW_REQUIRE_TRUE( CharacterPoseUtil::copyUnitPose( *pMesh, bones ) );
    SW_EXPECT_NEAR( 2.0f, bones._listLocal[1].getTranslation()._x, 1.0e-5f );

    (void)bones.addBone( hashed_string( "tail" ), 0, float4x4::Identity );
    SW_REQUIRE_TRUE( CharacterPoseUtil::copyUnitPose( *pMesh, bones ) );
    SW_EXPECT_EQUAL( 2u, bones.getBoneCount() );
}

/** @brief [SocketBindingTest] 붙임 자리(`SocketAnchorComponent`)는 같은 오브젝트 유닛의 뼈를 따라가고 뼈의 배율은 물려주지 않는다 — 뼈가 내려가면 붙인 자식(안장)도 그만큼 내려간다 */
SW_TEST_CASE( SocketBindingTest, AnchorFollowsTheBoneWithoutItsScale )
{
    const shared_ptr<Skeleton> skeleton = make_shared<Skeleton>();
    BoneTransform              rootPose;
    rootPose._scale = float3{ 100.0f, 100.0f, 100.0f }; // 임포트한 스켈레톤의 루트 배율
    BoneTransform bodyPose;
    bodyPose._translation = float3{ 0.0f, 0.02f, 0.0f };
    (void)skeleton->addBone( hashed_string( "root" ), -1, rootPose );
    (void)skeleton->addBone( hashed_string( "Body" ), 0, bodyPose );

    GameObjectManager      manager;
    GameObject*            pHorse = manager.createGameObject( hashed_string( "Horse" ) );
    SceneComponent*        pRoot  = pHorse->addComponent<SceneComponent>();
    SkeletalMeshComponent* pMesh  = pHorse->addComponent<SkeletalMeshComponent>();
    SocketAnchorComponent* pAnchor = pHorse->addComponent<SocketAnchorComponent>();
    SceneComponent*        pAttached = pHorse->addComponent<SceneComponent>();
    SW_REQUIRE_TRUE( pMesh->attachToComponent( pRoot ) );
    SW_REQUIRE_TRUE( pAnchor->attachToComponent( pRoot ) );
    SW_REQUIRE_TRUE( pAttached->attachToComponent( pAnchor ) );
    pMesh->setLocalScale( float3{ 0.4f, 0.4f, 0.4f } );
    pMesh->setSkeleton( skeleton );
    pRoot->setLocalPosition( float3{ 3.0f, 0.0f, 0.0f } );
    pAttached->setLocalPosition( float3{ 0.0f, 0.5f, 0.0f } );
    SW_EXPECT_FALSE( SocketAnchorComponentTestAccess::snapToSocket( *pAnchor ) ); // 이름이 비었다
    pAnchor->setSocketName( hashed_string( "Body" ) );
    pAnchor->setLocalPosition( float3{ 0.0f, 0.7f, 0.0f } );
    manager.beginPlay();
    SW_EXPECT_NEAR( 0.7f, pAnchor->getLocalPosition()._y, 1.0e-3f ); // 시작은 되돌린 자리를 두고, 포즈가 나온 뒤의 틱이 맞춘다
    SW_REQUIRE_TRUE( SocketAnchorComponentTestAccess::snapToSocket( *pAnchor ) );
    SW_EXPECT_NEAR( 0.8f, pAnchor->getLocalPosition()._y, 1.0e-3f ); // 0.02 × 100 × 0.4
    SW_EXPECT_NEAR( 3.0f, pAttached->getWorldPosition()._x, 1.0e-3f );
    SW_EXPECT_NEAR( 1.3f, pAttached->getWorldPosition()._y, 1.0e-3f ); // 배율 40 을 물려받으면 20 m 위가 된다

    BoneTransform lowered;
    lowered._translation = float3{ 0.0f, 0.015f, 0.0f }; // 달리는 걸음새가 몸을 내린다
    pMesh->getLocalPose().setBoneTransform( 1, lowered );
    pMesh->applyExternalPose();
    manager.update( GameSeconds{ 1.0f / 60.0f } ); // 틱이 포즈를 따라간다
    SW_EXPECT_NEAR( 0.6f, pAnchor->getLocalPosition()._y, 1.0e-3f );
    SW_EXPECT_NEAR( 1.1f, pAttached->getWorldPosition()._y, 1.0e-3f );

    pAnchor->setSocketName( hashed_string( "NoSuchBone" ) );
    SW_EXPECT_LOG( "SocketAnchor.SocketMissing" );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_NEAR( 0.6f, pAnchor->getLocalPosition()._y, 1.0e-3f ); // 못 찾으면 제자리
}

SW_TEST_FILE_END()
