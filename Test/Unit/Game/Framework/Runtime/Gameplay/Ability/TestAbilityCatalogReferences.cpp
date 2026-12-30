// AbilityCatalogReferencesTest — 어빌리티 카탈로그의 연결 계약: 어빌리티 → 비용 · 쿨다운 이펙트, 이펙트 → 부여 어빌리티, 세트 → 어빌리티 · 이펙트가 없으면 로드 실패
// (참조 표 `engine/settings/data_catalog_references.xml`), 같은 종류 id 겹침은 XML 에서도 코드 추가 API 에서도 거절이다.
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilityCatalogTestAccess.h"

SW_TEST_FILE_BEGIN( TestAbilityCatalogReferences )

using namespace sw;

/** @brief [AbilityCatalogReferencesTest] 모든 연결이 파일 안에 있으면 읽힌다(대상이 뒤에 적혀도 된다) */
SW_TEST_CASE( AbilityCatalogReferencesTest, CleanLinksLoad )
{
    AbilityCatalog catalog;
    SW_EXPECT_TRUE( catalog.loadFromDetachedText( R"(<AbilityCatalog>
  <AbilitySet id="AS_Start"><Ability id="GA_Strike"/><Effect id="GE_Buff"/></AbilitySet>
  <Ability id="GA_Strike" class="ApplyEffects" cooldown="GE_Cooldown"/>
  <AbilityEffect id="GE_Cooldown" durationPolicy="HasDuration" duration="1"><GrantedTag tag="Cooldown.Melee"/></AbilityEffect>
  <AbilityEffect id="GE_Buff" durationPolicy="Infinite"><GrantAbility id="GA_Strike"/></AbilityEffect>
</AbilityCatalog>)",
                                                  "AbilityCatalogReferencesTest" ) );
    SW_EXPECT_NOT_NULL( catalog.findAbilitySet( "AS_Start" ) );
}

/** @brief [AbilityCatalogReferencesTest] 없는 비용 이펙트 · 부여 어빌리티 · 세트의 어빌리티 · 세트의 이펙트는 하나마다 알리고 로드가 실패한다 */
SW_TEST_CASE( AbilityCatalogReferencesTest, BrokenLinksFailTheLoad )
{
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" ); // 넷 — 같은 id 의 선언 하나가 모두 센다
    AbilityCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<AbilityCatalog>
  <Ability id="GA_Strike" class="ApplyEffects" cost="GE_Missing"/>
  <AbilityEffect id="GE_Buff" durationPolicy="Infinite"><GrantAbility id="GA_Missing"/></AbilityEffect>
  <AbilitySet id="AS_Start"><Ability id="GA_Nobody"/><Effect id="GE_Nobody"/></AbilitySet>
</AbilityCatalog>)",
                                                   "AbilityCatalogReferencesTest" ) );
}

/** @brief [AbilityCatalogReferencesTest] 한 글 안에서 같은 종류 id 를 두 번 적으면 오류이고 로드가 실패한다. 다시 읽은 글은 앞 글을 통째로 바꾸고, 코드 추가 API 는 겹친 id 를 거절하고 앞 정의를 둔다 */
SW_TEST_CASE( AbilityCatalogReferencesTest, DuplicateIDIsRejectedInTextAndCode )
{
    SW_EXPECT_LOG( "GameDataXML.DuplicateID" );
    AbilityCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<AbilityCatalog>
  <AbilityEffect id="GE_Twice" durationPolicy="HasDuration" duration="1"/>
  <AbilityEffect id="GE_Twice" durationPolicy="HasDuration" duration="2"/>
</AbilityCatalog>)",
                                                   "AbilityCatalogReferencesTest" ) ); // 실패한 로드의 내용은 쓰지 않는다(공유 캐시는 실패한 파일을 내주지 않는다)

    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<AbilityCatalog><AbilityEffect id="GE_Once" durationPolicy="HasDuration" duration="1"/></AbilityCatalog>)", "first" ) );
    const shared_ptr<const AbilityEffectDef> pFirst = catalog.findEffect( "GE_Once" );
    SW_REQUIRE_NOT_NULL( pFirst );
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<AbilityCatalog><AbilityEffect id="GE_Once" durationPolicy="HasDuration" duration="2"/></AbilityCatalog>)", "second" ) ); // 뒤 글이 이긴다
    SW_EXPECT_TRUE( catalog.findEffect( "GE_Once" ) != pFirst );

    const shared_ptr<const AbilityEffectDef>           pSecond = catalog.findEffect( "GE_Once" );
    const expected<shared_ptr<const AbilityEffectDef>> added   = AbilityCatalogTestAccess::addEffect( catalog, *pSecond );
    SW_REQUIRE_FALSE( added.has_value() );
    SW_EXPECT_TRUE( added.error().type() == Error::Type::AlreadyExists );
    SW_EXPECT_TRUE( catalog.findEffect( "GE_Once" ) == pSecond );

    AbilityDef ability;
    ability._id = "GA_Twice";
    SW_EXPECT_TRUE( AbilityCatalogTestAccess::addAbility( catalog, ability ).has_value() );
    SW_EXPECT_FALSE( AbilityCatalogTestAccess::addAbility( catalog, ability ).has_value() );
    AbilitySetDef abilitySet;
    abilitySet._id = "AS_Twice";
    SW_EXPECT_TRUE( AbilityCatalogTestAccess::addAbilitySet( catalog, abilitySet ).has_value() );
    SW_EXPECT_FALSE( AbilityCatalogTestAccess::addAbilitySet( catalog, abilitySet ).has_value() );
    SW_EXPECT_FALSE( AbilityCatalogTestAccess::addAbility( catalog, AbilityDef{} ).has_value() ); // 빈 id
}

/** @brief [AbilityCatalogTest] 부여 태그가 없거나 즉시인 쿨다운 이펙트를 쓰는 어빌리티는 카탈로그를 파일째 거절한다 — 받으면 `isOnCooldown` 이 늘 거짓이라 연타가 된다(감사 G-8) */
SW_TEST_CASE( AbilityCatalogTest, CooldownEffectWithoutGrantedTagIsRejected )
{
    SW_EXPECT_LOG( "AbilityCatalog.CooldownEffectGrantsNoTag" );
    SW_EXPECT_LOG( "AbilityCatalog.AbilityInvalidFieldsSkipped" );
    AbilityCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<AbilityCatalog>
  <AbilityEffect id="GE_NoTag" durationPolicy="HasDuration" duration="1"/>
  <Ability id="GA_Spam" class="ApplyEffects" cooldown="GE_NoTag"/>
</AbilityCatalog>)",
                                                   "AbilityCatalogTest" ) );
    SW_EXPECT_NULL( catalog.findAbility( "GA_Spam" ) );

    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<AbilityCatalog>
  <AbilityEffect id="GE_Tagged" durationPolicy="HasDuration" duration="1"><GrantedTag tag="Cooldown.Skill.Heal"/></AbilityEffect>
  <Ability id="GA_Good" class="ApplyEffects" cooldown="GE_Tagged"/>
</AbilityCatalog>)",
                                                   "AbilityCatalogTest" ) );
    SW_EXPECT_NOT_NULL( catalog.findAbility( "GA_Good" ) );
}

/** @brief [AbilityCatalogTest] 주기를 0 이하로 적거나 즉시 이펙트에 적은 이펙트는 읽기 오류이고 카탈로그를 파일째 거절한다 — 조용히 주기 없음 · 매 프레임이 되지 않는다(감사 G-8) */
SW_TEST_CASE( AbilityCatalogTest, NonPositivePeriodIsRejected )
{
    SW_EXPECT_LOG( "AbilityCatalog.EffectPeriodInvalid" ); // 둘 — 같은 id 의 선언 하나가 모두 센다
    AbilityCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<AbilityCatalog>
  <AbilityEffect id="GE_ZeroPeriod" durationPolicy="Infinite" period="0"/>
  <AbilityEffect id="GE_InstantPeriod" durationPolicy="Instant" period="1"/>
</AbilityCatalog>)",
                                                   "AbilityCatalogTest" ) );
    SW_EXPECT_NULL( catalog.findEffect( "GE_ZeroPeriod" ) );
    SW_EXPECT_NULL( catalog.findEffect( "GE_InstantPeriod" ) );

    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<AbilityCatalog><AbilityEffect id="GE_Regen" durationPolicy="Infinite" period="1"/></AbilityCatalog>)", "AbilityCatalogTest" ) );
    SW_EXPECT_NOT_NULL( catalog.findEffect( "GE_Regen" ) );
}

/** @brief [AbilityCatalogTest] 세트의 어트리뷰트가 적은 범위 끝만 값을 갖고, 적지 않은 끝은 빈 값(제한 없음)이다 */
SW_TEST_CASE( AbilityCatalogTest, UnwrittenAttributeRangeEndStaysEmpty )
{
    AbilityCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<AbilityCatalog>
  <AbilitySet id="AS_Range"><AttributeSet class="Generic"><Attribute name="Health" base="10" min="0"/><Attribute name="Mana" base="5"/></AttributeSet></AbilitySet>
</AbilityCatalog>)",
                                                   "AbilityCatalogTest" ) );
    const AbilitySetDef* const pSet = catalog.findAbilitySet( "AS_Range" );
    SW_REQUIRE_NOT_NULL( pSet );
    SW_REQUIRE_TRUE( pSet->_listAttributeSet.size() == 1 );
    const vector<AbilitySetAttributeEntry>& listAttribute = pSet->_listAttributeSet[0]._listAttribute;
    SW_REQUIRE_TRUE( listAttribute.size() == 2 );
    SW_EXPECT_TRUE( listAttribute[0]._minValue.has_value() );
    SW_EXPECT_FALSE( listAttribute[0]._maxValue.has_value() );
    SW_EXPECT_FALSE( listAttribute[1]._minValue.has_value() || listAttribute[1]._maxValue.has_value() );
}

/** @brief [AbilityCatalogTest] 모디파이어 · 실행 계산이 깨진 이펙트는 그 부분만 빼고 남지 않는다 — 피해 이펙트가 조용히 아무것도 하지 않게 된다 */
SW_TEST_CASE( AbilityCatalogTest, BrokenModifierOrExecutionRejectsTheEffect )
{
    SW_EXPECT_LOG( "AbilityCatalog.EffectSetByCallerModifierNo" );
    SW_EXPECT_LOG( "AbilityCatalog.EffectAttributeBasedModifierNo" );
    SW_EXPECT_LOG( "AbilityCatalog.EffectModifierUnknownFrom" );
    SW_EXPECT_LOG( "AbilityCatalog.EffectUsesExecutionClass" );
    AbilityCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<AbilityCatalog>
  <AbilityEffect id="GE_NoCaller" durationPolicy="Instant"><Modifier attribute="Health" op="Add" source="SetByCaller"/></AbilityEffect>
  <AbilityEffect id="GE_NoBacking" durationPolicy="Instant"><Modifier attribute="Health" op="Add" source="AttributeBased"/></AbilityEffect>
  <AbilityEffect id="GE_BadFrom" durationPolicy="Instant"><Modifier attribute="Health" op="Add" magnitude="1" from="Taget"/></AbilityEffect>
  <AbilityEffect id="GE_BadExecution" durationPolicy="Instant"><Execution class="Damge"/></AbilityEffect>
</AbilityCatalog>)",
                                                   "AbilityCatalogTest" ) );
    SW_EXPECT_NULL( catalog.findEffect( "GE_NoCaller" ) );
    SW_EXPECT_NULL( catalog.findEffect( "GE_NoBacking" ) );
    SW_EXPECT_NULL( catalog.findEffect( "GE_BadFrom" ) );
    SW_EXPECT_NULL( catalog.findEffect( "GE_BadExecution" ) );
}

/** @brief [AbilityCatalogTest] 데이터가 적는 실행 계산의 이름이다 — 이름이 바뀌거나 등록 줄이 빠지면 그 카탈로그가 읽히지 않는다 */
SW_TEST_CASE( AbilityCatalogTest, ExecutionNamesStayTheSame )
{
    SW_EXPECT_EQUAL( string( "Damage" ), AbilityExecutionRegistry::joinNames() );
}

/** @brief [AbilityCatalogTest] 세트의 어트리뷰트 범위가 뒤바뀌면(min > max) 맞바꾸지 않고 카탈로그를 파일째 거절한다 */
SW_TEST_CASE( AbilityCatalogTest, InvertedAttributeRangeIsRejected )
{
    SW_EXPECT_LOG( "AbilityCatalog.AbilitySetAttributeRangeInverted" );
    AbilityCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<AbilityCatalog>
  <AbilitySet id="AS_Inverted"><AttributeSet class="Generic"><Attribute name="Health" base="10" min="100" max="0"/></AttributeSet></AbilitySet>
</AbilityCatalog>)",
                                                   "AbilityCatalogTest" ) );
    SW_EXPECT_NULL( catalog.findAbilitySet( "AS_Inverted" ) );

    AbilitySetAttributeEntry inverted;
    inverted._attribute = "Health";
    inverted._minValue  = 100.0f;
    inverted._maxValue  = 0.0f;
    AbilitySetDef codeSet;
    codeSet._id = "AS_CodeInverted";
    codeSet._listAttributeSet.push_back( AbilitySetAttributeSetEntry{} );
    codeSet._listAttributeSet.back()._className = "Generic";
    codeSet._listAttributeSet.back()._listAttribute.push_back( inverted );
    const expected<int32> added = AbilityCatalogTestAccess::addAbilitySet( catalog, codeSet ); // 코드로 더하는 길도 같은 규칙이다
    SW_REQUIRE_FALSE( added.has_value() );
    SW_EXPECT_TRUE( added.error().type() == Error::Type::InvalidArgument );
}

/** @brief [AbilityClassRegistryTest] 이미 있는 어빌리티 · 어트리뷰트 세트 클래스 이름은 거절하고(앞의 것이 남는다), 내린 이름은 다시 올릴 수 있다 — 게임 기능이 켜고 끌 때의 길 */
SW_TEST_CASE( AbilityClassRegistryTest, DuplicateClassIsRejectedUntilReleased )
{
    SW_EXPECT_LOG( "Registration.DuplicateName" ); // 둘 — 같은 id 의 선언 하나가 모두 센다
    AbilityClassRegistry classes;
    SW_EXPECT_FALSE( classes.registerAbilityClass<ApplyEffectsAbility>( "ApplyEffects" ).isActive() ); // 기본 등록이 이미 있다
    SW_EXPECT_FALSE( classes.registerAttributeSetClass<AttributeSet>( "Combat" ).isActive() );
    Subscription ability = classes.registerAbilityClass<ApplyEffectsAbility>( "KitStrike" );
    Subscription set     = classes.registerAttributeSetClass<AttributeSet>( "KitStats" );
    SW_EXPECT_TRUE( ability.isActive() && set.isActive() );
    ability.reset();
    set.reset();
    SW_EXPECT_FALSE( classes.hasAbilityClass( "KitStrike" ) );
    ability = classes.registerAbilityClass<ApplyEffectsAbility>( "KitStrike" );
    set     = classes.registerAttributeSetClass<AttributeSet>( "KitStats" );
    SW_EXPECT_TRUE( ability.isActive() && set.isActive() );
}

SW_TEST_FILE_END()
