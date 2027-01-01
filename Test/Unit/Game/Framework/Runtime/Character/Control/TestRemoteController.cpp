#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Serialization/ObjectStateSerializer.h"

#include "Game/Framework/Runtime/Character/Control/Controller/RemoteControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestRemoteController )

using namespace sw;

namespace
{
    /** @struct RemoteControllerComponentTestAccess @brief `RemoteControllerComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RemoteControllerComponentTestAccess
    {
        static constexpr const utf8* kMissingTickCountField = "_missingTickCount";

        static const DevCounter& getMissingTickCount( const RemoteControllerComponent& self ) { return test::ReflectedFieldRead::readReference<DevCounter>( self, kMissingTickCountField ); }
    };

    // getter 가 없는 칸은 반사로 읽는다. 칸 이름은 여기 한 곳에만 적는다(이름이 바뀌면 `requireCodeProperty` 가 치명 오류로 멈춘다).
    constexpr const utf8* kNextInputTickField = "_nextInputTick";

    /** @brief 폰 하나와 그것을 쥔 원격 조종자입니다. 상대 틱(네트)과 조종 시스템 틱(프레임)의 걸음이 달라도 의도가 맞는지 봅니다. */
    struct RemoteControllerTestFixture
    {
        GameObjectManager          _manager;
        PawnComponent*             _pPawn{ nullptr };
        RemoteControllerComponent* _pRemote{ nullptr };

        RemoteControllerTestFixture()
            : _pPawn{ _manager.createGameObject( hashed_string( "Hero" ) )->addComponent<PawnComponent>() }
        {
            _pRemote = RemoteControllerComponent::spawnForConnection( _manager, hashed_string( "Remote" ), 0, *_pPawn );
            SW_REQUIRE_NOT_NULL( _pRemote );
            _manager.beginPlay();
        }

        void update() { _manager.update( GameSeconds{ 1.0f / 60.0f } ); }

        static ControlIntent makeIntent( float32 forward, int32 buttonIndex, bool bTriggered )
        {
            ControlIntent intent;
            intent._move       = float2{ 0.0f, forward };
            intent._controlYaw = 0.5f;
            intent.setButton( buttonIndex, true );
            if ( bTriggered )
                intent.addTrigger( buttonIndex, intent._controlYaw, 0.0f, ControlViewTick::makePresent() );
            return intent;
        }
    };
} // namespace

/** @brief [RemoteControllerTest] 새 틱이 없는 프레임은 마지막 의도를 잇되 발동은 한 번만 낸다. */
SW_TEST_CASE( RemoteControllerTest, HoldsTheLastIntentAndTriggersOnce )
{
    RemoteControllerTestFixture fixture;
    fixture._pRemote->receiveIntent( 0, RemoteControllerTestFixture::makeIntent( 1.0f, 2, true ) );
    fixture.update();
    SW_EXPECT_TRUE( fixture._pPawn->isButtonDown( 2 ) );
    SW_EXPECT_TRUE( fixture._pPawn->wasButtonTriggered( 2 ) );
    SW_EXPECT_NEAR( 0.5f, fixture._pPawn->getIntent()._controlYaw, 1e-3f );

    fixture.update();
    SW_EXPECT_TRUE( fixture._pPawn->isButtonDown( 2 ) );
    SW_EXPECT_FALSE( fixture._pPawn->wasButtonTriggered( 2 ) );
    SW_EXPECT_NEAR( 1.0f, fixture._pPawn->getIntent()._move._y, 1e-3f );
    SW_EXPECT_NEAR( 0.5f, fixture._pPawn->getIntent()._controlYaw, 1e-3f );
    SW_EXPECT_EQUAL( 0u, RemoteControllerComponentTestAccess::getMissingTickCount( *fixture._pRemote ).get() ); // 프레임이 네트 틱보다 빠른 것은 빠진 틱이 아니다
}

/** @brief [RemoteControllerTest] uint32 끝 틱까지 받은 의도를 읽어도 끝난다. 고치기 전에는 32 비트 `<=` 반복이 끝 틱 다음 0 으로 감겨 프레임이 끝나지 않았다. */
SW_TEST_CASE( RemoteControllerTest, ReadingUpToTheLastTickEnds )
{
    RemoteControllerTestFixture fixture;
    constexpr uint32        kEnd = constant::InvalidIndex::kUint32;
    fixture._pRemote->setNextInputTick( kEnd - 1u );
    fixture._pRemote->receiveIntent( kEnd - 1u, RemoteControllerTestFixture::makeIntent( 1.0f, 2, false ) );
    fixture._pRemote->receiveIntent( kEnd, RemoteControllerTestFixture::makeIntent( -1.0f, 3, false ) );
    fixture.update();
    SW_EXPECT_TRUE( fixture._pPawn->isButtonDown( 2 ) ); // 끝 틱 값은 고리의 빈 칸 표시라 담기지 않는다 — 앞 틱의 의도다
    SW_EXPECT_NEAR( 1.0f, fixture._pPawn->getIntent()._move._y, 1e-3f );
}

/** @brief [RemoteControllerTest] 한 프레임에 여러 틱이 쌓이면 마지막 값에 그 사이의 발동을 모은다. */
SW_TEST_CASE( RemoteControllerTest, MergesTheTicksOfOneFrame )
{
    RemoteControllerTestFixture fixture;
    ControlIntent           first = RemoteControllerTestFixture::makeIntent( 1.0f, 1, false );
    first.addTrigger( 1, 0.25f, 0.125f, ControlViewTick::makeSeen( 10.0 ) );
    ControlIntent second = RemoteControllerTestFixture::makeIntent( -1.0f, 3, false );
    second.addTrigger( 1, 0.75f, 0.125f, ControlViewTick::makeSeen( 11.0 ) );
    fixture._pRemote->receiveIntent( 0, first );
    fixture._pRemote->receiveIntent( 1, second );
    fixture.update();
    SW_EXPECT_TRUE( fixture._pPawn->wasButtonTriggered( 1 ) );
    SW_EXPECT_FALSE( fixture._pPawn->isButtonDown( 1 ) ); // 눌림은 마지막 틱의 값이다
    SW_EXPECT_TRUE( fixture._pPawn->isButtonDown( 3 ) );
    SW_EXPECT_NEAR( -1.0f, fixture._pPawn->getIntent()._move._y, 1e-3f );
    // 같은 버튼의 두 발동이 저마다의 시선 · 보던 시각으로 남는다.
    const vector<ControlTrigger>& listTrigger = fixture._pPawn->getIntent()._listTrigger;
    SW_REQUIRE_EQUAL( size_t{ 2 }, listTrigger.size() );
    SW_EXPECT_NEAR( 0.25f, listTrigger[0].getYaw(), 1e-3f );
    SW_EXPECT_NEAR( 10.0, listTrigger[0].getViewTick().getServerTick( 0.0 ), 1e-6 );
    SW_EXPECT_NEAR( 0.75f, listTrigger[1].getYaw(), 1e-3f );
    SW_EXPECT_NEAR( 11.0, listTrigger[1].getViewTick().getServerTick( 0.0 ), 1e-6 );
    SW_EXPECT_EQUAL( 2u, test::ReflectedFieldRead::read<uint32>( *fixture._pRemote, kNextInputTickField ) );
}

/**
 * @brief [RemoteControllerTest] 한 프레임에 모인 발동이 의도 하나의 상한을 넘으면 넘는 틱은 다음 프레임이 읽는다
 * @details 고치기 전에는 발동 7 개를 한 의도에 모아 `ControlIntent::write` 가 실패했고, 리플레이 기록이 그 틱의 덩이(모든 폰)를 버렸다.
 */
SW_TEST_CASE( RemoteControllerTest, DefersTicksBeyondTheTriggerLimit )
{
    RemoteControllerTestFixture fixture;
    ControlIntent           crowded = RemoteControllerTestFixture::makeIntent( 1.0f, 1, false );
    for ( int32 index = 0; index < ControlIntent::kMaxTriggers - 1; ++index )
    {
        SW_REQUIRE_TRUE( crowded.addTrigger( 1, 0.0f, 0.0f, ControlViewTick::makePresent() ) );
    }
    ControlIntent next = RemoteControllerTestFixture::makeIntent( -1.0f, 3, false );
    SW_REQUIRE_TRUE( next.addTrigger( 3, 0.0f, 0.0f, ControlViewTick::makePresent() ) );
    SW_REQUIRE_TRUE( next.addTrigger( 3, 0.0f, 0.0f, ControlViewTick::makePresent() ) );
    fixture._pRemote->receiveIntent( 0, crowded );
    fixture._pRemote->receiveIntent( 1, next );
    fixture.update();
    const ControlIntent& first = fixture._pPawn->getIntent();
    SW_EXPECT_EQUAL( static_cast<size_t>( ControlIntent::kMaxTriggers - 1 ), first._listTrigger.size() );
    SW_EXPECT_TRUE( first.isDown( 1 ) );
    SW_EXPECT_EQUAL( 1u, test::ReflectedFieldRead::read<uint32>( *fixture._pRemote, kNextInputTickField ) );
    BitWriter writer;
    SW_EXPECT_TRUE( first.write( writer ) );

    fixture.update();
    SW_EXPECT_EQUAL( size_t{ 2 }, fixture._pPawn->getIntent()._listTrigger.size() );
    SW_EXPECT_TRUE( fixture._pPawn->wasButtonTriggered( 3 ) );
    SW_EXPECT_EQUAL( 2u, test::ReflectedFieldRead::read<uint32>( *fixture._pRemote, kNextInputTickField ) );
    SW_EXPECT_EQUAL( 0u, RemoteControllerComponentTestAccess::getMissingTickCount( *fixture._pRemote ).get() );
}

/** @brief [RemoteControllerTest] 뒤의 틱이 왔는데 빠진 틱만 센다. 이미 읽은 틱은 버린다. */
SW_TEST_CASE( RemoteControllerTest, CountsGapsAndDropsOldTicks )
{
    RemoteControllerTestFixture fixture;
    fixture._pRemote->receiveIntent( 0, RemoteControllerTestFixture::makeIntent( 1.0f, 0, false ) );
    fixture.update();
    fixture._pRemote->receiveIntent( 3, RemoteControllerTestFixture::makeIntent( 0.5f, 0, false ) );
    fixture.update();
    SW_EXPECT_EQUAL( 2u, RemoteControllerComponentTestAccess::getMissingTickCount( *fixture._pRemote ).get() );
    SW_EXPECT_NEAR( 0.5f, fixture._pPawn->getIntent()._move._y, 1e-2f );

    fixture._pRemote->receiveIntent( 2, RemoteControllerTestFixture::makeIntent( -1.0f, 0, true ) );
    fixture.update();
    SW_EXPECT_NEAR( 0.5f, fixture._pPawn->getIntent()._move._y, 1e-2f );
    SW_EXPECT_FALSE( fixture._pPawn->wasButtonTriggered( 0 ) );
}

/** @brief [RemoteControllerTest] 연결을 놓으면 되풀이도 멈추고 번호도 놓는다 — 같은 번호의 새 연결이 앞 연결의 눌림도 소유도 물려받지 않는다. 폰은 다음 연결이 맡을 때까지 쥔다. */
SW_TEST_CASE( RemoteControllerTest, ReleasedConnectionLeavesNoIntentAndNoOwner )
{
    RemoteControllerTestFixture fixture;
    fixture._pRemote->receiveIntent( 0, RemoteControllerTestFixture::makeIntent( 1.0f, 0, false ) );
    fixture.update();
    SW_EXPECT_TRUE( fixture._pPawn->isButtonDown( 0 ) );
    SW_EXPECT_TRUE( fixture._pRemote->findInputConnection() == 0 );
    fixture._pRemote->releaseConnection();
    SW_EXPECT_FALSE( fixture._pRemote->findInputConnection().has_value() );
    SW_EXPECT_FALSE( fixture._pPawn->findInputConnection().has_value() );
    SW_EXPECT_TRUE( fixture._pRemote->findPawn() == fixture._pPawn );
    fixture.update();
    SW_EXPECT_FALSE( fixture._pPawn->isButtonDown( 0 ) );
    SW_EXPECT_NEAR( 0.0f, fixture._pPawn->getIntent()._move._y, 1e-5f );
    fixture._pRemote->transferToConnection( 3 );
    SW_EXPECT_TRUE( fixture._pPawn->findInputConnection() == 3 );

    // 시작하기 전에 나간 연결은 `RemoteController.NoConnection` 오류가 아니다
    RemoteControllerComponent* const pGone = RemoteControllerComponent::attachForConnection( *fixture._manager.createGameObject( hashed_string( "Gone" ) ), 4 );
    SW_REQUIRE_NOT_NULL( pGone );
    pGone->releaseConnection();
    fixture.update();
}

/**
 * @brief [RemoteControllerTest] 데이터로 놓지 못한다(`REFLECT( NotPlaceable )`) — 이름 생성 함수가 없어 "Add Component" 목록에 없고, 씬 읽기는 오류를 남기고 만들지 않는다(연결 없는 원격 조종자가 서지 않는다)
 * @details 변이: `NotPlaceable` 을 지우면 생성 함수 단언과 읽은 오브젝트에 조종자가 없다는 단언이 진다.
 */
SW_TEST_CASE( RemoteControllerTest, DataCannotPlaceIt )
{
    SW_EXPECT_LOG( "ObjectStateSerializer.ComponentNotPlaceable" );
    const TypeInfo* pType = RemoteControllerComponent::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    SW_EXPECT_TRUE( pType->_addComponent == nullptr );
    const vector<hashed_string> listPlaceable = GameObjectManager::getRegisteredComponentTypeNames();
    SW_EXPECT_TRUE( VectorUtil::contains( listPlaceable, pType->_name ) == false );

    RemoteControllerTestFixture fixture; // 코드의 정본 길(`spawnForConnection`)로 선 조종자를 글로 적어 씬 데이터처럼 읽힌다
    const expected<string>  saved = ObjectStateSerializer::save( &fixture._pRemote->getOwner(), SerializeFormat::XML, ObjectSaveParams{ SerializePurpose::Authoring } );
    SW_REQUIRE_TRUE( saved.has_value() );
    SW_REQUIRE_TRUE( saved->find( pType->_name.c_str() ) != string::npos );
    GameObjectManager placed;
    GameObject*       pPlaced = placed.createGameObject( hashed_string( "Placed" ) );
    SW_REQUIRE_NOT_NULL( pPlaced );
    // 이 오류는 로드를 멈추지 않으므로 오류 줄 하나가 고칠 파일을 말해야 한다.
    bool               bFileNamed   = false;
    const Subscription subscription = Logger::registerGlobalListener( SW_DELEGATE_LAMBDA( LogWrittenDelegate, [&bFileNamed]( const LogEntry& entry )
    {
        const bool bNotPlaceable = entry._pID != nullptr && StringUtil::equals( entry._pID, "ObjectStateSerializer.ComponentNotPlaceable" );
        if ( bNotPlaceable )
            bFileNamed = StringUtil::contains( entry._message, "placed.scene.xml" );
    } ) );
    ObjectLoadContext  context{ SerializePurpose::Authoring };
    context._sourceName = "placed.scene.xml";
    SW_EXPECT_TRUE( ObjectStateSerializer::load( pPlaced, *saved, SerializeFormat::XML, context ) );
    SW_EXPECT_TRUE( bFileNamed );
    SW_EXPECT_NULL( pPlaced->getComponent<RemoteControllerComponent>() );
}

SW_TEST_FILE_END()
