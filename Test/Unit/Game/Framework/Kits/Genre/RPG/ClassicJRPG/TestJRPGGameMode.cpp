// JRPGGameModeTest — 클래식 JRPG 디렉터(타이밍 · 장비 · 전직 · 자동 플레이 포함): 명령은 판이 열린 동안만 받고, 씬 데이터가 비었으면 판을 열지 않으며, 걸음 조우 → 멤버마다 명령 → 승리 → 보스 → 승리와 상태 왕복(nogpu, 에셋 없음).
#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/Component/JRPGGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestJRPGGameMode )

using namespace sw;

namespace
{
    /** @struct JRPGGameModeComponentTestAccess @brief `JRPGGameModeComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct JRPGGameModeComponentTestAccess
    {
        static constexpr const utf8* kGetBattleRound = "getBattleRound";
        static constexpr const utf8* kGetLeaderHP = "getLeaderHP";
        static constexpr const utf8* kGetLeaderXP = "getLeaderXP";

        static int32 getBattleRound( const JRPGGameModeComponent& self ) { return test::ReflectedMethod<int32()>::call( self, kGetBattleRound ); }
        static int32 getLeaderHP( const JRPGGameModeComponent& self ) { return test::ReflectedMethod<int32()>::call( self, kGetLeaderHP ); }
        static int32 getLeaderXP( const JRPGGameModeComponent& self ) { return test::ReflectedMethod<int32()>::call( self, kGetLeaderXP ); }

        static constexpr const utf8* kProgressField = "_progress";

        static int32 getEnemiesAlive( const JRPGGameModeComponent& self )
        {
            if ( self.isInBattle() == false )
                return 0;
            return ContainerUtil::countIf( self.getBattle().getEnemies(), []( const JRPGEnemyState& enemy )
            { return enemy.isAlive(); } );
        }
        static int32 getFieldDoneCount( const JRPGGameModeComponent& self ) { return static_cast<int32>( test::ReflectedFieldRead::readReference<JRPGStoryProgress>( self, kProgressField )._listNPCDone.size() ); }
    };

    // JRPGGameModeComponent · JRPGBattle 의 PROPERTY( RuntimeState ) 칸 이름
    constexpr const utf8* kTimedCountField   = "_timedCount";
    constexpr const utf8* kComboPointsField  = "_comboPoints";
    constexpr const utf8* kPlaceListField    = "_listPlace";
    constexpr const utf8* kGoalPositionField = "_goalPosition";
    constexpr const utf8* kTravelCountField  = "_travelCount";
    constexpr const utf8* kAutoPlayField     = "_bAutoPlay"; ///< 기반 `GameModeComponent` 의 깃발

    int32 readTimedCount( const JRPGGameModeComponent& gameMode ) { return test::ReflectedFieldRead::read<int32>( gameMode, kTimedCountField ); }

    // 영웅이 늘 먼저 움직이고(민첩) 풀숲의 적은 한 번, 보스(HP 100)는 두 라운드에 쓰러진다 — 물리 피해는 (공격 / 2) × 0.875..1.125 라 80 은 35..45, 60 은 26..33 이다.
    constexpr const utf8* kJRPGGameModeXML = R"(<JRPGCatalog currency="Gold">
  <ExperienceCurve base="1000" exponent="0" maxLevel="10"/>
  <Class id="guard" name="Guard" hp="100" mp="0" str="80" agi="50" vit="20" intellect="5" luck="5" fieldCommand="Challenge"><Growth hp="5" str="2" agi="2" vit="2" intellect="1" luck="1"/></Class>
  <Class id="lamp" name="Lamp" hp="80" mp="10" str="60" agi="40" vit="20" intellect="5" luck="5" manual="lore" fieldCommand="Ask"><Growth hp="5" str="2" agi="2" vit="2" intellect="1" luck="1"/></Class>
  <Class id="sage" name="Sage" hp="70" mp="20" str="30" agi="36" vit="10" intellect="5" luck="5" requires="tome" manual="tome_lore"><Growth hp="5" str="2" agi="2" vit="2" intellect="1" luck="1"/></Class>
  <Spell id="glow" name="Glow" manual="lore" power="10"/>
  <Spell id="page" name="Page" manual="tome_lore" power="10"/>
  <Manual id="lore" name="Lore"><Stage proficiency="0" technique="glow"/></Manual>
  <Manual id="tome_lore" name="TomeLore"><Stage proficiency="0" technique="page"/></Manual>
  <Combo id="duo" name="Duo" members="guard,lamp" points="2" power="30"/>
  <Enemy id="bramble" name="Bramble" hp="10" str="4" agi="1" vit="0" exp="12" gold="3"/>
  <Enemy id="hollow" name="Hollow" hp="100" str="10" agi="1" vit="0" exp="50" gold="20" boss="true"/>
  <Enemy id="knight" name="Knight" hp="1000" str="400" agi="90" vit="0" exp="1" gold="1"/>
  <Area id="trail" rate="1" grace="3"><Group enemies="bramble,bramble" weight="1"/></Area>
  <Area id="depths" stepsMin="4" stepsMax="4"><Group enemies="bramble" weight="1"/></Area>
</JRPGCatalog>)";

    constexpr const utf8* kJRPGSceneXML = R"(<JRPGGameModeComponent _area="trail" _startPosition="0,0" _goalPosition="8,0" _stepLength="1" _startGold="5" _hurtSound="JRPGHurt" _encounterSound="JRPGEncounter" _healSound="JRPGHeal" _levelUpSound="JRPGLevelUp" _equipSound="JRPGEquip" _learnedSound="JRPGLearned" _classChangeSound="JRPGClassChange" _restSound="JRPGRest" _wonSound="JRPGWon" _lostSound="JRPGLost">
  <_walkSettings _moveSpeed="4" _min="0,-1" _max="10,1" />
  <_arrEventSound>
    <entry key="Attack"></entry>
    <entry key="TimedHit">JRPGTimed</entry>
    <entry key="Damage">JRPGHit</entry>
    <entry key="TimedBlock">JRPGTimed</entry>
    <entry key="Defending">JRPGDefend</entry>
    <entry key="SpellCast"></entry>
    <entry key="Healed">JRPGHeal</entry>
    <entry key="Revived">JRPGHeal</entry>
    <entry key="NotEnoughMP">JRPGRefused</entry>
    <entry key="NotEnoughInner">JRPGRefused</entry>
    <entry key="CannotUse">JRPGRefused</entry>
    <entry key="CastStarted">JRPGCast</entry>
    <entry key="LockBroken">JRPGLockBroken</entry>
    <entry key="CastCancelled">JRPGCastCancelled</entry>
    <entry key="CastReleased"></entry>
    <entry key="ComboPoints"></entry>
    <entry key="ComboUsed">JRPGCombo</entry>
    <entry key="ProficiencyGained"></entry>
    <entry key="Defeated">JRPGDefeated</entry>
    <entry key="FleeFailed">JRPGRefused</entry>
    <entry key="Fled">JRPGFled</entry>
    <entry key="Parried"></entry>
    <entry key="Dodged"></entry>
    <entry key="Jumped"></entry>
    <entry key="CounterAttack"></entry>
    <entry key="WeaknessRevealed"></entry>
    <entry key="Broken"></entry>
    <entry key="Recovered"></entry>
    <entry key="Shot"></entry>
    <entry key="Ultimate"></entry>
  </_arrEventSound>
  <_listHero><item>guard</item><item>lamp</item></_listHero>
  <_listBoss><item>hollow</item></_listBoss>
</JRPGGameModeComponent>)";

    constexpr const utf8* kJRPGChartXML = R"(<ElementChart><Element id="Sword"/></ElementChart>)";

    constexpr const utf8* kJRPGItemXML = R"(<ItemCatalog>
  <Item id="blade" slot="Weapon"><Stats attack="20"/></Item>
  <Item id="tome"/>
</ItemCatalog>)";

    // 타이밍 · 장비 · 전직을 쓰는 판 — 쉼터는 시작 자리다.
    constexpr const utf8* kJRPGFullSceneXML = R"(<JRPGGameModeComponent _area="trail" _startPosition="0,0" _goalPosition="8,0" _restPosition="0,0.5" _stepLength="1" _startGold="5"
  _timingTarget="0.25" _timingDuration="0.5" _restClass="sage" _classChangeLevel="1" _hurtSound="JRPGHurt" _encounterSound="JRPGEncounter" _healSound="JRPGHeal" _levelUpSound="JRPGLevelUp" _equipSound="JRPGEquip" _learnedSound="JRPGLearned" _classChangeSound="JRPGClassChange" _restSound="JRPGRest" _wonSound="JRPGWon" _lostSound="JRPGLost">
  <_walkSettings _moveSpeed="4" _min="0,-1" _max="10,1" />
  <_arrEventSound>
    <entry key="Attack"></entry>
    <entry key="TimedHit">JRPGTimed</entry>
    <entry key="Damage">JRPGHit</entry>
    <entry key="TimedBlock">JRPGTimed</entry>
    <entry key="Defending">JRPGDefend</entry>
    <entry key="SpellCast"></entry>
    <entry key="Healed">JRPGHeal</entry>
    <entry key="Revived">JRPGHeal</entry>
    <entry key="NotEnoughMP">JRPGRefused</entry>
    <entry key="NotEnoughInner">JRPGRefused</entry>
    <entry key="CannotUse">JRPGRefused</entry>
    <entry key="CastStarted">JRPGCast</entry>
    <entry key="LockBroken">JRPGLockBroken</entry>
    <entry key="CastCancelled">JRPGCastCancelled</entry>
    <entry key="CastReleased"></entry>
    <entry key="ComboPoints"></entry>
    <entry key="ComboUsed">JRPGCombo</entry>
    <entry key="ProficiencyGained"></entry>
    <entry key="Defeated">JRPGDefeated</entry>
    <entry key="FleeFailed">JRPGRefused</entry>
    <entry key="Fled">JRPGFled</entry>
    <entry key="Parried"></entry>
    <entry key="Dodged"></entry>
    <entry key="Jumped"></entry>
    <entry key="CounterAttack"></entry>
    <entry key="WeaknessRevealed"></entry>
    <entry key="Broken"></entry>
    <entry key="Recovered"></entry>
    <entry key="Shot"></entry>
    <entry key="Ultimate"></entry>
  </_arrEventSound>
  <_listHero><item>guard</item><item>lamp</item></_listHero>
  <_listBoss><item>hollow</item></_listBoss>
  <_listTimingWindow><TimingWindow _grade="Hit" early="0.1" late="0.1"/></_listTimingWindow>
  <_listStartItem><item>blade</item><item>tome</item></_listStartItem>
</JRPGGameModeComponent>)";

    constexpr float32 kJRPGFrame = 0.125f; ///< 한 프레임에 0.5 m — 걸음(1 m) 하나가 두 프레임이고 float 오차가 없다

    /** @brief 카탈로그를 건 게임 범위와 씬 데이터를 읽은 디렉터입니다. 테스트 본문이 범위를 `ScopedGameScope` 로 겁니다. */
    struct JRPGGameModeFixture
    {
        JRPGCatalog            _catalog;
        ItemCatalog            _itemCatalog;
        RecordingSoundPlayer   _soundPlayer{};
        SubsystemCollection    _scope;
        GameObjectManager      _manager;
        JRPGGameModeComponent* _pGameMode{ nullptr };

        /** @brief 상성표는 임시 도메인의 파일이다(`domain` 은 테스트마다 하나 — 두 디렉터가 같이 쓴다). */
        [[nodiscard]] bool initialize( const test::ScopedScratchDomain& domain, const utf8* pSceneXML = kJRPGSceneXML )
        {
            if ( FileUtil::writeFile( domain.makeDiskPath( "types.elementchart.xml" ), kJRPGChartXML ).has_value() == false )
                return false;
            const bool bCatalogBound = _catalog.loadFromDetachedText( kJRPGGameModeXML, "JRPGGameModeTest" ) && _scope.registerBorrowed<ISoundPlayer>( &_soundPlayer ) && _scope.registerBorrowed<const JRPGCatalog>( &_catalog );
            if ( bCatalogBound == false )
                return false;
            if ( _itemCatalog.loadFromDetachedText( kJRPGItemXML, "JRPGGameModeTest" ) == false || _scope.registerBorrowed<const ItemCatalog>( &_itemCatalog ) == false )
                return false;
            _pGameMode = _manager.createGameObject( hashed_string( "Director" ) )->addComponent<JRPGGameModeComponent>();
            StringBuilder<constant::buffer::kMax4096> sceneText;
            // 진행을 남기는 판이라 진행 파일 이름 없이는 열리지 않는다 — 씬 글마다 적지 않고 여기서 한 번 넣는다.
            sceneText.appendFormat( "<JRPGGameModeComponent _elementChart=\"%#\" _progressFile=\"jrpg_test.story\" %#", test::ScopedScratchDomain::makeID( "types.elementchart.xml" ).str(),
                                    pSceneXML + string_view( "<JRPGGameModeComponent " ).size() );
            return _pGameMode != nullptr && XMLSerializer::deserialize( _pGameMode, *JRPGGameModeComponent::StaticType(), sceneText.view() ).isRead();
        }

        /** @brief 판을 열고 빈 프레임 하나를 돌립니다(첫 프레임은 틱 그룹을 옮기는 일이 든다). */
        void beginPlay()
        {
            _manager.beginPlay();
            _manager.update( GameSeconds{ kJRPGFrame } );
        }

        /** @brief 동쪽으로 걸으며 @p frameCount 프레임을 돌립니다. 전투가 열리면 걷기 명령은 거절된다. */
        void walkEast( int32 frameCount )
        {
            for ( int32 frame = 0; frame < frameCount; ++frame )
            {
                (void)_pGameMode->submitMove( float2{ 1.0f, 0.0f } );
                _manager.update( GameSeconds{ kJRPGFrame } );
            }
        }

        /** @brief 두 멤버가 모두 공격해 한 라운드를 돌립니다. */
        [[nodiscard]] bool attackWithAll() const { return _pGameMode->submitCommand( JRPGCommand::makeAttack( 0 ) ) && _pGameMode->submitCommand( JRPGCommand::makeAttack( 0 ) ); }

        /** @brief 씬 데이터가 적는 `_combo` 칸을 코드로 정합니다(`initialize` 뒤, 판을 열기 전에). */
        void setCombo( const utf8* pComboID ) const
        {
            test::ReflectedFieldRead::edit<CatalogKey<JRPGComboDef>>( *_pGameMode, "_combo" ) = CatalogKey<JRPGComboDef>( hashed_string( pComboID ) );
        }

        /**
         * @brief 씬 데이터가 적는 장소 둘과 목표를 코드로 정합니다(`initialize` 뒤, 판을 열기 전에).
         * @details 마을(x 0..10, 조우 없음, 문 (6, 0))에서 열고, 굴(x 100..110, 지역 `depths` — 네 걸음마다 조우)의 (108, 0) 에 보스가 있다. @p townGate 로 마을의 문을 옮겨 깨진 데이터를 만든다.
         */
        void setPlaces( const float2& townGate = float2{ 6.0f, 0.0f } ) const
        {
            JRPGPlaceDef town;
            town._id      = hashed_string( "town" );
            town._name    = "Town";
            town._min     = float2{ 0.0f, -1.0f };
            town._max     = float2{ 10.0f, 1.0f };
            town._arrival = float2{ 0.0f, 0.0f };
            town._gate    = townGate;
            JRPGPlaceDef cave;
            cave._id      = hashed_string( "cave" );
            cave._name    = "Cave";
            cave._area    = CatalogKey<JRPGAreaDef>( hashed_string( "depths" ) );
            cave._min     = float2{ 100.0f, -1.0f };
            cave._max     = float2{ 110.0f, 1.0f };
            cave._arrival = float2{ 100.0f, 0.0f };
            cave._gate    = float2{ 100.0f, 0.5f };
            vector<JRPGPlaceDef>& listPlace = test::ReflectedFieldRead::edit<vector<JRPGPlaceDef>>( *_pGameMode, kPlaceListField );
            listPlace.push_back( town );
            listPlace.push_back( cave );
            test::ReflectedFieldRead::edit<float2>( *_pGameMode, kGoalPositionField ) = float2{ 108.0f, 0.0f };
        }
    };
} // namespace

/** @brief [JRPGGameModeTest] 판이 열리기 전의 명령은 모두 거절한다 — 클라이언트가 먼저 돌아도 판을 바꾸지 않는다 */
SW_TEST_CASE( JRPGGameModeTest, CommandsBeforeTheTrailOpensAreRefused )
{
    GameObjectManager      manager;
    JRPGGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<JRPGGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_EXPECT_FALSE( pGameMode->submitMove( float2{ 1.0f, 0.0f } ) );
    SW_EXPECT_FALSE( pGameMode->submitCommand( JRPGCommand::makeDefend() ) );
    SW_EXPECT_FALSE( pGameMode->submitFlee() );
    SW_EXPECT_FALSE( pGameMode->submitRest() );
    SW_EXPECT_FALSE( pGameMode->submitTiming() );
    SW_EXPECT_FALSE( pGameMode->submitEquip() );
    SW_EXPECT_FALSE( pGameMode->submitClassChange( 0 ) );
    SW_EXPECT_EQUAL( 0, pGameMode->getGold() );
    SW_EXPECT_EQUAL( -1, pGameMode->getCommandMember() );
}

/** @brief [JRPGGameModeTest] 카탈로그는 걸렸지만 씬이 영웅 · 보스 · 지역을 적지 않았으면 오류를 남기고 판을 열지 않는다 */
SW_TEST_CASE( JRPGGameModeTest, TrailWithoutSceneDataDoesNotOpen )
{
    SW_EXPECT_LOG( "JRPG.SetupIncomplete" );
    JRPGCatalog         catalog;
    ItemCatalog         items;
    SubsystemCollection scope;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kJRPGGameModeXML, "JRPGGameModeTest" ) );
    SW_REQUIRE_TRUE( scope.registerBorrowed<const JRPGCatalog>( &catalog ) && scope.registerBorrowed<const ItemCatalog>( &items ) );
    game::ScopedGameScope  scopedScope( scope );
    GameObjectManager      manager;
    JRPGGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<JRPGGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    // 영웅 · 보스 · 지역만 빠진 디렉터다. 필수 소리 칸은 kJRPGSceneXML 과 같은 값이다.
    constexpr const utf8* kArrSoundProperty[][2] = {
        {       "_hurtSound",        "JRPGHurt"},
        {  "_encounterSound",   "JRPGEncounter"},
        {       "_healSound",        "JRPGHeal"},
        {    "_levelUpSound",     "JRPGLevelUp"},
        {      "_equipSound",       "JRPGEquip"},
        {    "_learnedSound",     "JRPGLearned"},
        {       "_restSound",        "JRPGRest"},
        {"_classChangeSound", "JRPGClassChange"},
        {        "_wonSound",         "JRPGWon"},
        {       "_lostSound",        "JRPGLost"}
    };
    for ( const auto& soundProperty : kArrSoundProperty )
    {
        test::ReflectedFieldRead::edit<hashed_string>( *pGameMode, soundProperty[0] ) = hashed_string( soundProperty[1] );
    }
    manager.beginPlay();
    SW_EXPECT_FALSE( pGameMode->isStarted() );
    manager.endPlay();
}

/** @brief [JRPGGameModeTest] 결함: 상성표에 없는 속성의 보스는 판이 열린 뒤에야 거절되어 목표 자리에서 프레임마다 전투를 다시 열려 했다. 판을 열지 않는다 */
SW_TEST_CASE( JRPGGameModeTest, EnemyWithElementOutsideTheChartDoesNotOpen )
{
    SW_EXPECT_LOG( "JRPG.UnknownElement" );
    const test::ScopedScratchDomain domain;
    JRPGGameModeFixture             fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain ) );
    SW_REQUIRE_TRUE( fixture._catalog.loadFromDetachedText( R"(<JRPGCatalog currency="Gold">
  <ExperienceCurve base="1000" exponent="0" maxLevel="10"/>
  <Class id="guard" name="Guard" hp="100" mp="0" str="80" agi="50" vit="20"/>
  <Class id="lamp" name="Lamp" hp="80" mp="10" str="60" agi="40" vit="20"/>
  <Enemy id="bramble" name="Bramble" hp="10" str="4" agi="1" vit="0" exp="12" gold="3"/>
  <Enemy id="hollow" name="Hollow" hp="100" str="10" agi="1" vit="0" exp="50" gold="20" element="Gloom" boss="true"/>
  <Area id="trail" rate="1" grace="3"><Group enemies="bramble,bramble" weight="1"/></Area>
</JRPGCatalog>)",
                                                            "JRPGGameModeTest" ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture._manager.beginPlay();
    SW_EXPECT_FALSE( fixture._pGameMode->isStarted() );
    fixture._manager.endPlay();
}

/** @brief [JRPGGameModeTest] 유예 걸음 뒤의 걸음이 전투를 열고, 멤버마다 명령 하나 뒤에 라운드가 돌아 이기면 보상을 받고 다시 걷는다 */
SW_TEST_CASE( JRPGGameModeTest, StepEncounterRunsOneRoundPerPartyAndPaysRewards )
{
    const test::ScopedScratchDomain domain;
    JRPGGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_REQUIRE_TRUE( fixture._pGameMode->isStarted() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitCommand( JRPGCommand::makeAttack( 0 ) ) ); // 걷는 동안은 전투 명령이 없다
    fixture.walkEast( 6 );                                                                // 유예 세 걸음
    SW_EXPECT_EQUAL( JRPGGamePhase::Explore, fixture._pGameMode->getPhase() );
    fixture.walkEast( 2 );
    SW_REQUIRE_EQUAL( JRPGGamePhase::Battle, fixture._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 2, JRPGGameModeComponentTestAccess::getEnemiesAlive( *fixture._pGameMode ) );
    SW_EXPECT_FALSE( fixture._pGameMode->submitMove( float2{ 1.0f, 0.0f } ) );
    SW_EXPECT_EQUAL( 0, fixture._pGameMode->getCommandMember() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitCommand( JRPGCommand::makeAttack( 0 ) ) );
    SW_EXPECT_EQUAL( 1, fixture._pGameMode->getCommandMember() );
    SW_EXPECT_EQUAL( 0, JRPGGameModeComponentTestAccess::getBattleRound( *fixture._pGameMode ) ); // 라운드는 마지막 멤버의 명령이 돌린다
    SW_REQUIRE_TRUE( fixture._pGameMode->submitCommand( JRPGCommand::makeAttack( 1 ) ) );
    SW_EXPECT_EQUAL( JRPGGamePhase::Explore, fixture._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 11, fixture._pGameMode->getGold() );                                        // 시작 5 + 3 × 2
    SW_EXPECT_EQUAL( 12, JRPGGameModeComponentTestAccess::getLeaderXP( *fixture._pGameMode ) );  // 24 를 둘이 나눈다
    SW_EXPECT_EQUAL( 100, JRPGGameModeComponentTestAccess::getLeaderHP( *fixture._pGameMode ) ); // 적은 움직이기 전에 쓰러졌다
    fixture._manager.update( GameSeconds{ kJRPGFrame } );                                        // 명령이 쌓은 소리를 낸다
    SW_EXPECT_EQUAL( 2, fixture._soundPlayer.countPosted( "JRPGDefeated" ) );
    fixture._manager.endPlay();
}

/** @brief [JRPGGameModeTest] 다시 연 판은 지난 판의 필드 글을 지운다 — 남으면 화면에 지난 판 대사가 보인다 */
SW_TEST_CASE( JRPGGameModeTest, RestartClearsTheLastMessage )
{
    const test::ScopedScratchDomain domain;
    JRPGGameModeFixture             fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_REQUIRE_TRUE( fixture._pGameMode->isStarted() );
    test::ReflectedFieldRead::edit<string>( *fixture._pGameMode, "_message" ) = "last run";
    fixture._manager.endPlay();
    fixture.beginPlay();
    SW_EXPECT_TRUE( fixture._pGameMode->getMessage().empty() );
    fixture._manager.endPlay();
}

/** @brief [JRPGGameModeTest] 길 끝에 닿으면 보스전이 열리고 도망칠 수 없으며, 이기면 승리로 끝난다 */
SW_TEST_CASE( JRPGGameModeTest, ReachingTheGoalOpensTheBossBattleToVictory )
{
    const test::ScopedScratchDomain domain;
    JRPGGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    fixture.walkEast( 8 ); // 4 m — 첫 조우
    SW_REQUIRE_TRUE( fixture.attackWithAll() );
    fixture.walkEast( 6 ); // 7 m — 목표(8 m)의 반지름 안
    SW_REQUIRE_EQUAL( JRPGGamePhase::Battle, fixture._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 1, JRPGGameModeComponentTestAccess::getEnemiesAlive( *fixture._pGameMode ) );
    SW_EXPECT_FALSE( fixture._pGameMode->submitFlee() );
    SW_REQUIRE_TRUE( fixture.attackWithAll() );
    SW_EXPECT_EQUAL( JRPGGamePhase::Battle, fixture._pGameMode->getPhase() );
    SW_REQUIRE_TRUE( fixture.attackWithAll() );
    SW_EXPECT_EQUAL( MatchResult::Win, fixture._pGameMode->getMatchResult() );
    SW_EXPECT_FALSE( fixture.attackWithAll() ); // 끝난 판은 명령을 받지 않는다
    SW_EXPECT_EQUAL( 31, fixture._pGameMode->getGold() );
    fixture._manager.endPlay();
}

/** @brief [JRPGGameModeTest] 이길 수 없는 상대에게 겨루기를 청하면 파티가 쓰러져 지고, 그 겨루기는 끝난 것으로 세지 않는다 */
SW_TEST_CASE( JRPGGameModeTest, LostDuelLosesTheMatch )
{
    const test::ScopedScratchDomain domain;
    JRPGGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain ) );
    JRPGFieldNPCDef knight;
    knight._id        = hashed_string( "knight" );
    knight._duelEnemy = CatalogKey<JRPGEnemyDef>( hashed_string( "knight" ) );
    test::ReflectedFieldRead::edit<vector<JRPGFieldNPCDef>>( *fixture._pGameMode, "_listNPC" ).push_back( knight );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_REQUIRE_TRUE( fixture._pGameMode->isStarted() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitFieldCommand() );
    SW_REQUIRE_EQUAL( JRPGGamePhase::Battle, fixture._pGameMode->getPhase() );
    // 기사의 피해(400 / 2)는 누구의 체력보다 커 한 번에 한 사람이 쓰러진다. 남은 사람 수만큼만 명령을 받으므로 명령 하나씩 낸다.
    for ( int32 command = 0; command < 10 && fixture._pGameMode->getMatchResult() == MatchResult::Ongoing; ++command )
    {
        SW_REQUIRE_TRUE( fixture._pGameMode->submitCommand( JRPGCommand::makeAttack( 0 ) ) );
    }
    SW_EXPECT_EQUAL( MatchResult::Lose, fixture._pGameMode->getMatchResult() );
    SW_EXPECT_EQUAL( 0, JRPGGameModeComponentTestAccess::getFieldDoneCount( *fixture._pGameMode ) );
    fixture._manager.endPlay();
}

/** @brief [JRPGGameModeTest] 전투 중의 상태를 새 디렉터에 복원하면 같은 단계 · 멤버 · 적으로 이어지고, 잘린 바이트는 거절해 판이 그대로다 */
SW_TEST_CASE( JRPGGameModeTest, BattleStateSurvivesARoundTrip )
{
    const test::ScopedScratchDomain domain;
    JRPGGameModeFixture source;
    SW_REQUIRE_TRUE( source.initialize( domain ) );
    game::ScopedGameScope scopedScope( source._scope );
    source.beginPlay();
    source.walkEast( 8 );
    SW_REQUIRE_TRUE( source._pGameMode->submitCommand( JRPGCommand::makeAttack( 0 ) ) );
    Archive state;
    source._pGameMode->writeState( state );
    vector<uint8> bytes( state.getData(), state.getData() + state.getSize() );

    JRPGGameModeFixture restored;
    SW_REQUIRE_TRUE( restored.initialize( domain ) );
    restored.beginPlay();
    vector<uint8> truncated( bytes.begin(), bytes.end() - 4 );
    SW_EXPECT_LOG( "ComponentStateCodec.SavedStateUnreadable" );
    sw::ComponentStateCodec::restoreComponent( *restored._pGameMode, std::move( truncated ) );
    SW_EXPECT_EQUAL( JRPGGamePhase::Explore, restored._pGameMode->getPhase() );
    sw::ComponentStateCodec::restoreComponent( *restored._pGameMode, std::move( bytes ) );
    SW_REQUIRE_EQUAL( JRPGGamePhase::Battle, restored._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 1, restored._pGameMode->getCommandMember() );
    SW_EXPECT_EQUAL( 2, JRPGGameModeComponentTestAccess::getEnemiesAlive( *restored._pGameMode ) );
    SW_EXPECT_EQUAL( source._pGameMode->getPlayerX(), restored._pGameMode->getPlayerX() );
    SW_REQUIRE_TRUE( restored._pGameMode->submitCommand( JRPGCommand::makeAttack( 1 ) ) );
    SW_EXPECT_EQUAL( JRPGGamePhase::Explore, restored._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 11, restored._pGameMode->getGold() );
    restored._manager.endPlay();
    source._manager.endPlay();
}

/** @brief [JRPGGameModeTest] 창이 있는 판은 공격마다 · 막기에 한 번 누를 때를 기다리고, 누를 때에 누른 공격은 한 번 더 친다 — 놓친 누름은 세지 않는다 */
SW_TEST_CASE( JRPGGameModeTest, TimedPressStrikesTwiceAndAMissedPressDoesNot )
{
    const test::ScopedScratchDomain domain;
    JRPGGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain, kJRPGFullSceneXML ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    fixture.walkEast( 8 );
    SW_REQUIRE_TRUE( fixture.attackWithAll() );
    SW_REQUIRE_EQUAL( JRPGGamePhase::Timing, fixture._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 0, fixture._pGameMode->getTimingStep() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitCommand( JRPGCommand::makeDefend() ) ); // 타이밍 단계에는 명령이 없다
    for ( int32 frame = 0; frame < 12; ++frame )                                       // 누르지 않으면 0.5 초(네 프레임)씩 세 차례가 지난다
    {
        fixture._manager.update( GameSeconds{ kJRPGFrame } );
    }
    SW_REQUIRE_EQUAL( JRPGGamePhase::Explore, fixture._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 0, readTimedCount( *fixture._pGameMode ) );

    fixture.walkEast( 6 ); // 보스
    SW_REQUIRE_EQUAL( JRPGGamePhase::Battle, fixture._pGameMode->getPhase() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitCommand( JRPGCommand::makeAttack( 0 ) ) );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitCommand( JRPGCommand::makeDefend() ) );
    fixture._manager.update( GameSeconds{ kJRPGFrame } );
    fixture._manager.update( GameSeconds{ kJRPGFrame } ); // 0.25 초 — 누를 때
    SW_REQUIRE_TRUE( fixture._pGameMode->submitTiming() );
    SW_EXPECT_EQUAL( 2, fixture._pGameMode->getTimingStep() ); // 방어한 멤버는 건너뛰고 막기
    SW_REQUIRE_TRUE( fixture._pGameMode->submitTiming() );     // 너무 이르다 — 막지 못한다
    SW_EXPECT_EQUAL( JRPGGamePhase::Battle, fixture._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 1, JRPGGameModeComponentTestAccess::getBattleRound( *fixture._pGameMode ) );
    SW_EXPECT_EQUAL( 1, readTimedCount( *fixture._pGameMode ) );
    fixture._manager.endPlay();
}

/** @brief [JRPGGameModeTest] 가방의 검은 첫 멤버의 빈 무기 칸으로 가 공격력을 올리고, 쉼터에서는 책을 가진 멤버가 전직한다 — 낄 것이 없거나 쉼터 밖이면 거절한다 */
SW_TEST_CASE( JRPGGameModeTest, GearRaisesAttackAndTheInnChangesClass )
{
    const test::ScopedScratchDomain domain;
    JRPGGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain, kJRPGFullSceneXML ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_REQUIRE_TRUE( fixture._pGameMode->isStarted() );
    SW_EXPECT_EQUAL( 80, fixture._pGameMode->getLeaderAttack() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitEquip() );
    SW_EXPECT_EQUAL( 100, fixture._pGameMode->getLeaderAttack() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitEquip() ); // 남은 것은 책뿐이다
    SW_REQUIRE_TRUE( fixture._pGameMode->submitClassChange( 1 ) );
    SW_EXPECT_EQUAL( 1, fixture._pGameMode->getClassChangeCount() );
    SW_EXPECT_EQUAL( 30, fixture._pGameMode->getParty().getMember( 1 ).getStat( JRPGStat::Strength ) ); // 60 의 절반
    SW_EXPECT_FALSE( fixture._pGameMode->submitClassChange( 1 ) );                                      // 이미 그 직업이다
    fixture.walkEast( 4 );                                                                              // 2 m — 쉼터 밖
    SW_EXPECT_FALSE( fixture._pGameMode->submitClassChange( 0 ) );
    SW_EXPECT_EQUAL( 1, fixture._soundPlayer.countPosted( "JRPGClassChange" ) ); // 파티 알림에서 한 번만 난다
    fixture._manager.endPlay();
}

/** @brief [JRPGGameModeTest] 낀 장비 · 타이밍 단계의 누름이 저장을 거쳐 이어진다 */
SW_TEST_CASE( JRPGGameModeTest, GearAndTimingSurviveARoundTrip )
{
    const test::ScopedScratchDomain domain;
    JRPGGameModeFixture source;
    SW_REQUIRE_TRUE( source.initialize( domain, kJRPGFullSceneXML ) );
    game::ScopedGameScope scopedScope( source._scope );
    source.beginPlay();
    SW_REQUIRE_TRUE( source._pGameMode->submitEquip() );
    source.walkEast( 8 );
    SW_REQUIRE_TRUE( source.attackWithAll() );
    source._manager.update( GameSeconds{ kJRPGFrame } );
    source._manager.update( GameSeconds{ kJRPGFrame } );
    SW_REQUIRE_TRUE( source._pGameMode->submitTiming() );
    Archive state;
    source._pGameMode->writeState( state );

    JRPGGameModeFixture restored;
    SW_REQUIRE_TRUE( restored.initialize( domain, kJRPGFullSceneXML ) );
    restored.beginPlay();
    sw::ComponentStateCodec::restoreComponent( *restored._pGameMode, vector<uint8>( state.getData(), state.getData() + state.getSize() ) );
    SW_REQUIRE_EQUAL( JRPGGamePhase::Timing, restored._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 1, restored._pGameMode->getTimingStep() );
    SW_EXPECT_EQUAL( 100, restored._pGameMode->getLeaderAttack() );
    restored._manager.endPlay();
    source._manager.endPlay();
}

/** @brief [JRPGGameModeTest] 자동 플레이는 장비를 끼고 조우 · 타이밍 · 보스를 플레이어와 같은 명령으로 넘어 이긴다 */
SW_TEST_CASE( JRPGGameModeTest, AutoPlayWinsTheTrail )
{
    const test::ScopedScratchDomain domain;
    JRPGGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain, kJRPGFullSceneXML ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    SW_REQUIRE_TRUE( XMLSerializer::deserialize( fixture._pGameMode, *JRPGGameModeComponent::StaticType(), R"(<JRPGGameModeComponent _bAutoPlay="true" _hurtSound="JRPGHurt" _encounterSound="JRPGEncounter" _healSound="JRPGHeal" _levelUpSound="JRPGLevelUp" _equipSound="JRPGEquip" _learnedSound="JRPGLearned" _classChangeSound="JRPGClassChange" _restSound="JRPGRest" _wonSound="JRPGWon" _lostSound="JRPGLost">
  <_walkSettings _moveSpeed="4" _min="0,-1" _max="10,1" />
  <_arrEventSound>
    <entry key="Attack"></entry>
    <entry key="TimedHit">JRPGTimed</entry>
    <entry key="Damage">JRPGHit</entry>
    <entry key="TimedBlock">JRPGTimed</entry>
    <entry key="Defending">JRPGDefend</entry>
    <entry key="SpellCast"></entry>
    <entry key="Healed">JRPGHeal</entry>
    <entry key="Revived">JRPGHeal</entry>
    <entry key="NotEnoughMP">JRPGRefused</entry>
    <entry key="NotEnoughInner">JRPGRefused</entry>
    <entry key="CannotUse">JRPGRefused</entry>
    <entry key="CastStarted">JRPGCast</entry>
    <entry key="LockBroken">JRPGLockBroken</entry>
    <entry key="CastCancelled">JRPGCastCancelled</entry>
    <entry key="CastReleased"></entry>
    <entry key="ComboPoints"></entry>
    <entry key="ComboUsed">JRPGCombo</entry>
    <entry key="ProficiencyGained"></entry>
    <entry key="Defeated">JRPGDefeated</entry>
    <entry key="FleeFailed">JRPGRefused</entry>
    <entry key="Fled">JRPGFled</entry>
    <entry key="Parried"></entry>
    <entry key="Dodged"></entry>
    <entry key="Jumped"></entry>
    <entry key="CounterAttack"></entry>
    <entry key="WeaknessRevealed"></entry>
    <entry key="Broken"></entry>
    <entry key="Recovered"></entry>
    <entry key="Shot"></entry>
    <entry key="Ultimate"></entry>
  </_arrEventSound>
</JRPGGameModeComponent>)" )
                         .isRead() );
    fixture.beginPlay();
    for ( int32 frame = 0; frame < 200 && fixture._pGameMode->isMatchEnded() == false; ++frame )
    {
        fixture._manager.update( GameSeconds{ kJRPGFrame } );
    }
    SW_EXPECT_EQUAL( MatchResult::Win, fixture._pGameMode->getMatchResult() );
    SW_EXPECT_EQUAL( 100, fixture._pGameMode->getLeaderAttack() );
    SW_EXPECT_TRUE( readTimedCount( *fixture._pGameMode ) > 0 );
    SW_EXPECT_FALSE( fixture._pGameMode->isAcceptingInput() );
    fixture._manager.endPlay();
}

/** @brief [JRPGGameModeTest] 합동기는 콤보 포인트가 모이면 쓸 수 있고, 참여 멤버의 라운드 행동을 대신해 한 번에 라운드를 돌린다 — 포인트가 모자라거나 합동기를 정하지 않은 판은 거절한다 */
SW_TEST_CASE( JRPGGameModeTest, ComboNeedsPointsAndReplacesTheParticipantsRound )
{
    const test::ScopedScratchDomain domain;
    JRPGGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain ) );
    fixture.setCombo( "duo" );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    fixture.walkEast( 8 );
    SW_REQUIRE_TRUE( fixture.attackWithAll() ); // 풀숲은 한 라운드에 끝난다
    fixture.walkEast( 6 );
    SW_REQUIRE_EQUAL( JRPGGamePhase::Battle, fixture._pGameMode->getPhase() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitCombo( 0 ) ); // 보스전은 포인트 0 에서 시작한다
    SW_EXPECT_EQUAL( 0, fixture._pGameMode->getCommandMember() );
    SW_REQUIRE_TRUE( fixture.attackWithAll() ); // 한 타에 1 포인트, 둘이 쳐 2 포인트
    SW_REQUIRE_EQUAL( JRPGGamePhase::Battle, fixture._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 2, test::ReflectedFieldRead::read<int32>( fixture._pGameMode->getBattle(), kComboPointsField ) );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitCombo( 0 ) ); // 30 + (80 + 60) / 2 — 남은 보스 HP(22..39)를 넘는다
    SW_EXPECT_EQUAL( MatchResult::Win, fixture._pGameMode->getMatchResult() );
    SW_EXPECT_EQUAL( 31, fixture._pGameMode->getGold() );
    fixture._manager.endPlay();
}

/** @brief [JRPGGameModeTest] 합동기를 정하지 않은 판은 합동기 명령을 받지 않는다 */
SW_TEST_CASE( JRPGGameModeTest, ComboIsRefusedWhenTheTrailNamesNone )
{
    const test::ScopedScratchDomain domain;
    JRPGGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    fixture.walkEast( 8 );
    SW_REQUIRE_EQUAL( JRPGGamePhase::Battle, fixture._pGameMode->getPhase() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitCombo( 0 ) );
    SW_EXPECT_EQUAL( 0, fixture._pGameMode->getCommandMember() );
    fixture._manager.endPlay();
}

/** @brief [JRPGGameModeTest] 카탈로그에 없는 합동기를 적은 판은 오류를 남기고 열리지 않는다 */
SW_TEST_CASE( JRPGGameModeTest, TrailWithAnUnknownComboDoesNotOpen )
{
    SW_EXPECT_LOG( "JRPG.UnknownCombo" );
    const test::ScopedScratchDomain domain;
    JRPGGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain ) );
    fixture.setCombo( "nope" );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_EXPECT_FALSE( fixture._pGameMode->isStarted() );
    fixture._manager.endPlay();
}

/** @brief [JRPGGameModeTest] 직업이 적은 비급은 멤버가 처음 들어올 때와 전직할 때 익히고, 비급의 첫 초식은 숙련 0 에서 연다 */
SW_TEST_CASE( JRPGGameModeTest, ClassManualIsLearnedAtJoinAndAtClassChange )
{
    const test::ScopedScratchDomain domain;
    JRPGGameModeFixture fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain, kJRPGFullSceneXML ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_REQUIRE_TRUE( fixture._pGameMode->isStarted() );
    const JRPGParty& party = fixture._pGameMode->getParty();
    SW_EXPECT_TRUE( party.isTechniqueUnlocked( 1, hashed_string( "glow" ) ) ); // lamp 의 비급
    SW_EXPECT_FALSE( party.isTechniqueUnlocked( 0, hashed_string( "glow" ) ) );
    SW_EXPECT_FALSE( party.isTechniqueUnlocked( 1, hashed_string( "page" ) ) );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitClassChange( 1 ) ); // 쉼터에서 sage 로
    SW_EXPECT_TRUE( party.isTechniqueUnlocked( 1, hashed_string( "page" ) ) );
    SW_EXPECT_TRUE( party.canUseSpell( 1, hashed_string( "page" ) ) );
    fixture._manager.endPlay();
}

/** @brief [JRPGGameModeTest] 던전은 하루 횟수를 쓰고 다 쓰면 열리지 않으며, 챕터는 주인공마다 따로 남고 보스는 다음 챕터가 정한다 */
SW_TEST_CASE( JRPGGameModeTest, DungeonEntriesRunOutAndChaptersStayPerHero )
{
    const test::ScopedScratchDomain domain;
    JRPGGameModeFixture             fixture;
    // 엄격 읽기는 읽는 글마다 필수 칸을 보므로, 던전 · 이야기 칸은 필수 소리 칸을 가진 판 XML 에 덧붙여 한 번에 읽는다.
    constexpr const utf8* kOpenTag  = "<JRPGGameModeComponent ";
    constexpr const utf8* kCloseTag = "</JRPGGameModeComponent>";
    const string_view     scene{ kJRPGSceneXML };
    const string_view     sceneBody = scene.substr( string_view( kOpenTag ).size(), scene.size() - string_view( kOpenTag ).size() - string_view( kCloseTag ).size() );
    StringBuilder<constant::buffer::kMax4096> dungeonScene;
    dungeonScene.appendFormat( "%#_dungeonPosition=\"0,0.5\" %#%#%#", kOpenTag, sceneBody, R"(  <_storyRules><_listCharacter>
    <StoryCharacterDef _id="guard"><_listChapter><item>guard_1</item></_listChapter></StoryCharacterDef>
    <StoryCharacterDef _id="lamp"><_listChapter><item>lamp_1</item></_listChapter></StoryCharacterDef>
  </_listCharacter></_storyRules>
  <_listChapter>
    <JRPGChapterDef _id="guard_1"><_listBoss><item>bramble</item></_listBoss></JRPGChapterDef>
    <JRPGChapterDef _id="lamp_1"><_listBoss><item>hollow</item></_listBoss></JRPGChapterDef>
  </_listChapter>
  <_listDungeon><item>bramble</item><item>bramble</item></_listDungeon>
  <_dungeonRules><_listAllowance><AllowanceDef _id="jrpg_dungeon" _limit="1" _period="Daily"/></_listAllowance></_dungeonRules>
)", kCloseTag );
    SW_REQUIRE_TRUE( fixture.initialize( domain, dungeonScene.c_str() ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_REQUIRE_TRUE( fixture._pGameMode->isStarted() );
    SW_EXPECT_EQUAL( 0, fixture._pGameMode->getStoryHeroIndex() );
    SW_EXPECT_EQUAL( 1, fixture._pGameMode->getDungeonEntries() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitDungeon() );
    SW_EXPECT_EQUAL( 0, fixture._pGameMode->getDungeonEntries() );
    SW_REQUIRE_TRUE( fixture.attackWithAll() );
    SW_REQUIRE_EQUAL( JRPGGamePhase::Explore, fixture._pGameMode->getPhase() ); // 던전 승리는 판을 끝내지 않는다
    SW_EXPECT_FALSE( fixture._pGameMode->submitDungeon() );
    SW_EXPECT_TRUE( fixture._pGameMode->submitNextHero() );
    SW_EXPECT_EQUAL( 1, fixture._pGameMode->getStoryHeroIndex() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitHero( hashed_string( "guard" ) ) );
    fixture.walkEast( 8 );
    SW_REQUIRE_TRUE( fixture.attackWithAll() ); // 길 위의 조우
    fixture.walkEast( 6 );
    SW_REQUIRE_EQUAL( JRPGGamePhase::Battle, fixture._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 1, JRPGGameModeComponentTestAccess::getEnemiesAlive( *fixture._pGameMode ) ); // guard 의 장 보스는 가시덤불 하나
    SW_REQUIRE_TRUE( fixture.attackWithAll() );
    SW_EXPECT_EQUAL( MatchResult::Win, fixture._pGameMode->getMatchResult() );
    SW_EXPECT_EQUAL( 1, fixture._pGameMode->getHeroChapters() );
    fixture._manager.endPlay();
}

/** @brief [JRPGGameModeTest] 필드 커맨드는 조종 주인공의 직업이 정하고 NPC 는 한 번만 받으며, 파티 대화는 쉼터에서 한 번씩 본다 */
SW_TEST_CASE( JRPGGameModeTest, FieldCommandFollowsTheHeroAndPartyChatPlaysOnce )
{
    const test::ScopedScratchDomain domain;
    JRPGGameModeFixture             fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain ) );
    SW_REQUIRE_TRUE( XMLSerializer::deserialize( fixture._pGameMode, *JRPGGameModeComponent::StaticType(), R"(<JRPGGameModeComponent _restPosition="0,0.5" _hurtSound="Sound" _encounterSound="Sound" _healSound="Sound"
 _levelUpSound="Sound" _equipSound="Sound" _learnedSound="Sound" _classChangeSound="Sound" _restSound="Sound" _wonSound="Sound" _lostSound="Sound">
  <_walkSettings _moveSpeed="4" _min="0,-1" _max="10,1" />
  <_arrEventSound>
    <entry key="Attack">Sound</entry><entry key="TimedHit">Sound</entry><entry key="Damage">Sound</entry><entry key="TimedBlock">Sound</entry><entry key="Defending">Sound</entry>
    <entry key="SpellCast">Sound</entry><entry key="Healed">Sound</entry><entry key="Revived">Sound</entry><entry key="NotEnoughMP">Sound</entry><entry key="NotEnoughInner">Sound</entry>
    <entry key="CannotUse">Sound</entry><entry key="CastStarted">Sound</entry><entry key="LockBroken">Sound</entry><entry key="CastCancelled">Sound</entry><entry key="CastReleased">Sound</entry>
    <entry key="ComboPoints">Sound</entry><entry key="ComboUsed">Sound</entry><entry key="ProficiencyGained">Sound</entry><entry key="Defeated">Sound</entry><entry key="FleeFailed">Sound</entry>
    <entry key="Fled">Sound</entry><entry key="Parried">Sound</entry><entry key="Dodged">Sound</entry><entry key="Jumped">Sound</entry><entry key="CounterAttack">Sound</entry>
    <entry key="WeaknessRevealed">Sound</entry><entry key="Broken">Sound</entry><entry key="Recovered">Sound</entry><entry key="Shot">Sound</entry><entry key="Ultimate">Sound</entry>
  </_arrEventSound>
  <_storyRules>
    <_listCharacter>
      <StoryCharacterDef _id="guard"><_listChapter><item>guard_1</item></_listChapter></StoryCharacterDef>
      <StoryCharacterDef _id="lamp"><_listChapter><item>lamp_1</item></_listChapter></StoryCharacterDef>
    </_listCharacter>
    <_listChat><PartyChatDef _id="oath"><_listMember><item>guard</item><item>lamp</item></_listMember></PartyChatDef></_listChat>
  </_storyRules>
  <_listChapter>
    <JRPGChapterDef _id="guard_1"><_listBoss><item>bramble</item></_listBoss></JRPGChapterDef>
    <JRPGChapterDef _id="lamp_1"><_listBoss><item>hollow</item></_listBoss></JRPGChapterDef>
  </_listChapter>
  <_listChatLine><JRPGChatLineDef _id="oath" _line="together"/></_listChatLine>
  <_listNPC>
    <JRPGFieldNPCDef _id="sentry" _position="0.5,0" _duelEnemy="bramble"/>
    <JRPGFieldNPCDef _id="keeper" _position="0,0.5" _gold="5" _line="take this"/>
  </_listNPC>
</JRPGGameModeComponent>)" )
                         .isRead() );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_REQUIRE_TRUE( fixture._pGameMode->isStarted() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitFieldCommand() ); // guard: 겨루기
    SW_REQUIRE_EQUAL( JRPGGamePhase::Battle, fixture._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 0, JRPGGameModeComponentTestAccess::getFieldDoneCount( *fixture._pGameMode ) ); // 이겨야 끝난다
    SW_REQUIRE_TRUE( fixture.attackWithAll() );
    SW_EXPECT_EQUAL( 1, JRPGGameModeComponentTestAccess::getFieldDoneCount( *fixture._pGameMode ) );
    SW_EXPECT_FALSE( fixture._pGameMode->submitFieldCommand() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitHero( hashed_string( "lamp" ) ) );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitFieldCommand() ); // lamp: 캐묻기
    SW_EXPECT_EQUAL( 13, fixture._pGameMode->getGold() );        // 시작 5 + 겨루기 3 + 보상 5
    SW_EXPECT_EQUAL( 2, JRPGGameModeComponentTestAccess::getFieldDoneCount( *fixture._pGameMode ) );
    SW_EXPECT_TRUE( fixture._pGameMode->getMessage() == "take this" );
    // 결함: 등지기의 돈은 계정에 한 번뿐인데 판의 돈에 섞여, 지거나 저장 전에 끝나면 사라졌다. 번 돈(겨루기 3)과 따로 합으로 낸다.
    vector<MinigameResultValue> listValue;
    fixture._pGameMode->collectExtraResult( listValue );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listValue.size() );
    SW_EXPECT_TRUE( listValue[0]._claimKey.empty() );
    SW_EXPECT_EQUAL( int64{ 3 }, listValue[0]._amount );
    SW_EXPECT_FALSE( listValue[1]._claimKey.empty() );
    SW_EXPECT_EQUAL( int64{ 5 }, listValue[1]._amount );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitPartyChat() );
    SW_EXPECT_TRUE( fixture._pGameMode->getMessage() == "together" );
    SW_EXPECT_FALSE( fixture._pGameMode->submitPartyChat() );
    fixture._manager.endPlay();
}

/** @brief [JRPGGameModeTest] 세계 지도: 마을은 조우가 없고, 지도는 문 앞에서만 열리며, 고른 장소의 도착 자리로 간다 — 닫힌 지도 · 모르는 장소 · 지금 있는 장소는 거절한다. 굴에서는 걸은 거리로 조우하고 끝의 보스를 이기면 승리다 */
SW_TEST_CASE( JRPGGameModeTest, WorldMapTravelsBetweenPlacesAndTheCaveMeetsByDistance )
{
    const test::ScopedScratchDomain domain;
    JRPGGameModeFixture             fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain ) );
    fixture.setPlaces();
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_REQUIRE_TRUE( fixture._pGameMode->isStarted() );
    SW_EXPECT_EQUAL( 0, fixture._pGameMode->getPlaceIndex() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitWorldMap() );                        // 문(6, 0) 밖이다
    SW_EXPECT_FALSE( fixture._pGameMode->submitTravel( hashed_string( "cave" ) ) ); // 지도가 닫혀 있다
    fixture.walkEast( 12 );                                                         // 6 m — 판의 지역(trail)이면 넷째 걸음에 조우했다
    SW_REQUIRE_EQUAL( JRPGGamePhase::Explore, fixture._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 6.0f, fixture._pGameMode->getPlayerX() );

    SW_REQUIRE_TRUE( fixture._pGameMode->submitWorldMap() );
    SW_EXPECT_EQUAL( JRPGGamePhase::WorldMap, fixture._pGameMode->getPhase() );
    fixture.walkEast( 2 ); // 지도가 열린 동안은 걷지 않는다
    SW_EXPECT_EQUAL( 6.0f, fixture._pGameMode->getPlayerX() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitTravel( hashed_string( "town" ) ) );
    SW_EXPECT_FALSE( fixture._pGameMode->submitTravel( hashed_string( "nope" ) ) );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitWorldMap() ); // 고르지 않고 닫는다
    SW_EXPECT_EQUAL( JRPGGamePhase::Explore, fixture._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 0, fixture._pGameMode->getPlaceIndex() );

    SW_REQUIRE_TRUE( fixture._pGameMode->submitWorldMap() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitTravel( hashed_string( "cave" ) ) );
    SW_EXPECT_EQUAL( JRPGGamePhase::Explore, fixture._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 1, fixture._pGameMode->getPlaceIndex() );
    SW_EXPECT_EQUAL( 100.0f, fixture._pGameMode->getPlayerX() );
    SW_EXPECT_EQUAL( 1, test::ReflectedFieldRead::read<int32>( *fixture._pGameMode, kTravelCountField ) );

    fixture.walkEast( 6 ); // 3 m — 조우 거리(네 걸음) 안쪽
    SW_EXPECT_EQUAL( JRPGGamePhase::Explore, fixture._pGameMode->getPhase() );
    fixture.walkEast( 2 );
    SW_REQUIRE_EQUAL( JRPGGamePhase::Battle, fixture._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 104.0f, fixture._pGameMode->getPlayerX() );
    SW_EXPECT_EQUAL( 1, JRPGGameModeComponentTestAccess::getEnemiesAlive( *fixture._pGameMode ) );
    SW_REQUIRE_TRUE( fixture.attackWithAll() );
    SW_REQUIRE_EQUAL( JRPGGamePhase::Explore, fixture._pGameMode->getPhase() );
    fixture.walkEast( 6 ); // 107 m — 다음 조우(108 m)보다 먼저 목표(108, 0)의 반지름에 든다
    SW_REQUIRE_EQUAL( JRPGGamePhase::Battle, fixture._pGameMode->getPhase() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitFlee() ); // 보스전
    SW_REQUIRE_TRUE( fixture.attackWithAll() );
    SW_REQUIRE_TRUE( fixture.attackWithAll() );
    SW_EXPECT_EQUAL( MatchResult::Win, fixture._pGameMode->getMatchResult() );
    SW_EXPECT_EQUAL( 28, fixture._pGameMode->getGold() ); // 시작 5 + 굴의 적 3 + 보스 20
    fixture._manager.endPlay();
}

/** @brief [JRPGGameModeTest] 굴에서 저장한 상태를 마을에서 연 새 디렉터에 복원하면 장소 · 자리 · 조우 거리가 이어진다 */
SW_TEST_CASE( JRPGGameModeTest, PlaceAndEncounterDistanceSurviveARoundTrip )
{
    const test::ScopedScratchDomain domain;
    JRPGGameModeFixture             source;
    SW_REQUIRE_TRUE( source.initialize( domain ) );
    source.setPlaces();
    game::ScopedGameScope scopedScope( source._scope );
    source.beginPlay();
    source.walkEast( 12 );
    SW_REQUIRE_TRUE( source._pGameMode->submitWorldMap() );
    SW_REQUIRE_TRUE( source._pGameMode->submitTravel( hashed_string( "cave" ) ) );
    source.walkEast( 6 ); // 103 m — 조우까지 한 걸음
    Archive state;
    source._pGameMode->writeState( state );

    JRPGGameModeFixture restored;
    SW_REQUIRE_TRUE( restored.initialize( domain ) );
    restored.setPlaces();
    restored.beginPlay();
    SW_EXPECT_EQUAL( 0, restored._pGameMode->getPlaceIndex() );
    sw::ComponentStateCodec::restoreComponent( *restored._pGameMode, vector<uint8>( state.getData(), state.getData() + state.getSize() ) );
    SW_REQUIRE_EQUAL( 1, restored._pGameMode->getPlaceIndex() );
    SW_EXPECT_EQUAL( 103.0f, restored._pGameMode->getPlayerX() );
    restored.walkEast( 2 );
    SW_EXPECT_EQUAL( JRPGGamePhase::Battle, restored._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 104.0f, restored._pGameMode->getPlayerX() );
    restored._manager.endPlay();
    source._manager.endPlay();
}

/** @brief [JRPGGameModeTest] 문이 걷는 네모 밖인 장소를 적은 판은 오류를 남기고 열리지 않는다 */
SW_TEST_CASE( JRPGGameModeTest, PlaceWithAGateOutsideItsBoxDoesNotOpen )
{
    SW_EXPECT_LOG( "JRPG.PlaceInvalid" );
    const test::ScopedScratchDomain domain;
    JRPGGameModeFixture             fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain ) );
    fixture.setPlaces( float2{ 50.0f, 0.0f } );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture._manager.beginPlay();
    SW_EXPECT_FALSE( fixture._pGameMode->isStarted() );
    fixture._manager.endPlay();
}

/** @brief [JRPGGameModeTest] 자동 플레이는 마을의 문으로 걸어 세계 지도에서 목표가 든 굴을 고르고 굴 끝의 보스를 이긴다 */
SW_TEST_CASE( JRPGGameModeTest, AutoPlayTravelsToThePlaceOfTheGoalAndWins )
{
    const test::ScopedScratchDomain domain;
    JRPGGameModeFixture             fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain ) );
    fixture.setPlaces();
    test::ReflectedFieldRead::write( *fixture._pGameMode, kAutoPlayField, true );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    for ( int32 frame = 0; frame < 200 && fixture._pGameMode->isMatchEnded() == false; ++frame )
    {
        fixture._manager.update( GameSeconds{ kJRPGFrame } );
    }
    SW_EXPECT_EQUAL( MatchResult::Win, fixture._pGameMode->getMatchResult() );
    SW_EXPECT_EQUAL( 1, fixture._pGameMode->getPlaceIndex() );
    SW_EXPECT_EQUAL( 1, test::ReflectedFieldRead::read<int32>( *fixture._pGameMode, kTravelCountField ) );
    fixture._manager.endPlay();
}

SW_TEST_FILE_END()
