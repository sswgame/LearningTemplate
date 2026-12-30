// MonsterHuntGameModeTest — 몬스터 사냥 디렉터: 명령은 판이 열린 동안만 받고, 씬 데이터가 비었으면 판을 열지 않으며, 흥정 → 단서 → 사냥(표식 · 오일 · 공격) → 승리와 상태 왕복(nogpu).
#include "pch.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처가 엔진 서비스(`AssetPaths`)를 직접 쓴다

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/XMLSerializer.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/Component/MonsterHuntGameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStatsSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Kits/Genre/RPG/MonsterHuntRPG/MonsterHuntMutagensTestAccess.h"
#include "Unit/Game/Framework/Runtime/Base/GameMode/RecordingSoundPlayer.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"

SW_TEST_FILE_BEGIN( TestMonsterHuntGameMode )

using namespace sw;

namespace
{
    /** @struct MonsterHuntGameModeComponentTestAccess @brief `MonsterHuntGameModeComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MonsterHuntGameModeComponentTestAccess
    {
        static constexpr const utf8* kGetKnowledge = "getKnowledge";
        static constexpr const utf8* kGetMutagens = "getMutagens";

        static int32                      getKnowledge( const MonsterHuntGameModeComponent& self ) { return test::ReflectedMethod<int32()>::call( self, kGetKnowledge ); }
        static const MonsterHuntMutagens& getMutagens( const MonsterHuntGameModeComponent& self ) { return test::ReflectedMethod<const MonsterHuntMutagens&()>::call( self, kGetMutagens ); }

        static constexpr const utf8* kRunField = "_run";
        static constexpr const utf8* kEnrageField = "_enrage";
        static constexpr const utf8* kLearnedSkillField = "_listLearnedSkill";
        static constexpr const utf8* kMonsterStatusValueField = "_monsterStatus";
        static constexpr const utf8* kProgressField = "_progress";
        static constexpr const utf8* kRefreshSignIntensity = "refreshSignIntensity";
        static constexpr const utf8* kAdvanceFatigueDay = "advanceFatigueDay";

        static optional<int32> findEquippedSkillCount( const MonsterHuntGameModeComponent& self )
        {
            if ( test::ReflectedFieldRead::readReference<optional<MonsterHuntGameModeComponent::State>>( self, kRunField ).has_value() == false )
                return nullopt;
            vector<hashed_string> listEquipped;
            test::ReflectedMethod<const MonsterHuntMutagens &()>::call( self, kGetMutagens ).collectEquippedSkills( listEquipped );
            return static_cast<int32>( listEquipped.size() );
        }
        static int32 getEnraged( const MonsterHuntGameModeComponent& self ) { return test::ReflectedFieldRead::readReference<AwakeningGauge>( self, kEnrageField ).isActive() ? 1 : 0; }
        static int32 getLearnedSkillCount( const MonsterHuntGameModeComponent& self ) { return static_cast<int32>( test::ReflectedFieldRead::readReference<vector<hashed_string>>( self, kLearnedSkillField ).size() ); }
        static int32 getStatusActive( const MonsterHuntGameModeComponent& self ) { return test::ReflectedFieldRead::read<hashed_string>( self, kMonsterStatusValueField ).empty() ? 0 : 1; }
        static void resetProgress( MonsterHuntGameModeComponent& self )
        {
            if ( self.isStarted() == false )
                return;
            test::ReflectedFieldRead::edit<MonsterHuntProgress>( self, kProgressField ) = MonsterHuntProgress{};
            test::ReflectedMethod<void()>::call( self, kAdvanceFatigueDay );
            test::ReflectedMethod<void()>::call( self, kRefreshSignIntensity );
            PlayerStatsSubsystem::resetProgress( self, test::ReflectedFieldRead::edit<MonsterHuntProgress>( self, kProgressField ) );
        }
    };

    // 괴물 HP 90: 표식 15 → 75, 오일 공격 20 × 1.5 = 30 두 번 → 15, 세 번째에 쓰러진다. 괴물은 제자리(속도 0)에서 2 초마다 친다.
    constexpr const utf8* kHuntCatalogBody = R"(
  <Alchemy maxToxicity="100" toxicityDecay="0" alcohol="spirit"/>
  <Combat stamina="100" regen="0" delay="1" fast="0" strong="10" dodge="5" roll="10" adrenalineMax="3" adrenalinePerHit="0.1" adrenalineLoss="1" adrenalineBonus="0.1"/>
  <Monster id="howler" category="Beast" elements="Beast" maxKnowledge="3" readLevel="3" killsPerLevel="1" killCap="2" investigateLevel="1"><Weakness type="Oil" id="beast_oil" knowledge="1"/></Monster>
  <Sign id="gust" element="Gust" cost="30" power="15" altSkill="twin" altCost="40" altPowerScale="2"/>
  <SlotGroup level="1" slots="2"/>
  <SlotGroup level="5" slots="1"/>
  <SkillColor skill="twin" color="Blue"/>
  <Mutagen id="gland" color="Blue" stat="signIntensity" value="20" matchValue="10"/>
  <Contract id="ferry" reward="100" limit="1.5" angerMax="1" angerScale="1" angerPerRound="0.1">
    <Step id="tracks"><Clue id="net" position="1,0,0" radius="2" order="0"/></Step>
    <Step id="lair"><Clue id="bones" position="1,0,0" radius="2" order="0"/></Step>
  </Contract>
  <Contract id="sworn" quest="oath" reward="100"><Step id="tracks"><Clue id="net" position="1,0,0" radius="2" order="0"/></Step></Contract>
  <Contract id="weary" fatigue="60" jobLevels="2" reward="100"><Step id="tracks"><Clue id="net" position="1,0,0" radius="2" order="0"/></Step></Contract>
  <Job id="adept" stat="signIntensity" value="7"/>
  <Job id="tracker" stat="attackPower" value="50"/>
  <Job id="duelist" stat="attackPower" value="4"><Require job="tracker" level="3"/></Job>
)";

    constexpr const utf8* kHuntChartBody = R"(<Element id="Beast"/><Element id="BeastOil"/><Element id="Gust"/><Rule attack="BeastOil" defend="Beast" multiplier="1.5"/>)";

    /** @brief 루트 @p root 로 감싼 본문 뒤에 시험용 줄 @p extra 를 붙여 @p outValue 에 짓습니다(상태이상 시험만 카탈로그 · 상성표에 줄을 더한다). */
    void makeHuntText( StringBuilder<constant::buffer::kMax4096>& outValue, string_view root, const utf8* pBody, string_view extra )
    {
        outValue.appendFormat( "<%#>%#%#</%#>", root, pBody, extra, root );
    }

    constexpr const utf8* kHuntRecipeXML = R"(<RecipeCatalog><Recipe id="beast_oil"><In item="fat" count="1"/><Out item="beast_oil"/></Recipe></RecipeCatalog>)";

    constexpr const utf8* kHuntItemXML = R"(<ItemCatalog>
  <Item id="beast_oil"><MonsterHuntAlchemy type="Oil" element="BeastOil" hits="6" charges="1"/></Item>
  <Item id="tonic"><MonsterHuntAlchemy type="Potion" toxicity="20" duration="10" charges="1"/></Item>
</ItemCatalog>)";

    constexpr const utf8* kHuntSkillTreeXML = R"(<SkillTreeCatalog><Tree id="hunter">
  <Skill id="twin"/>
  <Skill id="edge"><Require skillID="twin"/><Stats attackPower="50"/></Skill>
</Tree></SkillTreeCatalog>)";

    /** @brief 디렉터의 필수 소리 칸입니다(`marsh.scene.xml` 과 같은 값). 엄격 읽기는 읽는 글마다 필수 칸을 보므로 디렉터 XML 은 모두 `readDirector` 로 읽는다. */
    constexpr const utf8* kHuntSoundAttributes       = R"(_contractSound="MonsterHuntContract" _knowledgeSound="MonsterHuntKnowledge" _learnSound="MonsterHuntLearn"
        _questSound="MonsterHuntQuest" _mutagenSound="MonsterHuntMutagen" _monsterSound="MonsterHuntMonster" _hitSound="MonsterHuntHit" _hurtSound="MonsterHuntHurt" _dodgeSound="MonsterHuntDodge"
        _potionSound="MonsterHuntPotion" _brewSound="MonsterHuntBrew" _wonSound="MonsterHuntWon" _lostSound="MonsterHuntLost")";
    constexpr const utf8* kHuntInvestigationSoundXML = R"(<_arrInvestigationSound>
        <entry key="ClueFound">MonsterHuntClue</entry><entry key="StepCompleted">MonsterHuntStep</entry><entry key="Solved">MonsterHuntSolved</entry>
        </_arrInvestigationSound>)";

    /** @brief 필수 걷기 칸입니다(`marsh.scene.xml` 과 같은 값). */
    constexpr const utf8* kHuntWalkXML = R"(<_walkSettings _moveSpeed="4" _min="-2,-4" _max="20,4" />)";

    /** @brief 필수 칸에 @p attributes · @p children 을 더한 디렉터 원소를 @p pGameMode 에 엄격하게 읽습니다. 앞서 읽은 칸 위에 덧읽는다. */
    [[nodiscard]] bool readDirector( MonsterHuntGameModeComponent* pGameMode, string_view attributes, string_view children = {} )
    {
        StringBuilder<constant::buffer::kMax4096> text;
        text.appendFormat( "<MonsterHuntGameModeComponent %# %#>%#%#%#</MonsterHuntGameModeComponent>", kHuntSoundAttributes, attributes, kHuntWalkXML, kHuntInvestigationSoundXML, children );
        return pGameMode != nullptr && XMLSerializer::deserialize( pGameMode, *MonsterHuntGameModeComponent::StaticType(), text.view() ).isRead();
    }

    constexpr float32 kHuntFrame = 0.125f;

    /** @brief 카탈로그를 건 게임 범위와 씬 데이터를 읽은 디렉터입니다. 상성표는 임시 도메인의 파일이다. 테스트 본문이 범위를 `ScopedGameScope` 로 겁니다. */
    struct MonsterHuntGameModeFixture
    {
        MonsterHuntCatalog            _catalog;
        RecipeCatalog                 _recipes;
        ItemCatalog                   _items;
        RecordingSoundPlayer          _soundPlayer{};
        SubsystemCollection           _scope;
        GameObjectManager             _manager;
        MonsterHuntGameModeComponent* _pGameMode{ nullptr };

        /** @param extraCatalog 카탈로그 끝에 덧붙는 줄(예: `<Status .../>`) @param extraChart 상성표 끝에 덧붙는 줄(예: `<Status element=... />`) */
        [[nodiscard]] bool initialize( const test::ScopedScratchDomain& domain, string_view extraCatalog = {}, string_view extraChart = {} )
        {
            (void)domain.makeDiskFolder( "marsh" ); // 폴더만 만든다
            StringBuilder<constant::buffer::kMax4096> chartText;
            StringBuilder<constant::buffer::kMax4096> catalogText;
            makeHuntText( chartText, "ElementChart", kHuntChartBody, extraChart );
            makeHuntText( catalogText, "MonsterHuntCatalog", kHuntCatalogBody, extraCatalog );
            if ( FileUtil::writeFile( domain.makeDiskPath( "marsh/oils.elementchart.xml" ), chartText.view() ).has_value() == false )
                return false;
            const bool bCatalogsLoaded = _recipes.loadFromDetachedText( kHuntRecipeXML, "MonsterHuntGameModeTest" ) && _items.loadFromDetachedText( kHuntItemXML, "MonsterHuntGameModeTest" ) &&
                                         FileUtil::writeFile( domain.makeDiskPath( "marsh/hunter.skilltrees.xml" ), kHuntSkillTreeXML ).has_value();
            const bool bCatalogsBound  = bCatalogsLoaded && _scope.registerBorrowed<ISoundPlayer>( &_soundPlayer ) && _scope.registerBorrowed<const RecipeCatalog>( &_recipes ) && _scope.registerBorrowed<const ItemCatalog>( &_items );
            if ( bCatalogsBound == false )
                return false;
            if ( _catalog.loadFromDetachedText( catalogText.view(), "MonsterHuntGameModeTest" ) == false || _scope.registerBorrowed<const MonsterHuntCatalog>( &_catalog ) == false )
                return false;
            StringBuilder<constant::buffer::kMax2048> attributes;
            attributes.appendFormat( "_progressFile=\"monster_hunt_test.progress\" _contract=\"ferry\" _monster=\"howler\" _askStep=\"30\" _elementChart=\"%#\" _oil=\"beast_oil\" _potion=\"tonic\" _sign=\"gust\" "
                                     "_startPosition=\"0,0\" _spawnPosition=\"1,0\" _playerMaxHP=\"40\" _fastDamage=\"20\" _attackReach=\"2\" _signReach=\"5\" _attackCooldownDuration=\"0.25\" "
                                     "_dodgeDuration=\"0.5\" _monsterMaxHP=\"90\" _monsterDamage=\"15\" _monsterReach=\"1.5\" _monsterSpeed=\"0\" _monsterAttackInterval=\"2\" "
                                     "_skillTreeCatalog=\"%#\" _skillTree=\"hunter\" _skillPoints=\"2\" _attackStat=\"attackPower\" _brewRecipe=\"beast_oil\"",
                                     test::ScopedScratchDomain::makeID( "marsh/oils.elementchart.xml" ).str(), test::ScopedScratchDomain::makeID( "marsh/hunter.skilltrees.xml" ).str() );
            _pGameMode = _manager.createGameObject( hashed_string( "Director" ) )->addComponent<MonsterHuntGameModeComponent>();
            return readDirector( _pGameMode, attributes.view(), "<_listBrewItem><item>fat</item></_listBrewItem><_listMutagen><item>gland</item></_listMutagen>" );
        }

        /** @brief 판을 열고 빈 프레임 하나를 돌립니다(첫 프레임은 틱 그룹을 옮기는 일이 든다). */
        void beginPlay()
        {
            _manager.beginPlay();
            _manager.update( GameSeconds{ kHuntFrame } );
        }

        void update( int32 frameCount )
        {
            for ( int32 frame = 0; frame < frameCount; ++frame )
            {
                _manager.update( GameSeconds{ kHuntFrame } );
            }
        }

        /** @brief 보상을 올려 흥정을 끝내고 두 단계의 단서를 찾아 사냥을 엽니다. */
        [[nodiscard]] bool beginHunt() const { return _pGameMode->submitRaise() && _pGameMode->submitInvestigate() && _pGameMode->submitInvestigate(); }
    };
} // namespace

/** @brief [MonsterHuntGameModeTest] 판이 열리기 전의 명령은 모두 거절한다 — 클라이언트가 먼저 돌아도 판을 바꾸지 않는다 */
SW_TEST_CASE( MonsterHuntGameModeTest, CommandsBeforeTheContractOpensAreRefused )
{
    GameObjectManager             manager;
    MonsterHuntGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<MonsterHuntGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_EXPECT_FALSE( pGameMode->submitRaise() );
    SW_EXPECT_FALSE( pGameMode->submitAccept() );
    SW_EXPECT_FALSE( pGameMode->submitMove( float2{ 1.0f, 0.0f } ) );
    SW_EXPECT_FALSE( pGameMode->submitInvestigate() );
    SW_EXPECT_FALSE( pGameMode->submitAttack( false ) );
    SW_EXPECT_FALSE( pGameMode->submitDodge() );
    SW_EXPECT_FALSE( pGameMode->submitSign( false ) );
    SW_EXPECT_FALSE( pGameMode->submitOil() );
    SW_EXPECT_FALSE( pGameMode->submitPotion() );
    SW_EXPECT_FALSE( pGameMode->submitBrew() );
    SW_EXPECT_FALSE( pGameMode->submitBomb() );
    SW_EXPECT_FALSE( pGameMode->submitReadBook() );
    SW_EXPECT_FALSE( pGameMode->submitAdrenaline() );
    SW_EXPECT_FALSE( pGameMode->submitRoll() );
    SW_EXPECT_FALSE( pGameMode->submitLevelUp() );
    SW_EXPECT_FALSE( pGameMode->submitUnequip() );
    SW_EXPECT_FALSE( pGameMode->submitLearnSkill() );
    SW_EXPECT_FALSE( pGameMode->submitMutagen() );
}

/** @brief [MonsterHuntGameModeTest] 씬이 상성표를 적지 않았으면 오류를 남기고 판을 열지 않는다 — C++ 기본값으로 열지 않는다 */
SW_TEST_CASE( MonsterHuntGameModeTest, ContractWithoutElementChartDoesNotOpen )
{
    SW_EXPECT_LOG( "GameMode.RequiredAssetMissing" );
    MonsterHuntCatalog                        catalog;
    RecipeCatalog                             recipes;
    ItemCatalog                               items;
    SubsystemCollection                       scope;
    StringBuilder<constant::buffer::kMax4096> catalogText;
    makeHuntText( catalogText, "MonsterHuntCatalog", kHuntCatalogBody, {} );
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( catalogText.view(), "MonsterHuntGameModeTest" ) );
    SW_REQUIRE_TRUE( scope.registerBorrowed<const MonsterHuntCatalog>( &catalog ) && scope.registerBorrowed<const RecipeCatalog>( &recipes ) && scope.registerBorrowed<const ItemCatalog>( &items ) );
    game::ScopedGameScope         scopedScope( scope );
    GameObjectManager             manager;
    MonsterHuntGameModeComponent* pGameMode = manager.createGameObject( hashed_string( "Director" ) )->addComponent<MonsterHuntGameModeComponent>();
    SW_REQUIRE_NOT_NULL( pGameMode );
    SW_REQUIRE_TRUE( readDirector( pGameMode, {} ) ); // 상성표 하나만 빠지게 한다
    manager.beginPlay();
    SW_EXPECT_FALSE( pGameMode->isStarted() );
    manager.endPlay();
}

/** @brief [MonsterHuntGameModeTest] 퀘스트를 적은 계약인데 씬이 퀘스트 카탈로그를 주지 않았으면 오류를 남기고 판을 열지 않는다 — 퀘스트 없이 대신 돌지 않는다 */
SW_TEST_CASE( MonsterHuntGameModeTest, ContractQuestWithoutQuestCatalogDoesNotOpen )
{
    SW_EXPECT_LOG( "GameMode.RequiredAssetMissing" );
    const test::ScopedScratchDomain domain;
    MonsterHuntGameModeFixture      fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    SW_REQUIRE_TRUE( readDirector( fixture._pGameMode, R"(_contract="sworn")" ) );
    fixture._manager.beginPlay();
    SW_EXPECT_FALSE( fixture._pGameMode->isStarted() );
    fixture._manager.endPlay();
}

/** @brief [MonsterHuntGameModeTest] 흥정으로 올린 보상, 단서가 올린 지식, 표식 · 오일 공격으로 쓰러뜨린 괴물이 승리로 이어진다 */
SW_TEST_CASE( MonsterHuntGameModeTest, HaggleInvestigateAndHuntToVictory )
{
    const test::ScopedScratchDomain domain;
    MonsterHuntGameModeFixture      fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_REQUIRE_TRUE( fixture._pGameMode->isStarted() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitInvestigate() ); // 흥정이 먼저다
    SW_EXPECT_EQUAL( 100, fixture._pGameMode->getReward() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitRaise() );
    SW_EXPECT_EQUAL( 130, fixture._pGameMode->getReward() );
    SW_REQUIRE_EQUAL( MonsterHuntPhase::Investigate, fixture._pGameMode->getPhase() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitInvestigate() );
    SW_EXPECT_FALSE( fixture._pGameMode->isWeaknessKnown() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitInvestigate() );
    SW_REQUIRE_EQUAL( MonsterHuntPhase::Hunt, fixture._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 2, fixture._pGameMode->getFoundClueCount() );
    SW_EXPECT_EQUAL( 1, MonsterHuntGameModeComponentTestAccess::getKnowledge( *fixture._pGameMode ) );
    SW_EXPECT_TRUE( fixture._pGameMode->isWeaknessKnown() );

    SW_REQUIRE_TRUE( fixture._pGameMode->submitSign( false ) );
    SW_EXPECT_EQUAL( 75, fixture._pGameMode->getMonsterHP() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitOil() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitOil() ); // 한 번뿐이다
    SW_REQUIRE_TRUE( fixture._pGameMode->submitAttack( false ) );
    SW_EXPECT_EQUAL( 45, fixture._pGameMode->getMonsterHP() );
    SW_EXPECT_EQUAL( 5, fixture._pGameMode->getOilHits() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitAttack( false ) ); // 쿨다운
    fixture.update( 2 );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitAttack( false ) );
    fixture.update( 2 );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitAttack( false ) );
    SW_EXPECT_EQUAL( MatchResult::Win, fixture._pGameMode->getMatchResult() );
    SW_EXPECT_EQUAL( 0, fixture._pGameMode->getMonsterHP() );
    SW_EXPECT_EQUAL( 40, fixture._pGameMode->getPlayerHP() ); // 괴물의 첫 공격(2 초) 전이다
    SW_EXPECT_EQUAL( 2, fixture._soundPlayer.countPosted( "MonsterHuntClue" ) );
    SW_EXPECT_EQUAL( 2, fixture._soundPlayer.countPosted( "MonsterHuntStep" ) );
    SW_EXPECT_EQUAL( 1, fixture._soundPlayer.countPosted( "MonsterHuntSolved" ) );
    SW_EXPECT_TRUE( fixture._soundPlayer.countPosted( "MonsterHuntKnowledge" ) >= 1 );
    fixture._manager.endPlay();
}

/** @brief [MonsterHuntGameModeTest] 의뢰를 받으면 일일 피로도를 쓰고, 모자라면 다음 의뢰를 받지 않는다 */
SW_TEST_CASE( MonsterHuntGameModeTest, ContractSpendsDailyFatigueAndRefusesWhenTooTired )
{
    const test::ScopedScratchDomain domain;
    MonsterHuntGameModeFixture      fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    SW_REQUIRE_TRUE( readDirector( fixture._pGameMode, R"(_contract="weary")",
                                   R"(<_fatigueRules><_listAllowance><AllowanceDef _id="hunt_fatigue" _limit="100" _period="Daily"/></_listAllowance></_fatigueRules>)" ) );
    fixture.beginPlay();
    SW_REQUIRE_TRUE( fixture._pGameMode->isStarted() );
    SW_EXPECT_EQUAL( 100, fixture._pGameMode->getFatigueLeft() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitAccept() );
    SW_EXPECT_EQUAL( 40, fixture._pGameMode->getFatigueLeft() );
    fixture._manager.endPlay();

    fixture.beginPlay(); // 같은 날의 다음 판 — 쓴 피로도는 남는다
    SW_REQUIRE_TRUE( fixture._pGameMode->isStarted() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitAccept() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitRaise() );
    SW_EXPECT_EQUAL( MonsterHuntPhase::Haggle, fixture._pGameMode->getPhase() );
    MonsterHuntGameModeComponentTestAccess::resetProgress( *fixture._pGameMode );
    SW_EXPECT_TRUE( fixture._pGameMode->submitAccept() );
    fixture._manager.endPlay();
}

/** @brief [MonsterHuntGameModeTest] 직업은 선행 레벨이 차야 고르고, 지금 직업의 능력치만 더하며, 의뢰를 완수하면 그 직업이 오른다 */
SW_TEST_CASE( MonsterHuntGameModeTest, HunterJobAddsItsStatAndLevelsOnCompletion )
{
    const test::ScopedScratchDomain domain;
    MonsterHuntGameModeFixture      fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_REQUIRE_TRUE( fixture._pGameMode->isStarted() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitJob( "duelist" ) ); // 추적자 3 레벨이 먼저다
    SW_REQUIRE_TRUE( fixture._pGameMode->submitJob( "adept" ) );
    SW_EXPECT_EQUAL( 7, fixture._pGameMode->getSignIntensity() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitJob( "tracker" ) );
    SW_EXPECT_EQUAL( 0, fixture._pGameMode->getSignIntensity() ); // 바꾼 직업의 것만 받는다
    SW_REQUIRE_TRUE( fixture.beginHunt() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitJob( "adept" ) ); // 사냥 중에는 바꾸지 않는다
    SW_REQUIRE_TRUE( fixture._pGameMode->submitOil() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitAttack( false ) ); // 20 × (1 + 0.5) × 1.5 = 45
    SW_EXPECT_EQUAL( 45, fixture._pGameMode->getMonsterHP() );
    fixture.update( 2 );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitAttack( false ) );
    SW_REQUIRE_EQUAL( MatchResult::Win, fixture._pGameMode->getMatchResult() );
    SW_EXPECT_EQUAL( 2, fixture._pGameMode->getJobLevel() );
    fixture._manager.endPlay();
}

/** @brief [MonsterHuntGameModeTest] 괴물은 간격마다 치고, 회피 중에는 맞지 않으며, 체력이 다하면 패배다 */
SW_TEST_CASE( MonsterHuntGameModeTest, MonsterStrikesUntilTheHunterFallsUnlessDodging )
{
    const test::ScopedScratchDomain domain;
    MonsterHuntGameModeFixture      fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_REQUIRE_TRUE( fixture.beginHunt() );
    fixture.update( 15 );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitDodge() );
    fixture.update( 1 ); // 2 초 — 회피 중이라 빗나간다
    SW_EXPECT_EQUAL( 40, fixture._pGameMode->getPlayerHP() );
    fixture.update( 16 );
    SW_EXPECT_EQUAL( 25, fixture._pGameMode->getPlayerHP() );
    fixture.update( 16 );
    SW_EXPECT_EQUAL( 10, fixture._pGameMode->getPlayerHP() );
    fixture.update( 16 );
    SW_EXPECT_EQUAL( MatchResult::Lose, fixture._pGameMode->getMatchResult() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitAttack( false ) );
    fixture._manager.endPlay();
}

/** @brief [MonsterHuntGameModeTest] 피해가 문턱까지 쌓인 괴물은 분노해 더 세게 친다 */
SW_TEST_CASE( MonsterHuntGameModeTest, DamagedMonsterFliesIntoARageAndHitsHarder )
{
    const test::ScopedScratchDomain domain;
    MonsterHuntGameModeFixture      fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    SW_REQUIRE_TRUE( readDirector( fixture._pGameMode, {}, R"(<_enrageRules _capacity="15" _gainPerDamageTaken="1" _duration="3" _damageScale="2"/>)" ) );
    fixture.beginPlay();
    SW_REQUIRE_TRUE( fixture.beginHunt() );
    SW_EXPECT_EQUAL( 0, MonsterHuntGameModeComponentTestAccess::getEnraged( *fixture._pGameMode ) );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitSign( false ) ); // 15
    SW_EXPECT_EQUAL( 1, MonsterHuntGameModeComponentTestAccess::getEnraged( *fixture._pGameMode ) );
    fixture.update( 16 ); // 첫 공격(2 초)은 분노 중(3 초)이다
    SW_EXPECT_EQUAL( 10, fixture._pGameMode->getPlayerHP() );
    fixture.update( 10 );
    SW_EXPECT_EQUAL( 0, MonsterHuntGameModeComponentTestAccess::getEnraged( *fixture._pGameMode ) );
    fixture._manager.endPlay();
}

/** @brief [MonsterHuntGameModeTest] 반쯤 찬 분노 게이지와 분노 중인 상태가 저장을 거쳐 이어진다 */
SW_TEST_CASE( MonsterHuntGameModeTest, RageGaugeSurvivesARoundTrip )
{
    constexpr const utf8*           kRules = R"(<_enrageRules _capacity="30" _gainPerDamageTaken="1" _duration="3" _damageScale="2"/>)";
    const test::ScopedScratchDomain domain;
    MonsterHuntGameModeFixture      source;
    SW_REQUIRE_TRUE( source.initialize( domain ) );
    game::ScopedGameScope scopedScope( source._scope );
    SW_REQUIRE_TRUE( readDirector( source._pGameMode, {}, kRules ) );
    source.beginPlay();
    SW_REQUIRE_TRUE( source.beginHunt() );
    SW_REQUIRE_TRUE( source._pGameMode->submitSign( false ) ); // 15 — 게이지 절반
    SW_REQUIRE_EQUAL( 0, MonsterHuntGameModeComponentTestAccess::getEnraged( *source._pGameMode ) );
    Archive half;
    source._pGameMode->writeState( half );

    MonsterHuntGameModeFixture restored;
    SW_REQUIRE_TRUE( restored.initialize( domain ) );
    SW_REQUIRE_TRUE( readDirector( restored._pGameMode, {}, kRules ) );
    restored.beginPlay();
    sw::ComponentStateCodec::restoreComponent( *restored._pGameMode, vector<uint8>( half.getData(), half.getData() + half.getSize() ) );
    SW_REQUIRE_TRUE( restored._pGameMode->submitAttack( false ) ); // 20 — 이어 쌓여 문턱을 넘는다
    SW_REQUIRE_EQUAL( 1, MonsterHuntGameModeComponentTestAccess::getEnraged( *restored._pGameMode ) );
    Archive enragedState;
    restored._pGameMode->writeState( enragedState );
    sw::ComponentStateCodec::restoreComponent( *source._pGameMode, vector<uint8>( enragedState.getData(), enragedState.getData() + enragedState.getSize() ) );
    SW_EXPECT_EQUAL( 1, MonsterHuntGameModeComponentTestAccess::getEnraged( *source._pGameMode ) );
    restored._manager.endPlay();
    source._manager.endPlay();
}

/** @brief [MonsterHuntGameModeTest] 사냥 중의 상태를 새 디렉터에 복원하면 같은 체력 · 오일 · 보상으로 이어지고, 잘린 바이트는 거절해 판이 그대로다 */
SW_TEST_CASE( MonsterHuntGameModeTest, HuntStateSurvivesARoundTrip )
{
    const test::ScopedScratchDomain domain;
    MonsterHuntGameModeFixture      source;
    SW_REQUIRE_TRUE( source.initialize( domain ) );
    game::ScopedGameScope scopedScope( source._scope );
    source.beginPlay();
    SW_REQUIRE_TRUE( source.beginHunt() );
    SW_REQUIRE_TRUE( source._pGameMode->submitOil() );
    SW_REQUIRE_TRUE( source._pGameMode->submitPotion() );
    SW_REQUIRE_TRUE( source._pGameMode->submitAttack( false ) );
    Archive state;
    source._pGameMode->writeState( state );
    vector<uint8> bytes( state.getData(), state.getData() + state.getSize() );

    MonsterHuntGameModeFixture restored;
    SW_REQUIRE_TRUE( restored.initialize( domain ) );
    restored.beginPlay();
    vector<uint8> truncated( bytes.begin(), bytes.end() - 4 );
    SW_EXPECT_LOG( "ComponentStateCodec.SavedStateUnreadable" );
    sw::ComponentStateCodec::restoreComponent( *restored._pGameMode, std::move( truncated ) );
    SW_EXPECT_EQUAL( MonsterHuntPhase::Haggle, restored._pGameMode->getPhase() );
    sw::ComponentStateCodec::restoreComponent( *restored._pGameMode, std::move( bytes ) );
    SW_REQUIRE_EQUAL( MonsterHuntPhase::Hunt, restored._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 60, restored._pGameMode->getMonsterHP() );
    SW_EXPECT_EQUAL( 5, restored._pGameMode->getOilHits() );
    SW_EXPECT_EQUAL( 130, restored._pGameMode->getReward() );
    SW_EXPECT_EQUAL( 20.0f, restored._pGameMode->getToxicity() );
    SW_EXPECT_FALSE( restored._pGameMode->submitPotion() );        // 쓴 횟수가 이어진다
    SW_EXPECT_FALSE( restored._pGameMode->submitAttack( false ) ); // 쿨다운이 이어진다
    restored._manager.endPlay();
    source._manager.endPlay();
}

/** @brief [MonsterHuntGameModeTest] 결함: 걷는 네모 밖에 선 위조 세이브를 이 디렉터만 받았다. 다른 점 이동 디렉터와 같이 거절해 판이 그대로다 */
SW_TEST_CASE( MonsterHuntGameModeTest, PositionOutsideTheWalkBoxIsRefused )
{
    const test::ScopedScratchDomain domain;
    MonsterHuntGameModeFixture      source;
    SW_REQUIRE_TRUE( source.initialize( domain ) );
    game::ScopedGameScope scopedScope( source._scope );
    source.beginPlay();
    sw::test::ReflectedFieldRead::edit<float2>( *source._pGameMode, "_playerPosition" ) = float2{ 1000.0f, 0.0f };
    Archive state;
    source._pGameMode->writeState( state );

    MonsterHuntGameModeFixture restored;
    SW_REQUIRE_TRUE( restored.initialize( domain ) );
    restored.beginPlay();
    SW_EXPECT_LOG( "ComponentStateCodec.SavedStateUnreadable" );
    sw::ComponentStateCodec::restoreComponent( *restored._pGameMode, vector<uint8>( state.getData(), state.getData() + state.getSize() ) );
    SW_EXPECT_EQUAL( 0.0f, restored._pGameMode->getPlayerX() );
    restored._manager.endPlay();
    source._manager.endPlay();
}

/** @brief [MonsterHuntGameModeTest] 배운 스킬이 대체 표식을 열고 무기 피해를 올리며, 색이 맞는 변이원이 표식을 세게 한다 — 배운 것은 저장을 거쳐 이어진다 */
SW_TEST_CASE( MonsterHuntGameModeTest, SkillsAndMutagensStrengthenTheHunterAndSurviveARoundTrip )
{
    const test::ScopedScratchDomain domain;
    MonsterHuntGameModeFixture      source;
    SW_REQUIRE_TRUE( source.initialize( domain ) );
    game::ScopedGameScope scopedScope( source._scope );
    source.beginPlay();
    SW_EXPECT_FALSE( source._pGameMode->submitLearnSkill() ); // 의뢰를 받은 뒤다
    SW_REQUIRE_TRUE( source.beginHunt() );
    SW_EXPECT_FALSE( source._pGameMode->submitSign( true ) ); // 아직 배우지 않았다
    SW_REQUIRE_TRUE( source._pGameMode->submitMutagen() );
    SW_EXPECT_EQUAL( 20, source._pGameMode->getSignIntensity() ); // 색이 맞는 스킬이 없다
    SW_EXPECT_FALSE( source._pGameMode->submitMutagen() );        // 하나뿐이고 둘째 그룹은 레벨 5 다
    SW_REQUIRE_TRUE( source._pGameMode->submitLearnSkill() );
    SW_EXPECT_EQUAL( 30, source._pGameMode->getSignIntensity() );
    SW_REQUIRE_TRUE( source._pGameMode->submitSign( true ) ); // 15 × 1.3 × 2
    SW_EXPECT_EQUAL( 51, source._pGameMode->getMonsterHP() );
    SW_REQUIRE_TRUE( source._pGameMode->submitLearnSkill() );
    SW_EXPECT_FALSE( source._pGameMode->submitLearnSkill() );    // 점수가 다했다
    SW_REQUIRE_TRUE( source._pGameMode->submitAttack( false ) ); // 20 × 1.5
    SW_EXPECT_EQUAL( 21, source._pGameMode->getMonsterHP() );
    Archive state;
    source._pGameMode->writeState( state );

    MonsterHuntGameModeFixture restored;
    SW_REQUIRE_TRUE( restored.initialize( domain ) );
    restored.beginPlay();
    sw::ComponentStateCodec::restoreComponent( *restored._pGameMode, vector<uint8>( state.getData(), state.getData() + state.getSize() ) );
    SW_REQUIRE_EQUAL( MonsterHuntPhase::Hunt, restored._pGameMode->getPhase() );
    SW_EXPECT_EQUAL( 2, MonsterHuntGameModeComponentTestAccess::getLearnedSkillCount( *restored._pGameMode ) );
    SW_EXPECT_EQUAL( 30, restored._pGameMode->getSignIntensity() );
    SW_EXPECT_FALSE( restored._pGameMode->submitLearnSkill() );
    restored._manager.endPlay();
    source._manager.endPlay();
}

/** @brief [MonsterHuntGameModeTest] 재료로 만든 오일은 사용 횟수가 다시 차 한 번 더 바를 수 있고, 재료가 다하면 만들지 못한다 */
SW_TEST_CASE( MonsterHuntGameModeTest, BrewRefillsTheOil )
{
    const test::ScopedScratchDomain domain;
    MonsterHuntGameModeFixture      fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_EXPECT_FALSE( fixture._pGameMode->submitBrew() ); // 의뢰를 받은 뒤다
    SW_REQUIRE_TRUE( fixture.beginHunt() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitOil() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitOil() ); // 횟수가 다했다
    SW_REQUIRE_TRUE( fixture._pGameMode->submitBrew() );
    SW_EXPECT_FALSE( fixture._pGameMode->submitBrew() ); // 재료가 다했다
    SW_EXPECT_TRUE( fixture._pGameMode->submitOil() );
    fixture._manager.endPlay();
}

/** @brief [MonsterHuntGameModeTest] 슬롯에 끼운 스킬만 능력치를 주고(빼면 빠지고 다시 배우기가 끼운다), 훈련은 한 번만 레벨을 올려 둘째 슬롯 그룹을 연다 */
SW_TEST_CASE( MonsterHuntGameModeTest, OnlySlottedSkillsGiveStatsAndTrainingOpensTheSecondGroup )
{
    const test::ScopedScratchDomain domain;
    MonsterHuntGameModeFixture      fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain ) );
    SW_REQUIRE_TRUE( readDirector( fixture._pGameMode, R"(_levelUpGain="4")" ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_EXPECT_FALSE( fixture._pGameMode->submitLevelUp() ); // 의뢰를 받은 뒤다
    SW_REQUIRE_TRUE( fixture.beginHunt() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitMutagen() );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitLearnSkill() );
    SW_EXPECT_EQUAL( 30, fixture._pGameMode->getSignIntensity() );
    SW_EXPECT_EQUAL( 1, MonsterHuntGameModeComponentTestAccess::findEquippedSkillCount( *fixture._pGameMode ).value_or( -1 ) );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitUnequip() );
    SW_EXPECT_EQUAL( 20, fixture._pGameMode->getSignIntensity() ); // 색이 맞는 스킬이 슬롯을 떠났다
    SW_EXPECT_EQUAL( 0, MonsterHuntGameModeComponentTestAccess::findEquippedSkillCount( *fixture._pGameMode ).value_or( -1 ) );
    SW_EXPECT_FALSE( fixture._pGameMode->submitUnequip() );    // 끼운 스킬이 없다
    SW_REQUIRE_TRUE( fixture._pGameMode->submitLearnSkill() ); // 새로 배우지 않고 슬롯에 도로 끼운다
    SW_EXPECT_EQUAL( 30, fixture._pGameMode->getSignIntensity() );
    SW_EXPECT_EQUAL( 1, MonsterHuntGameModeComponentTestAccess::getLearnedSkillCount( *fixture._pGameMode ) );
    SW_EXPECT_EQUAL( 1, fixture._pGameMode->getHunterLevel() );
    SW_EXPECT_FALSE( MonsterHuntMutagensTestAccess::isGroupOpen( MonsterHuntGameModeComponentTestAccess::getMutagens( *fixture._pGameMode ), 1 ) );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitLevelUp() );
    SW_EXPECT_EQUAL( 5, fixture._pGameMode->getHunterLevel() );
    SW_EXPECT_TRUE( MonsterHuntMutagensTestAccess::isGroupOpen( MonsterHuntGameModeComponentTestAccess::getMutagens( *fixture._pGameMode ), 1 ) );
    SW_EXPECT_FALSE( fixture._pGameMode->submitLevelUp() ); // 한 판에 한 번이다
    fixture._manager.endPlay();
}

/** @brief [MonsterHuntGameModeTest] 표식이 거는 상태이상은 주기마다 고정 피해를 주다가 시간이 다하면 풀리고, 카탈로그에 없는 상태이상을 거는 상성표로는 판이 열리지 않는다 */
SW_TEST_CASE( MonsterHuntGameModeTest, SignStatusBurnsTheMonsterUntilItWearsOff )
{
    const test::ScopedScratchDomain domain;
    MonsterHuntGameModeFixture      fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain, R"(<Status id="burn" duration="1" tick="0.3" damage="5" speed="0.5"/>)", R"(<Status element="Gust" status="burn" chance="1"/>)" ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_REQUIRE_TRUE( fixture.beginHunt() );
    SW_EXPECT_EQUAL( 0, MonsterHuntGameModeComponentTestAccess::getStatusActive( *fixture._pGameMode ) );
    SW_REQUIRE_TRUE( fixture._pGameMode->submitSign( false ) );
    SW_EXPECT_EQUAL( 75, fixture._pGameMode->getMonsterHP() ); // 표식 15
    SW_EXPECT_EQUAL( 1, MonsterHuntGameModeComponentTestAccess::getStatusActive( *fixture._pGameMode ) );
    fixture.update( 4 ); // 0.5 초 — 주기(0.3 초)가 한 번 돈다
    const int32 hpBurning = fixture._pGameMode->getMonsterHP();
    SW_EXPECT_TRUE( hpBurning < 75 );
    SW_EXPECT_EQUAL( 0, ( 75 - hpBurning ) % 5 ); // 고정 피해 5 의 배수다
    SW_EXPECT_EQUAL( 1, MonsterHuntGameModeComponentTestAccess::getStatusActive( *fixture._pGameMode ) );
    fixture.update( 10 ); // 1.75 초 — 1 초 지속이 끝났다
    SW_EXPECT_EQUAL( 0, MonsterHuntGameModeComponentTestAccess::getStatusActive( *fixture._pGameMode ) );
    const int32 hpWornOff = fixture._pGameMode->getMonsterHP();
    SW_EXPECT_TRUE( hpWornOff <= hpBurning );
    fixture.update( 4 );
    SW_EXPECT_EQUAL( hpWornOff, fixture._pGameMode->getMonsterHP() ); // 풀린 뒤에는 더 깎이지 않는다
    fixture._manager.endPlay();
}

/** @brief [MonsterHuntGameModeTest] 상성표가 카탈로그에 없는 상태이상을 걸면 오류를 남기고 판을 열지 않는다 */
SW_TEST_CASE( MonsterHuntGameModeTest, ChartStatusMissingFromTheCatalogDoesNotOpen )
{
    SW_EXPECT_LOG( "MonsterHunt.UnknownStatus" );
    const test::ScopedScratchDomain domain;
    MonsterHuntGameModeFixture      fixture;
    SW_REQUIRE_TRUE( fixture.initialize( domain, {}, R"(<Status element="Gust" status="missing" chance="1"/>)" ) );
    game::ScopedGameScope scopedScope( fixture._scope );
    fixture.beginPlay();
    SW_EXPECT_FALSE( fixture._pGameMode->isStarted() );
    fixture._manager.endPlay();
}

SW_TEST_FILE_END()
