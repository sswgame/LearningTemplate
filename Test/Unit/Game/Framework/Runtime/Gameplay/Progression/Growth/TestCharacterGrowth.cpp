// AbilityLevelTest · CharacterGrowthTest — 걸려 있는 이펙트의 레벨 다시 계산, 배운 어빌리티의 저장 · 되돌리기, 성장 컴포넌트의 레벨 · 스탯 점수 · 스킬 랭크 · 숙련.
#include "pch.h"

#include "Core/Time/Duration.h"
#include "Core/Memory/Memory.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Ability/Ability.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/CharacterGrowthComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/PlayerStats.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/SkillTreeCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/QuickSlotComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilityClassRegistryTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilityTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/CombatAttributeTestUtil.h"

SW_TEST_FILE_BEGIN( TestCharacterGrowth )

using namespace sw;

namespace
{
    constexpr const utf8* kAbilityXML = R"(<AbilityCatalog>
        <AbilityEffect id="GE_Grow" durationPolicy="Infinite"><Modifier attribute="MaxHealth" op="Add" magnitude="0" table="0,20,50"/></AbilityEffect>
        <AbilityEffect id="GE_Strength" durationPolicy="Infinite"><Modifier attribute="AttackPower" op="Add" magnitude="0" perLevel="2"/></AbilityEffect>
        <AbilityEffect id="GE_Tough" durationPolicy="Infinite"><Modifier attribute="MaxHealth" op="Add" magnitude="10" perLevel="10"/></AbilityEffect>
        <AbilityEffect id="GE_Stack" durationPolicy="Infinite" stacking="AggregateByTarget" stackLimit="1"><Modifier attribute="AttackPower" op="Add" magnitude="1" perLevel="1"/></AbilityEffect>
        <Ability id="GA_Tough" class="ApplyEffects" activateOnGranted="true"><Param name="selfEffect" text="GE_Tough"/></Ability>
        <Ability id="GA_Wait" class="WaitTest"/>
    </AbilityCatalog>)";

    constexpr const utf8* kSkillXML = R"(<SkillTreeCatalog>
        <Tree id="hero">
            <Skill id="toughness" ability="GA_Tough" maxRank="3"/>
            <Skill id="patience" ability="GA_Wait" maxRank="2"/>
        </Tree>
        <Tree id="scout" resetCost="30">
            <Skill id="sprint" maxRank="2"/>
            <Skill id="dash"><Require skillID="sprint"/></Skill>
        </Tree>
    </SkillTreeCatalog>)";

    /** @brief 0.5 초 기다리고 끝나는 어빌리티입니다(실행 중 저장 · 사용 숙련도). */
    class WaitTestAbility final : public Ability
    {
    public:
        void activateAbility( const AbilityEventData* pTriggerEvent ) override
        {
            (void)pTriggerEvent;
            (void)AbilityTestAccess::waitDelay( *this, Duration::fromSeconds( 0.5f ), SW_DELEGATE_METHOD( Delegate<void()>, &WaitTestAbility::handleDelayFinished, this ) );
        }

        static unique_ptr<Ability> create() { return unique_ptr<Ability>( make_unique<WaitTestAbility>() ); }

    private:
        void handleDelayFinished() { AbilityTestAccess::endAbility( *this ); }
    };

    /** @brief 같은 카탈로그를 쓰는 캐릭터를 만드는 무대입니다. */
    struct GrowthFixture
    {
        GameObjectManager    _manager;
        AbilityCatalog       _catalog;
        SkillTreeCatalog     _skills;
        AbilityClassRegistry _registry;
        Subscription         _waitClass;

        GrowthFixture()
            : _waitClass{ AbilityClassRegistryTestAccess::registerAbilityClass( _registry, hashed_string( "WaitTest" ), &WaitTestAbility::create ) }
        {
            (void)_catalog.loadFromDetachedText( kAbilityXML, "growth test abilities" ); // 지면 오류 로그가 테스트를 깬다
            (void)_skills.loadFromDetachedText( kSkillXML, "growth test skills" ); // 위와 같다
        }

        AbilitySystemComponent* makeHero( const utf8* pName )
        {
            AbilitySystemComponent* const pAbility = _manager.createGameObject( hashed_string( pName ) )->addComponent<AbilitySystemComponent>();
            pAbility->setCatalog( &_catalog );
            pAbility->setClassRegistry( &_registry );
            (void)AbilitySystemComponentTestAccess::addAttributeSet( *pAbility, test::CombatAttributeTestUtil::makeCombatAttributeSet() );
            return pAbility;
        }

        CharacterGrowthComponent* addGrowth( AbilitySystemComponent& ability, PlayerStats* pStats = nullptr, const hashed_string& linkRecord = hashed_string{},
                                             const vector<GrowthLinkDef>& listLink = {} ) const
        {
            CharacterGrowthComponent* const pGrowth = ability.getOwner().addComponent<CharacterGrowthComponent>();
            pGrowth->setStats( pStats );
            pGrowth->setLinkRules( linkRecord, listLink );
            pGrowth->setSkillTreeCatalog( &_skills );
            pGrowth->setRules( ExperienceCurveParams{ 100.0f, 0.0f, 0.0f, 10 }, 3, 2, hashed_string( "GE_Grow" ),
                               { GrowthStatDef{ hashed_string( "strength" ), CatalogKey<AbilityEffectDef>( hashed_string( "GE_Strength" ) ) } } );
            pGrowth->setSkillTreeID( hashed_string( "hero" ) );
            pGrowth->setProficiencyRules( { hashed_string( "GA_Wait" ) }, ExperienceCurveParams{ 10.0f, 0.0f, 0.0f, 5 }, 10 );
            pGrowth->onBeginPlay();
            return pGrowth;
        }

        template <typename TComponent>
        static Archive write( const TComponent& component )
        {
            Archive written;
            StateIO::writeObject( component, written );
            return written;
        }

        template <typename TComponent>
        static bool read( const Archive& written, TComponent& target )
        {
            Archive reading( written.getData(), written.getSize() );
            return StateIO::readInPlace( target, reading );
        }

        static bool isSameBytes( const Archive& left, const Archive& right )
        {
            return left.getSize() == right.getSize() && Memory::compare( left.getData(), right.getData(), left.getSize() ) == 0;
        }

        static float32 current( const AbilitySystemComponent& ability, const hashed_string& name ) { return ability.getAttributeValue( name ).value_or( -9999.0f ); }
        static float32 maxHealth( const AbilitySystemComponent& ability ) { return current( ability, CombatAttributes::maxHealth() ); }
        static float32 attack( const AbilitySystemComponent& ability ) { return current( ability, CombatAttributes::attackPower() ); }
    };
} // namespace

/** @brief [CharacterGrowthTest] 스킬 진화는 숙련 레벨을 보고 어빌리티를 바꾸며, 저장 · 랭크 되돌리기를 건너 남고, 되돌릴 수 있다 */
SW_TEST_CASE( CharacterGrowthTest, SkillEvolutionSwapsTheAbilityAndReverts )
{
    GrowthFixture              fixture;
    SkillTreeCatalog forms;
    SW_REQUIRE_TRUE( forms.loadFromDetachedText( R"(<SkillTreeCatalog>
        <Tree id="hero">
            <Skill id="patience" ability="GA_Wait" maxRank="2"><Evolve to="GA_Tough" level="2" revertible="true"/></Skill>
        </Tree>
    </SkillTreeCatalog>)",
                                                    "growth evolution skills" ) );
    const hashed_string             patience( "patience" );
    const hashed_string             wait( "GA_Wait" );
    const hashed_string             tough( "GA_Tough" );
    AbilitySystemComponent* const   pHero   = fixture.makeHero( "Hero" );
    CharacterGrowthComponent* const pGrowth = fixture.addGrowth( *pHero );
    pGrowth->setSkillTreeCatalog( &forms );
    (void)pGrowth->addExperience( 100 );
    SW_REQUIRE_TRUE( pGrowth->rankUpSkill( patience ) == SkillResult::Ok );

    QuickSlotComponent* const pQuickSlot = pHero->getOwner().addComponent<QuickSlotComponent>();
    SW_REQUIRE_TRUE( pQuickSlot->assignAbility( 0, wait ) );

    SW_EXPECT_FALSE( pGrowth->evolveSkill( patience, tough ) ); // 숙련 1
    SW_REQUIRE_TRUE( pGrowth->addAbilityExperience( wait, 10 ) );
    SW_REQUIRE_TRUE( pGrowth->evolveSkill( patience, tough ) );
    SW_EXPECT_EQUAL( 0, AbilitySystemComponentTestAccess::findAbilityLevel( *pHero, wait ) );
    SW_EXPECT_EQUAL( 2, AbilitySystemComponentTestAccess::findAbilityLevel( *pHero, tough ) ); // 랭크 1 + 숙련 2 - 1
    SW_EXPECT_FALSE( pGrowth->evolveSkill( patience, tough ) );
    SW_EXPECT_TRUE( pQuickSlot->getBar().getEntry( 0 )._entryID == tough ); // 퀵슬롯은 새 어빌리티를 가리킨다

    AbilitySystemComponent* const   pOther   = fixture.makeHero( "Other" );
    CharacterGrowthComponent* const pRestore = fixture.addGrowth( *pOther );
    pRestore->setSkillTreeCatalog( &forms );
    SW_REQUIRE_TRUE( GrowthFixture::read( GrowthFixture::write( *pGrowth ), *pRestore ) );
    SW_EXPECT_TRUE( pRestore->canDevolveSkill( patience ) );

    SW_REQUIRE_TRUE( pGrowth->devolveSkill( patience ) );
    SW_EXPECT_EQUAL( 0, AbilitySystemComponentTestAccess::findAbilityLevel( *pHero, tough ) );
    SW_EXPECT_EQUAL( 2, AbilitySystemComponentTestAccess::findAbilityLevel( *pHero, wait ) );
    SW_EXPECT_FALSE( pGrowth->devolveSkill( patience ) );
}

/** @brief [CharacterGrowthTest] 재료가 드는 스킬 진화는 가방에 없으면 거절하고, 진화할 때 빼며, 되돌려도 돌려주지 않는다 */
SW_TEST_CASE( CharacterGrowthTest, SkillEvolutionSpendsMaterialsFromTheBag )
{
    GrowthFixture              fixture;
    SkillTreeCatalog forms;
    SW_REQUIRE_TRUE( forms.loadFromDetachedText( R"(<SkillTreeCatalog>
        <Tree id="hero">
            <Skill id="patience" ability="GA_Wait"><Evolve to="GA_Tough" material="shard" materialCount="2" revertible="true"/></Skill>
        </Tree>
    </SkillTreeCatalog>)",
                                                 "growth material skills" ) );
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog><Item id="shard" maxStack="20"/></ItemCatalog>)", "growth material items" ) );
    const hashed_string             patience( "patience" );
    const hashed_string             tough( "GA_Tough" );
    const hashed_string             shard( "shard" );
    AbilitySystemComponent* const   pHero   = fixture.makeHero( "Hero" );
    CharacterGrowthComponent* const pGrowth = fixture.addGrowth( *pHero );
    pGrowth->setSkillTreeCatalog( &forms );
    InventoryComponent* const pBag = pHero->getOwner().addComponent<InventoryComponent>();
    SW_REQUIRE_TRUE( pBag->initialize( items, InventoryDesc{ 4 } ) == GameStateInitResult::Fresh );
    (void)pGrowth->addExperience( 100 );
    SW_REQUIRE_TRUE( pGrowth->rankUpSkill( patience ) == SkillResult::Ok );

    SW_EXPECT_FALSE( pGrowth->evolveSkill( patience, tough ) ); // 재료 없음
    SW_REQUIRE_EQUAL( 3, pBag->requireInventory().addItem( shard, 3 ) );
    SW_REQUIRE_TRUE( pGrowth->evolveSkill( patience, tough ) );
    SW_EXPECT_EQUAL( 1, pBag->requireInventory().getItemCount( shard ) );
    SW_REQUIRE_TRUE( pGrowth->devolveSkill( patience ) );
    SW_EXPECT_EQUAL( 1, pBag->requireInventory().getItemCount( shard ) );
}

SW_TEST_CASE( AbilityLevelTest, ActiveEffectLevelRecomputesInPlace )
{
    GrowthFixture                           fixture;
    AbilitySystemComponent* const pHero  = fixture.makeHero( "Hero" );
    const ActiveEffectHandle      handle = pHero->applyEffectToSelf( hashed_string( "GE_Grow" ), 2 );
    SW_REQUIRE_TRUE( handle.isValid() );
    SW_EXPECT_NEAR( 120.0f, GrowthFixture::maxHealth( *pHero ), 1.0e-4f );
    SW_REQUIRE_TRUE( pHero->setAttributeBaseValue( CombatAttributes::health(), 120.0f ) );

    SW_REQUIRE_TRUE( pHero->setActiveEffectLevel( handle, 3 ) );
    SW_EXPECT_NEAR( 150.0f, GrowthFixture::maxHealth( *pHero ), 1.0e-4f );
    SW_EXPECT_NEAR( 120.0f, GrowthFixture::current( *pHero, CombatAttributes::health() ), 1.0e-4f ); // 뗐다 다시 걸면 100 으로 잘린다
    SW_REQUIRE_TRUE( pHero->setActiveEffectLevel( handle, 9 ) );                           // 표보다 높으면 마지막 값
    SW_EXPECT_NEAR( 150.0f, GrowthFixture::maxHealth( *pHero ), 1.0e-4f );
    SW_EXPECT_EQUAL( 1u, pHero->effects().getCount() );
}

SW_TEST_CASE( AbilityLevelTest, StackingKeepsTheHigherLevel )
{
    GrowthFixture                           fixture;
    AbilitySystemComponent* const pHero = fixture.makeHero( "Hero" );
    (void)pHero->applyEffectToSelf( hashed_string( "GE_Stack" ), 2 );
    (void)pHero->applyEffectToSelf( hashed_string( "GE_Stack" ), 1 );
    SW_EXPECT_NEAR( 12.0f, GrowthFixture::attack( *pHero ), 1.0e-4f );
    (void)pHero->applyEffectToSelf( hashed_string( "GE_Stack" ), 4 );
    SW_EXPECT_NEAR( 14.0f, GrowthFixture::attack( *pHero ), 1.0e-4f );
    SW_EXPECT_EQUAL( 1u, pHero->effects().getCount() );
}

SW_TEST_CASE( AbilityLevelTest, LearnedAbilityAndItsLevelSurviveSaveAndRewind )
{
    GrowthFixture                           fixture;
    AbilitySystemComponent* const pSource = fixture.makeHero( "Source" );
    AbilitySystemComponent* const pTarget = fixture.makeHero( "Target" );
    const Archive                 before  = GrowthFixture::write( *pSource );

    SW_REQUIRE_TRUE( pSource->learnAbility( hashed_string( "GA_Tough" ) ).isValid() );
    SW_EXPECT_NEAR( 110.0f, GrowthFixture::maxHealth( *pSource ), 1.0e-4f );
    SW_REQUIRE_TRUE( pSource->setAbilityLevel( pSource->abilities().findHandle( hashed_string( "GA_Tough" ) ), 2 ) );
    SW_EXPECT_NEAR( 120.0f, GrowthFixture::maxHealth( *pSource ), 1.0e-4f );

    SW_REQUIRE_TRUE( GrowthFixture::read( GrowthFixture::write( *pSource ), *pTarget ) );
    SW_EXPECT_EQUAL( 2, AbilitySystemComponentTestAccess::findAbilityLevel( *pTarget, hashed_string( "GA_Tough" ) ) );
    SW_EXPECT_NEAR( 120.0f, GrowthFixture::maxHealth( *pTarget ), 1.0e-4f );
    SW_EXPECT_EQUAL( 1u, pTarget->effects().getCount() ); // 다시 준 패시브가 이펙트를 한 번 더 걸지 않는다

    // 배우기 전으로 되감으면 어빌리티와 패시브 이펙트가 함께 없어진다.
    SW_REQUIRE_TRUE( GrowthFixture::read( before, *pTarget ) );
    SW_EXPECT_EQUAL( 0, AbilitySystemComponentTestAccess::findAbilityLevel( *pTarget, hashed_string( "GA_Tough" ) ) );
    SW_EXPECT_NEAR( 100.0f, GrowthFixture::maxHealth( *pTarget ), 1.0e-4f );
    SW_EXPECT_EQUAL( 0u, pTarget->effects().getCount() );

    SW_REQUIRE_TRUE( pSource->removeLearnedAbility( hashed_string( "GA_Tough" ) ) );
    SW_EXPECT_NEAR( 100.0f, GrowthFixture::maxHealth( *pSource ), 1.0e-4f );
    SW_EXPECT_EQUAL( 0u, pSource->effects().getCount() );
}

SW_TEST_CASE( AbilityLevelTest, RunningLearnedAbilityResumesAfterLoad )
{
    GrowthFixture                           fixture;
    AbilitySystemComponent* const pSource = fixture.makeHero( "Source" );
    AbilitySystemComponent* const pTarget = fixture.makeHero( "Target" );
    const AbilitySpecHandle       handle  = pSource->learnAbility( hashed_string( "GA_Wait" ) );
    SW_REQUIRE_TRUE( pSource->tryActivateAbility( handle ) == AbilityActivationResult::Activated );
    AbilitySystemComponentTestAccess::advanceTime( *pSource, GameSeconds{ 0.2f } );

    SW_REQUIRE_TRUE( GrowthFixture::read( GrowthFixture::write( *pSource ), *pTarget ) );
    const AbilitySpecHandle targetHandle = pTarget->abilities().findHandle( hashed_string( "GA_Wait" ) );
    SW_EXPECT_TRUE( AbilitySystemComponentTestAccess::isAbilityActive( *pTarget, targetHandle ) );
    AbilitySystemComponentTestAccess::advanceTime( *pTarget, GameSeconds{ 0.4f } );
    SW_EXPECT_FALSE( AbilitySystemComponentTestAccess::isAbilityActive( *pTarget, targetHandle ) );
}

SW_TEST_CASE( CharacterGrowthTest, LevelAndStatPointsChangeAttributes )
{
    GrowthFixture                             fixture;
    AbilitySystemComponent* const   pHero   = fixture.makeHero( "Hero" );
    CharacterGrowthComponent* const pGrowth = fixture.addGrowth( *pHero );
    SW_EXPECT_FALSE( pGrowth->allocateStat( hashed_string( "strength" ), 1 ) ); // 점수가 아직 없다

    SW_EXPECT_EQUAL( 2, pGrowth->addExperience( 200 ) );
    SW_EXPECT_EQUAL( 3, pGrowth->getLevel() );
    SW_EXPECT_EQUAL( 6, pGrowth->getState()._statPoints );
    SW_EXPECT_EQUAL( 4, pGrowth->getSkillPoints() );
    SW_EXPECT_NEAR( 150.0f, GrowthFixture::maxHealth( *pHero ), 1.0e-4f );

    SW_EXPECT_TRUE( pGrowth->allocateStat( hashed_string( "strength" ), 2 ) );
    SW_EXPECT_TRUE( pGrowth->allocateStat( hashed_string( "strength" ), 1 ) );
    SW_EXPECT_FALSE( pGrowth->allocateStat( hashed_string( "strength" ), 4 ) );
    SW_EXPECT_FALSE( pGrowth->allocateStat( hashed_string( "luck" ), 1 ) );
    SW_EXPECT_EQUAL( 3, pGrowth->getState()._statPoints );
    SW_EXPECT_NEAR( 16.0f, GrowthFixture::attack( *pHero ), 1.0e-4f );
    SW_EXPECT_EQUAL( 2u, pHero->effects().getCount() ); // 성장 · 힘 — 레벨이 바뀌어도 더 쌓이지 않는다
}

SW_TEST_CASE( CharacterGrowthTest, SkillRankGrantsAbilityLevelAndRefundRemovesIt )
{
    GrowthFixture                             fixture;
    AbilitySystemComponent* const   pHero   = fixture.makeHero( "Hero" );
    CharacterGrowthComponent* const pGrowth = fixture.addGrowth( *pHero );
    (void)pGrowth->addExperience( 100 );

    SW_REQUIRE_TRUE( pGrowth->rankUpSkill( hashed_string( "toughness" ) ) == SkillResult::Ok );
    SW_REQUIRE_TRUE( pGrowth->rankUpSkill( hashed_string( "toughness" ) ) == SkillResult::Ok );
    SW_EXPECT_EQUAL( 0, pGrowth->getSkillPoints() );
    SW_EXPECT_EQUAL( 2, pGrowth->findSkillRank( hashed_string( "toughness" ) ) );
    SW_EXPECT_EQUAL( 2, AbilitySystemComponentTestAccess::findAbilityLevel( *pHero, hashed_string( "GA_Tough" ) ) );
    SW_EXPECT_NEAR( 140.0f, GrowthFixture::maxHealth( *pHero ), 1.0e-4f ); // 100 + 성장 20 + 패시브 20

    SW_REQUIRE_TRUE( pGrowth->rankDownSkill( hashed_string( "toughness" ) ) == SkillResult::Ok );
    SW_EXPECT_NEAR( 130.0f, GrowthFixture::maxHealth( *pHero ), 1.0e-4f );
    SW_REQUIRE_TRUE( pGrowth->rankDownSkill( hashed_string( "toughness" ) ) == SkillResult::Ok );
    SW_EXPECT_EQUAL( 0, AbilitySystemComponentTestAccess::findAbilityLevel( *pHero, hashed_string( "GA_Tough" ) ) );
    SW_EXPECT_NEAR( 120.0f, GrowthFixture::maxHealth( *pHero ), 1.0e-4f );
    SW_EXPECT_EQUAL( 2, pGrowth->getSkillPoints() );
}

SW_TEST_CASE( CharacterGrowthTest, UsingAbilityRaisesItsProficiencyLevel )
{
    GrowthFixture                             fixture;
    AbilitySystemComponent* const   pHero   = fixture.makeHero( "Hero" );
    CharacterGrowthComponent* const pGrowth = fixture.addGrowth( *pHero );
    (void)pGrowth->addExperience( 100 );
    SW_REQUIRE_TRUE( pGrowth->rankUpSkill( hashed_string( "patience" ) ) == SkillResult::Ok );

    const AbilitySpecHandle handle = pHero->abilities().findHandle( hashed_string( "GA_Wait" ) );
    SW_REQUIRE_TRUE( pHero->tryActivateAbility( handle ) == AbilityActivationResult::Activated );
    AbilitySystemComponentTestAccess::advanceTime( *pHero, GameSeconds{ 0.6f } );
    SW_EXPECT_EQUAL( 2, pGrowth->findProficiencyLevel( hashed_string( "GA_Wait" ) ) );
    SW_EXPECT_EQUAL( 2, AbilitySystemComponentTestAccess::findAbilityLevel( *pHero, hashed_string( "GA_Wait" ) ) ); // 랭크 1 + 숙련 2 - 1

    SW_EXPECT_TRUE( pGrowth->addAbilityExperience( hashed_string( "GA_Wait" ), 10 ) );
    SW_EXPECT_EQUAL( 3, AbilitySystemComponentTestAccess::findAbilityLevel( *pHero, hashed_string( "GA_Wait" ) ) );
    SW_EXPECT_FALSE( pGrowth->addAbilityExperience( hashed_string( "GA_Tough" ), 10 ) ); // 숙련 대상이 아니다
}

/** @brief [CharacterGrowthTest] 랭크 0 인 트리 어빌리티를 다른 경로로 배웠으면 숙련 레벨이 올라도 남고 레벨만 맞춘다 */
SW_TEST_CASE( CharacterGrowthTest, ProficiencyKeepsAnAbilityLearnedOutsideTheTree )
{
    GrowthFixture                             fixture;
    AbilitySystemComponent* const   pHero   = fixture.makeHero( "Hero" );
    CharacterGrowthComponent* const pGrowth = fixture.addGrowth( *pHero );
    SW_REQUIRE_TRUE( pHero->learnAbility( hashed_string( "GA_Wait" ) ).isValid() );

    SW_REQUIRE_TRUE( pGrowth->addAbilityExperience( hashed_string( "GA_Wait" ), 10 ) );
    SW_EXPECT_EQUAL( 2, pGrowth->findProficiencyLevel( hashed_string( "GA_Wait" ) ) );
    SW_EXPECT_EQUAL( 2, AbilitySystemComponentTestAccess::findAbilityLevel( *pHero, hashed_string( "GA_Wait" ) ) );
}

SW_TEST_CASE( CharacterGrowthTest, SaveRoundTripGivesTheSameBytesAndAttributes )
{
    GrowthFixture                             fixture;
    AbilitySystemComponent* const   pSource       = fixture.makeHero( "Source" );
    CharacterGrowthComponent* const pSourceGrowth = fixture.addGrowth( *pSource );
    (void)pSourceGrowth->addExperience( 250 );
    SW_REQUIRE_TRUE( pSourceGrowth->allocateStat( hashed_string( "strength" ), 2 ) );
    SW_REQUIRE_TRUE( pSourceGrowth->rankUpSkill( hashed_string( "toughness" ) ) == SkillResult::Ok );
    SW_REQUIRE_TRUE( pSourceGrowth->addAbilityExperience( hashed_string( "GA_Wait" ), 10 ) );

    AbilitySystemComponent* const   pTarget       = fixture.makeHero( "Target" );
    CharacterGrowthComponent* const pTargetGrowth = fixture.addGrowth( *pTarget );
    const Archive                   ability       = GrowthFixture::write( *pSource );
    const Archive                   growth        = GrowthFixture::write( *pSourceGrowth );
    SW_REQUIRE_TRUE( GrowthFixture::read( ability, *pTarget ) );
    SW_REQUIRE_TRUE( GrowthFixture::read( growth, *pTargetGrowth ) );

    SW_EXPECT_EQUAL( GrowthFixture::maxHealth( *pSource ), GrowthFixture::maxHealth( *pTarget ) );
    SW_EXPECT_EQUAL( GrowthFixture::attack( *pSource ), GrowthFixture::attack( *pTarget ) );
    SW_EXPECT_EQUAL( 1, pTargetGrowth->findSkillRank( hashed_string( "toughness" ) ) );
    SW_EXPECT_EQUAL( 2, pTargetGrowth->findProficiencyLevel( hashed_string( "GA_Wait" ) ) );
    SW_EXPECT_TRUE( GrowthFixture::isSameBytes( ability, GrowthFixture::write( *pTarget ) ) );
    SW_EXPECT_TRUE( GrowthFixture::isSameBytes( growth, GrowthFixture::write( *pTargetGrowth ) ) );
}

/** @brief [CharacterGrowthTest] 트리 둘이 점수를 나눠 쓰고, 되돌리기 비용을 못 내면 그대로이며, 프리셋 적용도 랭크를 내리면 같은 비용을 낸다 */
SW_TEST_CASE( CharacterGrowthTest, ExtraTreeResetCostAndPresets )
{
    GrowthFixture                             fixture;
    AbilitySystemComponent* const   pHero   = fixture.makeHero( "Hero" );
    CharacterGrowthComponent* const pGrowth = fixture.addGrowth( *pHero );
    pGrowth->addExtraSkillTreeID( hashed_string( "scout" ) );
    WalletComponent* const pWallet = pHero->getOwner().addComponent<WalletComponent>();
    test::ReflectedFieldRead::edit<hashed_string>( *pWallet, "_currency" ) = hashed_string( "Gold" );
    (void)pGrowth->addExperience( 300 );
    SW_REQUIRE_TRUE( pGrowth->rankUpSkill( hashed_string( "sprint" ) ) == SkillResult::Ok );
    SW_REQUIRE_TRUE( pGrowth->rankUpSkill( hashed_string( "dash" ) ) == SkillResult::Ok );
    SW_EXPECT_EQUAL( 1, pGrowth->loadSkillTreeDef( 1 )->computeDepth( hashed_string( "dash" ) ) );
    SW_REQUIRE_TRUE( pGrowth->saveSkillPreset( 0 ) );

    SW_EXPECT_FALSE( pGrowth->resetSkills( 1 ) ); // 지갑이 비었다
    SW_EXPECT_EQUAL( 1, pGrowth->findSkillRank( hashed_string( "dash" ) ) );
    pWallet->getWallet().setBalance( pWallet->getCurrency(), 50 );
    SW_REQUIRE_TRUE( pGrowth->resetSkills( 1 ) );
    SW_EXPECT_EQUAL( 0, pGrowth->findSkillRank( hashed_string( "sprint" ) ) );
    SW_EXPECT_EQUAL( 20, static_cast<int32>( pWallet->getWallet().getBalance( pWallet->getCurrency() ) ) );

    SW_REQUIRE_TRUE( pGrowth->applySkillPreset( 0 ) ); // 올리기만 하면 거저다
    SW_EXPECT_EQUAL( 1, pGrowth->findSkillRank( hashed_string( "dash" ) ) );
    SW_REQUIRE_TRUE( pGrowth->rankDownSkill( hashed_string( "dash" ) ) == SkillResult::Ok );
    SW_REQUIRE_TRUE( pGrowth->saveSkillPreset( 1 ) );
    SW_REQUIRE_TRUE( pGrowth->applySkillPreset( 0 ) );
    SW_EXPECT_FALSE( pGrowth->applySkillPreset( 1 ) ); // dash 를 내려야 해 30 이 드는데 20 뿐이다
    SW_EXPECT_EQUAL( 1, pGrowth->findSkillRank( hashed_string( "dash" ) ) );
}

/** @brief [CharacterGrowthTest] 전수는 점수를 쓰지 않고, 되돌려도 점수가 늘지 않으며 다시 전수받을 수 있다 */
SW_TEST_CASE( CharacterGrowthTest, GrantedSkillDoesNotFarmPoints )
{
    GrowthFixture                             fixture;
    AbilitySystemComponent* const   pHero   = fixture.makeHero( "Hero" );
    CharacterGrowthComponent* const pGrowth = fixture.addGrowth( *pHero );
    (void)pGrowth->addExperience( 100 );
    const int32 points = pGrowth->getSkillPoints();

    SW_REQUIRE_TRUE( pGrowth->grantSkill( hashed_string( "toughness" ) ) );
    SW_EXPECT_EQUAL( 1, pGrowth->findSkillRank( hashed_string( "toughness" ) ) );
    SW_EXPECT_EQUAL( points, pGrowth->getSkillPoints() );
    SW_EXPECT_FALSE( pGrowth->grantSkill( hashed_string( "toughness" ) ) );

    SW_REQUIRE_TRUE( pGrowth->resetSkills( 0 ) );
    SW_EXPECT_EQUAL( points, pGrowth->getSkillPoints() );
    SW_REQUIRE_TRUE( pGrowth->grantSkill( hashed_string( "toughness" ) ) );
    SW_REQUIRE_TRUE( pGrowth->rankDownSkill( hashed_string( "toughness" ) ) == SkillResult::Ok );
    SW_EXPECT_EQUAL( points, pGrowth->getSkillPoints() );
}

/** @brief [CharacterGrowthTest] 한 캐릭터의 레벨이 계정 기록을 거쳐 다른 캐릭터의 연계 기술을 올린다. 받는 쪽은 들어올 때와 명령 때만 읽고, 이펙트는 쌓이지 않고 상한에서 멈춘다 */
SW_TEST_CASE( CharacterGrowthTest, LinkSkillFollowsAnotherCharactersLevel )
{
    StatCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<StatCatalog><Stat id="link_donor" type="Max" name="Donor"/></StatCatalog>)", "growth test stats" ) );
    PlayerStats                 stats( catalog ); // 컴포넌트가 빌려 쓰므로 무대보다 먼저 선언한다
    const vector<GrowthLinkDef> listLink{ GrowthLinkDef{ hashed_string( "link_donor" ), CatalogKey<AbilityEffectDef>( hashed_string( "GE_Strength" ) ), 3, 2 } };

    GrowthFixture                             fixture;
    AbilitySystemComponent* const   pDonor       = fixture.makeHero( "Donor" );
    CharacterGrowthComponent* const pDonorGrowth = fixture.addGrowth( *pDonor, &stats, hashed_string( "link_donor" ), listLink );
    (void)pDonorGrowth->addExperience( 200 ); // 레벨 3 = 연계 1
    AbilitySystemComponent* const   pReceiver   = fixture.makeHero( "Receiver" );
    const float32                   baseAttack  = GrowthFixture::attack( *pReceiver );
    CharacterGrowthComponent* const pLinkGrowth = fixture.addGrowth( *pReceiver, &stats, hashed_string{}, listLink );
    SW_EXPECT_NEAR( baseAttack + 2.0f, GrowthFixture::attack( *pReceiver ), 1.0e-4f );
    const uint32 effectCount = static_cast<uint32>( pReceiver->effects().getCount() );

    (void)pDonorGrowth->addExperience( 700 ); // 레벨 10 = 연계 3 → 상한 2
    SW_EXPECT_NEAR( baseAttack + 2.0f, GrowthFixture::attack( *pReceiver ), 1.0e-4f ); // 플레이 중에는 따라가지 않는다
    pLinkGrowth->refreshLinks();
    SW_EXPECT_NEAR( baseAttack + 4.0f, GrowthFixture::attack( *pReceiver ), 1.0e-4f );
    SW_EXPECT_EQUAL( effectCount, static_cast<uint32>( pReceiver->effects().getCount() ) );
    SW_EXPECT_NEAR( baseAttack, GrowthFixture::attack( *pDonor ), 1.0e-4f ); // 제 기록은 제게 걸지 않는다
}

SW_TEST_FILE_END()
