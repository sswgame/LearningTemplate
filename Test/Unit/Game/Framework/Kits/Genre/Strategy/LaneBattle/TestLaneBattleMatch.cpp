#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/LaneBattle/LaneBattleMatch.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestLaneBattleMatch )

/** @brief 챔피언 둘 · 포탑 · 본진이 있는 작은 카탈로그를 읽습니다. */
bool loadSmallCatalog( sw::LaneBattleCatalog& outCatalog )
{
    const sw::string_view text =
        "<LaneBattleCatalog teamSize=\"1\" mapSize=\"60\" draft=\"p0 p1\" draftTime=\"1\" firstWave=\"1\" spell=\"blink\" trinket=\"totem\">"
        "<Champion id=\"a\" q=\"bolt\" w=\"bolt\" e=\"bolt\" r=\"bolt\"/><Champion id=\"b\" q=\"bolt\" w=\"bolt\" e=\"bolt\" r=\"bolt\"/>"
        "<Ability id=\"bolt\" shape=\"Line\" range=\"10\" amount=\"50\"/><Ability id=\"blink\" aim=\"Point\" effect=\"Blink\" range=\"6\"/>"
        "<Ability id=\"totem\" aim=\"Point\" effect=\"Ward\" range=\"8\"/>"
        "<Item id=\"blade\" cost=\"300\" attack=\"10\"/><Item id=\"cleaver\" cost=\"1000\" from=\"blade\" attack=\"40\"/>"
        "<Unit id=\"minion\" gold=\"20\" experience=\"40\"/><Unit id=\"turret\" health=\"500\"/><Unit id=\"nexus\" health=\"500\"/><Unit id=\"ward\" health=\"1\"/>"
        "<Place id=\"s0\" type=\"Spawn\" team=\"0\" x=\"30\" y=\"4\"/><Place id=\"s1\" type=\"Spawn\" team=\"1\" x=\"30\" y=\"56\"/>"
        "<Place id=\"m0\" type=\"LanePoint\" lane=\"mid\" x=\"30\" y=\"8\"/><Place id=\"m1\" type=\"LanePoint\" lane=\"mid\" x=\"30\" y=\"52\"/>"
        "<Place id=\"t0\" type=\"Turret\" team=\"0\" x=\"30\" y=\"18\"/><Place id=\"t1\" type=\"Turret\" team=\"1\" x=\"30\" y=\"42\"/>"
        "<Place id=\"n0\" type=\"Nexus\" team=\"0\" x=\"30\" y=\"10\"/><Place id=\"n1\" type=\"Nexus\" team=\"1\" x=\"30\" y=\"50\"/>"
        "</LaneBattleCatalog>";
    return outCatalog.loadFromDetachedText( text );
}

/** @brief 밴픽을 시간 초과로 넘겨 전투를 엽니다. */
void stepUntilBattle( sw::LaneBattleMatch& match )
{
    for ( int32 step = 0; step < 200 && match.getPhase() == sw::LanePhase::Draft; ++step )
    {
        match.step();
    }
}

/** @brief [LaneBattleTest] 차례가 아닌 밴픽과 죽지 않은 판의 틀린 명령은 거절하고, 상점 · 조합 값 · 스킬 점수를 판이 검사한다 */
SW_TEST_CASE( LaneBattleTest, ValidatesCommands )
{
    sw::LaneBattleCatalog catalog;
    SW_EXPECT_TRUE( loadSmallCatalog( catalog ) );
    sw::LaneBattleMatch match;
    SW_EXPECT_TRUE( match.initialize( catalog, 3 ) );
    sw::LaneCommand pick;
    pick._type     = sw::LaneCommandType::Draft;
    pick._champion = 1;
    pick._id       = "a";
    SW_EXPECT_FALSE( match.submit( pick ) );
    stepUntilBattle( match );
    SW_EXPECT_TRUE( match.getPhase() == sw::LanePhase::Battle );

    sw::LaneCommand buy;
    buy._type = sw::LaneCommandType::Buy;
    buy._id   = "blade";
    SW_EXPECT_TRUE( match.submit( buy ) );
    SW_EXPECT_EQUAL( 700, match.computePrice( 0, "cleaver" ) );

    sw::LaneCommand cast;
    cast._type  = sw::LaneCommandType::Cast;
    cast._point = sw::float2{ 30.0f, 12.0f };
    SW_EXPECT_FALSE( match.submit( cast ) ); // 배우지 않은 스킬
    sw::LaneCommand learn;
    learn._type = sw::LaneCommandType::LearnSkill;
    SW_EXPECT_TRUE( match.submit( learn ) );
    SW_EXPECT_FALSE( match.submit( learn ) ); // 레벨 1 은 점수 하나
    learn._slot = 3;
    SW_EXPECT_FALSE( match.submit( learn ) );
    SW_EXPECT_TRUE( match.submit( cast ) );
    SW_EXPECT_FALSE( match.submit( cast ) ); // 쿨다운
}

/** @brief [LaneBattleTest] 봇 생각 간격이 한 걸음보다 짧은 규칙은 판을 열지 않는다(걸음 수로 나눈 나머지라 0 으로 나눈다) */
SW_TEST_CASE( LaneBattleTest, BotThinkShorterThanOneStepDoesNotOpen )
{
    const sw::string_view text =
        "<LaneBattleCatalog teamSize=\"1\" mapSize=\"60\" draft=\"p0 p1\" botThink=\"0.01\" spell=\"totem\" trinket=\"totem\">"
        "<Champion id=\"a\" q=\"totem\" w=\"totem\" e=\"totem\" r=\"totem\"/><Ability id=\"totem\" aim=\"Point\" effect=\"Ward\" range=\"8\"/>"
        "<Unit id=\"minion\"/><Unit id=\"turret\"/><Unit id=\"nexus\"/><Unit id=\"ward\"/>"
        "<Place id=\"s0\" type=\"Spawn\" team=\"0\" x=\"30\" y=\"4\"/><Place id=\"s1\" type=\"Spawn\" team=\"1\" x=\"30\" y=\"56\"/>"
        "</LaneBattleCatalog>";
    sw::LaneBattleCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( text ) );
    SW_EXPECT_LOG( "LaneBattleMatch.BotThinkShorterThanStep" );
    sw::LaneBattleMatch match;
    SW_EXPECT_FALSE( match.initialize( catalog, 3 ) );
}

/** @brief [LaneBattleTest] 자리 바꾸기는 자기 자리에서만 시작하고, 판 밖 목적지는 가장자리까지다(클라이언트 값은 믿지 않는다) */
SW_TEST_CASE( LaneBattleTest, ClampsUntrustedValues )
{
    const sw::string_view pairText =
        "<LaneBattleCatalog teamSize=\"2\" mapSize=\"60\" draft=\"p0 p1 p0 p1\" draftTime=\"1\" swapTime=\"5\" spell=\"blink\" trinket=\"totem\">"
        "<Champion id=\"a\" q=\"blink\" w=\"blink\" e=\"blink\" r=\"blink\"/><Champion id=\"b\" q=\"blink\" w=\"blink\" e=\"blink\" r=\"blink\"/>"
        "<Champion id=\"c\" q=\"blink\" w=\"blink\" e=\"blink\" r=\"blink\"/><Champion id=\"d\" q=\"blink\" w=\"blink\" e=\"blink\" r=\"blink\"/>"
        "<Ability id=\"blink\" aim=\"Point\" effect=\"Blink\" range=\"6\"/><Ability id=\"totem\" aim=\"Point\" effect=\"Ward\" range=\"8\"/>"
        "<Unit id=\"minion\"/><Unit id=\"turret\"/><Unit id=\"nexus\"/><Unit id=\"ward\"/>"
        "<Place id=\"s0\" type=\"Spawn\" team=\"0\" x=\"30\" y=\"4\"/><Place id=\"s1\" type=\"Spawn\" team=\"1\" x=\"30\" y=\"56\"/>"
        "</LaneBattleCatalog>";
    sw::LaneBattleCatalog pair;
    SW_EXPECT_TRUE( pair.loadFromDetachedText( pairText ) );
    sw::LaneBattleMatch drafting;
    SW_EXPECT_TRUE( drafting.initialize( pair, 3 ) );
    for ( int32 step = 0; step < 200 && drafting.getDraft().isPicked() == false; ++step )
    {
        drafting.step();
    }
    sw::LaneCommand swap;
    swap._type  = sw::LaneCommandType::DraftSwap;
    swap._slot  = 1; // 챔피언 0 은 자리 0 이다
    swap._value = 0;
    SW_EXPECT_FALSE( drafting.submit( swap ) );
    swap._slot  = 0;
    swap._value = 1;
    SW_EXPECT_TRUE( drafting.submit( swap ) );

    sw::LaneBattleCatalog catalog;
    SW_EXPECT_TRUE( loadSmallCatalog( catalog ) );
    sw::LaneBattleMatch match;
    SW_EXPECT_TRUE( match.initialize( catalog, 3 ) );
    stepUntilBattle( match );

    sw::LaneCommand move;
    move._type  = sw::LaneCommandType::Move;
    move._point = sw::float2{ -500.0f, 500.0f };
    SW_EXPECT_TRUE( match.submit( move ) );
    SW_EXPECT_NEAR( 0.0f, match.getChampions()[0]._destination._x, 0.001f );
    SW_EXPECT_NEAR( 60.0f, match.getChampions()[0]._destination._y, 0.001f );
}

/** @brief [LaneBattleTest] 봇끼리 흘린 판은 명령 기록을 다시 흘리면 같은 상태가 된다(리플레이) */
SW_TEST_CASE( LaneBattleTest, ReplayReachesTheSameState )
{
    sw::LaneBattleCatalog catalog;
    SW_EXPECT_TRUE( loadSmallCatalog( catalog ) );
    sw::LaneBattleMatch match;
    SW_EXPECT_TRUE( match.initialize( catalog, 5 ) );
    stepUntilBattle( match );
    sw::LaneCommand move;
    move._type  = sw::LaneCommandType::SetBot;
    move._value = 0;
    SW_EXPECT_TRUE( match.submit( move ) );
    move._type  = sw::LaneCommandType::Move;
    move._point = sw::float2{ 30.0f, 20.0f };
    SW_EXPECT_TRUE( match.submit( move ) );
    for ( int32 step = 0; step < 1200; ++step )
    {
        match.step();
    }
    sw::LaneBattleMatch replayed;
    SW_EXPECT_TRUE( replayed.replay( catalog, 5, match.getCommandLog(), match.getStepCount() ) );
    SW_EXPECT_EQUAL( match.computeStateHash(), replayed.computeStateHash() );
}

/** @brief [LaneBattleTest] 다시 연 판은 명령 기록과 걸음이 비고 방금 연 판과 같은 상태다(넷 클라이언트가 서버의 기록만 받게 다시 연다) */
SW_TEST_CASE( LaneBattleTest, RestartReturnsToTheOpenedState )
{
    sw::LaneBattleCatalog catalog;
    SW_REQUIRE_TRUE( loadSmallCatalog( catalog ) );
    sw::LaneBattleMatch match;
    SW_REQUIRE_TRUE( match.initialize( catalog, 5 ) );
    const uint64    opened = match.computeStateHash();
    sw::LaneCommand bot;
    bot._type = sw::LaneCommandType::SetBot;
    SW_REQUIRE_TRUE( match.submit( bot ) );
    stepUntilBattle( match );

    SW_REQUIRE_TRUE( match.restart() );
    SW_EXPECT_TRUE( match.getPhase() == sw::LanePhase::Draft );
    SW_EXPECT_TRUE( match.getCommandLog().empty() );
    SW_EXPECT_EQUAL( 0u, match.getStepCount() );
    SW_EXPECT_EQUAL( 5u, match.getSeed() );
    SW_EXPECT_EQUAL( opened, match.computeStateHash() );
}

/** @brief [LaneBattleTest] 연속 처치 중인 챔피언을 끊으면 처치 골드에 현상금이 더해진다 */
SW_TEST_CASE( LaneBattleTest, ShutdownPaysBounty )
{
    // 포탑 · 미니언이 범위에 들지 않게 부활 자리를 공격로 밖에 두고 첫 웨이브를 늦춘다. 긴 직선 한 방이 상대를 처치한다.
    const sw::string_view text =
        "<LaneBattleCatalog teamSize=\"1\" mapSize=\"60\" draft=\"p0 p1\" draftTime=\"1\" firstWave=\"1000\" killGold=\"300\" bountyGold=\"100\" spell=\"blink\" trinket=\"totem\">"
        "<Champion id=\"a\" q=\"bolt\" w=\"bolt\" e=\"bolt\" r=\"bolt\"/><Champion id=\"b\" q=\"bolt\" w=\"bolt\" e=\"bolt\" r=\"bolt\"/>"
        "<Ability id=\"bolt\" shape=\"Line\" range=\"60\" amount=\"10000\"/><Ability id=\"blink\" aim=\"Point\" effect=\"Blink\" range=\"6\"/>"
        "<Ability id=\"totem\" aim=\"Point\" effect=\"Ward\" range=\"8\"/>"
        "<Unit id=\"minion\"/><Unit id=\"turret\" health=\"500\"/><Unit id=\"nexus\" health=\"500\"/><Unit id=\"ward\" health=\"1\"/>"
        "<Place id=\"s0\" type=\"Spawn\" team=\"0\" x=\"10\" y=\"4\"/><Place id=\"s1\" type=\"Spawn\" team=\"1\" x=\"10\" y=\"56\"/>"
        "</LaneBattleCatalog>";
    sw::LaneBattleCatalog catalog;
    SW_EXPECT_TRUE( catalog.loadFromDetachedText( text ) );
    sw::LaneBattleMatch match;
    SW_EXPECT_TRUE( match.initialize( catalog, 3 ) );
    stepUntilBattle( match );

    sw::LaneCommand command;
    for ( int32 champion = 0; champion < 2; ++champion )
    {
        command           = sw::LaneCommand{};
        command._champion = champion;
        command._type     = sw::LaneCommandType::SetBot;
        SW_EXPECT_TRUE( match.submit( command ) );
        command._type = sw::LaneCommandType::LearnSkill;
        SW_EXPECT_TRUE( match.submit( command ) );
    }
    command        = sw::LaneCommand{};
    command._type  = sw::LaneCommandType::Cast;
    command._point = sw::float2{ 1.0e30f, 1.0e30f };
    SW_EXPECT_FALSE( match.submit( command ) ); // 판의 몇 배를 넘는 겨눔은 거절한다(방향이 0 이 되면 모두가 맞는다)
    const float32 opening = match.getChampions()[0]._gold;
    command._point        = sw::float2{ 10.0f, 56.0f };
    SW_EXPECT_TRUE( match.submit( command ) );
    SW_EXPECT_EQUAL( opening + 400.0f, match.getChampions()[0]._gold ); // 처치 300 + 첫 처치 100
    SW_EXPECT_EQUAL( 1, match.getChampions()[0]._streak );
    for ( int32 step = 0; step < 600; ++step )
    {
        match.step();
    }
    const float32 before = match.getChampions()[1]._gold;
    command._champion    = 1;
    command._point       = sw::float2{ 10.0f, 4.0f };
    SW_EXPECT_TRUE( match.submit( command ) );
    SW_EXPECT_EQUAL( before + 400.0f, match.getChampions()[1]._gold );
    SW_EXPECT_EQUAL( 0, match.getChampions()[0]._streak );
}

/** @brief [LaneBattleTest] 지점 겨눔은 사거리 안으로 자르고, 직선 범위는 겨눈 방향으로 놓는다(미리보기와 판이 같은 모양을 쓴다) */
SW_TEST_CASE( LaneBattleTest, CastPointAndFootprint )
{
    sw::LaneBattleCatalog catalog;
    SW_EXPECT_TRUE( loadSmallCatalog( catalog ) );
    const sw::LaneAbilityDef* const pBlink = catalog.getAbilities().find( "blink" );
    const sw::LaneAbilityDef* const pBolt  = catalog.getAbilities().find( "bolt" );
    SW_REQUIRE_NOT_NULL( pBlink );
    SW_REQUIRE_NOT_NULL( pBolt );

    const sw::float2 point = sw::LaneBattleMatch::clampCastPoint( *pBlink, sw::float2{ 30.0f, 4.0f }, sw::float2{ 30.0f, 60.0f } );
    SW_EXPECT_TRUE( 9.9f < point._y && point._y <= 10.0f );

    const sw::LaneBattleMatch::AreaFootprint footprint = sw::LaneBattleMatch::makeFootprint( *pBolt, sw::float2{ 30.0f, 4.0f }, sw::float2{ 50.0f, 4.0f } );
    SW_EXPECT_TRUE( footprint._forward._x > 0.99f );
}

/** @brief [LaneBattleTest] 수풀 · 안개 밖의 적 본진 쪽 챔피언은 보이지 않는다 */
SW_TEST_CASE( LaneBattleTest, FogHidesDistantEnemies )
{
    sw::LaneBattleCatalog catalog;
    SW_EXPECT_TRUE( loadSmallCatalog( catalog ) );
    sw::LaneBattleMatch match;
    SW_EXPECT_TRUE( match.initialize( catalog, 1 ) );
    stepUntilBattle( match );
    const int32 enemyUnit = match.getChampions()[1]._unit;
    SW_EXPECT_FALSE( match.isVisible( 0, enemyUnit ) );
    SW_EXPECT_TRUE( match.isVisible( 1, enemyUnit ) );
}

/** @brief [LaneBattleTest] 결함: 쫓는 동안 시야를 다시 보지 않아 수풀에 숨은 적을 계속 쫓아 때렸다 */
SW_TEST_CASE( LaneBattleTest, ChaseEndsWhenTheTargetHides )
{
    const sw::string_view text =
        "<LaneBattleCatalog teamSize=\"1\" mapSize=\"60\" draft=\"p0 p1\" draftTime=\"1\" firstWave=\"1000\" spell=\"blink\" trinket=\"totem\">"
        "<Champion id=\"a\" range=\"2\" speed=\"6\" sight=\"30\" q=\"blink\" w=\"blink\" e=\"blink\" r=\"blink\"/>"
        "<Champion id=\"b\" range=\"2\" speed=\"6\" sight=\"30\" q=\"blink\" w=\"blink\" e=\"blink\" r=\"blink\"/>"
        "<Ability id=\"blink\" aim=\"Point\" effect=\"Blink\" range=\"6\"/><Ability id=\"totem\" aim=\"Point\" effect=\"Ward\" range=\"8\"/>"
        "<Unit id=\"minion\"/><Unit id=\"turret\"/><Unit id=\"nexus\"/><Unit id=\"ward\"/>"
        "<Place id=\"s0\" type=\"Spawn\" team=\"0\" x=\"10\" y=\"10\"/><Place id=\"s1\" type=\"Spawn\" team=\"1\" x=\"20\" y=\"10\"/>"
        "<Place id=\"brush\" type=\"Brush\" x=\"30\" y=\"10\" radius=\"3\"/>"
        "</LaneBattleCatalog>";
    sw::LaneBattleCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( text ) );
    sw::LaneBattleMatch match;
    SW_REQUIRE_TRUE( match.initialize( catalog, 3 ) );
    stepUntilBattle( match );
    const int32 attacker = match.getChampions()[0]._unit;
    const int32 hidden = match.getChampions()[1]._unit;
    for ( int32 champion = 0; champion < 2; ++champion )
    {
        sw::LaneCommand manual;
        manual._champion = champion;
        manual._type     = sw::LaneCommandType::SetBot;
        SW_REQUIRE_TRUE( match.submit( manual ) );
    }
    sw::LaneCommand attack;
    attack._type  = sw::LaneCommandType::Attack;
    attack._value = hidden;
    SW_REQUIRE_TRUE( match.submit( attack ) );
    sw::LaneCommand hide;
    hide._champion = 1;
    hide._type     = sw::LaneCommandType::Move;
    hide._point    = sw::float2{ 30.0f, 10.0f };
    SW_REQUIRE_TRUE( match.submit( hide ) );
    const float32 health = match.getUnits()[static_cast<size_t>( hidden )]._health;
    for ( int32 step = 0; step < 200; ++step )
    {
        match.step();
    }
    SW_EXPECT_EQUAL( sw::kNoLaneIndex, match.getUnits()[static_cast<size_t>( attacker )]._target );
    SW_EXPECT_TRUE( match.getUnits()[static_cast<size_t>( attacker )]._position._x < 25.0f );
    SW_EXPECT_NEAR( health, match.getUnits()[static_cast<size_t>( hidden )]._health, 0.001f );
}

/** @brief [LaneBattleTest] 가드 · 패리는 판이 판정한다: 패리 창의 공격은 피해 0 이고 때린 쪽이 굳으며, <Defense> 없는 판은 가드를 받지 않는다 */
SW_TEST_CASE( LaneBattleTest, ServerJudgesGuardAndParry )
{
    const sw::string_view text =
        "<LaneBattleCatalog teamSize=\"1\" mapSize=\"60\" draft=\"p0 p1\" draftTime=\"1\" firstWave=\"1000\" guardTime=\"1\" spell=\"blink\" trinket=\"totem\">"
        "<Champion id=\"a\" q=\"bolt\" w=\"bolt\" e=\"bolt\" r=\"bolt\"/><Champion id=\"b\" q=\"bolt\" w=\"bolt\" e=\"bolt\" r=\"bolt\"/>"
        "<Ability id=\"bolt\" shape=\"Line\" range=\"60\" amount=\"100\"/><Ability id=\"blink\" aim=\"Point\" effect=\"Blink\" range=\"6\"/>"
        "<Ability id=\"totem\" aim=\"Point\" effect=\"Ward\" range=\"8\"/>"
        "<Unit id=\"minion\"/><Unit id=\"turret\"/><Unit id=\"nexus\"/><Unit id=\"ward\"/>"
        "<Defense parryStagger=\"2\"><Parry><Window grade=\"Riposte\" early=\"0.25\" late=\"0.05\"/></Parry></Defense>"
        "<Place id=\"s0\" type=\"Spawn\" team=\"0\" x=\"10\" y=\"4\"/><Place id=\"s1\" type=\"Spawn\" team=\"1\" x=\"10\" y=\"56\"/>"
        "</LaneBattleCatalog>";
    sw::LaneBattleCatalog catalog;
    SW_EXPECT_TRUE( catalog.loadFromDetachedText( text ) );
    sw::LaneBattleMatch match;
    SW_EXPECT_TRUE( match.initialize( catalog, 3 ) );
    stepUntilBattle( match );
    sw::LaneCommand command;
    for ( int32 champion = 0; champion < 2; ++champion )
    {
        command           = sw::LaneCommand{};
        command._champion = champion;
        command._type     = sw::LaneCommandType::SetBot;
        SW_EXPECT_TRUE( match.submit( command ) );
        command._type = sw::LaneCommandType::LearnSkill;
        SW_EXPECT_TRUE( match.submit( command ) );
    }
    command           = sw::LaneCommand{};
    command._champion = 1;
    command._type     = sw::LaneCommandType::Guard;
    SW_EXPECT_TRUE( match.submit( command ) );
    SW_EXPECT_FALSE( match.submit( command ) ); // 쿨다운
    const float32 health = match.getUnits()[static_cast<size_t>( match.getChampions()[1]._unit )]._health;
    sw::LaneCommand cast;
    cast._type  = sw::LaneCommandType::Cast;
    cast._point = sw::float2{ 10.0f, 56.0f };
    SW_EXPECT_TRUE( match.submit( cast ) );
    SW_EXPECT_NEAR( health, match.getUnits()[static_cast<size_t>( match.getChampions()[1]._unit )]._health, 0.001f );
    SW_EXPECT_EQUAL( 1, match.getChampions()[1]._parryCount );
    sw::LaneCommand move;
    move._type  = sw::LaneCommandType::Move;
    move._point = sw::float2{ 20.0f, 4.0f };
    SW_EXPECT_FALSE( match.submit( move ) ); // 패리당해 굳었다
    sw::LaneBattleMatch replayed;
    SW_EXPECT_TRUE( replayed.replay( catalog, 3, match.getCommandLog(), match.getStepCount() ) );
    SW_EXPECT_EQUAL( match.computeStateHash(), replayed.computeStateHash() );

    sw::LaneBattleCatalog plain;
    SW_EXPECT_TRUE( loadSmallCatalog( plain ) );
    sw::LaneBattleMatch open;
    SW_EXPECT_TRUE( open.initialize( plain, 3 ) );
    stepUntilBattle( open );
    command._champion = 0;
    SW_EXPECT_FALSE( open.submit( command ) );
}

SW_TEST_FILE_END()
