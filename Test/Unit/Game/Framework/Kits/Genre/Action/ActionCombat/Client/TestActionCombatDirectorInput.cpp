// ActionCombatDirectorInputTest — 뷰가 읽은 디렉터 입력(`GameModeInput`)을 의도로 적어 파일 바이트를 거쳐 다시 내면 액션 컴뱃 디렉터가 같은 상태에 선다(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/Serialization/BitWriter.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Kits/Genre/Action/ActionCombat/Component/ActionCombatGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestActionCombatDirectorInput )

using namespace sw;

namespace
{
    /** @brief 디렉터 하나를 연 세계입니다. 세계마다 오브젝트 이름이 같아 상태 해시를 견줄 수 있다. */
    struct ActionCombatInputWorld
    {
        GameObjectManager              _manager;
        ActionCombatGameModeComponent* _pDirector;

        ActionCombatInputWorld()
            : _manager{}
            , _pDirector{ _manager.createGameObject( hashed_string( "Director" ) )->addComponent<ActionCombatGameModeComponent>() }
        {
            _manager.beginPlay();
        }
        ~ActionCombatInputWorld() { _manager.endPlay(); }

        /** @brief 뷰의 입력 함수와 같은 꼴로 이동 축 · 공격 · 대시를 읽어 명령 하나로 넘기고 한 틱을 돕니다. */
        void step( const GameModeInput& input )
        {
            (void)_pDirector->submitPlayerInput( input.getVector2D( hashed_string( "Move" ) ), input.wasActionTriggered( hashed_string( "Attack" ) ),
                                                 input.wasActionTriggered( hashed_string( "Dash" ) ) );
            _manager.update( GameSeconds{ 1.0f / 60.0f } );
        }
    };
} // namespace

/**
 * @brief [ActionCombatDirectorInputTest] 디렉터 입력의 답을 의도로 적고 `ControlIntent::write` · `read` 를 거쳐 다시 내면 디렉터가 같은 명령을 받아 같은 상태 해시에 선다
 * @details 기록 쪽은 손으로 만든 의도를 답의 원천으로 쓴다(실제 입력 맵 자리). 읽은 차례가 칸을 정하므로(이동 → 공격 → 대시) 재생 쪽도 같은 칸에서 같은 답을 읽는다.
 */
SW_TEST_CASE( ActionCombatDirectorInputTest, RecordedDirectorInputReplaysTheSameCommands )
{
    SW_EXPECT_LOG( "Action.RoomLayoutNoSpawns" ); // 씬 데이터 없이 연 홀이다
    ActionCombatInputWorld recordedWorld;
    ActionCombatInputWorld replayedWorld;
    ActionCombatInputWorld idleWorld;
    SW_REQUIRE_NOT_NULL( recordedWorld._pDirector );
    SW_REQUIRE_NOT_NULL( replayedWorld._pDirector );
    SW_REQUIRE_NOT_NULL( idleWorld._pDirector );
    SW_REQUIRE_TRUE( recordedWorld._pDirector->isStarted() && replayedWorld._pDirector->isStarted() );

    for ( int32 tick = 0; tick < 12; ++tick )
    {
        ControlIntent source;
        source._move = float2{ 0.6f, tick < 6 ? 0.3f : -0.3f };
        if ( tick == 2 )
            source.addTrigger( 0, 0.0f, 0.0f, ControlViewTick::makePresent() ); // 공격(둘째로 읽은 액션 = 발동 칸 0)
        if ( tick == 4 )
            source.addTrigger( 1, 0.0f, 0.0f, ControlViewTick::makePresent() ); // 대시(발동 칸 1)

        ControlIntent recorded;
        recordedWorld.step( GameModeInput( source, recorded, nullptr, recordedWorld._manager, 0 ) );

        BitWriter writer;
        SW_REQUIRE_TRUE( recorded.write( writer ) );
        BitReader     reader( writer.getBytes().data(), writer.getByteCount() );
        ControlIntent replayed;
        SW_REQUIRE_TRUE( replayed.read( reader ) );
        SW_EXPECT_TRUE( replayed == recorded );

        ControlIntent answered;
        replayedWorld.step( GameModeInput( replayed, answered, nullptr, replayedWorld._manager, 0 ) );
        SW_EXPECT_TRUE( answered == recorded ); // 재생도 같은 칸에 같은 답을 적었다

        const ControlIntent idle;
        ControlIntent       idleAnswered;
        idleWorld.step( GameModeInput( idle, idleAnswered, nullptr, idleWorld._manager, 0 ) );
    }
    SW_EXPECT_TRUE( recordedWorld._pDirector->getPlayerPosition()._x > 0.0f );
    SW_EXPECT_EQUAL( recordedWorld._pDirector->getPlayerPosition()._x, replayedWorld._pDirector->getPlayerPosition()._x );
    SW_EXPECT_EQUAL( ControlSystem::computeStateHash( recordedWorld._manager ), ControlSystem::computeStateHash( replayedWorld._manager ) );
    SW_EXPECT_TRUE( ControlSystem::computeStateHash( recordedWorld._manager ) != ControlSystem::computeStateHash( idleWorld._manager ) ); // 해시가 디렉터 상태를 덮는다
}

SW_TEST_FILE_END()
