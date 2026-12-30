// SequencePlaybackHistoryTest — 컷씬 기록의 개발 구현이 런타임의 표(`EngineDevTable::_sequencePlayback`)에 걸려 있고, 플레이어마다 최근 줄만 남는지(nogpu, 에셋 없음).
#include "pch.h"

#include "Dev/Engine/Gameplay/Sequencer/SequencePlaybackHistory.h"

#include "Engine/Base/EngineDevTable.h"
#include "Engine/Gameplay/Sequencer/ISequencePlaybackListener.h"
#include "Engine/Gameplay/Sequencer/SequenceAsset.h"
#include "Engine/Gameplay/Sequencer/SequencePlayerComponent.h"
#include "Engine/Gameplay/Sequencer/SequenceTimelineUtil.h"
#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestSequencePlaybackHistory )

using namespace sw;

namespace
{
    /** @struct SequencePlaybackHistoryTestAccess @brief `SequencePlaybackHistory` 의 비공개 값을 테스트에 엽니다. */
    struct SequencePlaybackHistoryTestAccess
    {
        static constexpr const utf8* kRecordedCountField = "_recordedCount";

        static uint64 getRecordedCount( const SequencePlaybackHistory& self ) { return test::ReflectedFieldRead::read<uint64>( self, kRecordedCountField ); }
    };
} // namespace

/**
 * @brief [SequencePlaybackHistoryTest] 재생하면 그 플레이어의 기록에 시작 · 카메라 신호 · 멈춤이 남고 다른 플레이어의 것과 섞이지 않는다. 신호를 듣는 쪽이 없어도 기록한다
 * @details 변이: 등록 줄이나 `SequencePlayerComponent` 의 `SW_DEV_CALL` 을 빼면 진다.
 */
SW_TEST_CASE( SequencePlaybackHistoryTest, PlayerReportsReachTheHistory )
{
    SW_REQUIRE_TRUE( EngineDevTable::s_table._sequencePlayback.get() != nullptr );
    GameObjectManager manager;
    GameObject* const pCut = manager.createGameObject( hashed_string( "Cut" ) );
    SW_REQUIRE_NOT_NULL( pCut->addComponent<CameraComponent>() );
    SequencePlayerComponent* const pPlayer = manager.createGameObject( hashed_string( "Director" ) )->addComponent<SequencePlayerComponent>();
    SequencePlayerComponent* const pOther  = manager.createGameObject( hashed_string( "OtherDirector" ) )->addComponent<SequencePlayerComponent>();
    SW_REQUIRE_TRUE( pPlayer != nullptr && pOther != nullptr );
    SequenceAsset asset;
    asset._frameMax = 10;
    SequenceTrackItem cut{};
    cut._type    = SequenceItemType::CameraCut;
    cut._name    = "Opening";
    cut._binding = asset.addBinding( "Cut" );
    cut._end     = 10;
    asset._listItem.push_back( cut );
    pPlayer->setSequence( asset );
    pPlayer->setBinding( cut._binding, pCut->getHandle() );
    SW_EXPECT_EQUAL( 0u, SequencePlaybackHistory::makeCopyOf( *pPlayer ).getCount() );

    pPlayer->play();
    pPlayer->stop();
    const SequencePlaybackHistory history = SequencePlaybackHistory::makeCopyOf( *pPlayer );
    SW_EXPECT_EQUAL( 1u, history.countOfType( SequenceHistoryType::Started ) );
    SW_EXPECT_EQUAL( 1u, history.countOfType( SequenceHistoryType::Stopped ) );
    SW_EXPECT_TRUE( history.countOfType( SequenceHistoryType::CameraSignal ) > 0 );
    for ( uint32 index = 0; index < history.getCount(); ++index )
    {
        const SequencePlaybackHistory::HistoryEntry& entry = history.getEntry( index );
        if ( entry._type != SequenceHistoryType::CameraSignal )
            continue;
        SW_EXPECT_TRUE( entry._name.view() == "Opening" );
        SW_EXPECT_EQUAL( cut._binding, entry._binding );
    }
    SW_EXPECT_EQUAL( 0u, SequencePlaybackHistory::makeCopyOf( *pOther ).getCount() );
}

/** @brief [SequencePlaybackHistoryTest] 플레이어가 사라지면 기록도 사라진다 — 같은 주소에 선 새 플레이어가 옛 기록을 잇지 않는다 */
SW_TEST_CASE( SequencePlaybackHistoryTest, DestroyedPlayerLeavesNoHistory )
{
    GameObjectManager              manager;
    GameObject* const              pDirector = manager.createGameObject( hashed_string( "Director" ) );
    SequencePlayerComponent* const pPlayer   = pDirector->addComponent<SequencePlayerComponent>();
    SW_REQUIRE_NOT_NULL( pPlayer );
    pPlayer->setSequence( SequenceAsset{} );
    pPlayer->play();
    SW_REQUIRE_TRUE( SequencePlaybackHistory::makeCopyOf( *pPlayer ).getCount() > 0 );
    SW_REQUIRE_TRUE( pDirector->removeComponent( pPlayer ) );
    const SequencePlayerComponent* const pNext = pDirector->addComponent<SequencePlayerComponent>(); // 풀이 놓은 자리를 다시 준다
    SW_REQUIRE_NOT_NULL( pNext );
    SW_EXPECT_EQUAL( 0u, SequencePlaybackHistory::makeCopyOf( *pNext ).getCount() );
}

/** @brief [SequencePlaybackHistoryTest] 기록은 고정 용량이라 넘치면 가장 오래된 줄을 덮고, 누적 수는 이어 센다 */
SW_TEST_CASE( SequencePlaybackHistoryTest, HistoryIsBounded )
{
    SequencePlaybackHistory history;
    for ( uint32 index = 0; index < SequencePlaybackHistory::kCapacity + 5; ++index )
    {
        history.record( SequenceHistoryType::Event, static_cast<int32>( index ), 0, "Beat" );
    }
    SW_EXPECT_EQUAL( SequencePlaybackHistory::kCapacity, history.getCount() );
    SW_EXPECT_EQUAL( uint64{ SequencePlaybackHistory::kCapacity + 5 }, SequencePlaybackHistoryTestAccess::getRecordedCount( history ) );
    SW_EXPECT_EQUAL( 5, history.getEntry( 0 )._frame );
    SW_EXPECT_EQUAL( static_cast<int32>( SequencePlaybackHistory::kCapacity + 4 ), history.getEntry( SequencePlaybackHistory::kCapacity - 1 )._frame );
}

SW_TEST_FILE_END()
