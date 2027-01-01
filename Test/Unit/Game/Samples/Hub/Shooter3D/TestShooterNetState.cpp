// ShooterNetStateTest — 슈터의 복제 상태(적 복제 객체 · 소유자 상태)는 칸 선언(`PROPERTY( Replicated, … )`)이 바이트를 정한다.
// 쓰고 읽으면 양자화 간격 안에서 같은 값이고, 선언 범위 밖 · 깨진 바이트는 읽기가 거절한다(nogpu, 에셋 없음).
// ShooterNetPawnTest — 네트워크 몸이 세션의 수명을 따른다(연결 없음).
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Data/Serialization/Layout/ReplicatedLayout.h"

#include "Game/Samples/Hub/Shooter3D/ShooterBodyMovementComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterNetPawnComponent.h"
#include "Game/Samples/Hub/Shooter3D/ShooterPlayerComponent.h"

#include "Foundation/Reflection/PropertyMetadata.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Layout/LayoutBitReport.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/SceneNetLinkTestBinding.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestShooterNetState )

using namespace sw;

namespace
{
    /** @struct ShooterNetPawnComponentTestAccess @brief `ShooterNetPawnComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ShooterNetPawnComponentTestAccess
    {
        static constexpr const utf8* kIsActive = "isActive";

        static bool isActive( const ShooterNetPawnComponent& self ) { return test::ReflectedMethod<bool()>::call( self, kIsActive ); }
    };
} // namespace

/** @brief [ShooterNetStateTest] 적 상태는 자리 1 cm · 요 0.001 라디안 간격으로 돌아오고, 단계가 선언 범위 밖이면 쓰지 않는다. */
SW_TEST_CASE( ShooterNetStateTest, EnemyStateRoundTripsWithinQuantizationStep )
{
    ShooterEnemyNetState sent;
    sent._position       = float3{ 12.345f, 0.5f, -7.891f };
    sent._yaw            = 1.2345f;
    sent._phase          = 3;
    sent._typeIndex      = 255;
    sent._appearanceSeed = 0xABCDEF01u;
    sent._health         = 712.34f;
    sent._maxHealth      = 1200.0f;
    BitWriter writer;
    SW_REQUIRE_TRUE( ReplicatedLayout::writeFull( sent, writer ) );
    SW_EXPECT_TRUE( writer.getBytes().size() < 4 * 4 + 1 + 2 + 5 ); // 손 코덱(실수 넷 · 가변 정수 셋 = 24 바이트)보다 작다

    BitReader            reader( writer.getBytes().data(), static_cast<int32>( writer.getBytes().size() ) );
    ShooterEnemyNetState received;
    SW_REQUIRE_TRUE( ReplicatedLayout::readFull( reader, received, nullptr ) == LayoutReadResult::Ok );
    SW_EXPECT_TRUE( ( received._position - sent._position ).getLength() <= 0.01f );
    SW_EXPECT_TRUE( MathUtil::abs( received._yaw - sent._yaw ) <= 0.001f );
    SW_EXPECT_EQUAL( sent._phase, received._phase );
    SW_EXPECT_EQUAL( sent._typeIndex, received._typeIndex );
    SW_EXPECT_EQUAL( sent._appearanceSeed, received._appearanceSeed );
    SW_EXPECT_TRUE( MathUtil::abs( received._health - sent._health ) <= 0.1f );
    SW_EXPECT_TRUE( MathUtil::abs( received._maxHealth - sent._maxHealth ) <= 0.1f );

    ShooterEnemyNetState badPhase = sent;
    badPhase._phase               = 5; // `ShooterEnemyPhase::Dying` 다음
    BitWriter badWriter;
    SW_EXPECT_FALSE( ReplicatedLayout::writeFull( badPhase, badWriter ) );
}

/**
 * @brief [ShooterNetStateTest] 클라이언트의 자기 몸은 서버가 알려 준 체력이 깎이면 맞은 표시를 낸다 — 첫 보고와 같은 체력 · 늘어난 체력(다시 태어남)에는 내지 않는다
 * @details 결함: 클라이언트에서는 피해를 정하는 `takeDamage` 가 돌지 않아 네트 판에서 자기 몸의 움찔 · 렌즈의 피가 나오지 않았다.
 */
SW_TEST_CASE( ShooterNetStateTest, ServerHealthDropShowsTheOwnBodyHurt )
{
    GameObjectManager             manager;
    ShooterPlayerComponent* const pPlayer = manager.createGameObject( hashed_string( "Player" ) )->addComponent<ShooterPlayerComponent>();
    SW_REQUIRE_TRUE( pPlayer != nullptr );
    pPlayer->applyServerReport( 0, 0, 100.0f, false ); // 첫 보고는 기준이다
    SW_EXPECT_EQUAL( 0u, pPlayer->getHitReactionCount() );
    pPlayer->applyServerReport( 0, 0, 80.0f, false );
    SW_EXPECT_EQUAL( 1u, pPlayer->getHitReactionCount() );
    pPlayer->applyServerReport( 0, 0, 80.0f, false );
    pPlayer->applyServerReport( 0, 0, 100.0f, false );
    SW_EXPECT_EQUAL( 1u, pPlayer->getHitReactionCount() );
}

/**
 * @brief [ShooterNetStateTest] 플레이어의 상태 칸은 안쪽 구조체로 모은 뒤에도 옛 이름 · 옛 순서이고, 근접 · 투척의 저작 칸은 컴포넌트의 칸이다
 * @details 배치 해시가 이름 · 형식 · 순서로 정해지므로 하나만 어긋나도 옛 세이브를 거절한다. 씬은 저작 칸을 컴포넌트의 속성으로 적는다.
 *          배치를 일부러 바꾸면(판을 올리면) 이 목록도 함께 고친다.
 */
SW_TEST_CASE( ShooterNetStateTest, PlayerPropertiesKeepTheSavedLayout )
{
    static constexpr const utf8* kArrStateName[] = {
        "_shotNoiseRadius", "_aimDistance", "_arrWeapon", "_healthStateMachine", "_handling", "_throwType", "_arrThrowCount", "_firePosition", "_fireZone",
        "_fireTick", "_markerType", "_listMeleePrevious", "_hitMarkerTimer", "_timeSinceShot", "_downTimer", "_bodyEyeHeight", "_bodyLegLift", "_bodyArmRatio",
        "_lookYaw", "_meleeElapsed", "_weaponIndex", "_shotCount", "_hitCount", "_meleeHitCount", "_hitReactionCount", "_killCount", "_downCount",
        "_bFirstPerson", "_bMeleeActive", "_bOut", "_bFlashlight", "_bInCover", "_bNoiseHeld", "_bKillcamTriggered" };
    vector<hashed_string> listStateName;
    for ( const PropertyInfo& prop : ShooterPlayerComponent::StaticType()->_listProperty )
    {
        if ( prop._metadata->hasFlag( PropertyMetadataFlag::RuntimeState ) )
            listStateName.push_back( prop._name );
    }
    SW_REQUIRE_EQUAL( std::size( kArrStateName ), listStateName.size() );
    for ( size_t index = 0; index < listStateName.size(); ++index )
    {
        SW_EXPECT_EQUAL( hashed_string( kArrStateName[index] ), listStateName[index] );
    }

    for ( const utf8* pName : { "_meleeDuration", "_meleeDamage", "_meleeImpulse", "_meleeReach", "_meleeRadius", "_meleeArc", "_listThrowableID", "_fireDuration", "_smokeDuration",
                                "_flashPrefab", "_smokePrefab", "_throwsPerType" } )
    {
        const PropertyInfo* pProperty = ShooterPlayerComponent::StaticType()->findProperty( hashed_string( pName ) );
        SW_EXPECT_TRUE_MSG( pProperty != nullptr && pProperty->_metadata->isAuthored(), pName );
    }
}

/** @brief [ShooterNetStateTest] 남의 몸 상태는 양자화 간격 안에서 돌아오고, 없는 무기 슬롯은 쓰지 않는다. 몸과 적의 복제 객체 번호는 겹치지 않는다. */
SW_TEST_CASE( ShooterNetStateTest, PawnStateRoundTripsWithinQuantizationStep )
{
    ShooterPawnNetState sent;
    sent._position    = float3{ 4.0f, 0.0f, -16.0f };
    sent._yaw         = -2.5f;
    sent._weaponIndex      = 2;
    sent._bAlive           = SW_FALSE;
    sent._hitReactionCount = 201;
    sent._floorNumber      = 300; // 예전 상한(움직이는 바닥 8)을 넘는 씬이다
    // 쏜 적 없는 플레이어의 발사 뒤 시간(10 초)은 복제 범위의 상한(1 초)으로 잘려 실린다 — 받는 쪽은 사격 동작(0.2 초) · 반동(0.12 초)이 끝난 뒤로만 읽는다.
    sent._timeSinceShot = 10.0f;
    BitWriter writer;
    SW_REQUIRE_TRUE( ReplicatedLayout::writeFull( sent, writer ) );
    BitReader           reader( writer.getBytes().data(), static_cast<int32>( writer.getBytes().size() ) );
    ShooterPawnNetState received;
    received._timeSinceShot = 0.0f;
    SW_REQUIRE_TRUE( ReplicatedLayout::readFull( reader, received, nullptr ) == LayoutReadResult::Ok );
    SW_EXPECT_TRUE( ( received._position - sent._position ).getLength() <= 0.01f );
    SW_EXPECT_TRUE( MathUtil::abs( received._yaw - sent._yaw ) <= 0.001f );
    SW_EXPECT_EQUAL( sent._weaponIndex, received._weaponIndex );
    SW_EXPECT_EQUAL( sent._bAlive, received._bAlive );
    SW_EXPECT_EQUAL( sent._floorNumber, received._floorNumber );
    SW_EXPECT_EQUAL( sent._hitReactionCount, received._hitReactionCount ); // 남의 몸의 맞음 움찔은 이 수가 바뀐 것으로 안다
    SW_EXPECT_NEAR( 1.0f, received._timeSinceShot, 0.005f );

    // 막 쏜 몸: 반동이 돌아오는 시간 안의 값이 5 ms 간격으로 돌아온다.
    sent._timeSinceShot = 0.033f;
    BitWriter shotWriter;
    SW_REQUIRE_TRUE( ReplicatedLayout::writeFull( sent, shotWriter ) );
    BitReader shotReader( shotWriter.getBytes().data(), static_cast<int32>( shotWriter.getBytes().size() ) );
    SW_REQUIRE_TRUE( ReplicatedLayout::readFull( shotReader, received, nullptr ) == LayoutReadResult::Ok );
    SW_EXPECT_NEAR( sent._timeSinceShot, received._timeSinceShot, 0.005f );

    sent._weaponIndex = 3;
    BitWriter badWriter;
    SW_EXPECT_FALSE( ReplicatedLayout::writeFull( sent, badWriter ) );
    SW_EXPECT_TRUE( ShooterNetPawnComponent::kPawnNetObjectID + ShooterNetPawnComponent::kMaxSeat <= ShooterNetPawnComponent::kEnemyNetObjectIDBase );
}

/** @brief [ShooterNetStateTest] 소유자 상태는 걸음 상태 · 서버 판정 결과 · 내 몸의 복제 객체를 한 선언으로 왕복하고, 잘린 바이트는 읽지 않는다. */
SW_TEST_CASE( ShooterNetStateTest, OwnerStateRoundTripsAsOneDeclaration )
{
    ShooterOwnerNetState sent;
    sent._move._position      = float3{ 3.0f, 1.5f, -2.25f };
    sent._move._verticalSpeed = -4.5f;
    sent._move._bOnGround     = SW_FALSE;
    sent._confirmedHitCount   = 17;
    sent._killCount           = 9;
    sent._pawnNetObjectID     = ShooterNetPawnComponent::kPawnNetObjectID + 1u;
    sent._bOut                = SW_TRUE;
    sent._health              = 62.5f;
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( ReplicatedLayout::writeFullBytes( sent, bytes ) );

    ShooterOwnerNetState received;
    SW_REQUIRE_TRUE( ReplicatedLayout::readFullBytes( bytes, received ) );
    SW_EXPECT_TRUE( received._move._position == sent._move._position );
    SW_EXPECT_EQUAL( sent._move._verticalSpeed, received._move._verticalSpeed );
    SW_EXPECT_EQUAL( sent._move._bOnGround, received._move._bOnGround );
    SW_EXPECT_EQUAL( sent._confirmedHitCount, received._confirmedHitCount );
    SW_EXPECT_EQUAL( sent._killCount, received._killCount );
    SW_EXPECT_EQUAL( sent._pawnNetObjectID, received._pawnNetObjectID );
    SW_EXPECT_EQUAL( sent._bOut, received._bOut );
    SW_EXPECT_EQUAL( sent._health, received._health );

    const vector<uint8> truncated( bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>( bytes.size() / 2 ) );
    SW_EXPECT_FALSE( ReplicatedLayout::readFullBytes( truncated, received ) );
}

/** @brief [ShooterNetStateTest] 소유자 상태의 비트를 칸마다 센다 — 걸음 상태가 대부분이고 실수는 원본 32 비트다. */
SW_TEST_CASE( ShooterNetStateTest, OwnerStateBitsByField )
{
    const test::LayoutBitReport report = test::LayoutBitReport::make( ReplicatedLayout::requireSchema<ShooterOwnerNetState>(), ShooterOwnerNetState{} );
    report.log( "ShooterOwnerNetState" );
    SW_EXPECT_EQUAL( 96 + 32 + 1, report.computeTotalBits( "_move." ) );
    SW_EXPECT_EQUAL( 32, report.computeTotalBits( "_health" ) );
    SW_EXPECT_EQUAL( 129 + 3 * 8 + 1 + ( 8 + 1 ) + 32, report.computeTotalBits( {} ) ); // 걸음 · 가변 정수 셋(0) · 끝난 판 · 바닥 틱 차이 · 체력
}

/** @brief [ShooterNetPawnTest] 플레이 중에 세션이 닫히면 역할을 놓고 몸이 혼자 하는 길로 돌아온다 — 아무도 옮기지 않는 몸(netDriven)이 남지 않는다. */
SW_TEST_CASE( ShooterNetPawnTest, ClosedSessionReturnsTheBodyToLocalMovement )
{
    GameObjectManager                   manager;
    SceneNetLinkTestBinding             link( manager, NetPeerRole::Client );
    GameObject* const                   pPlayer   = manager.createGameObject( hashed_string( "Player" ) );
    ShooterBodyMovementComponent* const pMovement = pPlayer->addComponent<ShooterBodyMovementComponent>();
    ShooterNetPawnComponent* const      pNetPawn  = pPlayer->addComponent<ShooterNetPawnComponent>();
    manager.beginPlay();
    SW_REQUIRE_TRUE( pNetPawn->isClient() );
    SW_EXPECT_TRUE( pMovement->isNetDriven() );

    link.closeSession();
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_FALSE( ShooterNetPawnComponentTestAccess::isActive( *pNetPawn ) );
    SW_EXPECT_FALSE( pMovement->isNetDriven() );
    manager.endPlay();
}

SW_TEST_FILE_END()
