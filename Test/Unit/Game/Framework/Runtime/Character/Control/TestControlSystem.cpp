#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다
#include "Core/Container/EnumArray.h"
#include "Core/File/FileUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/fixed_string.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/SceneTimeClocks.h"
#include "Engine/World/Physics/Component/RigidBodyComponent.h"
#include "Engine/World/Replay/ReplayFile.h"
#include "Engine/World/Scene/SceneContentPreload.h"
#include "Engine/Base/Frame/FrameTimeBudget.h"

#include "Game/Framework/Runtime/Base/GameMode/PrefabPool.h"
#include "Game/Framework/Runtime/Character/Control/AutoPlayPossession.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Controller/AIControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/IntentPlayback.h"
#include "Game/Framework/Runtime/Character/Control/Controller/IntentTrackControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/MirrorControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/PlayerControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Controller/RemoteControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntentHistory.h"
#include "Game/Framework/Runtime/Character/Control/Intent/IntentRewindSession.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Character/Movement/ClusterDriveComponent.h"
#include "Game/Framework/Runtime/Character/Replay/ReplayRecorder.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"
#include "Unit/Engine/Base/Subsystem/ScopedDeterministicRunPolicy.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Engine/Data/Serialization/Serializer/PropertyTestUtil.h"
#include "Unit/Engine/World/Physics/Component/PhysicsTestBodies.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/PrefabPoolComponentSpawner.h"
#include "Unit/Game/Framework/Runtime/Character/Control/ControlSystemTestAccess.h"

SW_TEST_FILE_BEGIN( TestControlSystem )

using namespace sw;

namespace
{
    /** @struct AIControllerComponentTestAccess @brief `AIControllerComponent` 의 비공개 값을 테스트에 엽니다. */
    struct AIControllerComponentTestAccess
    {
        static constexpr const utf8* kMoveStatusField = "_moveStatus";

        static NavMoveStatus getMoveStatus( const AIControllerComponent& self ) { return test::ReflectedFieldRead::readReference<NavMoveStatus>( self, kMoveStatusField ); }
    };

    /** @struct PawnComponentTestAccess @brief `PawnComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct PawnComponentTestAccess
    {
        static constexpr const utf8* kCaptureControlState = "captureControlState";

        static PawnControlState captureControlState( const PawnComponent& self ) { return test::ReflectedMethod<PawnControlState()>::call( self, kCaptureControlState ); }
    };

    /** @struct ControlIntentHistoryTestAccess @brief `ControlIntentHistory` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ControlIntentHistoryTestAccess
    {
        static constexpr const utf8* kCapacityTicksField = "_capacityTicks";

        static int32 getCapacityTicks( const ControlIntentHistory& self ) { return test::ReflectedFieldRead::read<int32>( self, kCapacityTicksField ); }
    };

    /** @brief 폰 하나와 기록 조종자 둘을 둔 씬입니다. 입력이 없어도 도는 조종자라 헤드리스로 돕니다. */
    struct ControlSystemFixture
    {
        GameObjectManager               _manager;
        GameObject*                     _pPawnObject{ nullptr };
        PawnComponent*                  _pPawn{ nullptr };
        IntentTrackControllerComponent* _pFirst{ nullptr };
        IntentTrackControllerComponent* _pSecond{ nullptr };

        ControlSystemFixture()
            : _pPawnObject{ _manager.createGameObject( hashed_string( "Hero" ) ) }
        {
            _pPawn   = _pPawnObject->addComponent<PawnComponent>();
            _pFirst  = _manager.createGameObject( hashed_string( "First" ) )->addComponent<IntentTrackControllerComponent>();
            _pSecond = _manager.createGameObject( hashed_string( "Second" ) )->addComponent<IntentTrackControllerComponent>();
            _manager.beginPlay();
        }

        void update() { _manager.update( GameSeconds{ 1.0f / 60.0f } ); }

        static ControlIntent makeMove( float32 forward )
        {
            ControlIntent intent;
            intent._move = float2{ 0.0f, forward };
            return intent;
        }
    };

    struct ControlTestUtil
    {
        static constexpr BlackboardKey<float3>  kGoalKey{ "Goal" };
        static constexpr BlackboardKey<float32> kDistanceKey{ "Distance" };
        static constexpr BlackboardKey<bool>    kAlertKey{ "Alert" };
        static constexpr BlackboardKey<float32> kStaleKey{ "Stale" };

        static ControlIntent makeFullIntent()
        {
            ControlIntent intent;
            intent._move         = float2{ 0.5f, -0.25f };
            intent._moveUp       = 1.0f;
            intent._controlYaw   = 1.25f;
            intent._controlPitch = -0.5f;
            intent._arrAnalog[0] = 1.0f;
            intent._arrAnalog[3] = -1.0f;
            intent.setButton( 0, true );
            intent.setButton( 31, true );
            intent.addTrigger( 0, 0.5f, 0.25f, ControlViewTick::makeSeen( 12.5 ) );
            return intent;
        }
    };

    /** @brief 조종 시스템의 틱에 서 있는 세계입니다. 키는 바이트 하나다(기록기 시작만 쓴다). */
    class ControlTickWorld final : public IIntentRewindTarget
    {
    public:
        explicit ControlTickWorld( const ControlSystem& system )
            : _system{ system }
        {
        }
        uint32 getTick() const override { return _system.getTick(); }
        bool   loadRecording( const ReplayFile& ) override { return true; }
        bool   captureKey( vector<uint8>& outBytes ) override
        {
            outBytes.assign( 1, uint8{ 0 } );
            return true;
        }
        bool   restoreKey( uint32, const vector<uint8>& ) override { return false; }
        void   stepTick() override {}
        uint64 stepReplayTick( float32 ) override { return 0; }

    private:
        const ControlSystem& _system;
    };
} // namespace

// ---------------------------------------------------------------------- 의도

SW_TEST_CASE( ControlIntentTest, ButtonsAreBitsAndOutOfRangeIsIgnored )
{
    ControlIntent intent;
    intent.setButton( 3, true );
    intent.addTrigger( 4, 0.0f, 0.0f, ControlViewTick::makePresent() );
    SW_EXPECT_TRUE( intent.isDown( 3 ) );
    SW_EXPECT_FALSE( intent.wasTriggered( 3 ) );
    SW_EXPECT_TRUE( intent.wasTriggered( 4 ) );
    SW_EXPECT_FALSE( intent.isDown( 4 ) );
    intent.setButton( 3, false );
    SW_EXPECT_FALSE( intent.isDown( 3 ) );

    // 폰에 없는 버튼(-1)은 늘 꺼져 있고 쓰기도 할 일이 없다.
    const ControlIntent before = intent;
    intent.setButton( -1, true );
    intent.setButton( ControlIntent::kButtonCount, true );
    intent.addTrigger( -1, 0.0f, 0.0f, ControlViewTick::makePresent() );
    intent.addTrigger( ControlIntent::kTriggerIndexCount, 0.0f, 0.0f, ControlViewTick::makePresent() );
    SW_EXPECT_TRUE( intent == before );
    SW_EXPECT_FALSE( intent.isDown( -1 ) );
    SW_EXPECT_FALSE( intent.wasTriggered( ControlIntent::kTriggerIndexCount ) );
}

// 누른 채 두면 한 칸만 내고, 놓거나 반대로 기울여야 다음 칸을 낸다. hold 는 지금 축을 이미 읽은 것으로 둔다.
SW_TEST_CASE( ControlIntentTest, AxisStepEdgeStepsOncePerTilt )
{
    AxisStepEdge edge;
    SW_EXPECT_EQUAL( 1, edge.consume( 0.9f, 0.5f ) );
    SW_EXPECT_EQUAL( 0, edge.consume( 0.9f, 0.5f ) );
    SW_EXPECT_EQUAL( 0, edge.consume( 0.2f, 0.5f ) );
    SW_EXPECT_EQUAL( -1, edge.consume( -0.9f, 0.5f ) );
    SW_EXPECT_EQUAL( 1, edge.consume( 0.9f, 0.5f ) );

    edge.reset();
    edge.hold( 0.9f, 0.5f );
    SW_EXPECT_EQUAL( 0, edge.consume( 0.9f, 0.5f ) );
}

// 요 0 이면 앞이 +Z, 오른쪽이 +X. 요 90° 면 앞이 +X.
SW_TEST_CASE( ControlIntentTest, MoveTurnsWithTheControlYaw )
{
    ControlIntent intent;
    intent._move       = float2{ 0.0f, 1.0f };
    const float3 ahead = intent.computeWorldMove();
    SW_EXPECT_NEAR( 1.0f, ahead._z, 1e-5f );
    SW_EXPECT_NEAR( 0.0f, ahead._x, 1e-5f );

    intent._controlYaw  = MathUtil::kHalfPi;
    const float3 turned = intent.computeWorldMove();
    SW_EXPECT_NEAR( 1.0f, turned._x, 1e-5f );
    SW_EXPECT_NEAR( 0.0f, turned._z, 1e-5f );

    intent._moveUp = -0.5f;
    SW_EXPECT_NEAR( -0.5f, intent.computeWorldMove()._y, 1e-5f );
}

SW_TEST_CASE( ControlIntentTest, WorldMoveRoundTripsAndIsLimitedToOne )
{
    ControlIntent intent;
    intent._controlYaw = 0.7f;
    intent.setWorldMove( float3{ 0.3f, 0.0f, -0.4f } );
    const float3 world = intent.computeWorldMove();
    SW_EXPECT_NEAR( 0.3f, world._x, 1e-5f );
    SW_EXPECT_NEAR( -0.4f, world._z, 1e-5f );

    intent.setWorldMove( float3{ 30.0f, 0.0f, 40.0f } );
    const float32 length = MathUtil::sqrt( intent._move._x * intent._move._x + intent._move._y * intent._move._y );
    SW_EXPECT_NEAR( 1.0f, length, 1e-5f );
}

// 로컬 · 원격 · 재생이 같은 값으로 움직이는 근거다: 선을 거친 값은 quantize 한 값과 같다.
SW_TEST_CASE( ControlIntentTest, WireFormatMatchesQuantize )
{
    ControlIntent intent = ControlTestUtil::makeFullIntent();
    BitWriter     writer;
    SW_REQUIRE_TRUE( intent.write( writer ) );
    SW_EXPECT_TRUE( writer.getByteCount() <= ControlIntent::kMaxSerializedBytes );

    ControlIntent read;
    BitReader     reader( writer.getBytes().data(), static_cast<int32>( writer.getByteCount() ) );
    SW_REQUIRE_TRUE( read.read( reader ) );
    intent.quantize();
    SW_EXPECT_TRUE( read == intent );
    SW_EXPECT_TRUE( read.isDown( 31 ) );
    SW_EXPECT_TRUE( read.wasTriggered( 0 ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, read._listTrigger.size() );
    SW_EXPECT_NEAR( 12.5, read._listTrigger[0].getViewTick().getServerTick( 0.0 ), 1e-6 );

    // 상한을 넘는 발동은 더하지 않는다 — 넘긴 의도는 쓰기가 실패해 그 틱이 통째로 빠진다.
    int32 addedCount = 0;
    for ( int32 index = 0; index < ControlIntent::kMaxTriggers; ++index )
    {
        addedCount += intent.addTrigger( 1, 0.0f, 0.0f, ControlViewTick::makePresent() ) ? 1 : 0;
    }
    SW_EXPECT_EQUAL( ControlIntent::kMaxTriggers - 1, addedCount );
    SW_EXPECT_EQUAL( static_cast<size_t>( ControlIntent::kMaxTriggers ), intent._listTrigger.size() );
    BitWriter crowded;
    SW_EXPECT_TRUE( intent.write( crowded ) );
    intent._listTrigger.push_back( intent._listTrigger.back() ); // 칸을 직접 고쳐 넘기면 쓰기는 여전히 거절한다
    BitWriter overflowed;
    SW_EXPECT_FALSE( intent.write( overflowed ) );
}

// 0 과 ±1 은 그대로 남는다 — 0 이 흐르면 서 있는 폰이 조금씩 움직인다.
SW_TEST_CASE( ControlIntentTest, QuantizeKeepsZeroAndUnitExact )
{
    ControlIntent intent;
    intent._move   = float2{ 1.0f, 0.0f };
    intent._moveUp = -1.0f;
    intent.quantize();
    SW_EXPECT_EQUAL( 1.0f, intent._move._x );
    SW_EXPECT_EQUAL( 0.0f, intent._move._y );
    SW_EXPECT_EQUAL( -1.0f, intent._moveUp );
    SW_EXPECT_EQUAL( 0.0f, intent._controlYaw );
}

// 대각선 최대 입력이 반올림으로 길이 1 을 넘으면 받는 쪽이 거절한다. 어떤 방향이든 선을 지나야 한다.
SW_TEST_CASE( ControlIntentTest, EveryMoveDirectionSurvivesTheWire )
{
    for ( int32 degree = 0; degree < 360; ++degree )
    {
        const float32 angle = static_cast<float32>( degree ) * MathUtil::kPi / 180.0f;
        ControlIntent intent;
        intent._move = float2{ MathUtil::sin( angle ), MathUtil::cos( angle ) };
        BitWriter writer;
        SW_REQUIRE_TRUE( intent.write( writer ) );
        ControlIntent read;
        BitReader     reader( writer.getBytes().data(), static_cast<int32>( writer.getByteCount() ) );
        SW_EXPECT_TRUE( read.read( reader ) );
    }
    ControlIntent tooLong;
    tooLong._move = float2{ 3.0f, 4.0f }; // 길면 길이 1 로 줄인다
    tooLong.quantize();
    const float32 length = MathUtil::sqrt( tooLong._move._x * tooLong._move._x + tooLong._move._y * tooLong._move._y );
    SW_EXPECT_TRUE( length <= 1.0f );
    SW_EXPECT_NEAR( 1.0f, length, 0.02f );
}

SW_TEST_CASE( ControlIntentTest, TruncatedBytesAreRefusedAndClearTheIntent )
{
    const ControlIntent intent = ControlTestUtil::makeFullIntent();
    BitWriter           writer;
    SW_REQUIRE_TRUE( intent.write( writer ) );
    ControlIntent read = intent;
    BitReader     reader( writer.getBytes().data(), 2 );
    SW_EXPECT_FALSE( read.read( reader ) );
    SW_EXPECT_TRUE( read == ControlIntent{} );
}

// ---------------------------------------------------------------------- 기록

SW_TEST_CASE( ControlIntentHistoryTest, TicksAccumulatePerPawn )
{
    ControlIntentHistory                  history;
    const TComponentHandle<PawnComponent> pawn{};
    history.initialize( 8 );
    history.record( 10, pawn, hashed_string( "Hero" ), ControlSystemFixture::makeMove( 0.5f ) );
    history.record( 11, pawn, hashed_string( "Hero" ), ControlSystemFixture::makeMove( 1.0f ) );
    SW_REQUIRE_EQUAL( 1, history.getTrackCount() );
    SW_EXPECT_TRUE( history.findTrack( ControlIntentTrackType::Pawn, hashed_string( "Hero" ) ) == 0 );
    SW_EXPECT_FALSE( history.findTrack( ControlIntentTrackType::Pawn, hashed_string( "Other" ) ).has_value() );
    SW_EXPECT_FALSE( history.findTrack( ControlIntentTrackType::GameModeInput, hashed_string( "Hero" ) ).has_value() ); // 이름이 같아도 종류가 다르면 다른 트랙이다

    vector<ControlIntent> listIntent;
    SW_REQUIRE_TRUE( history.copyTrack( 0, listIntent ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listIntent.size() );
    SW_EXPECT_EQUAL( 1.0f, listIntent[1]._move._y );
    SW_EXPECT_TRUE( history.findIntent( 0, 10 ) != nullptr );
    SW_EXPECT_TRUE( history.findIntent( 0, 12 ) == nullptr );
    SW_EXPECT_TRUE( history.findIntent( 5, 10 ) == nullptr );
    SW_EXPECT_FALSE( history.copyTrack( 5, listIntent ) );
}

// 건너뛴 틱은 이어 붙일 수 없다 — 그 틱부터 다시 쌓는다.
SW_TEST_CASE( ControlIntentHistoryTest, GapRestartsTheTrack )
{
    ControlIntentHistory                  history;
    const TComponentHandle<PawnComponent> pawn{};
    history.record( 1, pawn, hashed_string( "Hero" ), ControlSystemFixture::makeMove( 0.5f ) );
    history.record( 5, pawn, hashed_string( "Hero" ), ControlSystemFixture::makeMove( 1.0f ) );
    SW_EXPECT_EQUAL( uint32{ 5 }, history.getTrack( 0 )._firstTick );
    vector<ControlIntent> listIntent;
    SW_REQUIRE_TRUE( history.copyTrack( 0, listIntent ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, listIntent.size() );
}

// ---------------------------------------------------------------------- 빙의

SW_TEST_CASE( ControlSystemTest, PossessLinksBothSidesAndAPawnHasOneController )
{
    ControlSystemFixture fixture;
    SW_EXPECT_FALSE( fixture._pPawn->isPossessed() );
    fixture._pFirst->possess( *fixture._pPawn );
    SW_EXPECT_TRUE( fixture._pPawn->getController() == fixture._pFirst->getHandle() );
    SW_EXPECT_TRUE( fixture._pFirst->findPawn() == fixture._pPawn );

    fixture._pSecond->possess( *fixture._pPawn );
    SW_EXPECT_TRUE( fixture._pPawn->getController() == fixture._pSecond->getHandle() );
    SW_EXPECT_TRUE( fixture._pFirst->findPawn() == nullptr );

    fixture._pSecond->unpossess();
    SW_EXPECT_FALSE( fixture._pPawn->isPossessed() );
    fixture._pSecond->unpossess(); // 두 번 놓아도 괜찮다
}

/** @brief [ControlSystemTest] 리플레이를 트는 동안에는 씬 시작 조각을 벽시계 예산으로 다음 프레임에 넘기지 않는다 — 재생이 기록과 갈린다 */
SW_TEST_CASE( ControlSystemTest, ReplayStartsEveryPieceInItsTick )
{
    const test::ScopedDeterministicRunPolicy wallClock{ false };
    ControlSystemFixture                     fixture;
    ControlSystem&                           control = ControlSystem::getOrCreate( fixture._manager );
    SW_EXPECT_FALSE( fixture._manager.makeStartPieceBudget().isUnlimited() );

    const ControlIntentHistory history;
    control.setPlaybackHistory( &history );
    SW_EXPECT_TRUE( fixture._manager.makeStartPieceBudget().isUnlimited() );
    control.setPlaybackHistory( nullptr );
}

SW_TEST_CASE( ControlSystemTest, MovingToAnotherPawnReleasesTheFirst )
{
    ControlSystemFixture fixture;
    PawnComponent*       pOther = fixture._manager.createGameObject( hashed_string( "Other" ) )->addComponent<PawnComponent>();
    fixture._pFirst->possess( *fixture._pPawn );
    fixture._pFirst->possess( *pOther );
    SW_EXPECT_FALSE( fixture._pPawn->isPossessed() );
    SW_EXPECT_TRUE( pOther->getController() == fixture._pFirst->getHandle() );
}

// 폰의 연결은 빙의를 따라간다 — 탈것은 운전석 조종자의 연결이다.
SW_TEST_CASE( ControlSystemTest, InputPeerFollowsThePossession )
{
    ControlSystemFixture       fixture;
    RemoteControllerComponent* pRemote = RemoteControllerComponent::spawnForConnection( fixture._manager, hashed_string( "Remote" ), 6, *fixture._pPawn ); // 입력 피어 = 연결 id + 1
    SW_REQUIRE_NOT_NULL( pRemote );
    SW_EXPECT_EQUAL( 7u, fixture._pPawn->getInputPeer() );
    pRemote->transferToConnection( 8 );
    SW_EXPECT_EQUAL( 9u, fixture._pPawn->getInputPeer() );
    pRemote->unpossess();
    SW_EXPECT_EQUAL( 0u, fixture._pPawn->getInputPeer() );
}

// 켜면 AI 가 쥐고, 끄면 플레이어 0 이 되찾고 AI 는 사라진다. 다른 조종자(컷신)가 쥔 폰은 끈 채 그대로 둔다.
SW_TEST_CASE( AutoPlayPossessionTest, OnTakesThePawnAndOffHandsItBack )
{
    SW_EXPECT_LOG( "Control.AxisActionNotInInputMap" ); // 리그의 입력 맵에 폰의 이동 액션이 없다
    ControlSystemFixture fixture;
    AutoPlayPossession   autoPlay;
    GameObjectHandle     aiObject{};
    int32                spawnCount = 0;
    const auto           spawnAI    = [&fixture, &aiObject, &spawnCount]()
    {
        ++spawnCount;
        GameObject* const pObject = fixture._manager.createGameObject( hashed_string( "AutoPlayAI" ) );
        (void)pObject->addComponent<AIControllerComponent>();
        aiObject = pObject->getHandle();
        return pObject;
    };
    SW_EXPECT_FALSE( autoPlay.isStale( fixture._manager, nullptr, true ) );        // 폰이 없으면 맞출 것이 없다
    SW_EXPECT_TRUE( autoPlay.isStale( fixture._manager, fixture._pPawn, false ) ); // 아무도 쥐지 않은 폰은 꺼진 채여도 플레이어에게 준다
    SW_EXPECT_TRUE( autoPlay.isStale( fixture._manager, fixture._pPawn, true ) );

    AIControllerComponent* const pAI = autoPlay.sync( fixture._manager, *fixture._pPawn, true, spawnAI );
    SW_REQUIRE_NOT_NULL( pAI );
    SW_EXPECT_TRUE( fixture._pPawn->getController() == pAI->getHandle() );
    SW_EXPECT_FALSE( autoPlay.isStale( fixture._manager, fixture._pPawn, true ) );
    SW_EXPECT_TRUE( autoPlay.isStale( fixture._manager, fixture._pPawn, false ) );
    SW_EXPECT_TRUE( autoPlay.sync( fixture._manager, *fixture._pPawn, true, spawnAI ) == pAI ); // 이미 쥐었으면 다시 세우지 않는다
    SW_EXPECT_EQUAL( 1, spawnCount );

    SW_EXPECT_TRUE( autoPlay.sync( fixture._manager, *fixture._pPawn, false, spawnAI ) == nullptr );
    SW_EXPECT_TRUE( ControlSystem::findControllerType( fixture._manager, *fixture._pPawn ) == PawnControllerType::Player );
    SW_EXPECT_TRUE( ControlSystem::findControllerType( fixture._pPawn ) == PawnControllerType::Player ); // 감시 값 판은 매니저를 폰의 오브젝트에서 얻는다
    SW_EXPECT_FALSE( ControlSystem::findControllerType( nullptr ).has_value() );
    SW_EXPECT_FALSE( autoPlay.isStale( fixture._manager, fixture._pPawn, false ) );
    fixture.update();
    SW_EXPECT_TRUE( fixture._manager.resolveGameObject( aiObject ) == nullptr );

    fixture._pFirst->possess( *fixture._pPawn );
    SW_EXPECT_FALSE( autoPlay.isStale( fixture._manager, fixture._pPawn, false ) );
}

// 켠 채여도 컷신 트랙이 쥔 폰은 빼앗지 않고 AI 도 세우지 않는다. 세워 두면 그동안 끈 뒤 트랙이 플레이어에게 돌려줄 때 걷을 길이 없다.
// 트랙이 돌려준 뒤(빈 폰 · 플레이어)에야 AI 가 쥔다.
SW_TEST_CASE( AutoPlayPossessionTest, OnWaitsWhileACutsceneHoldsThePawn )
{
    ControlSystemFixture fixture;
    AutoPlayPossession   autoPlay;
    int32                spawnCount = 0;
    const auto           spawnAI    = [&fixture, &spawnCount]()
    {
        ++spawnCount;
        GameObject* const pObject = fixture._manager.createGameObject( hashed_string( "AutoPlayAI" ) );
        (void)pObject->addComponent<AIControllerComponent>();
        return pObject;
    };
    fixture._pFirst->play( *fixture._pPawn, { ControlSystemFixture::makeMove( 1.0f ) }, false );
    SW_EXPECT_FALSE( autoPlay.isStale( fixture._manager, fixture._pPawn, true ) );
    SW_EXPECT_TRUE( autoPlay.sync( fixture._manager, *fixture._pPawn, true, spawnAI ) == nullptr );
    SW_EXPECT_EQUAL( 0, spawnCount );
    SW_EXPECT_TRUE( fixture._pPawn->getController() == fixture._pFirst->getHandle() );

    fixture._pFirst->unpossess();
    SW_EXPECT_TRUE( autoPlay.isStale( fixture._manager, fixture._pPawn, true ) );
    AIControllerComponent* const pAI = autoPlay.sync( fixture._manager, *fixture._pPawn, true, spawnAI );
    SW_REQUIRE_NOT_NULL( pAI );
    SW_EXPECT_TRUE( fixture._pPawn->getController() == pAI->getHandle() );
    SW_EXPECT_EQUAL( 1, spawnCount );
}

// 프리팹이 AI 조종자를 세우지 못하면 오류 한 번이고, 걷기(`reset`) 전까지 플러시마다 다시 스폰하지 않는다.
SW_TEST_CASE( AutoPlayPossessionTest, RefusedPrefabSpawnsOnceUntilReset )
{
    SW_EXPECT_LOG( "AutoPlay.ControllerPrefabInvalid" );
    ControlSystemFixture fixture;
    AutoPlayPossession   autoPlay;
    int32                spawnCount        = 0;
    const auto           spawnNoController = [&fixture, &spawnCount]()
    {
        ++spawnCount;
        return fixture._manager.createGameObject( hashed_string( "NotAController" ) );
    };
    SW_EXPECT_TRUE( autoPlay.sync( fixture._manager, *fixture._pPawn, true, spawnNoController ) == nullptr );
    SW_EXPECT_FALSE( autoPlay.isStale( fixture._manager, fixture._pPawn, true ) );
    SW_EXPECT_TRUE( autoPlay.sync( fixture._manager, *fixture._pPawn, true, spawnNoController ) == nullptr );
    SW_EXPECT_EQUAL( 1, spawnCount );
    SW_EXPECT_FALSE( fixture._pPawn->isPossessed() );

    autoPlay.reset();
    SW_EXPECT_TRUE( autoPlay.isStale( fixture._manager, fixture._pPawn, true ) );
}

SW_TEST_CASE( ControlSystemTest, ControllerProducesAndReleaseStopsTheMotion )
{
    ControlSystemFixture fixture;
    fixture._pFirst->play( *fixture._pPawn, { ControlSystemFixture::makeMove( 1.0f ), ControlSystemFixture::makeMove( 0.5f ) }, false );
    fixture.update();
    SW_EXPECT_EQUAL( 1.0f, fixture._pPawn->getIntent()._move._y );
    fixture.update();
    SW_EXPECT_NEAR( 0.5f, fixture._pPawn->getIntent()._move._y, 0.01f );
    fixture.update();
    SW_EXPECT_EQUAL( 0.0f, fixture._pPawn->getIntent()._move._y ); // 트랙이 끝나면 의도는 0 이다
    SW_EXPECT_FALSE( fixture._pFirst->isPlaying() );
    SW_EXPECT_TRUE( fixture._pPawn->isPossessed() ); // 돌려주지 않으면 그대로 쥔다
}

/** @brief [ControlSystemTest] 따라 조종자는 범위 안에서 원천 폰의 의도를 그대로 내고, 범위 밖이면 세운다 */
SW_TEST_CASE( ControlSystemTest, MirrorControllerRepeatsTheSourceIntentInRange )
{
    ControlSystemFixture fixture;
    fixture._pPawnObject->addComponent<SceneComponent>();
    GameObject*     pFollower = fixture._manager.createGameObject( hashed_string( "Follower" ) );
    SceneComponent* pPlace    = pFollower->addComponent<SceneComponent>();
    PawnComponent*  pPawn     = pFollower->addComponent<PawnComponent>();
    pPlace->setLocalPosition( float3{ 2.0f, 0.0f, 0.0f } );
    MirrorControllerComponent* pMirror = fixture._manager.createGameObject( hashed_string( "Mind" ) )->addComponent<MirrorControllerComponent>();
    test::ReflectedFieldRead::write( *pMirror, "_source", fixture._pPawnObject->getHandle() );
    test::ReflectedFieldRead::write( *pMirror, "_linkRange", 5.0f );
    pMirror->possess( *pPawn );
    fixture._pFirst->play( *fixture._pPawn, { ControlSystemFixture::makeMove( 1.0f ), ControlSystemFixture::makeMove( 1.0f ), ControlSystemFixture::makeMove( 1.0f ), ControlSystemFixture::makeMove( 1.0f ) }, false );
    fixture.update();
    fixture.update();
    SW_EXPECT_EQUAL( 1.0f, pPawn->getIntent()._move._y );

    pPlace->setLocalPosition( float3{ 20.0f, 0.0f, 0.0f } );
    fixture.update();
    SW_EXPECT_EQUAL( 0.0f, pPawn->getIntent()._move._y );
}

/** @brief [ControlSystemTest] 묶음 이동은 폰의 의도 방향으로 자기와 자식의 강체를 함께 민다 */
SW_TEST_CASE( ControlSystemTest, ClusterDrivePushesOwnAndChildBodies )
{
    ControlSystemFixture fixture;
    (void)test::PhysicsTestBodies::addBox( fixture._manager, "Floor", float3{ 0.0f, -0.5f, 0.0f }, float3{ 20.0f, 0.5f, 20.0f }, PhysicsBodyType::Static );
    RigidBodyComponent* pCore = test::PhysicsTestBodies::addBox( *fixture._pPawnObject, float3{ 0.0f, 0.3f, 0.0f }, float3{ 0.25f, 0.25f, 0.25f }, PhysicsBodyType::Dynamic );
    RigidBodyComponent* pLimb = test::PhysicsTestBodies::addBox( fixture._manager, "Limb", float3{ 2.0f, 0.3f, 0.0f }, float3{ 0.25f, 0.25f, 0.25f }, PhysicsBodyType::Dynamic );
    SW_REQUIRE_NOT_NULL( pCore );
    SW_REQUIRE_NOT_NULL( pLimb );
    SW_REQUIRE_TRUE( pLimb->getOwner().attachToParent( fixture._pPawnObject, AttachRule::KeepWorld ) );
    fixture._pPawnObject->addComponent<ClusterDriveComponent>();
    fixture._pFirst->play( *fixture._pPawn, vector<ControlIntent>( 60, ControlSystemFixture::makeMove( 1.0f ) ), false );
    for ( uint32 frame = 0; frame < 60; ++frame )
    {
        fixture.update();
    }
    SW_EXPECT_TRUE( pCore->getLinearVelocity()._z > 1.0f );
    SW_EXPECT_TRUE( pLimb->getLinearVelocity()._z > 1.0f );
}

SW_TEST_CASE( ControlSystemTest, UnpossessedPawnStopsButKeepsItsLook )
{
    ControlSystemFixture fixture;
    ControlIntent        intent = ControlSystemFixture::makeMove( 1.0f );
    intent._controlYaw          = 0.5f;
    fixture._pFirst->play( *fixture._pPawn, { intent, intent }, false );
    fixture.update();
    fixture._pFirst->unpossess();
    SW_EXPECT_EQUAL( 0.0f, fixture._pPawn->getIntent()._move._y );
    SW_EXPECT_NEAR( 0.5f, fixture._pPawn->getIntent()._controlYaw, 1e-3f );
}

// 트랙이 끝나면 다음 틱에 빙의를 돌려준다. 같은 틱에 옮기면 두 조종자가 폰을 몬다.
SW_TEST_CASE( ControlSystemTest, PlaybackReturnsThePawnOnTheNextTick )
{
    ControlSystemFixture fixture;
    fixture._pFirst->possess( *fixture._pPawn );
    fixture._pSecond->play( *fixture._pPawn, { ControlSystemFixture::makeMove( 1.0f ) }, true );
    SW_EXPECT_TRUE( fixture._pPawn->getController() == fixture._pSecond->getHandle() );
    fixture.update();
    SW_EXPECT_TRUE( fixture._pPawn->getController() == fixture._pSecond->getHandle() );
    fixture.update();
    SW_EXPECT_TRUE( fixture._pPawn->getController() == fixture._pFirst->getHandle() );
}

SW_TEST_CASE( ControlSystemTest, PlaybackWithNoPreviousControllerReleases )
{
    ControlSystemFixture fixture;
    fixture._pSecond->play( *fixture._pPawn, { ControlSystemFixture::makeMove( 1.0f ) }, true );
    fixture.update();
    fixture.update();
    SW_EXPECT_FALSE( fixture._pPawn->isPossessed() );
}

// 트랙이 끝난 틱에 미룬 반환이 남은 채 새 트랙을 걸면, 그 반환이 새 빙의를 풀지 않는다(시나리오의 잇단 `<Intent>`).
SW_TEST_CASE( ControlSystemTest, PlaybackRestartedBeforeTheReturnKeepsThePawn )
{
    ControlSystemFixture fixture;
    fixture._pSecond->play( *fixture._pPawn, { ControlSystemFixture::makeMove( 1.0f ) }, true );
    fixture.update(); // 마지막 의도를 내고 반환을 미룬다
    fixture._pSecond->play( *fixture._pPawn, { ControlSystemFixture::makeMove( 1.0f ), ControlSystemFixture::makeMove( 1.0f ) }, true );
    fixture.update();
    SW_EXPECT_TRUE( fixture._pPawn->getController() == fixture._pSecond->getHandle() );
}

SW_TEST_CASE( ControlSystemTest, QueuedPossessIgnoresDeadControllers )
{
    ControlSystemFixture fixture;
    ControlSystem&       system = ControlSystem::getOrCreate( fixture._manager );
    system.queuePossess( TComponentHandle<ControllerComponent>{ fixture._pFirst }, TComponentHandle<PawnComponent>{ fixture._pPawn } );
    SW_EXPECT_FALSE( fixture._pPawn->isPossessed() ); // 다음 틱 첫머리에 적용한다
    fixture.update();
    SW_EXPECT_TRUE( fixture._pPawn->getController() == fixture._pFirst->getHandle() );

    system.queuePossess( TComponentHandle<ControllerComponent>{}, TComponentHandle<PawnComponent>{ fixture._pPawn } );
    fixture.update();
    SW_EXPECT_TRUE( fixture._pPawn->getController() == fixture._pFirst->getHandle() );

    system.queuePossess( TComponentHandle<ControllerComponent>{ fixture._pFirst }, TComponentHandle<PawnComponent>{} ); // 무효 폰은 놓기다
    fixture.update();
    SW_EXPECT_FALSE( fixture._pPawn->isPossessed() );
}

SW_TEST_CASE( ControlSystemTest, ControlRotationRequestsAndOffsetsApply )
{
    ControlSystemFixture fixture;
    fixture._pFirst->possess( *fixture._pPawn );
    fixture._pPawn->requestControlRotation( 1.0f, 0.25f );
    fixture.update();
    SW_EXPECT_NEAR( 1.0f, fixture._pPawn->getIntent()._controlYaw, 1e-3f );
    SW_EXPECT_NEAR( 0.25f, fixture._pPawn->getIntent()._controlPitch, 1e-3f );

    fixture._pPawn->addControlRotationOffset( 0.5f, 0.0f );
    fixture.update();
    SW_EXPECT_NEAR( 1.5f, fixture._pPawn->getIntent()._controlYaw, 1e-3f );

    // 요청은 그 앞의 오프셋을 버린다.
    fixture._pPawn->addControlRotationOffset( 2.0f, 0.0f );
    fixture._pPawn->requestControlRotation( 0.1f, 0.0f );
    fixture.update();
    SW_EXPECT_NEAR( 0.1f, fixture._pPawn->getIntent()._controlYaw, 1e-3f );

    // 피치는 폰의 한도 안이다.
    fixture._pPawn->addControlRotationOffset( 0.0f, 50.0f );
    fixture.update();
    SW_EXPECT_NEAR( fixture._pPawn->getMaxPitch(), fixture._pPawn->getIntent()._controlPitch, 1e-3f );
}

// 폰의 시계가 세계보다 빠르면 추가 걸음은 조종자를 돌리지 않고 발동은 첫 걸음에만 남는다(걸음마다 남으면 눌림 한 번이 네 번 난다).
SW_TEST_CASE( ControlSystemTest, ExtraStepsOfAFasterPawnDoNotRepeatTriggers )
{
    ControlSystemFixture fixture;
    SceneTimeClocks&     clocks = fixture._manager.getTimeClocks();
    const uint16         fast   = clocks.addClock( SceneTimeClocks::kDefaultGroupClock );
    SW_EXPECT_TRUE( clocks.setScale( fast, 4.0f ) );

    ControlIntent intent = ControlSystemFixture::makeMove( 1.0f );
    intent.addTrigger( 0, 0.0f, 0.0f, ControlViewTick::makeSeen( 1.0 ) );
    fixture._pFirst->play( *fixture._pPawn, { intent, intent }, false );
    fixture.update();
    SW_EXPECT_EQUAL( size_t{ 1 }, fixture._pPawn->getIntent()._listTrigger.size() ); // 세계 속도의 폰은 손대지 않는다

    fixture._pPawnObject->setTimeClock( fast );
    fixture.update();
    SW_EXPECT_TRUE( fixture._pPawn->getIntent()._listTrigger.empty() );
    SW_EXPECT_EQUAL( 1.0f, fixture._pPawn->getIntent()._move._y ); // 누르고 있는 입력은 이어진다
}

SW_TEST_CASE( ControlSystemTest, UnpossessedPawnStillAppliesRotationRequests )
{
    ControlSystemFixture fixture;
    fixture._pPawn->requestControlRotation( 0.5f, 0.0f );
    fixture.update();
    SW_EXPECT_NEAR( 0.5f, fixture._pPawn->getIntent()._controlYaw, 1e-3f );
}

SW_TEST_CASE( ControlSystemTest, ButtonSchemaNamesFindTheirIndex )
{
    ControlSystemFixture fixture;
    fixture._pPawn->setButtonNames( { hashed_string( "Jump" ), hashed_string( "Fire" ) } );
    fixture._pPawn->setAnalogNames( { hashed_string( "Throttle" ) } );
    SW_EXPECT_TRUE( fixture._pPawn->findButton( hashed_string( "Fire" ) ) == 1 );
    SW_EXPECT_FALSE( fixture._pPawn->findButton( hashed_string( "Nope" ) ).has_value() );
    SW_EXPECT_TRUE( fixture._pPawn->findAnalog( hashed_string( "Throttle" ) ) == 0 );
    SW_EXPECT_FALSE( fixture._pPawn->isButtonDown( nullopt ) );
    SW_EXPECT_FALSE( fixture._pPawn->isButtonDown( -1 ) );
}

SW_TEST_CASE( ControlSystemTest, SchemaNamesPastTheIntentSlotsAreNotFound )
{
    // 의도의 칸 수를 넘는 이름은 조종자가 채우지 않는다. 인덱스를 주면 그 입력이 조용히 늘 꺼져 있으므로 없는 이름으로 알린다.
    ControlSystemFixture                   fixture;
    fixed_string<constant::buffer::kMax32> name;
    vector<hashed_string>                  listButton;
    for ( int32 index = 0; index <= ControlIntent::kButtonCount; ++index )
    {
        formatstring( name, "B%#", index );
        listButton.push_back( hashed_string( name.c_str() ) );
    }
    vector<hashed_string> listAnalog;
    for ( int32 index = 0; index <= ControlIntent::kAnalogCount; ++index )
    {
        formatstring( name, "A%#", index );
        listAnalog.push_back( hashed_string( name.c_str() ) );
    }
    fixture._pPawn->setButtonNames( listButton );
    fixture._pPawn->setAnalogNames( listAnalog );

    SW_EXPECT_TRUE( fixture._pPawn->findButton( listButton[ControlIntent::kButtonCount - 1] ) == ControlIntent::kButtonCount - 1 );
    SW_EXPECT_FALSE( fixture._pPawn->findButton( listButton[ControlIntent::kButtonCount] ).has_value() );
    SW_EXPECT_TRUE( fixture._pPawn->findAnalog( listAnalog[ControlIntent::kAnalogCount - 1] ) == ControlIntent::kAnalogCount - 1 );
    SW_EXPECT_FALSE( fixture._pPawn->findAnalog( listAnalog[ControlIntent::kAnalogCount] ).has_value() );
}

SW_TEST_CASE( ControlSystemTest, AutoPossessPlayersCountFromPlayer0 )
{
    // 플레이어가 아닌 값이 Player0 뒤에 끼면 그 뒤 플레이어의 번호가 밀린다.
    SW_EXPECT_FALSE( PawnComponent::findPlayerIndex( PawnAutoPossess::None ).has_value() );
    SW_EXPECT_FALSE( PawnComponent::findPlayerIndex( PawnAutoPossess::AI ).has_value() );
    SW_EXPECT_TRUE( PawnComponent::findPlayerIndex( PawnAutoPossess::Player0 ) == 0u );
    SW_EXPECT_TRUE( PawnComponent::findPlayerIndex( PawnAutoPossess::Player3 ) == 3u );
}

/** @brief [ControlSystemTest] 플레이어 번호로 조종자를 찾기만 하면 만들지 않고, 만든 뒤에는 그 번호의 것만 찾는다 */
SW_TEST_CASE( ControlSystemTest, FindPlayerControllerNeverCreates )
{
    GameObjectManager manager;
    SW_EXPECT_NULL( ControlSystem::findPlayerController( manager, 1 ) );
    SW_EXPECT_TRUE( manager.getComponentRegistry().getAll<PlayerControllerComponent>().empty() );
    PlayerControllerComponent* const pSecond = ControlSystem::getOrCreatePlayerController( manager, 1 );
    SW_REQUIRE_NOT_NULL( pSecond );
    SW_EXPECT_TRUE( ControlSystem::findPlayerController( manager, 1 ) == pSecond );
    SW_EXPECT_NULL( ControlSystem::findPlayerController( manager, 0 ) );
}

SW_TEST_CASE( ControlSystemTest, AutoPossessSpawnsAnAIThatDiesWithThePawn )
{
    GameObjectManager manager;
    GameObject*       pObject = manager.createGameObject( hashed_string( "Guard" ) );
    PawnComponent*    pPawn   = pObject->addComponent<PawnComponent>();
    pPawn->setAutoPossess( PawnAutoPossess::AI );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_FALSE( pPawn->isPossessed() ); // 플레이 전에는 쥐지 않는다

    manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_REQUIRE_TRUE( pPawn->isPossessed() );
    const ControllerComponent* pController = manager.resolveComponent( pPawn->getController() );
    SW_REQUIRE_NOT_NULL( pController );
    SW_EXPECT_TRUE( pController->isSpawnedForPawn() );
    SW_EXPECT_TRUE( pController->getOwner().isTransient() ); // 세이브 · 핫 리로드가 싣지 않는다 — 복원한 폰이 다시 세운다
    const GameObjectHandle controllerObject = pController->getOwner().getHandle();

    manager.destroyGameObject( pObject );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( manager.resolveGameObject( controllerObject ) == nullptr );
}

/** @brief [ControlSystemTest] 월드 원점이 옮겨지면 AI 조종자의 목적지와 블랙보드의 위치도 같은 만큼 옮겨진다 — 옛 원점 기준의 자리로 가지 않는다. 위치가 아닌 값은 그대로다 */
SW_TEST_CASE( ControlSystemTest, AIPositionsFollowTheWorldOrigin )
{
    GameObjectManager      manager;
    AIControllerComponent* pAI = manager.createGameObject( hashed_string( "AI" ) )->addComponent<AIControllerComponent>();
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    pAI->moveTo( float3{ 1010.0f, 2.0f, 5.0f } );
    Blackboard& blackboard = pAI->getBlackboard();
    blackboard.declare( ControlTestUtil::kGoalKey, ControlTestUtil::kDistanceKey );
    blackboard.set( ControlTestUtil::kGoalKey, float3{ 1010.0f, 2.0f, 5.0f } );
    blackboard.set( ControlTestUtil::kDistanceKey, 7.0f );

    manager.notifyWorldOriginShifted( float3{ -1000.0f, 0.0f, 0.0f } );
    SW_EXPECT_TRUE( ( pAI->getDestination() == float3{ 10.0f, 2.0f, 5.0f } ) );
    SW_EXPECT_TRUE( ( blackboard.get( ControlTestUtil::kGoalKey ) == sw::optional<float3>( float3{ 10.0f, 2.0f, 5.0f } ) ) );
    SW_EXPECT_TRUE( blackboard.get( ControlTestUtil::kDistanceKey ) == sw::optional<float32>( 7.0f ) );
}

/** @brief [ControlSystemTest] 풀(`PrefabPool`)에 돌려준 폰은 자동 빙의가 세운 AI 조종자를 놓고(조종자는 지워진다) 쉬는 동안 쥐이지 않다가, 다시 꺼내면 갓 스폰한 폰처럼 다시 빙의된다 */
SW_TEST_CASE( ControlSystemTest, PooledPawnDropsItsAIAndIsPossessedAgainWhenReused )
{
    GameObjectManager manager;
    PrefabPool        pool = PrefabPoolComponentSpawner<PawnComponent>::makePool( 2 );
    manager.beginPlay();
    GameObject* pObject = pool.acquire( manager, "Guard" );
    SW_REQUIRE_NOT_NULL( pObject );
    PawnComponent* pPawn = pObject->getComponent<PawnComponent>();
    SW_REQUIRE_NOT_NULL( pPawn );
    pPawn->setAutoPossess( PawnAutoPossess::AI );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_REQUIRE_TRUE( pPawn->isPossessed() );
    const ControllerComponent* pFirstController = manager.resolveComponent( pPawn->getController() );
    SW_REQUIRE_NOT_NULL( pFirstController );
    const GameObjectHandle firstControllerObject = pFirstController->getOwner().getHandle();

    pool.release( manager, pObject->getHandle() );
    SW_EXPECT_FALSE( pPawn->isPossessed() );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( manager.resolveGameObject( firstControllerObject ) == nullptr );
    SW_EXPECT_FALSE( pPawn->isPossessed() ); // 꺼져 쉬는 폰은 쥐지 않는다

    SW_REQUIRE_TRUE( pool.acquire( manager, "Guard" ) == pObject );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( pPawn->isPossessed() );
    SW_EXPECT_EQUAL( uint64{ 1 }, pool.getCreatedCount().get() );
}

// 폰도 조종자도 없으면 시스템이 프레임에서 빠진다.
SW_TEST_CASE( ControlSystemTest, SystemLeavesWhenNothingUsesIt )
{
    GameObjectManager manager;
    SW_EXPECT_TRUE( ControlSystem::find( manager ) == nullptr );
    GameObject* pObject = manager.createGameObject( hashed_string( "Hero" ) );
    (void)pObject->addComponent<PawnComponent>();
    SW_EXPECT_TRUE( ControlSystem::find( manager ) != nullptr );
    manager.destroyGameObject( pObject );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( ControlSystem::find( manager ) == nullptr );
}

SW_TEST_CASE( ControlSystemTest, RecordingCapturesEachTick )
{
    ControlSystemFixture fixture;
    ControlSystem&       system = ControlSystem::getOrCreate( fixture._manager );
    fixture._pFirst->play( *fixture._pPawn, { ControlSystemFixture::makeMove( 1.0f ), ControlSystemFixture::makeMove( 0.5f ) }, false );
    ControlSystemTestAccess::setRecording( system, true, 16 );
    SW_EXPECT_TRUE( ControlSystemTestAccess::isRecording( system ) );
    fixture.update();
    fixture.update();
    ControlSystemTestAccess::setRecording( system, false );
    fixture.update();
    const optional<int32> track = ControlSystemTestAccess::getHistory( system ).findTrack( ControlIntentTrackType::Pawn, hashed_string( "Hero" ) );
    SW_REQUIRE_TRUE( track.has_value() );
    vector<ControlIntent> listIntent;
    SW_REQUIRE_TRUE( ControlSystemTestAccess::getHistory( system ).copyTrack( *track, listIntent ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listIntent.size() );
    SW_EXPECT_EQUAL( 1.0f, listIntent[0]._move._y );
    SW_EXPECT_EQUAL( 16, ControlIntentHistoryTestAccess::getCapacityTicks( ControlSystemTestAccess::getHistory( system ) ) );
}

/** @brief 기록 중 명령 대상의 이름이 재생 읽기 상한(`kMaxNameBytes`)보다 길면 명령을 적용하지 않고 싣지도 않는다. 상한 안의 이름은 싣는다 */
SW_TEST_CASE( ControlSystemTest, CommandWithOverlongTargetNameIsRefused )
{
    SW_EXPECT_LOG( "ControlSystem.CommandTargetNameTooLong" );
    ControlSystemFixture fixture;
    ControlSystem&       system = ControlSystem::getOrCreate( fixture._manager );
    ControlSystemTestAccess::setRecording( system, true, 16 );
    BitWriter command;
    command.writeVarUint( 7u );

    const string longName( static_cast<size_t>( ControlIntentHistory::kMaxNameBytes ) + 1, 'n' );
    GameObject*  pLong = fixture._manager.createGameObject( hashed_string( longName ) );
    SW_REQUIRE_TRUE( pLong != nullptr && pLong->getName().view().size() > static_cast<size_t>( ControlIntentHistory::kMaxNameBytes ) );
    bool bApplied = false;
    SW_EXPECT_FALSE( ControlSystem::acceptCommand( *pLong, command, [&bApplied]( AcceptedGameCommand )
    { bApplied = true; } ) );
    SW_EXPECT_FALSE( bApplied );
    SW_EXPECT_EQUAL( uint32{ 0 }, system.getPendingCommandByteCount() );

    GameObject* pShort = fixture._manager.createGameObject( hashed_string( "Target" ) );
    SW_REQUIRE_TRUE( pShort != nullptr );
    SW_EXPECT_TRUE( ControlSystem::acceptCommand( *pShort, command, [&bApplied]( AcceptedGameCommand )
    { bApplied = true; } ) );
    SW_EXPECT_TRUE( bApplied );
    SW_EXPECT_TRUE( system.getPendingCommandByteCount() > 0u );
}

/** @brief 리플레이 기록기를 붙이면 시뮬레이션이 돈 틱마다 상태 해시 · dt · 의도 덩이가 그 틱 번호로 하나씩 쌓이고, 떼면 멈춘다. 기록기의 시작 틱에 서 있지 않으면 붙지 않는다 */
SW_TEST_CASE( ControlSystemTest, ReplayRecorderGetsEachTick )
{
    SW_EXPECT_LOG( "ControlSystem.ReplayRecorderTickMismatch" );
    ControlSystemFixture fixture;
    ControlSystem&       system = ControlSystem::getOrCreate( fixture._manager );
    fixture._pFirst->play( *fixture._pPawn, { ControlSystemFixture::makeMove( 1.0f ), ControlSystemFixture::makeMove( 0.5f ) }, false );
    ControlTickWorld         world{ system };
    expected<ReplayRecorder> started = ReplayRecorder::start( 1, world, 60 );
    SW_REQUIRE_TRUE( started.has_value() );
    ReplayRecorder& recorder = *started;
    system.setTick( 3 );
    SW_EXPECT_FALSE( system.attachReplayRecorder( recorder ) );
    system.setTick( 0 );
    SW_REQUIRE_TRUE( system.attachReplayRecorder( recorder ) );
    SW_EXPECT_TRUE( ControlSystemTestAccess::isRecording( system ) );
    fixture.update();
    fixture.update();
    system.detachReplayRecorder();
    fixture.update();
    uint32 arrCount[kEnumCount<ReplayTrack>] = {};
    for ( const ReplayFile::Chunk& chunk : recorder.getFile().getChunks() )
    {
        SW_EXPECT_TRUE( chunk._tick < 2 );
        ++arrCount[static_cast<size_t>( chunk._track )];
    }
    SW_EXPECT_EQUAL( 1u, arrCount[static_cast<size_t>( ReplayTrack::KeySnapshot )] );
    SW_EXPECT_EQUAL( 2u, arrCount[static_cast<size_t>( ReplayTrack::StateHash )] );
    SW_EXPECT_EQUAL( build::kShipping ? 0u : 2u, arrCount[static_cast<size_t>( ReplayTrack::ObjectHashes )] ); // 갈림 진단용 요약은 개발 구성만 싣는다
    SW_EXPECT_EQUAL( 2u, arrCount[static_cast<size_t>( ReplayTrack::FrameDelta )] );
    SW_EXPECT_EQUAL( 2u, arrCount[static_cast<size_t>( ReplayTrack::Intent )] );
    SW_EXPECT_FALSE( recorder.isAttached() );

    // 연결은 두 쪽 수명에 묶인다. 기록기가 먼저 사라지면 다음 틱이 사라진 주소를 부르지 않는다(ASan).
    {
        expected<ReplayRecorder> replaced = ReplayRecorder::start( 1, world, 60 );
        expected<ReplayRecorder> early    = ReplayRecorder::start( 1, world, 60 );
        SW_REQUIRE_TRUE( replaced.has_value() && early.has_value() );
        SW_REQUIRE_TRUE( system.attachReplayRecorder( *replaced ) );
        SW_EXPECT_TRUE( replaced->isAttached() );
        SW_REQUIRE_TRUE( system.attachReplayRecorder( *early ) ); // 다른 기록기를 붙이면 앞 것은 떼어진다
        SW_EXPECT_FALSE( replaced->isAttached() );
        SW_EXPECT_TRUE( early->isAttached() );
    }
    fixture.update();
    // 조종 시스템이 먼저 사라지면(장면을 내림) 기록기는 연결이 끊겼음을 안다.
    expected<ReplayRecorder> late = ReplayRecorder::start( 1, world, 60 );
    SW_REQUIRE_TRUE( late.has_value() );
    SW_REQUIRE_TRUE( system.attachReplayRecorder( *late ) );
    fixture._manager.removeFrameSystem<ControlSystem>();
    SW_EXPECT_FALSE( late->isAttached() );
}

/**
 * @brief 뗀 기록기는 뗀 틱에 선 조종 시스템에만 다시 붙고(로컬 킬캠 복귀), 다시 붙은 뒤의 dt · 의도 덩이가 빈틈 없이 이어진다.
 * @details 킬캠은 기록기를 떼고 지난 틱을 돈 뒤 죽은 자리 키로 돌아온다. 키 복원이 세운 새 조종 시스템은 의도 기록이 비어 있다(`setRecording( false )` 로 흉내 낸다).
 */
SW_TEST_CASE( ControlSystemTest, ReplayRecorderReattachesAtTheTickItLeft )
{
    SW_EXPECT_LOG( "ControlSystem.ReplayRecorderTickMismatch" );
    ControlSystemFixture fixture;
    ControlSystem&       system = ControlSystem::getOrCreate( fixture._manager );
    fixture._pFirst->play( *fixture._pPawn, { ControlSystemFixture::makeMove( 1.0f ), ControlSystemFixture::makeMove( 0.5f ), ControlSystemFixture::makeMove( 0.25f ), ControlSystemFixture::makeMove( -0.5f ) }, false );
    ControlTickWorld         world{ system };
    expected<ReplayRecorder> started = ReplayRecorder::start( 1, world, 60 );
    SW_REQUIRE_TRUE( started.has_value() );
    ReplayRecorder& recorder = *started;
    SW_REQUIRE_TRUE( system.attachReplayRecorder( recorder ) );
    fixture.update();
    fixture.update();
    system.detachReplayRecorder();
    SW_EXPECT_EQUAL( 0u, recorder.getStartTick() );
    SW_EXPECT_EQUAL( 2u, recorder.getAttachTick() );

    system.setTick( 1 ); // 킬캠이 지난 틱을 도는 자리
    SW_EXPECT_FALSE( system.attachReplayRecorder( recorder ) );
    system.setTick( 2 ); // 죽은 자리 키로 돌아온 자리
    ControlSystemTestAccess::setRecording( system, false );
    SW_REQUIRE_TRUE( system.attachReplayRecorder( recorder ) );
    fixture.update();
    fixture.update();
    system.detachReplayRecorder();

    uint32 deltaCount = 0;
    for ( const ReplayFile::Chunk& chunk : recorder.getFile().getChunks() )
    {
        if ( chunk._track != ReplayTrack::FrameDelta )
            continue;
        SW_EXPECT_EQUAL( deltaCount, chunk._tick );
        ++deltaCount;
    }
    SW_EXPECT_EQUAL( 4u, deltaCount );
    ControlIntentHistory loaded;
    SW_REQUIRE_TRUE( loaded.readChunks( recorder.getFile(), "test" ).has_value() );
    SW_REQUIRE_EQUAL( 1, loaded.getTrackCount() );
    SW_EXPECT_EQUAL( 0u, loaded.getTrack( 0 )._firstTick );
    vector<ControlIntent> listIntent;
    SW_REQUIRE_TRUE( loaded.copyTrack( 0, listIntent ) );
    SW_REQUIRE_EQUAL( size_t{ 4 }, listIntent.size() );
    ControlIntent expected = ControlSystemFixture::makeMove( -0.5f );
    expected.quantize(); // 기록은 양자화한 의도다(-0.5 는 -64/127 칸)
    SW_EXPECT_EQUAL( expected._move._y, listIntent[3]._move._y );
}

// ---------------------------------------------------------------------- 재생 진입점

SW_TEST_CASE( IntentPlaybackTest, TracksFindTheirPawnsByName )
{
    SW_EXPECT_LOG( "IntentPlayback.IntentPlaybackSkippedTrack" );
    ControlSystemFixture                  fixture;
    ControlIntentHistory                  history;
    const TComponentHandle<PawnComponent> pawn{};
    history.record( 0, pawn, hashed_string( "Hero" ), ControlSystemFixture::makeMove( 1.0f ) );
    const TComponentHandle<PawnComponent> ghost{};
    ControlIntentHistory                  withGhost;
    withGhost.record( 0, ghost, hashed_string( "NoSuchPawn" ), ControlSystemFixture::makeMove( 1.0f ) );

    SW_EXPECT_EQUAL( 1u, IntentPlayback::start( fixture._manager, history, false, 0 ) );
    fixture.update();
    SW_EXPECT_EQUAL( 1.0f, fixture._pPawn->getIntent()._move._y );
    GameObject* pTrackObject = fixture._manager.findGameObjectByName( hashed_string( "IntentTrack.Hero" ) );
    SW_EXPECT_TRUE( pTrackObject != nullptr );

    uint32 skipped = 0;
    SW_EXPECT_EQUAL( 0u, IntentPlayback::start( fixture._manager, withGhost, false, 0, &skipped ) );
    SW_EXPECT_EQUAL( 1u, skipped );
}

// 다시 재생해도 조종자를 하나만 쓴다. 되감기는 키 틱에서 이어 돈다.
SW_TEST_CASE( IntentPlaybackTest, RestartReusesTheControllerAndHonoursTheFirstIndex )
{
    ControlSystemFixture                  fixture;
    ControlIntentHistory                  history;
    const TComponentHandle<PawnComponent> pawn{};
    history.record( 0, pawn, hashed_string( "Hero" ), ControlSystemFixture::makeMove( 0.5f ) );
    history.record( 1, pawn, hashed_string( "Hero" ), ControlSystemFixture::makeMove( 1.0f ) );

    SW_EXPECT_EQUAL( 1u, IntentPlayback::start( fixture._manager, history, false, 1 ) );
    fixture.update();
    SW_EXPECT_EQUAL( 1.0f, fixture._pPawn->getIntent()._move._y ); // 둘째 틱부터 나온다

    const uint32 objectCount = fixture._manager.getComponentRegistry().getAll<ControllerComponent>().size();
    SW_EXPECT_EQUAL( 1u, IntentPlayback::start( fixture._manager, history, false, 0 ) );
    SW_EXPECT_EQUAL( objectCount, static_cast<uint32>( fixture._manager.getComponentRegistry().getAll<ControllerComponent>().size() ) );

    // 트랙보다 뒤에서 이어 돌면 그 폰은 이미 끝났다 — 건드리지 않고 건너뛴 것도 아니다.
    uint32 skipped = 9;
    SW_EXPECT_EQUAL( 0u, IntentPlayback::start( fixture._manager, history, false, 5, &skipped ) );
    SW_EXPECT_EQUAL( 0u, skipped );
}

/**
 * @brief [IntentPlaybackTest] 결함: 키 뒤에 처음 선 폰(감독이 세운 적)의 트랙을 키 복원이 지금 걸려 해 폰이 없다고 건너뛰었다(킬캠 리플레이의 IntentPlaybackSkippedTrack).
 *        키 틱으로 이어 돌기(`resumeAt`)는 그 트랙을 건드리지 않고, 그 첫 틱 앞의 `startTracksBeginningAt` 이 처음부터 건다.
 */
SW_TEST_CASE( IntentPlaybackTest, TrackBeginningAfterTheKeyStartsAtItsFirstTick )
{
    ControlSystemFixture                  fixture;
    ControlIntentHistory                  history;
    const TComponentHandle<PawnComponent> pawn{};
    history.record( 3, pawn, hashed_string( "Hero" ), ControlSystemFixture::makeMove( 1.0f ) );
    history.record( 4, pawn, hashed_string( "Hero" ), ControlSystemFixture::makeMove( 0.5f ) );

    uint32 skipped = 9;
    SW_EXPECT_EQUAL( 0u, IntentPlayback::resumeAt( fixture._manager, history, 0, &skipped ) );
    SW_EXPECT_EQUAL( 0u, skipped );
    SW_EXPECT_TRUE( fixture._manager.findGameObjectByName( hashed_string( "IntentTrack.Hero" ) ) == nullptr ); // 키 틱에는 아무도 몰지 않는다

    SW_EXPECT_EQUAL( 0u, IntentPlayback::startTracksBeginningAt( fixture._manager, history, 2 ) );
    SW_EXPECT_EQUAL( 1u, IntentPlayback::startTracksBeginningAt( fixture._manager, history, 3, &skipped ) );
    SW_EXPECT_EQUAL( 0u, skipped );
    fixture.update();
    SW_EXPECT_EQUAL( 1.0f, fixture._pPawn->getIntent()._move._y ); // 트랙의 첫 칸부터 나온다
}

/**
 * @brief [IntentPlaybackTest] 결함: 재생 세계가 자동 빙의가 AI 인 폰(사격장 적)에도 트랙을 걸어 자동 빙의가 AI 조종자를 세우지 않았다.
 *        폰이 실은 조종자 상태(블랙보드 · 행동 트리 단계 경과)가 키 값에서 멈춰, 키 복원 뒤 첫 틱을 돈 해시가 기록과 갈렸다(shooter3d 리플레이 왕복 tick 3).
 *        재생 진입점 둘은 그 폰을 남겨 두고, 첫 조종 프레임에 다시 선 AI 조종자가 실린 상태에서 판단을 잇는다. 개발 명령의 `start` 는 그대로 AI 대신 몬다.
 */
SW_TEST_CASE( IntentPlaybackTest, ReplayLeavesAutoAIPawnsToTheirRestoredController )
{
    GameObjectManager manager;
    PawnComponent*    pKeyed = manager.createGameObject( hashed_string( "Enemy" ) )->addComponent<PawnComponent>();
    PawnComponent*    pLater = manager.createGameObject( hashed_string( "Enemy_2" ) )->addComponent<PawnComponent>();
    pKeyed->setAutoPossess( PawnAutoPossess::AI );
    pLater->setAutoPossess( PawnAutoPossess::AI );
    manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    AIControllerComponent* pAI = static_cast<AIControllerComponent*>( manager.resolveComponent( pKeyed->getController() ) );
    SW_REQUIRE_NOT_NULL( pAI );
    pAI->setStateName( hashed_string( "Seen" ) ); // 기본 조종자는 블랙보드 키를 선언하지 않아 상태 이름으로 판단 상태를 싣는다
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( ComponentStateCodec::captureObject( pKeyed->getOwner(), bytes ) ); // 조종자는 폰의 파생이라 오브젝트 상태에 함께 실린다
    SW_REQUIRE_TRUE( bytes.empty() == false );
    ControlIntentHistory history;
    history.record( 0, TComponentHandle<PawnComponent>{ pKeyed }, hashed_string( "Enemy" ), ControlSystemFixture::makeMove( 1.0f ) );
    history.record( 1, TComponentHandle<PawnComponent>{ pKeyed }, hashed_string( "Enemy" ), ControlSystemFixture::makeMove( 1.0f ) );
    history.record( 2, TComponentHandle<PawnComponent>{ pLater }, hashed_string( "Enemy_2" ), ControlSystemFixture::makeMove( 1.0f ) );

    GameObjectManager restoredManager;
    PawnComponent*    pRestored = restoredManager.createGameObject( hashed_string( "Enemy" ) )->addComponent<PawnComponent>();
    PawnComponent*    pSpawned  = restoredManager.createGameObject( hashed_string( "Enemy_2" ) )->addComponent<PawnComponent>();
    pRestored->setAutoPossess( PawnAutoPossess::AI );
    pSpawned->setAutoPossess( PawnAutoPossess::AI );
    ComponentStateCodec::restoreObject( pRestored->getOwner(), bytes );
    restoredManager.beginPlay();
    uint32 skipped = 9;
    SW_EXPECT_EQUAL( 0u, IntentPlayback::resumeAt( restoredManager, history, 1, &skipped ) );
    SW_EXPECT_EQUAL( 0u, skipped ); // 맡긴 폰은 건너뛴 트랙이 아니다(경고 없음)
    SW_EXPECT_EQUAL( 0u, IntentPlayback::startTracksBeginningAt( restoredManager, history, 2, &skipped ) );
    SW_EXPECT_EQUAL( 0u, skipped );
    SW_EXPECT_TRUE( restoredManager.findGameObjectByName( hashed_string( "IntentTrack.Enemy" ) ) == nullptr );

    restoredManager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( ControlSystem::findControllerType( restoredManager, *pRestored ) == PawnControllerType::AI );
    SW_EXPECT_TRUE( ControlSystem::findControllerType( restoredManager, *pSpawned ) == PawnControllerType::AI );
    const AIControllerComponent* pRestoredAI = static_cast<const AIControllerComponent*>( restoredManager.resolveComponent( pRestored->getController() ) );
    SW_REQUIRE_NOT_NULL( pRestoredAI );
    SW_EXPECT_TRUE( pRestoredAI->getStateName() == hashed_string( "Seen" ) ); // 키의 판단 상태에서 잇는다

    SW_EXPECT_EQUAL( 2u, IntentPlayback::start( restoredManager, history, false, 0 ) );
}

// 감독이 AI 조종자를 직접 빙의시킨 폰(아레나 적)은 자동 빙의가 AI 가 아니다. 트랙이 빼앗으면 AI 의 이동 목표가 키 값에서 멈춘다.
SW_TEST_CASE( IntentPlaybackTest, ReplayLeavesPawnsAnAIControllerAlreadyHolds )
{
    GameObjectManager      manager;
    PawnComponent*         pPawn = manager.createGameObject( hashed_string( "Grunt" ) )->addComponent<PawnComponent>();
    AIControllerComponent* pAI   = manager.createGameObject( hashed_string( "GruntAI" ) )->addComponent<AIControllerComponent>();
    manager.beginPlay();
    pAI->possess( *pPawn );
    ControlIntentHistory history;
    history.record( 0, TComponentHandle<PawnComponent>{ pPawn }, hashed_string( "Grunt" ), ControlSystemFixture::makeMove( 1.0f ) );

    uint32 skipped = 9;
    SW_EXPECT_EQUAL( 0u, IntentPlayback::resumeAt( manager, history, 0, &skipped ) );
    SW_EXPECT_EQUAL( 0u, skipped );
    SW_EXPECT_TRUE( ControlSystem::findControllerType( manager, *pPawn ) == PawnControllerType::AI );
}

/** @brief [IntentPlaybackTest] 기록이 아닌 바이트는 이유와 출처를 담은 오류이고 기록은 비운다(디스크 파일 읽기는 개발 명령 `intent.play` 가 한다) */
SW_TEST_CASE( IntentPlaybackTest, UnreadableBytesReportAnError )
{
    SW_EXPECT_LOG( "Replay.Truncated" ); // 리플레이 파일 읽기가 머리보다 짧은 바이트를 오류 로그와 함께 거절한다
    ControlIntentHistory history;
    const vector<uint8>  bytes{ 0xDE, 0xAD };
    const expected<void> loaded = history.loadFromBytes( bytes, "garbage.swintent" );
    SW_REQUIRE_FALSE( loaded.has_value() );
    SW_EXPECT_FALSE( loaded.error().message().empty() );
    SW_EXPECT_TRUE( loaded.error().detail().find( "garbage.swintent" ) != string_view::npos );
    SW_EXPECT_EQUAL( 0, history.getTrackCount() );
}

/**
 * @brief [IntentPlaybackTest] 조종자의 트랙 칸은 공유 캐시 종류라 미리 읽기가 붙들고, 시작한 조종자가 그 기록을 튼다
 * @details 음성 대조: 칸이 경로 글(`DataPath`)이던 때는 미리 읽기가 바이트만 읽고 버려, 플레이 중 스폰한 조종자의 `onBeginPlay` 가 게임 스레드에서 다시 읽었다.
 */
SW_TEST_CASE( IntentPlaybackTest, PreloadHoldsTheTrackFileOfAController )
{
    const test::ScopedScratchDomain       domain;
    const string                          trackID = test::ScopedScratchDomain::makeID( "hero.swreplay" ).str();
    ControlIntentHistory                  history;
    const TComponentHandle<PawnComponent> recordedPawn{};
    history.record( 0, recordedPawn, hashed_string( "Hero" ), ControlSystemFixture::makeMove( 1.0f ) );
    ReplayFile file{ 1 };
    SW_REQUIRE_TRUE( ReplayRecorder::appendIntentHistory( history, file ) );
    SW_REQUIRE_TRUE( file.writeFile( domain.makeDiskPath( "hero.swreplay" ) ).has_value() );

    const AssetCacheBase* const pCache = engine::EngineScopeUtil::getSubsystem<AssetManager>().getCacheRegistry().findAssetCache( SharedAssetCache<ControlIntentHistory>::kAssetTypeName );
    SW_REQUIRE_TRUE( pCache != nullptr );
    SW_REQUIRE_FALSE( pCache->isCached( trackID ) );
    SceneContentPreload preload;
    SW_REQUIRE_TRUE( test::TestRunner::waitUntil( [&]()
    { return preload.update( {}, { trackID } ); } ) );
    SW_EXPECT_TRUE( pCache->isCached( trackID ) );

    GameObjectManager               manager;
    PawnComponent* const            pPawn       = manager.createGameObject( hashed_string( "Hero" ) )->addComponent<PawnComponent>();
    IntentTrackControllerComponent* pController = manager.createGameObject( hashed_string( "Track" ) )->addComponent<IntentTrackControllerComponent>();
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *pController, "_trackFile", trackID ) );
    SW_REQUIRE_TRUE( PropertyTestUtil::applyText( *pController, "_trackName", "Hero" ) );
    manager.beginPlay();
    pController->possess( *pPawn );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 1.0f, pPawn->getIntent()._move._y );
}

/** @brief [ControlSystemTest] 바라보던 쪽은 상태에 실리고 다시 빙의한 조종자가 잇는다 — 불러온 플레이어가 늘 같은 쪽을 보지 않는다 */
SW_TEST_CASE( ControlSystemTest, RestoredPawnKeepsTheControlRotation )
{
    ControlSystemFixture fixture;
    Archive              forward;
    fixture._pPawn->writeState( forward );
    SW_EXPECT_EQUAL( uint64{ 0 }, static_cast<uint64>( forward.getSize() ) );
    fixture._pPawn->requestControlRotation( 1.25f, -0.5f );
    fixture.update();
    Archive written;
    fixture._pPawn->writeState( written );
    vector<uint8> bytes;
    written.writeData( bytes );

    PawnComponent* pRebuilt = fixture._manager.createGameObject( hashed_string( "Rebuilt" ) )->addComponent<PawnComponent>();
    SW_REQUIRE_NOT_NULL( pRebuilt );
    ComponentStateCodec::restoreComponent( *pRebuilt, std::move( bytes ) );
    fixture._pFirst->possess( *pRebuilt );
    SW_EXPECT_NEAR( 1.25f, fixture._pFirst->getControlYaw(), 1.0e-3f );
    SW_EXPECT_NEAR( -0.5f, fixture._pFirst->getControlPitch(), 1.0e-3f );
}

/** @brief [ControlSystemTest] AI 의 판단 상태(블랙보드 · 상태 이름 · 목적지 · 초점)는 상태로 남는다 — 월드 원점이 옮겨진 뒤에 되살려도 같은 절대 자리다 */
SW_TEST_CASE( ControlSystemTest, AIStateSurvivesRestore )
{
    GameObjectManager      manager;
    AIControllerComponent* pAI = manager.createGameObject( hashed_string( "AI" ) )->addComponent<AIControllerComponent>();
    pAI->moveTo( float3{ 1010.0f, 2.0f, 5.0f } );
    pAI->setStateName( hashed_string( "Chase" ) );
    Blackboard& written = pAI->getBlackboard();
    written.declare( ControlTestUtil::kGoalKey, ControlTestUtil::kDistanceKey, ControlTestUtil::kAlertKey, ControlTestUtil::kStaleKey );
    written.set( ControlTestUtil::kGoalKey, float3{ 1010.0f, 2.0f, 5.0f } );
    written.set( ControlTestUtil::kDistanceKey, 7.0f );
    written.set( ControlTestUtil::kAlertKey, true );
    Archive archive;
    pAI->writeState( archive );
    vector<uint8> bytes;
    archive.writeData( bytes );

    GameObjectManager      restoredManager;
    AIControllerComponent* pRestored = restoredManager.createGameObject( hashed_string( "AI" ) )->addComponent<AIControllerComponent>();
    restoredManager.setWorldOrigin( double3{ 1000.0, 0.0, 0.0 } );
    pRestored->getBlackboard().declare( ControlTestUtil::kGoalKey, ControlTestUtil::kDistanceKey, ControlTestUtil::kAlertKey, ControlTestUtil::kStaleKey );
    pRestored->getBlackboard().set( ControlTestUtil::kStaleKey, 1.0f );
    ComponentStateCodec::restoreComponent( *pRestored, std::move( bytes ) );
    SW_EXPECT_TRUE( pRestored->hasDestination() );
    SW_EXPECT_NEAR( 10.0f, pRestored->getDestination()._x, 1.0e-3f );
    SW_EXPECT_TRUE( pRestored->getStateName() == hashed_string( "Chase" ) );
    SW_EXPECT_TRUE( AIControllerComponentTestAccess::getMoveStatus( *pRestored ) == NavMoveStatus::Moving );
    const Blackboard& blackboard = pRestored->getBlackboard();
    SW_EXPECT_NEAR( 10.0f, blackboard.get( ControlTestUtil::kGoalKey ).value_or( float3{} )._x, 1.0e-3f );
    SW_EXPECT_TRUE( blackboard.get( ControlTestUtil::kDistanceKey ) == sw::optional<float32>( 7.0f ) );
    SW_EXPECT_TRUE( blackboard.isSet( ControlTestUtil::kAlertKey ) );
    SW_EXPECT_FALSE( blackboard.isSet( ControlTestUtil::kStaleKey ) ); // 읽기는 통째로 바꾼다
}

/**
 * @brief [ControlSystemTest] 자동 빙의가 세운 AI 조종자는 폰이 세운 파생이라, 그 판단 상태가 폰 오브젝트 상태에 실리고 되살린 폰이 다시 세운 조종자가 첫 판단 전에 받는다
 * @details 키 복원과 같은 차례다. 오브젝트 상태를 입힌 뒤 시작하면 폰의 시작이 조종자를 세우고, 다음 시작 단계가 조종 프레임보다 먼저 그 조종자에 상태를 입힌다.
 */
SW_TEST_CASE( ControlSystemTest, SpawnedAIControllerStateTravelsWithThePawn )
{
    GameObjectManager manager;
    PawnComponent*    pPawn = manager.createGameObject( hashed_string( "Enemy" ) )->addComponent<PawnComponent>();
    pPawn->setAutoPossess( PawnAutoPossess::AI );
    manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    AIControllerComponent* pAI = static_cast<AIControllerComponent*>( manager.resolveComponent( pPawn->getController() ) );
    SW_REQUIRE_NOT_NULL( pAI );
    SW_EXPECT_TRUE( pAI->getOwner().isTransient() ); // 파생이라 씬 섹션에 실리지 않는다
    pAI->moveTo( float3{ 3.0f, 0.0f, 4.0f } );
    pAI->setStateName( hashed_string( "Seen" ) );
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( ComponentStateCodec::captureObject( pPawn->getOwner(), bytes ) );
    SW_REQUIRE_TRUE( bytes.empty() == false );

    GameObjectManager restoredManager;
    PawnComponent*    pRestored = restoredManager.createGameObject( hashed_string( "Enemy" ) )->addComponent<PawnComponent>();
    pRestored->setAutoPossess( PawnAutoPossess::AI );
    ComponentStateCodec::restoreObject( pRestored->getOwner(), bytes );
    restoredManager.beginPlay();
    SW_EXPECT_TRUE( pRestored->isPossessed() ); // 실린 조종자 상태가 있어 시작에서 바로 세웠다
    restoredManager.update( GameSeconds{ 1.0f / 60.0f } );
    const AIControllerComponent* pRestoredAI = static_cast<const AIControllerComponent*>( restoredManager.resolveComponent( pRestored->getController() ) );
    SW_REQUIRE_NOT_NULL( pRestoredAI );
    SW_EXPECT_TRUE( pRestoredAI->hasDestination() );
    SW_EXPECT_NEAR( 3.0f, pRestoredAI->getDestination()._x, 1.0e-3f );
    SW_EXPECT_TRUE( pRestoredAI->getStateName() == hashed_string( "Seen" ) );
    vector<uint8> bytesAgain;
    SW_REQUIRE_TRUE( ComponentStateCodec::captureObject( pRestored->getOwner(), bytesAgain ) );
    SW_EXPECT_TRUE( bytesAgain.empty() == false ); // 입힌 뒤에는 산 조종자에서 다시 뜬다
}

/**
 * @brief [ControlSystemTest] 결함: 폰을 입힐 때는 자동 빙의 조종자가 아직 없어 조종자 회전을 버렸고, 시작에서 선 조종자가 의도의 회전을 받았다.
 *        시작 단계 뒤 폰 상태가 입힌 바이트와 갈려 `DerivedStateOverwritten` 오류가 났다(shooter_3d_slice). 맡아 둔 회전을 빙의가 받는다.
 */
SW_TEST_CASE( ControlSystemTest, SpawnedAIControllerKeepsTheRestoredRotation )
{
    GameObjectManager manager;
    PawnComponent*    pPawn = manager.createGameObject( hashed_string( "Enemy" ) )->addComponent<PawnComponent>();
    pPawn->setAutoPossess( PawnAutoPossess::AI );
    manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    AIControllerComponent* pAI = static_cast<AIControllerComponent*>( manager.resolveComponent( pPawn->getController() ) );
    SW_REQUIRE_NOT_NULL( pAI );
    pAI->setControlRotation( 0.75f, -0.25f ); // 의도의 회전과 다르다(다음 조종 프레임 전)
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( ComponentStateCodec::captureObject( pPawn->getOwner(), bytes ) );
    SW_REQUIRE_TRUE( bytes.empty() == false );

    GameObjectManager restoredManager;
    PawnComponent*    pRestored = restoredManager.createGameObject( hashed_string( "Enemy" ) )->addComponent<PawnComponent>();
    pRestored->setAutoPossess( PawnAutoPossess::AI );
    ComponentStateCodec::restoreObject( pRestored->getOwner(), bytes );
    SW_EXPECT_NEAR( 0.75f, PawnComponentTestAccess::captureControlState( *pRestored )._controllerYaw, 1.0e-6f ); // 조종자가 서기 전에도 맡아 둔 회전으로 뜬다
    restoredManager.beginPlay();
    const ControllerComponent* pRestoredAI = restoredManager.resolveComponent( pRestored->getController() );
    SW_REQUIRE_NOT_NULL( pRestoredAI );
    SW_EXPECT_NEAR( 0.75f, pRestoredAI->getControlYaw(), 1.0e-6f );
    SW_EXPECT_NEAR( -0.25f, pRestoredAI->getControlPitch(), 1.0e-6f );
    vector<uint8> bytesAgain;
    SW_REQUIRE_TRUE( ComponentStateCodec::captureObject( pRestored->getOwner(), bytesAgain ) );
    SW_EXPECT_TRUE( bytesAgain == bytes );
}

/** @brief [ControlSystemTest] 실린 조종자 상태가 없는 폰은 시작에서 조종자를 세우지 않고 첫 조종 프레임에 쥔다(새 판의 빙의 때는 그대로다) */
SW_TEST_CASE( ControlSystemTest, FreshAIPawnPossessesOnTheFirstControlFrame )
{
    GameObjectManager manager;
    PawnComponent*    pPawn = manager.createGameObject( hashed_string( "Enemy" ) )->addComponent<PawnComponent>();
    pPawn->setAutoPossess( PawnAutoPossess::AI );
    manager.beginPlay();
    SW_EXPECT_FALSE( pPawn->isPossessed() );
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_TRUE( pPawn->isPossessed() );
}

/**
 * @brief [ControlSystemTest] 빙의 전에 건 조종 회전 요청 · 오프셋이 남은 채 뜬 상태를 되살린 폰도 첫 조종 프레임에 조종자에 같은 요로 넣는다
 * @details 사격장 적은 감독 플러시(틱 뒤)에서 `launch` 가 요청을 걸고, 자동 빙의는 다음 조종 프레임에 한다. 키가 그 사이에 찍히면 요청을 버린 재생은
 *          조종 요 0 에서 시작해 다음 틱 해시가 기록과 갈렸다(shooter3d 리플레이 왕복).
 */
SW_TEST_CASE( ControlSystemTest, PendingControlRotationTravelsWithThePawn )
{
    GameObjectManager manager;
    PawnComponent*    pPawn = manager.createGameObject( hashed_string( "Enemy" ) )->addComponent<PawnComponent>();
    pPawn->setAutoPossess( PawnAutoPossess::AI );
    manager.beginPlay();
    pPawn->requestControlRotation( 1.25f, 0.0f );
    pPawn->addControlRotationOffset( 0.5f, 0.0f );
    Archive written;
    pPawn->writeState( written );
    vector<uint8> bytes;
    written.writeData( bytes );

    GameObjectManager restoredManager;
    PawnComponent*    pRestored = restoredManager.createGameObject( hashed_string( "Enemy" ) )->addComponent<PawnComponent>();
    pRestored->setAutoPossess( PawnAutoPossess::AI );
    ComponentStateCodec::restoreComponent( *pRestored, std::move( bytes ) );
    restoredManager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    restoredManager.update( GameSeconds{ 1.0f / 60.0f } );
    const ControllerComponent* pRecorded = manager.resolveComponent( pPawn->getController() );
    const ControllerComponent* pReplayed = restoredManager.resolveComponent( pRestored->getController() );
    SW_REQUIRE_NOT_NULL( pRecorded );
    SW_REQUIRE_NOT_NULL( pReplayed );
    SW_EXPECT_NEAR( 1.75f, pRecorded->getControlYaw(), 1.0e-3f );
    SW_EXPECT_EQUAL( pRecorded->getControlYaw(), pReplayed->getControlYaw() );
    SW_EXPECT_EQUAL( pPawn->getIntent()._controlYaw, pRestored->getIntent()._controlYaw );
}

/**
 * @brief [ControlSystemTest] 이미 쥔 조종자는 뜬 조종 회전을 의도 격자로 자르지 않고 그대로 받고, 되살린 폰을 다시 뜨면 입힌 바이트와 같다
 * @details 키 복원은 몸을 세우고 빙의한 뒤 상태를 입힌다(아레나 `spawnUnit`). 회전을 다음 조종 프레임의 요청으로 넘기면 고정소수점으로 잘려 회전 속도로 도는 AI 가
 *          기록과 갈리고, 시작 직후 다시 뜬 상태가 입힌 것과 달라 `GameObjectManager.DerivedStateOverwritten` 이 난다.
 */
SW_TEST_CASE( ControlSystemTest, PossessedPawnRestoresTheExactControllerRotation )
{
    GameObjectManager               manager;
    PawnComponent*                  pPawn       = manager.createGameObject( hashed_string( "Hero" ) )->addComponent<PawnComponent>();
    IntentTrackControllerComponent* pController = manager.createGameObject( hashed_string( "Controller" ) )->addComponent<IntentTrackControllerComponent>();
    pController->possess( *pPawn );
    pController->setControlRotation( 0.123456f, -0.0654321f ); // 의도 격자(0.0001 rad) 밖의 값
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( ComponentStateCodec::captureObject( pPawn->getOwner(), bytes ) );
    SW_REQUIRE_TRUE( bytes.empty() == false );

    GameObjectManager               restoredManager;
    PawnComponent*                  pRestored           = restoredManager.createGameObject( hashed_string( "Hero" ) )->addComponent<PawnComponent>();
    IntentTrackControllerComponent* pRestoredController = restoredManager.createGameObject( hashed_string( "Controller" ) )->addComponent<IntentTrackControllerComponent>();
    pRestoredController->possess( *pRestored );
    ComponentStateCodec::restoreObject( pRestored->getOwner(), bytes );
    SW_EXPECT_EQUAL( 0.123456f, pRestoredController->getControlYaw() );
    SW_EXPECT_EQUAL( -0.0654321f, pRestoredController->getControlPitch() );
    SW_EXPECT_TRUE( PawnComponentTestAccess::captureControlState( *pRestored )._bRotationRequested == SW_FALSE ); // 다음 조종 프레임이 덮을 요청이 남지 않는다
    vector<uint8> bytesAgain;
    SW_REQUIRE_TRUE( ComponentStateCodec::captureObject( pRestored->getOwner(), bytesAgain ) );
    SW_EXPECT_TRUE( bytesAgain == bytes );
}

SW_TEST_FILE_END()
