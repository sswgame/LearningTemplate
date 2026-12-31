#include "pch.h"

#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Network/SeatSessionMessage.h"
#include "Game/Framework/Kits/Genre/Casual/HideSeek/Component/HideSeekComponent.h"
#include "Game/Framework/Kits/Genre/Casual/HideSeek/HideSeekNetState.h"
#include "Game/Framework/Kits/Genre/Casual/HideSeek/HideSeekState.h"
#include "Game/Framework/Kits/Genre/Casual/HideSeek/HideSeekUserMap.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Base/FrameSystemUser.h"

SW_TEST_FILE_BEGIN( TestHideSeekState )
using namespace sw;

namespace
{
    /** @struct HideSeekStateTestAccess @brief `HideSeekState` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct HideSeekStateTestAccess
    {
        static constexpr const utf8* kIsOver = "isOver";

        static bool isOver( const HideSeekState& self ) { return test::ReflectedMethod<bool()>::call( self, kIsOver ); }
    };
} // namespace

/** @brief [HideSeekTest] 모두 잡히면 술래 편, 시간이 다 되면 숨는 편이 이기고 한 번 정해진 승자는 바뀌지 않는다 */
SW_TEST_CASE( HideSeekTest, CaughtAllOrTimeUp )
{
    sw::HideSeekState caught;
    caught.advance( 10.0f, true, sw::StepSeconds{ 1.0f } );
    SW_EXPECT_EQUAL( sw::HideSeekState::kSeekerTeam, caught._winner );
    caught.advance( 0.5f, false, sw::StepSeconds{ 1.0f } );
    SW_EXPECT_EQUAL( sw::HideSeekState::kSeekerTeam, caught._winner );

    sw::HideSeekState hidden;
    hidden.advance( 10.0f, false, sw::StepSeconds{ 1.0f } );
    SW_EXPECT_FALSE( HideSeekStateTestAccess::isOver( hidden ) );
    hidden.addWrongPick( 9.0f );
    hidden.advance( 10.0f, false, sw::StepSeconds{ 1.0f } );
    SW_EXPECT_EQUAL( sw::HideSeekState::kHiderTeam, hidden._winner );
    SW_EXPECT_EQUAL( 1, hidden._wrongPickCount );
}

/** @brief [HideSeekTest] 결함: 복제 상한에 윗값이 없어 4 이상을 적으면 네 번째 복제부터 붓칠 레코드 키가 없어 도색이 접속한 사람에게 가지 않았다. 레코드 키의 칸 수를 넘는 값은 읽기가 거절한다 */
SW_TEST_CASE( HideSeekTest, CloneCountAboveTheRecordKeysIsRefused )
{
    GameObjectManager  manager;
    HideSeekComponent* pGame = manager.createGameObject( hashed_string( "Match" ) )->addComponent<HideSeekComponent>();
    SW_REQUIRE_NOT_NULL( pGame );
    SW_EXPECT_TRUE( XMLSerializer::deserialize( pGame, *HideSeekComponent::StaticType(), R"(<HideSeekComponent _maxCloneCount="3"/>)" ).isRead() );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_FALSE( XMLSerializer::deserialize( pGame, *HideSeekComponent::StaticType(), R"(<HideSeekComponent _maxCloneCount="4"/>)" ).isRead() );
}

/** @brief [HideSeekTest] 첫 술래는 라운드마다 참가자 차례로 돌아간다 */
SW_TEST_CASE( HideSeekTest, FirstSeekerRotates )
{
    SW_EXPECT_EQUAL( 0, sw::HideSeekState::chooseFirstSeeker( 0, 3 ) );
    SW_EXPECT_EQUAL( 2, sw::HideSeekState::chooseFirstSeeker( 2, 3 ) );
    SW_EXPECT_EQUAL( 0, sw::HideSeekState::chooseFirstSeeker( 3, 3 ) );
}

/** @brief [HideSeekTest] 몸 색은 채널마다 허용 차이 안이어야 벽에 섞인다 */
SW_TEST_CASE( HideSeekTest, ColorMatchNeedsEveryChannel )
{
    const sw::float3 wall{ 0.8f, 0.2f, 0.2f };
    SW_EXPECT_TRUE( sw::HideSeekState::isColorMatch( sw::float3{ 0.75f, 0.25f, 0.2f }, wall, 0.1f ) );
    SW_EXPECT_FALSE( sw::HideSeekState::isColorMatch( sw::float3{ 0.8f, 0.2f, 0.4f }, wall, 0.1f ) );
}

/** @brief [HideSeekTest] 조용히 버티면 저절로 휘파람이 나고, 직접 불면 그 시간이 처음으로 돌아간다 */
SW_TEST_CASE( HideSeekTest, WhistleRevealsAndResets )
{
    const sw::Duration interval   = sw::Duration::fromSeconds( 2 );
    const sw::Duration revealTime = sw::Duration::fromSeconds( 1 );
    float32            quiet      = 0.0f;
    float32            revealLeft = 0.0f;
    sw::HideSeekState::advanceWhistle( interval, revealTime, 1.0f, quiet, revealLeft );
    SW_EXPECT_TRUE( revealLeft <= 0.0f );
    sw::HideSeekState::advanceWhistle( interval, revealTime, 1.0f, quiet, revealLeft );
    SW_EXPECT_TRUE( revealLeft > 0.0f );
    SW_EXPECT_TRUE( quiet <= 0.0f );
    sw::HideSeekState::advanceWhistle( interval, revealTime, 1.0f, quiet, revealLeft );
    SW_EXPECT_TRUE( revealLeft <= 0.0f );
    sw::HideSeekState::startReveal( revealTime, quiet, revealLeft );
    SW_EXPECT_TRUE( quiet <= 0.0f );
    SW_EXPECT_TRUE( revealLeft > 0.0f );
}

/** @brief [HideSeekTest] 사용자 맵은 쓴 대로 읽히고, 범위 밖 색 · 잘린 바이트는 거절한다 */
SW_TEST_CASE( HideSeekTest, UserMapRoundTripAndRejection )
{
    sw::HideSeekUserMap map;
    map._listProp.push_back( sw::HideSeekUserMap::Prop{
        sw::float3{1.0f, 0.0f, -2.0f},
        sw::float3{0.0f, 0.5f,  1.0f}
    } );
    sw::vector<uint8> bytes;
    SW_EXPECT_TRUE( sw::StateIO::writeBytes( map, bytes ) );

    sw::HideSeekUserMap read;
    SW_EXPECT_TRUE( sw::StateIO::readBytes( bytes.data(), bytes.size(), read ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, read._listProp.size() );
    SW_EXPECT_TRUE( sw::HideSeekState::isColorMatch( read._listProp[0]._color, map._listProp[0]._color, 0.0f ) );
    SW_EXPECT_FALSE( sw::StateIO::readBytes( bytes.data(), bytes.size() - 1, read ) );

    map._listProp[0]._color._x = 2.0f;
    sw::vector<uint8> badBytes;
    SW_EXPECT_TRUE( sw::StateIO::writeBytes( map, badBytes ) );
    SW_EXPECT_FALSE( sw::StateIO::readBytes( badBytes.data(), badBytes.size(), read ) );
}

/** @brief [HideSeekTest] 서버가 보낸 판 상태와 붓칠 레코드는 쓴 대로 읽히고, 범위 밖 값 · 상한을 넘는 수는 거절한다 */
SW_TEST_CASE( HideSeekTest, NetStateRoundTripAndRejection )
{
    sw::HideSeekNetState       state;
    sw::HideSeekNetState::Body body;
    body._position = sw::float3{ 1.0f, 0.0f, -2.0f };
    body._bSeeker  = SW_TRUE;
    state._listPlayer.push_back( body );
    state._round = 2;
    sw::vector<uint8> bytes;
    SW_EXPECT_TRUE( sw::StateIO::writeBytes( state, bytes ) );

    sw::HideSeekNetState read;
    SW_EXPECT_TRUE( sw::StateIO::readBytes( bytes.data(), bytes.size(), read ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, read._listPlayer.size() );
    SW_EXPECT_EQUAL( 2, read._round );
    SW_EXPECT_FALSE( sw::StateIO::readBytes( bytes.data(), bytes.size() - 1, read ) );

    // 가장 큰 판(참가자 · 복제를 꽉 채움)과 소품 64 개 목록이 각각 전송 상한에 든다.
    sw::HideSeekNetState full;
    full._listPlayer.resize( sw::HideSeekNetState::kMaxPlayers, body );
    full._listClone.resize( sw::HideSeekNetState::kMaxCloneTotal, body );
    sw::vector<uint8> fullBytes;
    SW_EXPECT_TRUE( sw::StateIO::writeBytes( full, fullBytes ) );
    SW_EXPECT_TRUE( fullBytes.size() <= static_cast<size_t>( sw::SeatSessionMessage::kMaxStateBytes ) );
    sw::HideSeekUserMap props;
    props._listProp.resize( sw::HideSeekUserMap::kMaxProps );
    SW_EXPECT_TRUE( sw::StateIO::writeBytes( props, fullBytes ) );
    SW_EXPECT_TRUE( fullBytes.size() <= static_cast<size_t>( sw::SeatSessionMessage::kMaxRecordBytes ) );

    state._listPlayer.resize( sw::HideSeekNetState::kMaxPlayers + 1, body );
    SW_EXPECT_TRUE( sw::StateIO::writeBytes( state, bytes ) );
    SW_EXPECT_FALSE( sw::StateIO::readBytes( bytes.data(), bytes.size(), read ) );

    sw::HideSeekNetPaint paint;
    paint._listStroke.push_back( sw::PaintStroke{} );
    paint._listStroke[0]._radius = 0.2f;
    SW_EXPECT_TRUE( sw::StateIO::writeBytes( paint, bytes ) );
    sw::HideSeekNetPaint readPaint;
    SW_EXPECT_TRUE( sw::StateIO::readBytes( bytes.data(), bytes.size(), readPaint ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, readPaint._listStroke.size() );
    paint._base._x = 2.0f;
    SW_EXPECT_TRUE( sw::StateIO::writeBytes( paint, bytes ) );
    SW_EXPECT_FALSE( sw::StateIO::readBytes( bytes.data(), bytes.size(), readPaint ) );
}

/** @brief [HideSeekTest] 숨바꼭질 판의 프레임 시스템은 마지막 컴포넌트와 함께 떨어진다 */
SW_TEST_CASE( HideSeekTest, SystemDetachesWithItsLastComponent )
{
    FrameSystemUser{ "HideSeekComponent", "HideSeekSystem" }.expectDetachesWithLastComponent();
}

SW_TEST_FILE_END()
