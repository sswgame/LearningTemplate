// AbilityCatalogReferencesTest — 어빌리티 카탈로그의 연결 계약: 어빌리티 → 비용 · 쿨다운 이펙트, 이펙트 → 부여 어빌리티, 세트 → 어빌리티 · 이펙트가 없으면 로드 실패
// (참조 표 `engine/settings/data_catalog_references.xml`), 같은 종류 id 겹침은 XML 에서도 코드 추가 API 에서도 거절이다.
#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/GameData/GamePackDataUtil.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCueItemDef.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"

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

/**
 * @brief [AbilityCatalogTest] 큐 항목이 읽는 에셋은 모두 함께 읽을 에셋으로 나오고(연출이라 서버는 비운다), 접미사 없이 매니페스트로만 선언된 카탈로그 파일도 제 캐시가 받는다.
 *        받지 않으면 미리 읽기가 바이트만 읽고 버려 큐가 처음 난 프레임이 프리팹을 동기로 읽었다
 */
SW_TEST_CASE( AbilityCatalogTest, PreloadFollowsCueItems )
{
    AbilityCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<AbilityCatalog>
  <AbilityCue tag="AbilityCue.Hit"><Item type="Sound" event="GimmickBreak"/><Item type="Prefab" prefab="engine/prefabs/cue_spark.prefab.xml"/></AbilityCue>
  <AbilityCue tag="AbilityCue.Hit.Fire"><Item type="VFX" effect="engine/vfx/footstep/dust.vfx.xml"/></AbilityCue>
</AbilityCatalog>)",
                                                   "AbilityCatalogTest" ) );
    vector<string> listPath;
    catalog.collectReferencedAssetPaths( listPath );
    const vector<string> listExpected = build::kWithClientCode ? vector<string>{ "engine/prefabs/cue_spark.prefab.xml", "engine/vfx/footstep/dust.vfx.xml" } : vector<string>{};
    SW_EXPECT_TRUE( listPath == listExpected );

    string path;
    SW_REQUIRE_TRUE( GamePackDataUtil::tryMakeTypePath( "common", AbilityCatalog::kDataType, path ).has_value() );
    SW_EXPECT_TRUE( SharedAssetCacheLookup::isPathOfType( path, AbilityCatalog::kAssetType ) );
    SW_REQUIRE_TRUE( GamePackDataUtil::tryMakeTypePath( "common", "items", path ).has_value() );
    SW_EXPECT_FALSE( SharedAssetCacheLookup::isPathOfType( path, AbilityCatalog::kAssetType ) );
}

/** @brief [AbilityCatalogTest] 큐의 항목은 적은 차례대로 읽히고, 다른 큐를 부르는 항목은 파일 뒤쪽의 큐에도 이어진다 */
SW_TEST_CASE( AbilityCatalogTest, CueItemsKeepTheirOrderAndLink )
{
    AbilityCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<AbilityCatalog>
  <AbilityCue tag="AbilityCue.Hit">
    <Item type="CameraShake" amplitude="0.2" duration="0.5" radius="20" delay="0.25" onRemoved="true"/>
    <Item type="Cue" tag="AbilityCue.Hit.Fire"/>
  </AbilityCue>
  <AbilityCue tag="AbilityCue.Hit.Fire"><Item type="Sound" event="GimmickBreak"/></AbilityCue>
</AbilityCatalog>)",
                                                   "AbilityCatalogTest" ) );
    const optional<TagID> hitTag = TagRegistry::find( "AbilityCue.Hit" );
    SW_REQUIRE_TRUE( hitTag.has_value() );
    const AbilityCueDef* const pHit = catalog.findCue( *hitTag );
    SW_REQUIRE_NOT_NULL( pHit );
    SW_REQUIRE_EQUAL( size_t{ 2 }, pHit->_listItem.size() );
    SW_EXPECT_TRUE( pHit->_listItem[0]->_head._type == hashed_string( "CameraShake" ) );
    SW_EXPECT_TRUE( pHit->_listItem[0]->_head._delay == Duration::fromSeconds( 0.25 ) );
    SW_EXPECT_TRUE( pHit->_listItem[0]->_head._bOnRemoved );
    SW_EXPECT_NULL( pHit->_listItem[0]->_pLinkedCue );
    SW_REQUIRE_NOT_NULL( pHit->_listItem[1]->_pLinkedCue );
    SW_EXPECT_EQUAL( size_t{ 1 }, pHit->_listItem[1]->_pLinkedCue->_listItem.size() );
}

/** @brief [AbilityCatalogTest] 큐끼리 돌아오는 순환은 읽기 오류다 — 자기를 부르는 것, 둘이 맞부르는 것, 조상 태그의 정의로 이어져 돌아오는 것 모두 카탈로그를 파일째 거절한다 */
SW_TEST_CASE( AbilityCatalogTest, CueCycleIsRejected )
{
    SW_EXPECT_LOG( "AbilityCatalog.GameplayCueCycle" ); // 셋 — 같은 id 의 선언 하나가 모두 센다
    for ( const utf8* pXML : { R"(<AbilityCatalog><AbilityCue tag="AbilityCue.Hit"><Item type="Cue" tag="AbilityCue.Hit"/></AbilityCue></AbilityCatalog>)",
                               R"(<AbilityCatalog><AbilityCue tag="AbilityCue.Hit"><Item type="Cue" tag="Explosion"/></AbilityCue><AbilityCue tag="Explosion"><Item type="Cue" tag="AbilityCue.Hit"/></AbilityCue></AbilityCatalog>)",
                               R"(<AbilityCatalog><AbilityCue tag="AbilityCue.Hit"><Item type="Cue" tag="AbilityCue.Hit.Fire"/></AbilityCue></AbilityCatalog>)" } )
    {
        AbilityCatalog catalog;
        SW_EXPECT_FALSE( catalog.loadFromDetachedText( pXML, "AbilityCatalogTest" ) );
    }
}

/** @brief [AbilityCatalogTest] 끝 효과가 돌아오는 순환 · 없는 대상 · 즉시 이펙트의 끝 효과 · 빠진 `reason` · 틀린 조건식은 카탈로그를 파일째 거절한다 */
SW_TEST_CASE( AbilityCatalogTest, BrokenEndEffectsAreRejected )
{
    SW_EXPECT_LOG( "AbilityCatalog.EffectEndCycle" ); // 둘 — 같은 id 의 선언 하나가 모두 센다
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_LOG( "AbilityCatalog.EffectInstantButGrantAbility" );
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    SW_EXPECT_LOG( "AbilityCatalog.EffectInvalidFieldsSkipped" );
    SW_EXPECT_LOG( "AbilityCatalog.InvalidCondition" );
    for ( const utf8* pXML : { R"(<AbilityCatalog><AbilityEffect id="GE_Self" durationPolicy="HasDuration" duration="1"><OnEnd id="GE_Self" reason="Expired"/></AbilityEffect></AbilityCatalog>)",
                               R"(<AbilityCatalog><AbilityEffect id="GE_A" durationPolicy="HasDuration" duration="1"><OnEnd id="GE_B" reason="Expired"/></AbilityEffect><AbilityEffect id="GE_B" durationPolicy="Infinite"><OnEnd id="GE_A" reason="Removed"/></AbilityEffect></AbilityCatalog>)",
                               R"(<AbilityCatalog><AbilityEffect id="GE_A" durationPolicy="Infinite"><OnEnd id="GE_Missing" reason="Removed"/></AbilityEffect></AbilityCatalog>)",
                               R"(<AbilityCatalog><AbilityEffect id="GE_A" durationPolicy="Instant"><OnEnd id="GE_B" reason="Expired"/></AbilityEffect><AbilityEffect id="GE_B" durationPolicy="Infinite"/></AbilityCatalog>)",
                               R"(<AbilityCatalog><AbilityEffect id="GE_A" durationPolicy="Infinite"><OnEnd id="GE_B"/></AbilityEffect><AbilityEffect id="GE_B" durationPolicy="Infinite"/></AbilityCatalog>)",
                               R"(<AbilityCatalog><AbilityEffect id="GE_A" durationPolicy="Infinite"><OnEnd id="GE_B" reason="Removed" when="tag("/></AbilityEffect><AbilityEffect id="GE_B" durationPolicy="Infinite"/></AbilityCatalog>)" } )
    {
        AbilityCatalog catalog;
        SW_EXPECT_FALSE( catalog.loadFromDetachedText( pXML, "AbilityCatalogTest" ) );
    }
}

/** @brief [AbilityCatalogTest] 정의가 없는 큐를 부르는 항목은 읽기 오류다 */
SW_TEST_CASE( AbilityCatalogTest, CueLinkWithoutADefinitionIsRejected )
{
    SW_EXPECT_LOG( "AbilityCatalog.GameplayCueLinkMissing" );
    AbilityCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<AbilityCatalog><AbilityCue tag="AbilityCue.Hit"><Item type="Cue" tag="Explosion"/></AbilityCue></AbilityCatalog>)", "AbilityCatalogTest" ) );
}

/** @brief [AbilityCatalogTest] 틀린 큐 항목은 하나마다 알리고 큐를 넣지 않는다 — 없는 종류 · 빠진 인자 · 듣지 않을 칸 · 틀린 조건식 · 항목 없는 큐 */
SW_TEST_CASE( AbilityCatalogTest, BrokenCueItemsAreRejected )
{
    struct BrokenItem
    {
        const utf8* _pLogID;
        const utf8* _pItemXML;
    };
    static constexpr BrokenItem kArrItem[] = {
        {           "AbilityCueItem.UnknownType",                                                       R"(<Item type="Fireworks"/>)"},
        {      "AbilityCueItem.InvalidArguments",                                        R"(<Item type="CameraShake" amplitude="0.2"/>)"},
        {      "AbilityCueItem.LinkIgnoresField",              R"(<Item type="Cue" tag="AbilityCue.Hit.Fire" lifetime="1"/>)"},
        {   "AbilityCueItem.SurfaceItemAttached", R"(<Item type="Decal" prefab="engine/prefabs/cue_spark.prefab.xml" size="1" depth="1" attach="true"/>)"},
        {   "AbilityCueItem.LifetimeNotPositive",                                R"(<Item type="Light" intensity="1" lifetime="0"/>)"},
        {"AbilityCueItem.PostProcessWithoutValue",                                              R"(<Item type="PostProcess" weight="1"/>)"},
        {   "AbilityCueItem.InvalidCondition",                                  R"(<Item type="Light" intensity="1" when="tag("/>)"},
        { "AbilityCatalog.GameplayCueWithoutItem",                                                                                      ""},
    };
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" ); // 흔들림의 길이
    SW_EXPECT_LOG( "AbilityCatalog.GameplayCueInvalidItem" );
    for ( const BrokenItem& item : kArrItem )
    {
        SW_EXPECT_LOG( item._pLogID );
        StringBuilder<constant::buffer::kMax512> text;
        text.appendFormat( R"(<AbilityCatalog><AbilityCue tag="AbilityCue.Hit">%#</AbilityCue></AbilityCatalog>)", item._pItemXML );
        AbilityCatalog catalog;
        SW_EXPECT_FALSE( catalog.loadFromDetachedText( text.view(), "AbilityCatalogTest" ) );
        SW_EXPECT_EQUAL( 0u, catalog.getCueCount() );
    }
}

/** @brief [AbilityCatalogTest] 데이터가 적는 큐 항목 종류의 이름이다 — 이름이 바뀌거나 등록 줄이 빠지면 그 카탈로그가 읽히지 않는다 */
SW_TEST_CASE( AbilityCatalogTest, CueItemNamesStayTheSame )
{
    SW_EXPECT_EQUAL( string( "CameraShake, Cue, Decal, Haptic, HitStop, Light, PostProcess, Prefab, Sound, VFX" ), AbilityCueItemRegistry::joinNames() );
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

/** @brief [AbilityCatalogTest] 이펙트 · 어빌리티 · 세트의 자식 줄이 종류마다 제 칸에 들어갑니다. 실행 계산의 세 인자는 한 번 돌려 확인합니다. */
SW_TEST_CASE( AbilityCatalogTest, EveryChildRowIsRead )
{
    AbilityCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<AbilityCatalog>
  <AbilityEffect id="GE_Full" durationPolicy="Infinite">
    <Modifier attribute="Health" op="Add" magnitude="2" perLevel="1" table="3,4"/>
    <AssetTag tag="State.Burning"/>
    <GrantedTag tag="Cooldown.Melee"/>
    <RequiredTag tag="Ability.Skill.Heal"/>
    <BlockedTag tag="Ability.Skill.Nova"/>
    <RemoveEffectsWithTag tag="Ability.Skill.Fireball"/>
    <Cue tag="AbilityCue.Hit.Fire"/>
    <OngoingRequiredTag tag="Ability.Attack.Melee"/>
    <GrantAbility id="GA_Full"/>
  </AbilityEffect>
  <AbilityEffect id="GE_Hit" durationPolicy="Instant"><Execution class="Damage" setByCaller="Raw" attackPowerCoefficient="0.5" base="3"/></AbilityEffect>
  <Ability id="GA_Full" class="ApplyEffects" cooldown="GE_Full">
    <AbilityTag tag="Ability.Skill.Fireball"/>
    <CancelTag tag="Ability.Skill.Heal"/>
    <BlockTag tag="Ability.Skill.Nova"/>
    <OwnedTag tag="State.Burning"/>
    <RequiredTag tag="Ability.Attack.Melee"/>
    <BlockedTag tag="Ability.Movement.Dash"/>
    <TriggerTag tag="AbilityCue.Hit.Fire"/>
    <OwnedTagTrigger tag="Cooldown.Melee"/>
    <Param name="projectile" text="arena_bolt"/>
    <Param name="range" value="6"/>
  </Ability>
  <AbilitySet id="AS_Full">
    <AttributeSet class="Generic"><Attribute name="Health" base="10" min="1" max="20"/></AttributeSet>
    <Ability id="GA_Full" level="2" input="3"/>
    <Effect id="GE_Full" level="4"/>
    <Tag tag="State.Burning"/>
  </AbilitySet>
</AbilityCatalog>)",
                                                  "AbilityCatalogTest" ) );
    const auto holds = []( const TagContainer& tags, const utf8* pTag )
    {
        const optional<TagID> tag = TagRegistry::find( pTag );
        return tag.has_value() && tags.getTagCount() == 1 && tags.hasTag( *tag, TagMatch::Exact );
    };

    const shared_ptr<const AbilityEffectDef> pEffect = catalog.findEffect( "GE_Full" );
    SW_REQUIRE_NOT_NULL( pEffect );
    SW_REQUIRE_TRUE( pEffect->_listModifier.size() == 1 );
    const AbilityEffectModifier& modifier = pEffect->_listModifier[0];
    SW_EXPECT_TRUE( modifier._attribute == hashed_string( "Health" ) );
    SW_EXPECT_NEAR( 2.0f, modifier._scalableMagnitude._baseValue, MathUtil::kCoarseEpsilon );
    SW_EXPECT_NEAR( 1.0f, modifier._scalableMagnitude._perLevel, MathUtil::kCoarseEpsilon );
    SW_REQUIRE_TRUE( modifier._scalableMagnitude._listValue.size() == 2 );
    SW_EXPECT_NEAR( 4.0f, modifier._scalableMagnitude._listValue[1], MathUtil::kCoarseEpsilon );
    SW_EXPECT_TRUE( holds( pEffect->_assetTags, "State.Burning" ) );
    SW_EXPECT_TRUE( holds( pEffect->_grantedTags, "Cooldown.Melee" ) );
    SW_EXPECT_TRUE( holds( pEffect->_applicationRequiredTags, "Ability.Skill.Heal" ) );
    SW_EXPECT_TRUE( holds( pEffect->_applicationBlockedTags, "Ability.Skill.Nova" ) );
    SW_EXPECT_TRUE( holds( pEffect->_removeEffectsWithTags, "Ability.Skill.Fireball" ) );
    SW_EXPECT_TRUE( holds( pEffect->_cueTags, "AbilityCue.Hit.Fire" ) );
    SW_EXPECT_TRUE( holds( pEffect->_ongoingRequiredTags, "Ability.Attack.Melee" ) );
    SW_REQUIRE_TRUE( pEffect->_listGrantedAbility.size() == 1 );
    SW_EXPECT_TRUE( pEffect->_listGrantedAbility[0] == hashed_string( "GA_Full" ) );

    const AbilityDef* const pAbility = catalog.findAbility( "GA_Full" );
    SW_REQUIRE_NOT_NULL( pAbility );
    SW_EXPECT_TRUE( holds( pAbility->_abilityTags, "Ability.Skill.Fireball" ) );
    SW_EXPECT_TRUE( holds( pAbility->_cancelAbilitiesWithTags, "Ability.Skill.Heal" ) );
    SW_EXPECT_TRUE( holds( pAbility->_blockAbilitiesWithTags, "Ability.Skill.Nova" ) );
    SW_EXPECT_TRUE( holds( pAbility->_activationOwnedTags, "State.Burning" ) );
    SW_EXPECT_TRUE( holds( pAbility->_activationRequiredTags, "Ability.Attack.Melee" ) );
    SW_EXPECT_TRUE( holds( pAbility->_activationBlockedTags, "Ability.Movement.Dash" ) );
    SW_EXPECT_TRUE( holds( pAbility->_triggerEventTags, "AbilityCue.Hit.Fire" ) );
    SW_EXPECT_TRUE( holds( pAbility->_ownedTagTriggerTags, "Cooldown.Melee" ) );
    const auto name = pAbility->_mapNameParameter.find( hashed_string( "projectile" ) );
    SW_REQUIRE_TRUE( name != pAbility->_mapNameParameter.end() );
    SW_EXPECT_TRUE( name->second == hashed_string( "arena_bolt" ) );
    const auto range = pAbility->_mapParameter.find( hashed_string( "range" ) );
    SW_REQUIRE_TRUE( range != pAbility->_mapParameter.end() );
    SW_EXPECT_NEAR( 6.0f, range->second, MathUtil::kCoarseEpsilon );

    const AbilitySetDef* const pSet = catalog.findAbilitySet( "AS_Full" );
    SW_REQUIRE_NOT_NULL( pSet );
    SW_REQUIRE_TRUE( pSet->_listAttributeSet.size() == 1 && pSet->_listAbility.size() == 1 && pSet->_listEffect.size() == 1 );
    SW_EXPECT_TRUE( pSet->_listAttributeSet[0]._className == hashed_string( "Generic" ) );
    SW_REQUIRE_TRUE( pSet->_listAttributeSet[0]._listAttribute.size() == 1 );
    const AbilitySetAttributeEntry& attribute = pSet->_listAttributeSet[0]._listAttribute[0];
    SW_EXPECT_TRUE( attribute._attribute == hashed_string( "Health" ) );
    SW_EXPECT_NEAR( 10.0f, attribute._baseValue, MathUtil::kCoarseEpsilon );
    SW_REQUIRE_TRUE( attribute._minValue.has_value() && attribute._maxValue.has_value() );
    SW_EXPECT_NEAR( 1.0f, *attribute._minValue, MathUtil::kCoarseEpsilon );
    SW_EXPECT_NEAR( 20.0f, *attribute._maxValue, MathUtil::kCoarseEpsilon );
    SW_EXPECT_TRUE( pSet->_listAbility[0]._abilityID == hashed_string( "GA_Full" ) );
    SW_EXPECT_EQUAL( 2, pSet->_listAbility[0]._level );
    SW_EXPECT_EQUAL( 3, pSet->_listAbility[0]._inputID );
    SW_EXPECT_TRUE( pSet->_listEffect[0]._effectID == hashed_string( "GE_Full" ) );
    SW_EXPECT_EQUAL( 4, pSet->_listEffect[0]._level );
    SW_EXPECT_TRUE( holds( pSet->_looseTags, "State.Burning" ) );

    const shared_ptr<const AbilityEffectDef> pHit = catalog.findEffect( "GE_Hit" );
    SW_REQUIRE_NOT_NULL( pHit );
    SW_REQUIRE_TRUE( pHit->_listExecution.size() == 1 );
    GameObjectManager       manager;
    GameObject*             pObject    = manager.createGameObject( hashed_string( "Target" ) );
    AbilitySystemComponent* pAbilities = pObject->addComponent<AbilitySystemComponent>();
    AbilityEffectSpec       spec;
    spec._mapSourceAttribute.insert_or_assign( CombatAttributes::attackPower(), 4.0f );
    spec.setSetByCallerMagnitude( hashed_string( "Raw" ), 10.0f );
    vector<EvaluatedModifier> listEvaluated;
    pHit->_listExecution[0]->execute( AbilityEffectExecutionParams{ &spec, pAbilities, 1 }, listEvaluated );
    SW_REQUIRE_TRUE( listEvaluated.size() == 1 );
    SW_EXPECT_NEAR( 15.0f, listEvaluated[0]._magnitude, MathUtil::kCoarseEpsilon ); // 3 + 4 x 0.5 + 10, 방어 없음
}

/** @brief [AbilityCatalogTest] 모르는 자식 줄(`<Modifer>`)은 조용히 버리지 않고 카탈로그를 파일째 거절합니다. */
SW_TEST_CASE( AbilityCatalogTest, UnknownChildRowIsRejected )
{
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    SW_EXPECT_LOG( "AbilityCatalog.EffectInvalidFieldsSkipped" );
    AbilityCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<AbilityCatalog><AbilityEffect id="GE_Typo" durationPolicy="Infinite"><Modifer attribute="Health" op="Add"/></AbilityEffect></AbilityCatalog>)",
                                                   "AbilityCatalogTest" ) );
    SW_EXPECT_NULL( catalog.findEffect( "GE_Typo" ) );
}

/** @brief [AbilityClassRegistryTest] 이미 있는 어빌리티 · 어트리뷰트 세트 클래스 이름은 거절하고(앞의 것이 남는다), 내린 이름은 다시 올릴 수 있다 — 게임 기능이 켜고 끌 때의 길 */
SW_TEST_CASE( AbilityCatalogTest, RepeatedParamNameIsRejected )
{
    SW_EXPECT_LOG( "XMLFields.RepeatedKey" );
    SW_EXPECT_LOG( "AbilityCatalog.AbilityInvalidFieldsSkipped" );
    AbilityCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText(
        R"(<AbilityCatalog><Ability id="GA_Twice" class="ApplyEffects"><Param name="range" value="6"/><Param name="range" text="far"/></Ability></AbilityCatalog>)", "AbilityCatalogTest" ) );
}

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
