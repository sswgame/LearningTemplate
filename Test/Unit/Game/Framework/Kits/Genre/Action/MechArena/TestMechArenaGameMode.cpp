// MechArenaGameModeTest — 기체 대전 디렉터: 명령은 판이 열린 동안만 받고, 카탈로그가 없거나 모르는 기체면 열지 않으며, 개발 트리를 건 판은 진행 파일 이름 없이 열지 않고, 플레이어의 사격으로 적 게이지가 바닥나면 이겨 결과 값을 내고 상태 바이트를 왕복한다(nogpu).
#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"

#include "Game/Framework/Kits/Genre/Action/MechArena/Component/MechArenaGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/IMinigameResultSource.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/SkillTreeCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/ProgressFileStartCheck.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"

SW_TEST_FILE_BEGIN( TestMechArenaGameMode )

using namespace sw;

namespace
{
    constexpr const utf8* kMechDirectorWeaponXML = R"xml(<WeaponCatalog>
  <Weapon id="rifle" fireSound="RifleFire" projectile="beam" accepts="tag(Ammo.MechBeam)" fireInterval="0.1" reloadTime="0.2" minSpread="0" maxSpread="0" spreadPerShot="0" magazineSize="3" maxReserveAmmo="3"/>
</WeaponCatalog>)xml";

    constexpr const utf8* kMechDirectorProjectileXML = R"(<ProjectileCatalog>
  <Projectile id="beam" tags="Ammo.MechBeam" damage="10" range="100" speed="0" gravityScale="0"/>
</ProjectileCatalog>)";

    constexpr const utf8* kMechDirectorCatalogXML = R"(<MechCatalog>
  <Mech id="gunner" name="Gunner" cost="100" hp="100" lockOnBreak="1.2"><Weapon id="rifle" kind="Shot" weapon="rifle" down="0"/></Mech>
  <Mech id="fencer" name="Fencer" cost="100" hp="100" lockOnBreak="1.2"><Weapon id="saber" kind="Melee" combo="mech_saber" range="5" down="0"/></Mech>
  <Mech id="target" name="Target" cost="100" hp="10" lockOnBreak="1.2"/>
</MechCatalog>)";

    // 적은 무기가 없고 제자리(가까이 붙지 않는 거리)라 한 발에 격추된다 — 게이지 100 이 코스트 100 에 바닥난다.
    constexpr const utf8* kMechDirectorXML = R"(<MechArenaGameModeComponent _moveDataPath="game/definitions/mech_arena/mech_arena.moves.xml" _playerSpawn="0,0,0" _botDashChance="0" _winReward="50" _wonSound="MechArenaWon" _lostSound="MechArenaLost">
  <_arrEventSound>
    <entry key="Fired"></entry>
    <entry key="Hit">MechArenaHit</entry>
    <entry key="Downed">MechArenaDowned</entry>
    <entry key="WokeUp">MechArenaWokeUp</entry>
    <entry key="Destroyed">MechArenaDestroyed</entry>
    <entry key="Respawned">MechArenaRespawned</entry>
    <entry key="Overheated">MechArenaOverheated</entry>
    <entry key="Transformed">MechArenaTransformed</entry>
    <entry key="SkillStarted">MechArenaSkill</entry>
    <entry key="SkillEnded">MechArenaSkillEnded</entry>
    <entry key="ComboAdvanced"></entry>
    <entry key="MechSwapped">MechArenaRespawned</entry>
    <entry key="MatchEnded"></entry>
  </_arrEventSound>
  <_rules _teamGauge="100" />
  <_listPlayerMech><item>gunner</item></_listPlayerMech>
  <_listEnemyPlacement><MechArenaPilotPlacement _mechID="target" _position="0,0,10" /></_listEnemyPlacement>
</MechArenaGameModeComponent>)";

    // 적이 닿는 거리 안에 서 있어 한 번 베면 격추된다. 기술의 소리는 게임의 기술 표다.
    constexpr const utf8* kMechMeleeDirectorXML = R"(<MechArenaGameModeComponent _moveDataPath="game/definitions/mech_arena/mech_arena.moves.xml" _playerSpawn="0,0,0" _botDashChance="0" _winReward="50" _wonSound="MechArenaWon" _lostSound="MechArenaLost">
  <_arrEventSound>
    <entry key="Fired"></entry>
    <entry key="Hit">MechArenaHit</entry>
    <entry key="Downed">MechArenaDowned</entry>
    <entry key="WokeUp">MechArenaWokeUp</entry>
    <entry key="Destroyed">MechArenaDestroyed</entry>
    <entry key="Respawned">MechArenaRespawned</entry>
    <entry key="Overheated">MechArenaOverheated</entry>
    <entry key="Transformed">MechArenaTransformed</entry>
    <entry key="SkillStarted">MechArenaSkill</entry>
    <entry key="SkillEnded">MechArenaSkillEnded</entry>
    <entry key="ComboAdvanced"></entry>
    <entry key="MechSwapped">MechArenaRespawned</entry>
    <entry key="MatchEnded"></entry>
  </_arrEventSound>
  <_rules _teamGauge="100" />
  <_listPlayerMech><item>fencer</item></_listPlayerMech>
  <_listEnemyPlacement><MechArenaPilotPlacement _mechID="target" _position="0,0,3" /></_listEnemyPlacement>
</MechArenaGameModeComponent>)";

    constexpr float32 kMechArenaGameModeFrame      = 1.0f / 60.0f;
    constexpr int32   kMechArenaGameModeFrameLimit = 60;

    /** @brief 카탈로그를 건 게임 범위와 디렉터 하나입니다. */
    struct MechDirectorTest
    {
        MechCatalog                 _mechs{};
        WeaponCatalog               _weapons{};
        ProjectileCatalog           _projectiles{};
        RecordingSoundPlayer        _soundPlayer{};
        SubsystemCollection         _scope{};
        GameObjectManager           _manager{};
        MechArenaGameModeComponent* _pGameMode{ nullptr };

        [[nodiscard]] bool open( const utf8* pDirectorXML )
        {
            const bool bLoaded = _mechs.loadFromDetachedText( kMechDirectorCatalogXML, "MechArenaGameModeTest" ) && _weapons.loadFromDetachedText( kMechDirectorWeaponXML, "MechArenaGameModeTest" ) &&
                                 _projectiles.loadFromDetachedText( kMechDirectorProjectileXML, "MechArenaGameModeTest" );
            const bool bBound = bLoaded && _scope.registerBorrowed<const MechCatalog>( &_mechs ) && _scope.registerBorrowed<const WeaponCatalog>( &_weapons ) && _scope.registerBorrowed<const ProjectileCatalog>( &_projectiles ) && _scope.registerBorrowed<ISoundPlayer>( &_soundPlayer );
            if ( bBound == false )
                return false;
            _pGameMode = _manager.createGameObject( hashed_string( "Director" ) )->addComponent<MechArenaGameModeComponent>();
            return _pGameMode != nullptr && XMLSerializer::deserialize( _pGameMode, *MechArenaGameModeComponent::StaticType(), pDirectorXML ).isRead();
        }
    };
} // namespace

/** @brief [MechArenaGameModeTest] 판이 열리기 전의 명령은 거절한다 — 클라이언트가 먼저 돌아도 판을 바꾸지 않는다 */
SW_TEST_CASE( MechArenaGameModeTest, CommandsBeforeTheMatchOpensAreRefused )
{
    GameObjectManager           manager;
    MechArenaGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<MechArenaGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_EXPECT_FALSE( pGameMode->isAcceptingInput() );
    SW_EXPECT_FALSE( pGameMode->submitPlayerInput( MechInput{} ) );
    SW_EXPECT_FALSE( pGameMode->requestNextMech() );
    SW_EXPECT_FALSE( pGameMode->findPlayerState().has_value() );
}

/** @brief [MechArenaGameModeTest] 기체 카탈로그가 범위에 없으면 오류를 남기고 판을 열지 않는다 */
SW_TEST_CASE( MechArenaGameModeTest, MatchWithoutTheCatalogDoesNotOpen )
{
    SW_EXPECT_LOG( "GameMode.BoundCatalogMissing" );
    GameObjectManager           manager;
    MechArenaGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<MechArenaGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_REQUIRE_TRUE( XMLSerializer::deserialize( pGameMode, *MechArenaGameModeComponent::StaticType(), kMechDirectorXML ).isRead() ); // 카탈로그만 빠진 디렉터
    manager.beginPlay();
    SW_EXPECT_FALSE( pGameMode->isStarted() );
    manager.endPlay();
}

/** @brief [MechArenaGameModeTest] 카탈로그에 없는 기체를 적은 씬은 판을 열지 않는다 */
SW_TEST_CASE( MechArenaGameModeTest, UnknownMechDoesNotOpen )
{
    SW_EXPECT_LOG( "MechArena.PilotRefused" );
    MechDirectorTest test;
    SW_REQUIRE_TRUE( test.open( R"(<MechArenaGameModeComponent _moveDataPath="game/definitions/mech_arena/mech_arena.moves.xml" _wonSound="MechArenaWon" _lostSound="MechArenaLost">
  <_arrEventSound>
    <entry key="Fired"></entry>
    <entry key="Hit">MechArenaHit</entry>
    <entry key="Downed">MechArenaDowned</entry>
    <entry key="WokeUp">MechArenaWokeUp</entry>
    <entry key="Destroyed">MechArenaDestroyed</entry>
    <entry key="Respawned">MechArenaRespawned</entry>
    <entry key="Overheated">MechArenaOverheated</entry>
    <entry key="Transformed">MechArenaTransformed</entry>
    <entry key="SkillStarted">MechArenaSkill</entry>
    <entry key="SkillEnded">MechArenaSkillEnded</entry>
    <entry key="ComboAdvanced"></entry>
    <entry key="MechSwapped">MechArenaRespawned</entry>
    <entry key="MatchEnded"></entry>
  </_arrEventSound>
  <_listPlayerMech><item>ghost</item></_listPlayerMech>
  <_listEnemyPlacement><MechArenaPilotPlacement _mechID="target" _position="0,0,10" /></_listEnemyPlacement>
</MechArenaGameModeComponent>)" ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_EXPECT_FALSE( test._pGameMode->isStarted() );
    test._manager.endPlay();
}

/**
 * @brief [MechArenaGameModeTest] 결함: 개발 트리를 건 판이 진행 파일 이름(`_progressFile`) 없이 열려 격납고를 저장 없이 돌렸다. 이름이 있으면 열리고 없으면 열지 않는다
 * @details 트리를 걸지 않은 판은 남길 격납고가 없어 이름 없이 열린다(다른 케이스들). 트리의 기체(vanguard · bulwark)는 이 덱에 없어 덱의 gunner 는 처음부터 가진 기체다.
 */
SW_TEST_CASE( MechArenaGameModeTest, HangarMatchWithoutAProgressFileDoesNotOpen )
{
    MechDirectorTest fixture;
    SW_REQUIRE_TRUE( fixture.open( kMechDirectorXML ) );
    SW_REQUIRE_TRUE( test::ReflectedFieldRead::edit<AssetRef<SkillTreeCatalog>>( *fixture._pGameMode, "_hangarTreePath" ).assign( "game/definitions/mech_arena/mech_arena.skilltrees.xml" ) );
    test::ReflectedFieldRead::write( *fixture._pGameMode, "_hangarTreeID", hashed_string( "mecharena" ) );
    test::ReflectedFieldRead::write( *fixture._pGameMode, test::ProgressFileStartCheck::kField, string( "mech_arena_test.hangar" ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    test::ProgressFileStartCheck::run( fixture._manager, *fixture._pGameMode );
}

/** @brief [MechArenaGameModeTest] 플레이어의 사격 명령이 적을 격추해 적 게이지가 바닥나면 이기고 상금이 결과 값이 되며, 그 판의 상태 바이트가 같은 판으로 되살아난다 */
SW_TEST_CASE( MechArenaGameModeTest, PlayerFireEmptiesTheEnemyGaugeAndReportsTheMoney )
{
    MechDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kMechDirectorXML ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    SW_EXPECT_EQUAL( 100, test._pGameMode->findEnemyGauge().value() );
    SW_EXPECT_EQUAL( 3, test._pGameMode->findPlayerAmmo().value() );
    SW_EXPECT_FALSE( test._pGameMode->requestNextMech() ); // 격추되지 않았고 덱도 하나다
    test._manager.update( GameSeconds{ kMechArenaGameModeFrame } );
    MechInput fire;
    fire.setDown( MechButton::kFire, true );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( fire ) );
    for ( int32 frame = 0; frame < kMechArenaGameModeFrameLimit && test._pGameMode->findEnded() == 0; ++frame )
    {
        test._manager.update( GameSeconds{ kMechArenaGameModeFrame } );
    }
    SW_REQUIRE_EQUAL( 1, test._pGameMode->findEnded().value() );
    SW_EXPECT_TRUE( test._pGameMode->getMatchResult() == MatchResult::Win );
    SW_EXPECT_TRUE( test._soundPlayer.countPosted( "RifleFire" ) >= 1 ); // 무기 표의 소리
    SW_EXPECT_EQUAL( 1, test._soundPlayer.countPosted( "MechArenaHit" ) );
    SW_EXPECT_FALSE( test._pGameMode->isAcceptingInput() );

    vector<MinigameResultValue> listValue;
    test._pGameMode->getOwner().findInterface<IMinigameResultSource>()->collectMinigameResult( listValue ); // 판 결과는 디렉터의 포트를 거쳐 모은다
    SW_REQUIRE_EQUAL( size_t( 1 ), listValue.size() );
    SW_EXPECT_TRUE( listValue[0]._name == hashed_string( MinigameResultValue::kMoneyName ) );
    SW_EXPECT_EQUAL( int64{ 50 }, listValue[0]._amount );

    Archive written;
    test._pGameMode->writeState( written );
    vector<uint8> bytes( written.getData(), written.getData() + written.getSize() );
    sw::ComponentStateCodec::restoreComponent( *test._pGameMode, std::move( bytes ) );
    SW_EXPECT_TRUE( test._pGameMode->getMatchResult() == MatchResult::Win );
    Archive rewritten;
    test._pGameMode->writeState( rewritten );
    SW_EXPECT_EQUAL( written.getSize(), rewritten.getSize() );
    test._manager.endPlay();
}

/** @brief [MechArenaGameModeTest] 근접의 시작 · 맞음은 기술 표의 소리를 내고 탄의 맞음 소리는 내지 않는다 */
SW_TEST_CASE( MechArenaGameModeTest, MeleeSoundsComeFromTheMoveTable )
{
    MechDirectorTest test;
    SW_REQUIRE_TRUE( test.open( kMechMeleeDirectorXML ) );
    game::ScopedGameScope scopedScope( test._scope );
    test._manager.beginPlay();
    SW_REQUIRE_TRUE( test._pGameMode->isStarted() );
    test._manager.update( GameSeconds{ kMechArenaGameModeFrame } );
    MechInput melee;
    melee.setDown( MechButton::kMelee, true );
    SW_REQUIRE_TRUE( test._pGameMode->submitPlayerInput( melee ) );
    for ( int32 frame = 0; frame < kMechArenaGameModeFrameLimit && test._pGameMode->findEnded() == 0; ++frame )
    {
        test._manager.update( GameSeconds{ kMechArenaGameModeFrame } );
    }
    SW_REQUIRE_EQUAL( 1, test._pGameMode->findEnded().value() );
    SW_EXPECT_EQUAL( 1, test._soundPlayer.countPosted( "MechArenaSlash" ) );
    SW_EXPECT_EQUAL( 1, test._soundPlayer.countPosted( "MechArenaSlashHit" ) );
    SW_EXPECT_EQUAL( 0, test._soundPlayer.countPosted( "MechArenaHit" ) );
    test._manager.endPlay();
}

SW_TEST_FILE_END()
