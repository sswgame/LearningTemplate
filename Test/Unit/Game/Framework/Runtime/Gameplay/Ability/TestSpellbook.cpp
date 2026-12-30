// SpellbookTest — 재료를 조합한 주문의 비용 · 초안 · 새기기 · 쓰기(마나 차감 · 시간 덮기 · 모자라면 아무것도 안 쓰기).
#include "pch.h"

#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEffectDef.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"
#include "Game/Framework/Runtime/Gameplay/Ability/SpellbookComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilityCatalogTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/CombatAttributeTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestSpellbook )

using namespace sw;

namespace
{
    /** @struct SpellbookComponentTestAccess @brief `SpellbookComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SpellbookComponentTestAccess
    {
        static constexpr const utf8* kComputeCost = "computeCost";
        static constexpr const utf8* kCast = "cast";
        static constexpr const utf8* kAdvanceShoutCooldown = "advanceShoutCooldown";
        static constexpr const utf8* kShout = "shout";

        static float32 computeCost( float32 baseCost, float32 magnitude, Duration duration ) { return test::ReflectedMethod<float32( float32, float32, Duration )>::callStatic<SpellbookComponent>( kComputeCost, baseCost, magnitude, duration ); }
        static bool    cast( SpellbookComponent& self ) { return test::ReflectedMethod<bool()>::call( self, kCast ); }
        static void    advanceShoutCooldown( SpellbookComponent& self, GameSeconds deltaTime ) { test::ReflectedMethod<void( GameSeconds )>::call( self, kAdvanceShoutCooldown, deltaTime ); }
        static bool    shout( SpellbookComponent& self ) { return test::ReflectedMethod<bool()>::call( self, kShout ); }

        static constexpr const utf8* kDraftField = "_listDraft";
        static constexpr const utf8* kSpellField = "_listSpell";

        static float32 getDraftCount( const SpellbookComponent& self ) { return static_cast<float32>( test::ReflectedFieldRead::readReference<vector<SpellPart>>( self, kDraftField ).size() ); }
        static float32 getSpellCount( const SpellbookComponent& self ) { return static_cast<float32>( test::ReflectedFieldRead::readReference<vector<SpellPart>>( self, kSpellField ).size() ); }
    };

    /** @brief 마나 100 인 시전자와 마나 비용 · 최대 마나 버프 이펙트를 둔 카탈로그입니다. */
    struct SpellbookFixture
    {
        GameObjectManager       _manager;
        AbilityCatalog          _catalog;
        AbilitySystemComponent* _pAbility{ nullptr };
        SpellbookComponent*     _pBook{ nullptr };

        SpellbookFixture()
        {
            addSetByCallerEffect( "GE_SpellManaCost", EffectDurationPolicy::Instant, CombatAttributes::mana(), "Data.Mana" );
            addSetByCallerEffect( "GE_SpellShield", EffectDurationPolicy::HasDuration, CombatAttributes::maxMana(), "Data.Magnitude" );

            GameObject* const pObject = _manager.createGameObject( hashed_string( "Caster" ) );
            _pAbility                 = pObject->addComponent<AbilitySystemComponent>();
            _pAbility->setCatalog( &_catalog );
            (void)AbilitySystemComponentTestAccess::addAttributeSet( *_pAbility, test::CombatAttributeTestUtil::makeCombatAttributeSet() );
            _pBook = pObject->addComponent<SpellbookComponent>();

            SpellIngredient shield;
            shield._id          = hashed_string( "shield" );
            shield._effect      = hashed_string( "GE_SpellShield" );
            shield._setByCaller = hashed_string( "Data.Magnitude" );
            shield._baseCost    = 1.0f;
            _pBook->addIngredient( shield );
        }

        void addSetByCallerEffect( const utf8* pID, EffectDurationPolicy policy, const hashed_string& attribute, const utf8* pName )
        {
            AbilityEffectDef def;
            def._id                  = hashed_string( pID );
            def._durationPolicy      = policy;
            def._duration._baseValue = 1.0f;
            AbilityEffectModifier modifier;
            modifier._attribute       = attribute;
            modifier._op              = AttributeModOp::Add;
            modifier._magnitudeSource = EffectMagnitudeSource::SetByCaller;
            modifier._setByCallerName = hashed_string( pName );
            def._listModifier.push_back( modifier );
            (void)AbilityCatalogTestAccess::addEffect( _catalog, def );
        }
    };
} // namespace

SW_TEST_CASE( SpellbookTest, CostFollowsMagnitudeAndDuration )
{
    SW_EXPECT_NEAR( 22.4f, SpellbookComponentTestAccess::computeCost( 1.0f, 50.0f, Duration::fromSeconds( 10.0f ) ), 0.1f );
    SW_EXPECT_NEAR( 13.9f, SpellbookComponentTestAccess::computeCost( 20.0f, 20.0f, Duration::zero() ), 0.1f ); // 즉시 효과는 시간 1 로 본다
}

SW_TEST_CASE( SpellbookTest, ComposeRejectsUnknownAndRepeatedEffects )
{
    SpellbookFixture fixture;
    SW_EXPECT_TRUE( fixture._pBook->compose( hashed_string( "nothing" ), 10.0f, Duration::fromSeconds( 1.0f ) ) == false );
    SW_EXPECT_TRUE( fixture._pBook->compose( hashed_string( "shield" ), 0.0f, Duration::fromSeconds( 1.0f ) ) == false );
    SW_EXPECT_TRUE( fixture._pBook->commitDraft() == false ); // 초안이 비었다
    SW_REQUIRE_TRUE( fixture._pBook->compose( hashed_string( "shield" ), 40.0f, Duration::fromSeconds( 5.0f ) ) );
    SW_EXPECT_TRUE( fixture._pBook->compose( hashed_string( "shield" ), 10.0f, Duration::fromSeconds( 1.0f ) ) == false );
    SW_REQUIRE_TRUE( fixture._pBook->commitDraft() );
    SW_EXPECT_NEAR( 0.0f, SpellbookComponentTestAccess::getDraftCount( *fixture._pBook ), 1.0e-4f );
    SW_EXPECT_NEAR( 1.0f, SpellbookComponentTestAccess::getSpellCount( *fixture._pBook ), 1.0e-4f );
}

SW_TEST_CASE( SpellbookTest, CastPaysManaAndKeepsComposedDuration )
{
    SpellbookFixture fixture;
    SW_REQUIRE_TRUE( fixture._pBook->compose( hashed_string( "shield" ), 40.0f, Duration::fromSeconds( 5.0f ) ) );
    SW_REQUIRE_TRUE( fixture._pBook->commitDraft() );
    const float32 cost = fixture._pBook->getSpellCost();

    SW_REQUIRE_TRUE( SpellbookComponentTestAccess::cast( *fixture._pBook ) );
    SW_EXPECT_NEAR( 100.0f - cost, fixture._pAbility->attributes().findBaseValue( CombatAttributes::mana() ).value_or( 0.0f ), 0.01f );
    SW_EXPECT_NEAR( 140.0f, fixture._pAbility->getAttributeValue( CombatAttributes::maxMana() ).value_or( 0.0f ), 0.01f );
    AbilitySystemComponentTestAccess::advanceTime( *fixture._pAbility, GameSeconds{ 4.0f } ); // 정의의 1 초가 아니라 만든 5 초
    SW_EXPECT_EQUAL( 1u, fixture._pAbility->effects().getCount() );
    AbilitySystemComponentTestAccess::advanceTime( *fixture._pAbility, GameSeconds{ 2.0f } );
    SW_EXPECT_EQUAL( 0u, fixture._pAbility->effects().getCount() );
}

SW_TEST_CASE( SpellbookTest, CastWithoutEnoughManaSpendsNothing )
{
    SpellbookFixture fixture;
    SW_REQUIRE_TRUE( fixture._pBook->compose( hashed_string( "shield" ), 100.0f, Duration::fromSeconds( 30.0f ) ) );
    SW_REQUIRE_TRUE( fixture._pBook->commitDraft() );
    SW_REQUIRE_TRUE( fixture._pBook->getSpellCost() > 100.0f );

    SW_EXPECT_TRUE( SpellbookComponentTestAccess::cast( *fixture._pBook ) == false );
    SW_EXPECT_NEAR( 100.0f, fixture._pAbility->attributes().findBaseValue( CombatAttributes::mana() ).value_or( 0.0f ), 0.01f );
    SW_EXPECT_EQUAL( 0u, fixture._pAbility->effects().getCount() );
}

SW_TEST_CASE( SpellbookTest, ShoutNeedsLearnedWordsAndRests )
{
    SpellbookFixture fixture;
    SpellShout       ward;
    ward._id = hashed_string( "ward" );
    for ( const float32 value : { 10.0f, 30.0f } )
    {
        SpellShoutWord word;
        word._effect      = hashed_string( "GE_SpellShield" );
        word._setByCaller = hashed_string( "Data.Magnitude" );
        word._value       = value;
        word._duration    = Duration::fromSeconds( 1.0f );
        word._cooldown    = Duration::fromSeconds( 5.0f );
        ward._listWord.push_back( word );
    }
    fixture._pBook->addShout( ward );

    SW_EXPECT_TRUE( SpellbookComponentTestAccess::shout( *fixture._pBook ) == false ); // 배운 단어가 없다
    SW_EXPECT_TRUE( fixture._pBook->learnWord( hashed_string( "nothing" ) ) == false );
    SW_REQUIRE_TRUE( fixture._pBook->learnWord( hashed_string( "ward" ) ) );
    SW_REQUIRE_TRUE( SpellbookComponentTestAccess::shout( *fixture._pBook ) );
    SW_EXPECT_NEAR( 110.0f, fixture._pAbility->getAttributeValue( CombatAttributes::maxMana() ).value_or( 0.0f ), 0.01f );
    SW_EXPECT_TRUE( SpellbookComponentTestAccess::shout( *fixture._pBook ) == false ); // 재사용 대기

    AbilitySystemComponentTestAccess::advanceTime( *fixture._pAbility, GameSeconds{ 2.0f } );
    SpellbookComponentTestAccess::advanceShoutCooldown( *fixture._pBook, GameSeconds{ 6.0f } );
    SW_REQUIRE_TRUE( fixture._pBook->learnWord( hashed_string( "ward" ) ) );
    SW_EXPECT_TRUE( fixture._pBook->learnWord( hashed_string( "ward" ) ) == false ); // 다 배웠다
    SW_REQUIRE_TRUE( SpellbookComponentTestAccess::shout( *fixture._pBook ) );
    SW_EXPECT_NEAR( 130.0f, fixture._pAbility->getAttributeValue( CombatAttributes::maxMana() ).value_or( 0.0f ), 0.01f );
}

SW_TEST_FILE_END()
