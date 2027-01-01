#include "pch.h"

#include "Core/Time/Duration.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Character/Movement/MovementConstraint.h"
#include "Game/Framework/Runtime/Gameplay/Ability/Ability.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEffectDef.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AttributeSet.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"
#include "Game/Framework/Runtime/Gameplay/Ability/TagCountContainer.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Engine/Animation/Component/PlanarSkinComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilityTestAccess.h"

SW_TEST_FILE_BEGIN( TestAbilitySystem )

using namespace sw;

namespace
{
    /** @brief 불린 횟수를 세는 어빌리티입니다. */
    class CountingAbility final : public Ability
    {
    public:
        uint32 _activatedCount{ 0 };
        uint32 _endedCount{ 0 };
        uint32 _cancelledCount{ 0 };
        uint32 _pressedCount{ 0 };
        uint32 _releasedCount{ 0 };
        uint32 _tickCount{ 0 };
        uint32 _grantedCount{ 0 };
        uint32 _removedCount{ 0 };
        uint8  _bEndAtOnce        : 1;
        uint8  _bCommitOnActivate : 1;
        uint8  _bReject           : 1;

        CountingAbility()
            : _bEndAtOnce{ SW_FALSE }
            , _bCommitOnActivate{ SW_FALSE }
            , _bReject{ SW_FALSE }
        {
        }

        bool canActivateAbility( const AbilityEventData* pTriggerEvent ) const override
        {
            (void)pTriggerEvent;
            return _bReject == SW_FALSE;
        }
        void activateAbility( const AbilityEventData* pTriggerEvent ) override
        {
            (void)pTriggerEvent;
            ++_activatedCount;
            if ( _bCommitOnActivate == SW_TRUE )
                (void)AbilityTestAccess::commitAbility( *this );
            if ( _bEndAtOnce == SW_TRUE )
                AbilityTestAccess::endAbility( *this );
        }
        void onEndAbility( bool bWasCancelled ) override
        {
            ++_endedCount;
            _cancelledCount += bWasCancelled ? 1u : 0u;
        }
        void onTickAbility( float32 deltaTime ) override
        {
            (void)deltaTime;
            ++_tickCount;
        }
        void onGranted() override { ++_grantedCount; }
        void onRemoved() override { ++_removedCount; }
        void onInputPressed() override { ++_pressedCount; }
        void onInputReleased() override { ++_releasedCount; }
    };

    /** @brief 발동하자마자 지연 0 작업을 겁니다. */
    class ZeroDelayAbility final : public Ability
    {
    public:
        AbilityTask* _pReturned{ nullptr };
        uint32       _finishedCount{ 0 };

        void activateAbility( const AbilityEventData* pTriggerEvent ) override
        {
            (void)pTriggerEvent;
            _pReturned = AbilityTestAccess::waitDelay( *this, Duration::zero(), SW_DELEGATE_METHOD( Delegate<void()>, &ZeroDelayAbility::handleDelayFinished, this ) );
        }
        void handleDelayFinished() { ++_finishedCount; }
    };

    /** @brief 어트리뷰트 세트를 붙인 오브젝트 하나입니다. */
    struct AbilityFixture
    {
        GameObjectManager       _manager;
        AbilitySystemComponent* _pAbilities{ nullptr };
        AttributeSet*           _pSet{ nullptr };

        static inline const hashed_string kHealth{ "Health" };
        static inline const hashed_string kMaxHealth{ "MaxHealth" };
        static inline const hashed_string kMana{ "Mana" };
        static inline const hashed_string kPower{ "Power" };

        AbilityFixture()
            : _pAbilities{ _manager.createGameObject( hashed_string( "Hero" ) )->addComponent<AbilitySystemComponent>() }
        {
            unique_ptr<AttributeSet> pSet = make_unique<AttributeSet>();
            pSet->defineAttribute( kHealth, 100.0f );
            pSet->defineAttribute( kMaxHealth, 100.0f );
            pSet->defineAttribute( kMana, 50.0f );
            pSet->defineAttribute( kPower, 10.0f );
            _pSet = AbilitySystemComponentTestAccess::addAttributeSet( *_pAbilities, std::move( pSet ) );
        }

        float32 current( const hashed_string& name ) const { return _pAbilities->getAttributeValue( name ).value_or( -9999.0f ); }
        float32 base( const hashed_string& name ) const { return _pAbilities->attributes().findBaseValue( name ).value_or( -9999.0f ); }

        ActiveEffectHandle apply( const shared_ptr<AbilityEffectDef>& pDef, int32 level = 1 ) const { return _pAbilities->applyEffectSpecToSelf( _pAbilities->makeOutgoingSpec( pDef, level ) ); }

        CountingAbility& give( const AbilityDef& config = {}, int32 inputID = AbilitySpecHandle::kNoInputID ) const
        {
            unique_ptr<CountingAbility> pAbility = make_unique<CountingAbility>();
            CountingAbility&            ability  = *pAbility;
            ability.setDef( config );
            (void)AbilitySystemComponentTestAccess::giveAbility( *_pAbilities, std::move( pAbility ), 1, inputID );
            return ability;
        }

        static shared_ptr<AbilityEffectDef> makeEffect( EffectDurationPolicy policy, Duration duration = Duration::zero() )
        {
            shared_ptr<AbilityEffectDef> pDef = make_shared<AbilityEffectDef>();
            pDef->_durationPolicy             = policy;
            pDef->_duration._baseValue        = duration.toSecondsFloat32();
            return pDef;
        }

        static void addModifier( AbilityEffectDef& def, const hashed_string& attribute, AttributeModOp op, float32 magnitude, float32 perLevel = 0.0f )
        {
            AbilityEffectModifier modifier;
            modifier._attribute                    = attribute;
            modifier._op                           = op;
            modifier._scalableMagnitude._baseValue = magnitude;
            modifier._scalableMagnitude._perLevel  = perLevel;
            def._listModifier.push_back( modifier );
        }
    };

    struct AbilityTestUtil
    {
        static TagContainer makeTags( std::initializer_list<TagID> listTag )
        {
            TagContainer tags;
            for ( const TagID& tag : listTag )
            {
                tags.addTag( tag );
            }
            return tags;
        }
    };
    using Util = AbilityTestUtil;
} // namespace

// ---------------------------------------------------------------------- 어트리뷰트

SW_TEST_CASE( AbilityAttributeTest, UnknownAttributesHaveNoValue )
{
    AbilityFixture fixture;
    SW_EXPECT_TRUE( fixture._pAbilities->attributes().has( AbilityFixture::kHealth ) );
    SW_EXPECT_FALSE( fixture._pAbilities->attributes().has( hashed_string( "Nope" ) ) );
    SW_EXPECT_FALSE( fixture._pAbilities->getAttributeValue( hashed_string( "Nope" ) ).has_value() );
    SW_EXPECT_FALSE( fixture._pAbilities->setAttributeBaseValue( hashed_string( "Nope" ), 1.0f ) );
}

SW_TEST_CASE( AbilityAttributeTest, BaseChangesReachCurrentAndListeners )
{
    AbilityFixture          fixture;
    float32      seenOld      = 0.0f;
    float32      seenNew      = 0.0f;
    uint32       count        = 0;
    Subscription subscription = fixture._pAbilities->events().registerAttributeChanged( AbilityFixture::kMana, SW_DELEGATE_LAMBDA( AbilitySystemComponent::AttributeChangedDelegate, [&]( const AttributeChangeData& data )
    {
        seenOld = data._oldValue;
        seenNew = data._newValue;
        ++count;
    } ) );
    SW_EXPECT_TRUE( fixture._pAbilities->setAttributeBaseValue( AbilityFixture::kMana, 30.0f ) );
    SW_EXPECT_EQUAL( 30.0f, fixture.current( AbilityFixture::kMana ) );
    SW_EXPECT_EQUAL( 1u, count );
    SW_EXPECT_EQUAL( 50.0f, seenOld );
    SW_EXPECT_EQUAL( 30.0f, seenNew );
    SW_EXPECT_TRUE( fixture._pAbilities->setAttributeBaseValue( AbilityFixture::kMana, 30.0f ) );
    SW_EXPECT_EQUAL( 1u, count ); // 값이 그대로면 알리지 않는다
}

SW_TEST_CASE( AbilityAttributeTest, RangeClampsBothValues )
{
    AbilityFixture fixture;
    fixture._pSet->setAttributeRange( AbilityFixture::kMana, 0.0f, 60.0f );
    SW_EXPECT_TRUE( fixture._pAbilities->setAttributeBaseValue( AbilityFixture::kMana, 500.0f ) );
    SW_EXPECT_EQUAL( 60.0f, fixture.base( AbilityFixture::kMana ) );
    SW_EXPECT_TRUE( fixture._pAbilities->setAttributeBaseValue( AbilityFixture::kMana, -5.0f ) );
    SW_EXPECT_EQUAL( 0.0f, fixture.base( AbilityFixture::kMana ) );
}

/** @brief [AbilityAttributeTest] 어빌리티 세트의 어트리뷰트 세트 하나라도 클래스가 없거나 값이 빠지면 아무 세트도 붙이지 않는다(앞 세트만 붙은 반쪽 주인이 남지 않는다) */
SW_TEST_CASE( AbilityAttributeTest, GiveAbilitySetIsAllOrNothing )
{
    SW_EXPECT_LOG( "AbilityCatalog.CreateAttributeSetAttributeSetClass" );
    SW_EXPECT_LOG( "AbilitySystemComponent.GiveAbilitySetAttributeSetClass" );
    SW_EXPECT_LOG( "AbilitySystemComponent.GiveAbilitySetIncomplete" );
    AbilityCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<AbilityCatalog>
  <AbilitySet id="AS_UnknownClass"><AttributeSet class="Generic"><Attribute name="Stamina" base="10"/></AttributeSet><AttributeSet class="NoSuchSet"/></AbilitySet>
  <AbilitySet id="AS_Incomplete"><AttributeSet class="Generic"><Attribute name="Stamina" base="10"/></AttributeSet><AttributeSet class="Combat"/></AbilitySet>
</AbilityCatalog>)",
                                                   "AbilityAttributeTest" ) );
    AbilityClassRegistry    classes;
    GameObjectManager       manager;
    AbilitySystemComponent* pAbilities = manager.createGameObject( hashed_string( "Hero" ) )->addComponent<AbilitySystemComponent>();
    pAbilities->setCatalog( &catalog );
    pAbilities->setClassRegistry( &classes );
    SW_EXPECT_FALSE( pAbilities->giveAbilitySet( hashed_string( "AS_UnknownClass" ), AbilitySetAttributeSetEntry{} ) );
    SW_EXPECT_FALSE( pAbilities->giveAbilitySet( hashed_string( "AS_Incomplete" ), AbilitySetAttributeSetEntry{} ) ); // Combat 의 체력 · 마나 값이 없다
    SW_EXPECT_FALSE( pAbilities->attributes().has( hashed_string( "Stamina" ) ) );
}

/**
 * @brief [AbilityAttributeTest] 세트가 값을 적지 않은 전투 어트리뷰트를 행(`giveAbilitySet( setID, 행 )`)이 채운다. 세트와 행이 같은 어트리뷰트를 적거나, 행의 클래스가 세트에 없거나,
 *        행도 세트도 적지 않은 값이 있으면 아무것도 주지 않는다(수치의 정본이 하나가 되게 한다)
 */
SW_TEST_CASE( AbilityAttributeTest, GiveAbilitySetTakesRowValues )
{
    SW_EXPECT_LOG( "AbilitySystemComponent.GiveAbilitySetRowOverlapsSet" );
    SW_EXPECT_LOG( "AbilitySystemComponent.GiveAbilitySetRowClassNotInSet" );
    SW_EXPECT_LOG( "AbilitySystemComponent.GiveAbilitySetIncomplete" );
    AbilityCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<AbilityCatalog>
  <AbilitySet id="AS_Armored"><AttributeSet class="Combat"><Attribute name="Mana" base="5"/><Attribute name="MaxMana" base="5"/><Attribute name="Armor" base="7"/></AttributeSet></AbilitySet>
  <AbilitySet id="AS_Complete"><AttributeSet class="Combat"><Attribute name="Health" base="9"/><Attribute name="MaxHealth" base="9"/><Attribute name="Mana" base="5"/><Attribute name="MaxMana" base="5"/><Attribute name="AttackPower" base="1"/><Attribute name="Armor" base="7"/><Attribute name="MoveSpeed" base="1"/></AttributeSet></AbilitySet>
  <AbilitySet id="AS_GenericOnly"><AttributeSet class="Generic"><Attribute name="Stamina" base="10"/></AttributeSet></AbilitySet>
</AbilityCatalog>)",
                                                   "AbilityAttributeTest" ) );
    AbilityClassRegistry classes;
    GameObjectManager    manager;

    AbilitySetAttributeSetEntry row;
    row._className = CombatAttributes::getAttributeSetClassName();
    for ( const hashed_string& name : { CombatAttributes::health(), CombatAttributes::maxHealth(), CombatAttributes::attackPower(), CombatAttributes::moveSpeed() } )
    {
        AbilitySetAttributeEntry entry;
        entry._attribute = name;
        entry._baseValue = name == CombatAttributes::moveSpeed() ? 2.5f : 40.0f;
        row._listAttribute.push_back( entry );
    }

    AbilitySystemComponent* pFilled = manager.createGameObject( hashed_string( "Filled" ) )->addComponent<AbilitySystemComponent>();
    pFilled->setCatalog( &catalog );
    pFilled->setClassRegistry( &classes );
    SW_REQUIRE_TRUE( pFilled->giveAbilitySet( hashed_string( "AS_Armored" ), row ) );
    SW_EXPECT_EQUAL( 40.0f, pFilled->getAttributeValue( CombatAttributes::maxHealth() ).value_or( 0.0f ) );
    SW_EXPECT_EQUAL( 40.0f, pFilled->getAttributeValue( CombatAttributes::health() ).value_or( 0.0f ) );
    SW_EXPECT_EQUAL( 2.5f, pFilled->getAttributeValue( CombatAttributes::moveSpeed() ).value_or( 0.0f ) );
    SW_EXPECT_EQUAL( 7.0f, pFilled->getAttributeValue( CombatAttributes::armor() ).value_or( 0.0f ) ); // 세트가 적은 값은 그대로다

    AbilitySystemComponent* pOverlap = manager.createGameObject( hashed_string( "Overlap" ) )->addComponent<AbilitySystemComponent>();
    pOverlap->setCatalog( &catalog );
    pOverlap->setClassRegistry( &classes );
    SW_EXPECT_FALSE( pOverlap->giveAbilitySet( hashed_string( "AS_Complete" ), row ) ); // 세트가 이미 적었다
    SW_EXPECT_FALSE( pOverlap->attributes().has( CombatAttributes::health() ) );

    AbilitySystemComponent* pWrongClass = manager.createGameObject( hashed_string( "WrongClass" ) )->addComponent<AbilitySystemComponent>();
    pWrongClass->setCatalog( &catalog );
    pWrongClass->setClassRegistry( &classes );
    SW_EXPECT_FALSE( pWrongClass->giveAbilitySet( hashed_string( "AS_GenericOnly" ), row ) ); // 세트에 전투 세트가 없다
    SW_EXPECT_FALSE( pWrongClass->attributes().has( hashed_string( "Stamina" ) ) );

    AbilitySystemComponent* pNoRow = manager.createGameObject( hashed_string( "NoRow" ) )->addComponent<AbilitySystemComponent>();
    pNoRow->setCatalog( &catalog );
    pNoRow->setClassRegistry( &classes );
    SW_EXPECT_FALSE( pNoRow->giveAbilitySet( hashed_string( "AS_Armored" ), AbilitySetAttributeSetEntry{} ) ); // 행이 없으면 체력이 빠진 세트다
}

SW_TEST_CASE( AbilityAttributeTest, HealthReadingNeedsBothAttributes )
{
    AbilityFixture           fixture;
    HealthReading reading = fixture._pAbilities->getHealthReading();
    SW_EXPECT_TRUE( reading._bHasHealth == SW_TRUE );
    SW_EXPECT_EQUAL( 100.0f, reading._health );
    SW_EXPECT_TRUE( reading._bDead == SW_FALSE );
    SW_EXPECT_TRUE( fixture._pAbilities->setAttributeBaseValue( AbilityFixture::kHealth, 0.0f ) );
    SW_EXPECT_TRUE( fixture._pAbilities->getHealthReading()._bDead == SW_TRUE );

    fixture._pAbilities->setHealthAttributes( AbilityFixture::kHealth, hashed_string( "NoSuchMax" ) );
    SW_EXPECT_TRUE( fixture._pAbilities->getHealthReading()._bHasHealth == SW_FALSE );
}

// ---------------------------------------------------------------------- 즉시 이펙트

SW_TEST_CASE( AbilityEffectTest, InstantEffectsWriteTheBase )
{
    AbilityFixture  fixture;
    shared_ptr<AbilityEffectDef> pAdd = AbilityFixture::makeEffect( EffectDurationPolicy::Instant );
    AbilityFixture::addModifier( *pAdd, AbilityFixture::kHealth, AttributeModOp::Add, -10.0f, -5.0f );
    (void)fixture.apply( pAdd, 3 ); // 레벨 3 = -10 + -5 × 2
    SW_EXPECT_EQUAL( 80.0f, fixture.base( AbilityFixture::kHealth ) );
    SW_EXPECT_EQUAL( 80.0f, fixture.current( AbilityFixture::kHealth ) );
    SW_EXPECT_EQUAL( 0u, fixture._pAbilities->effects().getCount() ); // 즉시 이펙트는 남지 않는다

    shared_ptr<AbilityEffectDef> pMultiply = AbilityFixture::makeEffect( EffectDurationPolicy::Instant );
    AbilityFixture::addModifier( *pMultiply, AbilityFixture::kMana, AttributeModOp::Multiply, 2.0f );
    (void)fixture.apply( pMultiply );
    SW_EXPECT_EQUAL( 100.0f, fixture.base( AbilityFixture::kMana ) );

    shared_ptr<AbilityEffectDef> pDivide = AbilityFixture::makeEffect( EffectDurationPolicy::Instant );
    AbilityFixture::addModifier( *pDivide, AbilityFixture::kMana, AttributeModOp::Divide, 4.0f );
    (void)fixture.apply( pDivide );
    SW_EXPECT_EQUAL( 25.0f, fixture.base( AbilityFixture::kMana ) );

    shared_ptr<AbilityEffectDef> pOverride = AbilityFixture::makeEffect( EffectDurationPolicy::Instant );
    AbilityFixture::addModifier( *pOverride, AbilityFixture::kPower, AttributeModOp::Override, 7.0f );
    (void)fixture.apply( pOverride );
    SW_EXPECT_EQUAL( 7.0f, fixture.base( AbilityFixture::kPower ) );
}

SW_TEST_CASE( AbilityEffectTest, MissingAttributeIsWarnedAndSkipped )
{
    SW_EXPECT_LOG( "AbilitySystemComponent.EffectModifiesWhichObject" );
    AbilityFixture  fixture;
    shared_ptr<AbilityEffectDef> pDef = AbilityFixture::makeEffect( EffectDurationPolicy::Instant );
    AbilityFixture::addModifier( *pDef, hashed_string( "Nope" ), AttributeModOp::Add, 1.0f );
    (void)fixture.apply( pDef );
}

/** @brief [AbilityEffectTest] 결함: 읽을 어트리뷰트(`backing`)가 없는 AttributeBased 모디파이어가 아무 말 없이 빠졌다 — 쏜 쪽 · 맞는 쪽 모두 경고하고 뺀다 */
SW_TEST_CASE( AbilityEffectTest, MissingBackingAttributeIsWarnedAndSkipped )
{
    SW_EXPECT_LOG( "AbilitySystemComponent.EffectBackingAttributeMissing" );
    AbilityFixture                          fixture;
    shared_ptr<AbilityEffectDef> pDef = AbilityFixture::makeEffect( EffectDurationPolicy::Instant );
    AbilityEffectModifier        modifier;
    modifier._attribute        = AbilityFixture::kMana;
    modifier._magnitudeSource  = EffectMagnitudeSource::AttributeBased;
    modifier._backingAttribute = hashed_string( "Nope" );
    pDef->_listModifier.push_back( modifier );
    modifier._bFromSource = SW_FALSE;
    pDef->_listModifier.push_back( modifier );
    (void)fixture.apply( pDef );
    SW_EXPECT_EQUAL( 50.0f, fixture.base( AbilityFixture::kMana ) );
}

SW_TEST_CASE( AbilityEffectTest, MagnitudeComesFromAttributesAndCallers )
{
    AbilityFixture                   fixture;
    shared_ptr<AbilityEffectDef> pDef = AbilityFixture::makeEffect( EffectDurationPolicy::Instant );
    AbilityEffectModifier fromSource;
    fromSource._attribute            = AbilityFixture::kHealth;
    fromSource._magnitudeSource      = EffectMagnitudeSource::AttributeBased;
    fromSource._backingAttribute     = AbilityFixture::kPower;
    fromSource._preMultiplyAdditive  = 2.0f;
    fromSource._coefficient          = -1.0f;
    fromSource._postMultiplyAdditive = -3.0f; // ( 10 + 2 ) × -1 - 3 = -15
    pDef->_listModifier.push_back( fromSource );
    AbilityEffectModifier byCaller;
    byCaller._attribute       = AbilityFixture::kMana;
    byCaller._magnitudeSource = EffectMagnitudeSource::SetByCaller;
    byCaller._setByCallerName = hashed_string( "Spent" );
    pDef->_listModifier.push_back( byCaller );

    AbilityEffectSpec spec = fixture._pAbilities->makeOutgoingSpec( pDef );
    spec.setSetByCallerMagnitude( hashed_string( "Spent" ), -20.0f );
    SW_EXPECT_TRUE( fixture._pAbilities->setAttributeBaseValue( AbilityFixture::kPower, 999.0f ) ); // 쏜 쪽 값은 스펙을 만든 순간의 것이다
    (void)fixture._pAbilities->applyEffectSpecToSelf( spec );
    SW_EXPECT_EQUAL( 85.0f, fixture.base( AbilityFixture::kHealth ) );
    SW_EXPECT_EQUAL( 30.0f, fixture.base( AbilityFixture::kMana ) );
}

/** @brief [AbilityEffectTest] 결함: 넣지 않은 SetByCaller 를 0 으로 채워 Override 모디파이어가 어트리뷰트를 0 으로 만들었다 — 오류를 남기고 그 모디파이어를 뺀다 */
SW_TEST_CASE( AbilityEffectTest, UnsetCallerMagnitudeSkipsTheModifier )
{
    SW_EXPECT_LOG( "AbilitySystemComponent.EffectSetByCallerNotSet" );
    AbilityFixture                   fixture;
    shared_ptr<AbilityEffectDef> pDef = AbilityFixture::makeEffect( EffectDurationPolicy::Instant );
    AbilityEffectModifier byCaller;
    byCaller._attribute       = AbilityFixture::kMana;
    byCaller._magnitudeSource = EffectMagnitudeSource::SetByCaller;
    byCaller._setByCallerName = hashed_string( "Unset" );
    pDef->_listModifier.push_back( byCaller );
    byCaller._op = AttributeModOp::Override;
    pDef->_listModifier.push_back( byCaller );
    (void)fixture.apply( pDef );
    SW_EXPECT_EQUAL( 50.0f, fixture.base( AbilityFixture::kMana ) );
}

/** @brief [AbilityEffectTest] 결함: NaN 크기 · 값이 base 에 그대로 들어가 클램프 · 죽음 판정을 지나 체력에 남았다 — 유한하지 않은 base 는 쓰지 않는다 */
SW_TEST_CASE( AbilityEffectTest, NonFiniteBaseValueIsRefused )
{
    SW_EXPECT_LOG( "AbilitySystemComponent.AttributeValueNotFinite" );
    SW_EXPECT_LOG( "AbilitySystemComponent.EffectValueNotFinite" );
    AbilityFixture fixture;
    SW_EXPECT_FALSE( fixture._pAbilities->setAttributeBaseValue( AbilityFixture::kMana, std::nanf( "" ) ) );
    shared_ptr<AbilityEffectDef> pDef = AbilityFixture::makeEffect( EffectDurationPolicy::Instant );
    AbilityEffectModifier byCaller;
    byCaller._attribute       = AbilityFixture::kMana;
    byCaller._magnitudeSource = EffectMagnitudeSource::SetByCaller;
    byCaller._setByCallerName = hashed_string( "Spent" );
    pDef->_listModifier.push_back( byCaller );
    AbilityEffectSpec spec = fixture._pAbilities->makeOutgoingSpec( pDef );
    spec.setSetByCallerMagnitude( hashed_string( "Spent" ), std::nanf( "" ) );
    (void)fixture._pAbilities->applyEffectSpecToSelf( spec );
    SW_EXPECT_EQUAL( 50.0f, fixture.base( AbilityFixture::kMana ) );
}

// ---------------------------------------------------------------------- 지속 이펙트

SW_TEST_CASE( AbilityEffectTest, DurationEffectChangesCurrentUntilItExpires )
{
    AbilityFixture  fixture;
    shared_ptr<AbilityEffectDef> pDef = AbilityFixture::makeEffect( EffectDurationPolicy::HasDuration, Duration::fromSeconds( 1.0f ) );
    AbilityFixture::addModifier( *pDef, AbilityFixture::kPower, AttributeModOp::Add, 5.0f );
    const ActiveEffectHandle handle = fixture.apply( pDef );
    SW_EXPECT_EQUAL( 15.0f, fixture.current( AbilityFixture::kPower ) );
    SW_EXPECT_EQUAL( 10.0f, fixture.base( AbilityFixture::kPower ) );
    SW_EXPECT_NEAR( 1.0f, fixture._pAbilities->effects().getRemainingTime( handle ), 1e-4f );

    AbilitySystemComponentTestAccess::advanceTime( *fixture._pAbilities, GameSeconds{ 0.6f } );
    SW_EXPECT_NEAR( 0.4f, fixture._pAbilities->effects().getRemainingTime( handle ), 1e-4f );
    SW_EXPECT_TRUE( AbilitySystemComponentTestAccess::isActiveEffect( *fixture._pAbilities, handle ) );
    AbilitySystemComponentTestAccess::advanceTime( *fixture._pAbilities, GameSeconds{ 0.6f } );
    SW_EXPECT_FALSE( AbilitySystemComponentTestAccess::isActiveEffect( *fixture._pAbilities, handle ) );
    SW_EXPECT_EQUAL( 10.0f, fixture.current( AbilityFixture::kPower ) );
    SW_EXPECT_EQUAL( 0u, fixture._pAbilities->effects().getCount() );
}

/** @brief [AbilityEffectTest] 플레이 시작 전에 받은 따라잡을 시간은 시작할 때 흘러 지속 이펙트를 만료시킵니다. */
SW_TEST_CASE( AbilityEffectTest, CatchUpBeforeBeginPlayExpiresDurationEffects )
{
    AbilityFixture                          fixture;
    shared_ptr<AbilityEffectDef> pDef   = AbilityFixture::makeEffect( EffectDurationPolicy::HasDuration, Duration::fromSeconds( 1.0f ) );
    const ActiveEffectHandle     handle = fixture.apply( pDef );
    fixture._pAbilities->catchUpTime( GameSeconds{ 2.0f } );
    SW_EXPECT_TRUE( AbilitySystemComponentTestAccess::isActiveEffect( *fixture._pAbilities, handle ) );
    fixture._manager.beginPlay();
    SW_EXPECT_FALSE( AbilitySystemComponentTestAccess::isActiveEffect( *fixture._pAbilities, handle ) );
}

SW_TEST_CASE( AbilityEffectTest, InfiniteEffectLastsUntilRemoved )
{
    AbilityFixture  fixture;
    shared_ptr<AbilityEffectDef> pDef = AbilityFixture::makeEffect( EffectDurationPolicy::Infinite );
    AbilityFixture::addModifier( *pDef, AbilityFixture::kPower, AttributeModOp::Add, 5.0f );
    const ActiveEffectHandle handle = fixture.apply( pDef );
    AbilitySystemComponentTestAccess::advanceTime( *fixture._pAbilities, GameSeconds{ 1000.0f } );
    SW_EXPECT_EQUAL( 15.0f, fixture.current( AbilityFixture::kPower ) );
    SW_EXPECT_TRUE( fixture._pAbilities->removeActiveEffect( handle ) );
    SW_EXPECT_EQUAL( 10.0f, fixture.current( AbilityFixture::kPower ) );
    SW_EXPECT_FALSE( fixture._pAbilities->removeActiveEffect( handle ) );
}

// 더하기 → 곱하기 → 나누기 순이고, 덮어쓰기가 있으면 그 값이다.
SW_TEST_CASE( AbilityEffectTest, ModifiersAggregateInAFixedOrder )
{
    AbilityFixture  fixture;
    shared_ptr<AbilityEffectDef> pMultiply = AbilityFixture::makeEffect( EffectDurationPolicy::Infinite );
    AbilityFixture::addModifier( *pMultiply, AbilityFixture::kPower, AttributeModOp::Multiply, 2.0f );
    shared_ptr<AbilityEffectDef> pAdd = AbilityFixture::makeEffect( EffectDurationPolicy::Infinite );
    AbilityFixture::addModifier( *pAdd, AbilityFixture::kPower, AttributeModOp::Add, 5.0f );
    (void)fixture.apply( pMultiply );
    (void)fixture.apply( pAdd );
    SW_EXPECT_EQUAL( 30.0f, fixture.current( AbilityFixture::kPower ) ); // ( 10 + 5 ) × 2

    shared_ptr<AbilityEffectDef> pDivide = AbilityFixture::makeEffect( EffectDurationPolicy::Infinite );
    AbilityFixture::addModifier( *pDivide, AbilityFixture::kPower, AttributeModOp::Divide, 3.0f );
    (void)fixture.apply( pDivide );
    SW_EXPECT_EQUAL( 10.0f, fixture.current( AbilityFixture::kPower ) );

    shared_ptr<AbilityEffectDef> pOverride = AbilityFixture::makeEffect( EffectDurationPolicy::Infinite );
    AbilityFixture::addModifier( *pOverride, AbilityFixture::kPower, AttributeModOp::Override, 1.0f );
    const ActiveEffectHandle handle = fixture.apply( pOverride );
    SW_EXPECT_EQUAL( 1.0f, fixture.current( AbilityFixture::kPower ) );
    SW_EXPECT_TRUE( fixture._pAbilities->removeActiveEffect( handle ) );
    SW_EXPECT_EQUAL( 10.0f, fixture.current( AbilityFixture::kPower ) );
}

// ---------------------------------------------------------------------- 스택

SW_TEST_CASE( AbilityEffectTest, StacksAggregateUpToTheLimit )
{
    AbilityFixture  fixture;
    shared_ptr<AbilityEffectDef> pDef = AbilityFixture::makeEffect( EffectDurationPolicy::HasDuration, Duration::fromSeconds( 2.0f ) );
    pDef->_id             = hashed_string( "Buff" );
    pDef->_stackingPolicy = EffectStackingPolicy::AggregateByTarget;
    pDef->_stackLimit     = 2;
    AbilityFixture::addModifier( *pDef, AbilityFixture::kPower, AttributeModOp::Add, 5.0f );
    const ActiveEffectHandle first = fixture.apply( pDef );
    AbilitySystemComponentTestAccess::advanceTime( *fixture._pAbilities, GameSeconds{ 1.0f } );
    const ActiveEffectHandle second = fixture.apply( pDef );
    SW_EXPECT_TRUE( first == second );
    SW_EXPECT_EQUAL( 2, fixture._pAbilities->effects().getStackCount( first ) );
    SW_EXPECT_EQUAL( 20.0f, fixture.current( AbilityFixture::kPower ) );
    SW_EXPECT_NEAR( 2.0f, fixture._pAbilities->effects().getRemainingTime( first ), 1e-4f ); // 시간을 새로 잰다

    (void)fixture.apply( pDef );
    SW_EXPECT_EQUAL( 2, fixture._pAbilities->effects().getStackCount( first ) ); // 상한
    SW_EXPECT_EQUAL( 1u, fixture._pAbilities->effects().getCount() );

    SW_EXPECT_TRUE( fixture._pAbilities->removeActiveEffect( first, 1 ) );
    SW_EXPECT_EQUAL( 15.0f, fixture.current( AbilityFixture::kPower ) );
}

SW_TEST_CASE( AbilityEffectTest, SingleStackExpiryKeepsTheRest )
{
    AbilityFixture  fixture;
    shared_ptr<AbilityEffectDef> pDef = AbilityFixture::makeEffect( EffectDurationPolicy::HasDuration, Duration::fromSeconds( 1.0f ) );
    pDef->_stackingPolicy        = EffectStackingPolicy::AggregateByTarget;
    pDef->_stackLimit            = 3;
    pDef->_stackExpirationPolicy = EffectStackExpirationPolicy::RemoveSingleStackAndRefreshDuration;
    AbilityFixture::addModifier( *pDef, AbilityFixture::kPower, AttributeModOp::Add, 5.0f );
    const ActiveEffectHandle handle = fixture.apply( pDef );
    (void)fixture.apply( pDef );
    AbilitySystemComponentTestAccess::advanceTime( *fixture._pAbilities, GameSeconds{ 1.1f } );
    SW_EXPECT_EQUAL( 1, fixture._pAbilities->effects().getStackCount( handle ) );
    SW_EXPECT_EQUAL( 15.0f, fixture.current( AbilityFixture::kPower ) );
    AbilitySystemComponentTestAccess::advanceTime( *fixture._pAbilities, GameSeconds{ 1.1f } );
    SW_EXPECT_FALSE( AbilitySystemComponentTestAccess::isActiveEffect( *fixture._pAbilities, handle ) );
}

// ---------------------------------------------------------------------- 주기

SW_TEST_CASE( AbilityEffectTest, PeriodicEffectWritesTheBaseEachPeriod )
{
    AbilityFixture  fixture;
    shared_ptr<AbilityEffectDef> pDef = AbilityFixture::makeEffect( EffectDurationPolicy::HasDuration, Duration::fromSeconds( 1.0f ) );
    pDef->_period = Duration::fromSeconds( 0.25 );
    AbilityFixture::addModifier( *pDef, AbilityFixture::kHealth, AttributeModOp::Add, -1.0f );
    (void)fixture.apply( pDef );
    SW_EXPECT_EQUAL( 99.0f, fixture.base( AbilityFixture::kHealth ) ); // 걸리는 순간 한 번
    AbilitySystemComponentTestAccess::advanceTime( *fixture._pAbilities, GameSeconds{ 0.26f } );
    SW_EXPECT_EQUAL( 98.0f, fixture.base( AbilityFixture::kHealth ) );
    // 한 프레임이 주기를 여럿 넘어도 순서대로 돌고, 만료 뒤의 주기는 돌지 않는다.
    AbilitySystemComponentTestAccess::advanceTime( *fixture._pAbilities, GameSeconds{ 100.0f } );
    SW_EXPECT_TRUE( fixture.base( AbilityFixture::kHealth ) >= 95.0f );
    SW_EXPECT_EQUAL( 0u, fixture._pAbilities->effects().getCount() );
}

SW_TEST_CASE( AbilityEffectTest, PeriodicEffectCanWaitForTheFirstPeriod )
{
    AbilityFixture  fixture;
    shared_ptr<AbilityEffectDef> pDef    = AbilityFixture::makeEffect( EffectDurationPolicy::Infinite );
    pDef->_period                        = Duration::fromSeconds( 1 );
    pDef->_bExecutePeriodicOnApplication = SW_FALSE;
    AbilityFixture::addModifier( *pDef, AbilityFixture::kHealth, AttributeModOp::Add, -1.0f );
    (void)fixture.apply( pDef );
    SW_EXPECT_EQUAL( 100.0f, fixture.base( AbilityFixture::kHealth ) );
    AbilitySystemComponentTestAccess::advanceTime( *fixture._pAbilities, GameSeconds{ 2.5f } );
    SW_EXPECT_EQUAL( 98.0f, fixture.base( AbilityFixture::kHealth ) );
}

// ---------------------------------------------------------------------- 태그 조건

SW_TEST_CASE( AbilityEffectTest, ApplicationTagsDecideWhetherItApplies )
{
    AbilityFixture         fixture;
    const TagID wet                  = "Test.State.Wet"_tag;
    shared_ptr<AbilityEffectDef> pNeeds               = AbilityFixture::makeEffect( EffectDurationPolicy::Infinite );
    pNeeds->_applicationRequiredTags = Util::makeTags( { wet } );
    SW_EXPECT_FALSE( fixture.apply( pNeeds ).isValid() );
    shared_ptr<AbilityEffectDef> pBlocked = AbilityFixture::makeEffect( EffectDurationPolicy::Infinite );
    pBlocked->_applicationBlockedTags = Util::makeTags( { wet } );
    SW_EXPECT_TRUE( fixture.apply( pBlocked ).isValid() );

    fixture._pAbilities->getOwnedTagCounts().updateCount( wet, 1 );
    SW_EXPECT_TRUE( fixture.apply( pNeeds ).isValid() );
    SW_EXPECT_FALSE( fixture.apply( pBlocked ).isValid() );

    // 디버거 기록: 거부는 까닭으로, 적용은 적용으로 남는다(늦은 것이 뒤)
    vector<AbilitySystemComponent::EffectLog::Entry> listLog;
    fixture._pAbilities->effectLog().collect( listLog );
    SW_REQUIRE_EQUAL( size_t( 4 ), listLog.size() );
    SW_EXPECT_TRUE( listLog[0]._type == AbilityEffectLogType::RejectedMissingTag );
    SW_EXPECT_TRUE( listLog[1]._type == AbilityEffectLogType::Applied );
    SW_EXPECT_TRUE( listLog[2]._type == AbilityEffectLogType::Applied );
    SW_EXPECT_TRUE( listLog[3]._type == AbilityEffectLogType::RejectedBlockedTag );
}

// 디버거 기록: 건 길이 적히고, 제거 원인이 남으며, 고정 용량을 넘으면 오래된 것이 밀린다.
SW_TEST_CASE( AbilityEffectTest, EffectLogKeepsSourceAndRemovalCause )
{
    AbilityFixture               fixture;
    shared_ptr<AbilityEffectDef> pEffect       = AbilityFixture::makeEffect( EffectDurationPolicy::Infinite );
    AbilityEffectSpec spec          = fixture._pAbilities->makeOutgoingSpec( pEffect );
    spec._context._sourceName       = hashed_string( "volume:Swamp" );
    const ActiveEffectHandle handle = fixture._pAbilities->applyEffectSpecToSelf( spec );
    SW_REQUIRE_TRUE( handle.isValid() );
    SW_REQUIRE_TRUE( fixture._pAbilities->removeActiveEffect( handle ) );
    vector<AbilitySystemComponent::EffectLog::Entry> listLog;
    fixture._pAbilities->effectLog().collect( listLog );
    SW_REQUIRE_EQUAL( size_t( 2 ), listLog.size() );
    SW_EXPECT_TRUE( listLog[0]._sourceName == hashed_string( "volume:Swamp" ) );
    SW_EXPECT_TRUE( listLog[1]._type == AbilityEffectLogType::RemovedExplicitly );

    for ( uint32 index = 0; index < AbilitySystemComponent::EffectLog::kCapacity; ++index )
    {
        (void)fixture.apply( AbilityFixture::makeEffect( EffectDurationPolicy::Infinite ) );
    }
    fixture._pAbilities->effectLog().collect( listLog );
    SW_EXPECT_EQUAL( size_t( AbilitySystemComponent::EffectLog::kCapacity ), listLog.size() );
    SW_EXPECT_TRUE( listLog[0]._type == AbilityEffectLogType::Applied );
}

SW_TEST_CASE( AbilityEffectTest, GrantedTagsLastAsLongAsTheEffect )
{
    AbilityFixture         fixture;
    const TagID slow   = "Test.State.Slow"_tag;
    shared_ptr<AbilityEffectDef> pDef   = AbilityFixture::makeEffect( EffectDurationPolicy::HasDuration, Duration::fromSeconds( 1.0f ) );
    pDef->_grantedTags = Util::makeTags( { slow } );
    (void)fixture.apply( pDef );
    SW_EXPECT_TRUE( fixture._pAbilities->getOwnedTagCounts().hasMatchingTag( slow ) );
    SW_EXPECT_NEAR( 1.0f, fixture._pAbilities->effects().findLongestRemainingTimeWithGrantedTags( Util::makeTags( { slow } ) ), 1e-4f );
    AbilitySystemComponentTestAccess::advanceTime( *fixture._pAbilities, GameSeconds{ 2.0f } );
    SW_EXPECT_FALSE( fixture._pAbilities->getOwnedTagCounts().hasMatchingTag( slow ) );
    SW_EXPECT_EQUAL( 0.0f, fixture._pAbilities->effects().findLongestRemainingTimeWithGrantedTags( Util::makeTags( { slow } ) ) );
}

// 이동 제약 계약: 속박 · 기절 태그는 계층으로 이동 차단이 되고, 겹친 효과 하나가 풀려도 다른 것의 차단은 남는다(소유 수명으로 합성).
SW_TEST_CASE( AbilityEffectTest, MovementConstraintComposesByEffectLifetime )
{
    AbilityFixture fixture;
    const GameObject& owner = fixture._pAbilities->getOwner();
    SW_EXPECT_FALSE( MovementConstraint::read( owner )._bMoveBlocked == SW_TRUE );
    SW_EXPECT_EQUAL( 1.0f, MovementConstraint::read( owner )._speedScale ); // 배율 속성이 없는 개체

    shared_ptr<AbilityEffectDef> pRoot = AbilityFixture::makeEffect( EffectDurationPolicy::Infinite );
    pRoot->_grantedTags           = Util::makeTags( { "State.MoveBlocked.Rooted"_tag } );
    shared_ptr<AbilityEffectDef> pStun = AbilityFixture::makeEffect( EffectDurationPolicy::HasDuration, Duration::fromSeconds( 1.0f ) );
    pStun->_grantedTags           = Util::makeTags( { "State.MoveBlocked.Stunned"_tag } );
    const ActiveEffectHandle root = fixture.apply( pRoot );
    (void)fixture.apply( pStun );
    SW_EXPECT_TRUE( MovementConstraint::read( owner )._bMoveBlocked == SW_TRUE );
    SW_EXPECT_TRUE( MovementConstraint::read( owner )._bJumpBlocked == SW_TRUE ); // 이동 차단이면 점프도

    AbilitySystemComponentTestAccess::advanceTime( *fixture._pAbilities, GameSeconds{ 2.0f } ); // 기절이 끝났다 — 속박은 남는다
    SW_EXPECT_TRUE( MovementConstraint::read( owner )._bMoveBlocked == SW_TRUE );
    SW_REQUIRE_TRUE( fixture._pAbilities->removeActiveEffect( root ) );
    SW_EXPECT_FALSE( MovementConstraint::read( owner )._bMoveBlocked == SW_TRUE );
}

SW_TEST_CASE( AbilityEffectTest, EffectsCanRemoveOthersByTag )
{
    AbilityFixture         fixture;
    const TagID poison  = "Test.Effect.Poison"_tag;
    shared_ptr<AbilityEffectDef> pPoison = AbilityFixture::makeEffect( EffectDurationPolicy::Infinite );
    pPoison->_assetTags = Util::makeTags( { poison } );
    (void)fixture.apply( pPoison );
    SW_EXPECT_EQUAL( 1u, fixture._pAbilities->effects().getCount() );

    shared_ptr<AbilityEffectDef> pCure = AbilityFixture::makeEffect( EffectDurationPolicy::Instant );
    pCure->_removeEffectsWithTags = Util::makeTags( { poison } );
    (void)fixture.apply( pCure );
    SW_EXPECT_EQUAL( 0u, fixture._pAbilities->effects().getCount() );
    SW_EXPECT_EQUAL( 0, fixture._pAbilities->removeActiveEffectsWithTags( TagContainer{} ) );
}

// 걸린 동안의 조건이 깨지면 효과만 멈췄다가, 조건이 돌아오면 다시 든다.
SW_TEST_CASE( AbilityEffectTest, OngoingTagsInhibitAndResume )
{
    AbilityFixture         fixture;
    const TagID rage           = "Test.State.Rage"_tag;
    const TagID hot            = "Test.State.Hot"_tag;
    shared_ptr<AbilityEffectDef> pDef           = AbilityFixture::makeEffect( EffectDurationPolicy::Infinite );
    pDef->_ongoingRequiredTags = Util::makeTags( { rage } );
    pDef->_grantedTags         = Util::makeTags( { hot } );
    AbilityFixture::addModifier( *pDef, AbilityFixture::kPower, AttributeModOp::Add, 5.0f );
    const ActiveEffectHandle handle = fixture.apply( pDef );
    SW_REQUIRE_TRUE( AbilitySystemComponentTestAccess::isActiveEffect( *fixture._pAbilities, handle ) ); // 조건이 없어도 멈춘 채로 걸린다
    SW_EXPECT_EQUAL( 10.0f, fixture.current( AbilityFixture::kPower ) );
    SW_EXPECT_FALSE( fixture._pAbilities->getOwnedTagCounts().hasMatchingTag( hot ) );

    fixture._pAbilities->getOwnedTagCounts().updateCount( rage, 1 );
    SW_EXPECT_EQUAL( 15.0f, fixture.current( AbilityFixture::kPower ) );
    SW_EXPECT_TRUE( fixture._pAbilities->getOwnedTagCounts().hasMatchingTag( hot ) );

    fixture._pAbilities->getOwnedTagCounts().updateCount( rage, -1 );
    SW_EXPECT_EQUAL( 10.0f, fixture.current( AbilityFixture::kPower ) );
    SW_EXPECT_FALSE( fixture._pAbilities->getOwnedTagCounts().hasMatchingTag( hot ) );
    SW_EXPECT_TRUE( AbilitySystemComponentTestAccess::isActiveEffect( *fixture._pAbilities, handle ) );
}

// 무적이 체력 내림을 막으면 맞은 것이 아니다 — 큐도 나가지 않는다. 회복은 막지 않는다.
SW_TEST_CASE( AbilityEffectTest, InvulnerabilityBlocksHealthLossAndItsCue )
{
    AbilityFixture          fixture;
    const TagID  cue          = "Test.Cue.Hit"_tag;
    uint32       cues         = 0;
    Subscription subscription = fixture._pAbilities->events().registerAbilityCue( SW_DELEGATE_LAMBDA( AbilitySystemComponent::AbilityCueDelegate, [&]( const AbilityCueEvent& )
    { ++cues; } ) );
    shared_ptr<AbilityEffectDef> pHit         = AbilityFixture::makeEffect( EffectDurationPolicy::Instant );
    pHit->_cueTags            = Util::makeTags( { cue } );
    AbilityFixture::addModifier( *pHit, AbilityFixture::kHealth, AttributeModOp::Add, -10.0f );
    (void)fixture.apply( pHit );
    SW_EXPECT_EQUAL( 1u, cues );

    fixture._pAbilities->getOwnedTagCounts().updateCount( AbilitySystemComponentTestAccess::getInvulnerableTag(), 1 );
    SW_EXPECT_TRUE( fixture._pAbilities->isInvulnerable() );
    (void)fixture.apply( pHit );
    SW_EXPECT_EQUAL( 90.0f, fixture.base( AbilityFixture::kHealth ) );
    SW_EXPECT_EQUAL( 1u, cues );

    shared_ptr<AbilityEffectDef> pHeal = AbilityFixture::makeEffect( EffectDurationPolicy::Instant );
    AbilityFixture::addModifier( *pHeal, AbilityFixture::kHealth, AttributeModOp::Add, 5.0f );
    (void)fixture.apply( pHeal );
    SW_EXPECT_EQUAL( 95.0f, fixture.base( AbilityFixture::kHealth ) );
}

SW_TEST_CASE( AbilityEffectTest, CuesFollowThePhases )
{
    AbilityFixture                              fixture;
    vector<AbilityCuePhase> listPhase;
    Subscription                     subscription = fixture._pAbilities->events().registerAbilityCue( SW_DELEGATE_LAMBDA( AbilitySystemComponent::AbilityCueDelegate, [&]( const AbilityCueEvent& event )
                        { listPhase.push_back( event._phase ); } ) );
    shared_ptr<AbilityEffectDef>     pDef         = AbilityFixture::makeEffect( EffectDurationPolicy::Infinite );
    pDef->_cueTags                                = Util::makeTags( { "Test.Cue.Aura"_tag } );
    const ActiveEffectHandle handle               = fixture.apply( pDef );
    SW_EXPECT_TRUE( fixture._pAbilities->removeActiveEffect( handle ) );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listPhase.size() );
    SW_EXPECT_TRUE( listPhase[0] == AbilityCuePhase::Added );
    SW_EXPECT_TRUE( listPhase[1] == AbilityCuePhase::Removed );
}

// ---------------------------------------------------------------------- 비용

SW_TEST_CASE( AbilityEffectTest, CostChecksTheCurrentValue )
{
    AbilityFixture  fixture;
    shared_ptr<AbilityEffectDef> pCost = AbilityFixture::makeEffect( EffectDurationPolicy::Instant );
    AbilityFixture::addModifier( *pCost, AbilityFixture::kMana, AttributeModOp::Add, -60.0f );
    SW_EXPECT_FALSE( fixture._pAbilities->canApplyAttributeModifiers( fixture._pAbilities->makeOutgoingSpec( pCost ) ) );
    SW_EXPECT_TRUE( fixture._pAbilities->setAttributeBaseValue( AbilityFixture::kMana, 60.0f ) );
    SW_EXPECT_TRUE( fixture._pAbilities->canApplyAttributeModifiers( fixture._pAbilities->makeOutgoingSpec( pCost ) ) );
    shared_ptr<AbilityEffectDef> pMissing = AbilityFixture::makeEffect( EffectDurationPolicy::Instant );
    AbilityFixture::addModifier( *pMissing, hashed_string( "Nope" ), AttributeModOp::Add, -1.0f );
    SW_EXPECT_FALSE( fixture._pAbilities->canApplyAttributeModifiers( fixture._pAbilities->makeOutgoingSpec( pMissing ) ) );
}

// 같은 어트리뷰트에 비용이 둘이면 합으로 본다. 하나씩 보면 통과한 뒤 음수가 된다.
SW_TEST_CASE( AbilityEffectTest, CostSumsModifiersOfTheSameAttribute )
{
    AbilityFixture  fixture;
    shared_ptr<AbilityEffectDef> pCost = AbilityFixture::makeEffect( EffectDurationPolicy::Instant );
    AbilityFixture::addModifier( *pCost, AbilityFixture::kMana, AttributeModOp::Add, -30.0f );
    AbilityFixture::addModifier( *pCost, AbilityFixture::kMana, AttributeModOp::Add, -30.0f );
    SW_EXPECT_FALSE( fixture._pAbilities->canApplyAttributeModifiers( fixture._pAbilities->makeOutgoingSpec( pCost ) ) );
    SW_EXPECT_TRUE( fixture._pAbilities->setAttributeBaseValue( AbilityFixture::kMana, 60.0f ) );
    SW_EXPECT_TRUE( fixture._pAbilities->canApplyAttributeModifiers( fixture._pAbilities->makeOutgoingSpec( pCost ) ) );
}

// ---------------------------------------------------------------------- 어빌리티

SW_TEST_CASE( AbilityTest, GrantActivateEndAndClear )
{
    AbilityFixture           fixture;
    CountingAbility& ability = fixture.give();
    SW_EXPECT_EQUAL( 1u, ability._grantedCount );
    SW_EXPECT_EQUAL( 1u, fixture._pAbilities->abilities().getCount() );
    const AbilitySpecHandle handle = ability.getSpecHandle();
    SW_EXPECT_TRUE( fixture._pAbilities->tryActivateAbility( handle ) == AbilityActivationResult::Activated );
    SW_EXPECT_TRUE( AbilitySystemComponentTestAccess::isAbilityActive( *fixture._pAbilities, handle ) );
    SW_EXPECT_TRUE( fixture._pAbilities->tryActivateAbility( handle ) == AbilityActivationResult::AlreadyActive );

    AbilitySystemComponentTestAccess::advanceTime( *fixture._pAbilities, GameSeconds{ 0.1f } );
    SW_EXPECT_EQUAL( 1u, ability._tickCount );

    AbilityTestAccess::endAbility( ability );
    SW_EXPECT_EQUAL( 1u, ability._endedCount );
    SW_EXPECT_EQUAL( 0u, ability._cancelledCount );
    AbilitySystemComponentTestAccess::advanceTime( *fixture._pAbilities, GameSeconds{ 0.1f } );
    SW_EXPECT_EQUAL( 1u, ability._tickCount ); // 끝나면 돌지 않는다

    SW_EXPECT_TRUE( fixture._pAbilities->tryActivateAbility( AbilitySpecHandle{} ) == AbilityActivationResult::InvalidSpec );
    SW_EXPECT_TRUE( AbilitySystemComponentTestAccess::clearAbility( *fixture._pAbilities, handle ) );
    SW_EXPECT_FALSE( AbilitySystemComponentTestAccess::clearAbility( *fixture._pAbilities, handle ) );
    SW_EXPECT_EQUAL( 0u, fixture._pAbilities->abilities().getCount() );
}

SW_TEST_CASE( AbilityTest, ClearingARunningAbilityCancelsIt )
{
    AbilityFixture                     fixture;
    uint32                  endedLater   = 0;
    Subscription            subscription = fixture._pAbilities->events().registerAbilityEnded( SW_DELEGATE_LAMBDA( AbilitySystemComponent::AbilityEndedDelegate, [&]( const Ability&, bool bCancelled )
               { endedLater += bCancelled ? 1u : 0u; } ) );
    CountingAbility&           ability      = fixture.give();
    const AbilitySpecHandle handle       = ability.getSpecHandle();
    SW_REQUIRE_TRUE( fixture._pAbilities->tryActivateAbility( handle ) == AbilityActivationResult::Activated );
    SW_EXPECT_TRUE( AbilitySystemComponentTestAccess::clearAbility( *fixture._pAbilities, handle ) );
    SW_EXPECT_EQUAL( 1u, endedLater );
}

SW_TEST_CASE( AbilityTest, RetriggerRestartsARunningAbility )
{
    AbilityFixture        fixture;
    AbilityDef config;
    config._bRetriggerInstancedAbility = SW_TRUE;
    CountingAbility&           ability    = fixture.give( config );
    const AbilitySpecHandle handle     = ability.getSpecHandle();
    SW_REQUIRE_TRUE( fixture._pAbilities->tryActivateAbility( handle ) == AbilityActivationResult::Activated );
    SW_REQUIRE_TRUE( fixture._pAbilities->tryActivateAbility( handle ) == AbilityActivationResult::Activated );
    SW_EXPECT_EQUAL( 2u, ability._activatedCount );
    SW_EXPECT_EQUAL( 1u, ability._cancelledCount );
}

SW_TEST_CASE( AbilityTest, PassiveActivatesWhenGranted )
{
    AbilityFixture        fixture;
    AbilityDef config;
    config._bActivateOnGranted = SW_TRUE;
    SW_EXPECT_EQUAL( 1u, fixture.give( config )._activatedCount );
}

SW_TEST_CASE( AbilityTest, TagConditionsDecideActivation )
{
    AbilityFixture         fixture;
    const TagID stunned = "Test.State.Stunned"_tag;
    const TagID armed   = "Test.State.Armed"_tag;
    AbilityDef  config;
    config._activationRequiredTags  = Util::makeTags( { armed } );
    config._activationBlockedTags   = Util::makeTags( { stunned } );
    CountingAbility&           ability = fixture.give( config );
    const AbilitySpecHandle handle  = ability.getSpecHandle();
    SW_EXPECT_TRUE( fixture._pAbilities->canActivateAbility( handle ) == AbilityActivationResult::MissingRequiredTag );
    fixture._pAbilities->getOwnedTagCounts().updateCount( armed, 1 );
    SW_EXPECT_TRUE( fixture._pAbilities->canActivateAbility( handle ) == AbilityActivationResult::Activated );
    fixture._pAbilities->getOwnedTagCounts().updateCount( stunned, 1 );
    SW_EXPECT_TRUE( fixture._pAbilities->canActivateAbility( handle ) == AbilityActivationResult::BlockedByTag );
    fixture._pAbilities->getOwnedTagCounts().updateCount( stunned, -1 );
    ability._bReject = SW_TRUE;
    SW_EXPECT_TRUE( fixture._pAbilities->canActivateAbility( handle ) == AbilityActivationResult::RejectedByAbility );
}

SW_TEST_CASE( AbilityTest, RunningAbilityOwnsTagsBlocksAndCancelsOthers )
{
    AbilityFixture         fixture;
    const TagID melee   = "Test.Ability.Melee"_tag;
    const TagID casting = "Test.State.Casting"_tag;
    AbilityDef  meleeConfig;
    meleeConfig._abilityTags = Util::makeTags( { melee } );
    CountingAbility& swing      = fixture.give( meleeConfig );

    AbilityDef spellConfig;
    spellConfig._activationOwnedTags     = Util::makeTags( { casting } );
    spellConfig._blockAbilitiesWithTags  = Util::makeTags( { melee } );
    spellConfig._cancelAbilitiesWithTags = Util::makeTags( { melee } );
    CountingAbility& spell                  = fixture.give( spellConfig );

    SW_REQUIRE_TRUE( fixture._pAbilities->tryActivateAbility( swing.getSpecHandle() ) == AbilityActivationResult::Activated );
    SW_REQUIRE_TRUE( fixture._pAbilities->tryActivateAbility( spell.getSpecHandle() ) == AbilityActivationResult::Activated );
    SW_EXPECT_EQUAL( 1u, swing._cancelledCount );
    SW_EXPECT_TRUE( fixture._pAbilities->getOwnedTagCounts().hasMatchingTag( casting ) );
    SW_EXPECT_TRUE( fixture._pAbilities->canActivateAbility( swing.getSpecHandle() ) == AbilityActivationResult::BlockedByTag );

    AbilityTestAccess::endAbility( spell );
    SW_EXPECT_FALSE( fixture._pAbilities->getOwnedTagCounts().hasMatchingTag( casting ) );
    SW_EXPECT_TRUE( fixture._pAbilities->canActivateAbility( swing.getSpecHandle() ) == AbilityActivationResult::Activated );
}

SW_TEST_CASE( AbilityTest, CostAndCooldownApplyOnCommit )
{
    AbilityFixture  fixture;
    shared_ptr<AbilityEffectDef> pCost = AbilityFixture::makeEffect( EffectDurationPolicy::Instant );
    AbilityFixture::addModifier( *pCost, AbilityFixture::kMana, AttributeModOp::Add, -30.0f );
    shared_ptr<AbilityEffectDef> pCooldown = AbilityFixture::makeEffect( EffectDurationPolicy::HasDuration, Duration::fromSeconds( 1.0f ) );
    pCooldown->_grantedTags = Util::makeTags( { "Test.Cooldown.Fire"_tag } );
    AbilityDef config;
    config._pCostEffect            = pCost;
    config._pCooldownEffect        = pCooldown;
    CountingAbility& ability          = fixture.give( config );
    ability._bCommitOnActivate     = SW_TRUE;
    ability._bEndAtOnce            = SW_TRUE;
    const AbilitySpecHandle handle = ability.getSpecHandle();

    SW_REQUIRE_TRUE( fixture._pAbilities->tryActivateAbility( handle ) == AbilityActivationResult::Activated );
    SW_EXPECT_EQUAL( 20.0f, fixture.base( AbilityFixture::kMana ) );
    SW_EXPECT_TRUE( ability.isOnCooldown() );
    SW_EXPECT_NEAR( 1.0f, ability.getCooldownRemaining(), 1e-4f );
    SW_EXPECT_TRUE( fixture._pAbilities->tryActivateAbility( handle ) == AbilityActivationResult::OnCooldown );

    AbilitySystemComponentTestAccess::advanceTime( *fixture._pAbilities, GameSeconds{ 1.5f } );
    SW_EXPECT_TRUE( fixture._pAbilities->tryActivateAbility( handle ) == AbilityActivationResult::CannotAffordCost );
    SW_EXPECT_EQUAL( 20.0f, fixture.base( AbilityFixture::kMana ) );
}

SW_TEST_CASE( AbilityTest, InputPressActivatesAndReleaseIsDelivered )
{
    AbilityFixture           fixture;
    CountingAbility& ability = fixture.give( AbilityDef{}, 3 );
    fixture._pAbilities->abilityInputPressed( 9 );
    SW_EXPECT_EQUAL( 0u, ability._activatedCount );
    fixture._pAbilities->abilityInputPressed( AbilitySpecHandle::kNoInputID );
    fixture._pAbilities->abilityInputPressed( 3 );
    SW_EXPECT_EQUAL( 1u, ability._activatedCount );
    SW_EXPECT_TRUE( ability.isInputPressed() );
    fixture._pAbilities->abilityInputPressed( 3 ); // 도는 중이면 다시 발동하지 않는다
    SW_EXPECT_EQUAL( 1u, ability._activatedCount );
    fixture._pAbilities->abilityInputReleased( 3 );
    SW_EXPECT_FALSE( ability.isInputPressed() );
    SW_EXPECT_EQUAL( 1u, ability._releasedCount );
}

SW_TEST_CASE( AbilityTest, EventsTriggerByTagHierarchy )
{
    AbilityFixture        fixture;
    AbilityDef config;
    config._triggerEventTags = Util::makeTags( { "Test.Event.Hit"_tag } );
    CountingAbility& ability    = fixture.give( config );
    ability._bEndAtOnce      = SW_TRUE;

    SW_EXPECT_EQUAL( 1, fixture._pAbilities->handleGameplayEvent( "Test.Event.Hit.Fire"_tag, AbilityEventData{} ) );
    SW_EXPECT_EQUAL( 1u, ability._activatedCount );
    SW_EXPECT_EQUAL( 0, fixture._pAbilities->handleGameplayEvent( "Test.Event.Other"_tag, AbilityEventData{} ) );
    SW_EXPECT_EQUAL( 0, fixture._pAbilities->handleGameplayEvent( TagID{}, AbilityEventData{} ) );
}

// 구독자는 그 태그와 조상 태그로 받는다. 형제 태그는 받지 않는다.
SW_TEST_CASE( AbilityTest, EventSubscribersHearDescendants )
{
    AbilityFixture          fixture;
    uint32       parent              = 0;
    uint32       sibling             = 0;
    Subscription parentSubscription  = fixture._pAbilities->events().registerGameplayEvent( "Test.Event.Hit"_tag, SW_DELEGATE_LAMBDA( AbilitySystemComponent::AbilityEventDelegate, [&]( const AbilityEventData& )
     { ++parent; } ) );
    Subscription siblingSubscription = fixture._pAbilities->events().registerGameplayEvent( "Test.Event.Heal"_tag, SW_DELEGATE_LAMBDA( AbilitySystemComponent::AbilityEventDelegate, [&]( const AbilityEventData& )
    { ++sibling; } ) );
    (void)fixture._pAbilities->handleGameplayEvent( "Test.Event.Hit.Fire"_tag, AbilityEventData{} );
    SW_EXPECT_EQUAL( 1u, parent );
    SW_EXPECT_EQUAL( 0u, sibling );
}

SW_TEST_CASE( AbilityTest, OwnedTagTriggersOnlyWhenItAppears )
{
    AbilityFixture         fixture;
    const TagID burning = "Test.State.Burning"_tag;
    AbilityDef  config;
    config._ownedTagTriggerTags = Util::makeTags( { burning } );
    CountingAbility& ability       = fixture.give( config );
    ability._bEndAtOnce         = SW_TRUE;
    fixture._pAbilities->getOwnedTagCounts().updateCount( burning, 1 );
    SW_EXPECT_EQUAL( 1u, ability._activatedCount );
    fixture._pAbilities->getOwnedTagCounts().updateCount( burning, 1 ); // 0 → 1 일 때만이다
    SW_EXPECT_EQUAL( 1u, ability._activatedCount );
}

SW_TEST_CASE( AbilityTest, ActivateByTagAndCancelAll )
{
    AbilityFixture         fixture;
    const TagID melee = "Test.Ability.Melee"_tag;
    AbilityDef  config;
    config._abilityTags   = Util::makeTags( { "Test.Ability.Melee.Swing"_tag } );
    CountingAbility& ability = fixture.give( config );
    SW_EXPECT_TRUE( fixture._pAbilities->tryActivateAbilitiesByTag( Util::makeTags( { melee } ) ) );
    SW_EXPECT_TRUE( ability.isActive() );
    SW_EXPECT_FALSE( fixture._pAbilities->tryActivateAbilitiesByTag( Util::makeTags( { "Test.Ability.Other"_tag } ) ) );
    AbilitySystemComponentTestAccess::cancelAbilitiesWithTags( *fixture._pAbilities, Util::makeTags( { melee } ), &ability ); // 빼 둔 것은 취소하지 않는다
    SW_EXPECT_TRUE( ability.isActive() );
    fixture._pAbilities->cancelAllAbilities();
    SW_EXPECT_FALSE( ability.isActive() );
    SW_EXPECT_EQUAL( 1u, ability._cancelledCount );
}

// 어빌리티가 콜백 안에서 자기를 치워도 순회가 깨지지 않는다.
SW_TEST_CASE( AbilityTest, RemovalDuringCallbacksIsDeferred )
{
    AbilityFixture                     fixture;
    AbilitySystemComponent* pAbilities   = fixture._pAbilities;
    uint32                  ends         = 0;
    CountingAbility&           first        = fixture.give();
    CountingAbility&           second       = fixture.give();
    const AbilitySpecHandle firstHandle  = first.getSpecHandle();
    const AbilitySpecHandle secondHandle = second.getSpecHandle();
    Subscription            subscription = pAbilities->events().registerAbilityEnded( SW_DELEGATE_LAMBDA( AbilitySystemComponent::AbilityEndedDelegate, [&, pAbilities, secondHandle]( const Ability&, bool )
               {
        ++ends;
        (void)AbilitySystemComponentTestAccess::clearAbility( *pAbilities, secondHandle );
    } ) );
    SW_REQUIRE_TRUE( pAbilities->tryActivateAbility( firstHandle ) == AbilityActivationResult::Activated );
    SW_REQUIRE_TRUE( pAbilities->tryActivateAbility( secondHandle ) == AbilityActivationResult::Activated );
    pAbilities->cancelAllAbilities();
    SW_EXPECT_TRUE( ends >= 1u );
    SW_EXPECT_TRUE( pAbilities->abilities().findAbility( secondHandle ) == nullptr );
    SW_EXPECT_EQUAL( 1u, pAbilities->abilities().getCount() );
}

/**
 * @brief [AbilityTest] 쉬는 틱: 시간으로 움직일 것이 없으면 주 틱이 꺼지고, 기간 이펙트 · 켜진 어빌리티가 생기면 켜졌다가 끝나면 다시 꺼진다. 무한 이펙트는 틱을 켜지 않고, 수동 시간이면 늘 꺼진다
 */
SW_TEST_CASE( AbilityTest, IdleComponentStopsTicking )
{
    AbilityFixture fixture;
    SW_EXPECT_FALSE( fixture._pAbilities->canEverTick() );

    (void)fixture.apply( AbilityFixture::makeEffect( EffectDurationPolicy::Infinite ) );
    SW_EXPECT_FALSE( fixture._pAbilities->canEverTick() ); // 시간으로 움직이지 않는다

    const shared_ptr<AbilityEffectDef> pTimed = AbilityFixture::makeEffect( EffectDurationPolicy::HasDuration, Duration::fromSeconds( 1.0f ) );
    const ActiveEffectHandle handle = fixture.apply( pTimed );
    SW_EXPECT_TRUE( fixture._pAbilities->canEverTick() );
    AbilitySystemComponentTestAccess::advanceTime( *fixture._pAbilities, GameSeconds{ 1.1f } );
    SW_EXPECT_FALSE( AbilitySystemComponentTestAccess::isActiveEffect( *fixture._pAbilities, handle ) );
    SW_EXPECT_FALSE( fixture._pAbilities->canEverTick() );

    CountingAbility& ability = fixture.give();
    SW_EXPECT_FALSE( fixture._pAbilities->canEverTick() ); // 받기만 한 어빌리티는 돌지 않는다
    SW_REQUIRE_TRUE( fixture._pAbilities->tryActivateAbility( ability.getSpecHandle() ) == AbilityActivationResult::Activated );
    SW_EXPECT_TRUE( fixture._pAbilities->canEverTick() );
    AbilityTestAccess::endAbility( ability );
    SW_EXPECT_FALSE( fixture._pAbilities->canEverTick() );

    fixture._pAbilities->setManualTime( true );
    const ActiveEffectHandle manualHandle = fixture.apply( pTimed );
    SW_EXPECT_TRUE( AbilitySystemComponentTestAccess::isActiveEffect( *fixture._pAbilities, manualHandle ) );
    SW_EXPECT_FALSE( fixture._pAbilities->canEverTick() );
    fixture._pAbilities->setManualTime( false );
    SW_EXPECT_TRUE( fixture._pAbilities->canEverTick() );
}

/** @brief [AbilityTest] 시작하면서 끝난 작업은 지워지므로 포인터를 돌려주지 않는다 */
SW_TEST_CASE( AbilityTest, TaskFinishedWhileStartingReturnsNull )
{
    const AbilityFixture         fixture;
    unique_ptr<ZeroDelayAbility> pAbility = make_unique<ZeroDelayAbility>();
    ZeroDelayAbility&            ability  = *pAbility;
    const AbilitySpecHandle      handle   = AbilitySystemComponentTestAccess::giveAbility( *fixture._pAbilities, std::move( pAbility ) );
    SW_REQUIRE_TRUE( fixture._pAbilities->tryActivateAbility( handle ) == AbilityActivationResult::Activated );

    SW_EXPECT_EQUAL( 1u, ability._finishedCount );
    SW_EXPECT_TRUE( ability._pReturned == nullptr );
    SW_EXPECT_EQUAL( 0u, AbilityTestAccess::getActiveTaskCount( ability ) );
}

// ---------------------------------------------------------------------- 발동 조건 · 끝 효과 · 몽타주

/** @brief [AbilityActivationTest] 발동 조건(`when`)이 거짓이면 발동하지 않고 비용 · 쿨다운이 들지 않으며, 참이 되면 발동한다 */
SW_TEST_CASE( AbilityActivationTest, FalseConditionCostsNothing )
{
    const TagID enraged = "Test.State.Enraged"_tag;
    const TagID cooling = "Test.Cooldown.Rage"_tag;

    AbilityCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"XML(<AbilityCatalog>
  <AbilityEffect id="GE_RageCost" durationPolicy="Instant"><Modifier attribute="Mana" op="Add" magnitude="-20"/></AbilityEffect>
  <AbilityEffect id="GE_RageCooldown" durationPolicy="HasDuration" duration="5"><GrantedTag tag="Test.Cooldown.Rage"/></AbilityEffect>
  <Ability id="GA_Rage" class="ApplyEffects" cost="GE_RageCost" cooldown="GE_RageCooldown" when="tag(Test.State.Enraged)"/>
  <AbilitySet id="AS_Rage"><Ability id="GA_Rage"/></AbilitySet>
</AbilityCatalog>)XML",
                                                   "AbilityActivationTest" ) );
    const AbilityClassRegistry classes;
    const AbilityFixture       fixture;
    fixture._pAbilities->setCatalog( &catalog );
    fixture._pAbilities->setClassRegistry( &classes );
    SW_REQUIRE_TRUE( fixture._pAbilities->giveAbilitySet( hashed_string( "AS_Rage" ), AbilitySetAttributeSetEntry{} ) );
    const AbilitySpecHandle handle = fixture._pAbilities->abilities().findHandle( hashed_string( "GA_Rage" ) );

    SW_EXPECT_TRUE( fixture._pAbilities->tryActivateAbility( handle ) == AbilityActivationResult::ConditionNotMet );
    SW_EXPECT_EQUAL( 50.0f, fixture.current( AbilityFixture::kMana ) );
    SW_EXPECT_EQUAL( 0, fixture._pAbilities->getOwnedTagCounts().getCount( cooling ) );

    fixture._pAbilities->getOwnedTagCounts().updateCount( enraged, 1 );
    SW_EXPECT_TRUE( fixture._pAbilities->tryActivateAbility( handle ) == AbilityActivationResult::Activated );
    SW_EXPECT_EQUAL( 30.0f, fixture.current( AbilityFixture::kMana ) );
    SW_EXPECT_EQUAL( 1, fixture._pAbilities->getOwnedTagCounts().getCount( cooling ) );
}

/** @brief [AbilityEffectTest] 끝 효과(`<OnEnd>`)는 만료와 제거에서 다른 줄을 걸고, 조건이 거짓인 줄은 건너뛰며, 리셋으로 걷을 때는 걸지 않는다 */
SW_TEST_CASE( AbilityEffectTest, EndEffectsDifferForExpiryAndRemoval )
{
    const TagID expired = "Test.State.AfterExpiry"_tag;
    const TagID removed = "Test.State.AfterRemoval"_tag;
    const TagID never  = "Test.State.Never"_tag;
    (void)"Test.State.Primed"_tag;

    AbilityCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"XML(<AbilityCatalog>
  <AbilityEffect id="GE_Fuse" durationPolicy="HasDuration" duration="1">
    <OnEnd id="GE_AfterExpiry" reason="Expired"/>
    <OnEnd id="GE_Never" reason="Expired" when="tag(Test.State.Primed)"/>
    <OnEnd id="GE_AfterRemoval" reason="Removed"/>
  </AbilityEffect>
  <AbilityEffect id="GE_AfterExpiry" durationPolicy="Infinite"><GrantedTag tag="Test.State.AfterExpiry"/></AbilityEffect>
  <AbilityEffect id="GE_AfterRemoval" durationPolicy="Infinite"><GrantedTag tag="Test.State.AfterRemoval"/></AbilityEffect>
  <AbilityEffect id="GE_Never" durationPolicy="Infinite"><GrantedTag tag="Test.State.Never"/></AbilityEffect>
</AbilityCatalog>)XML",
                                                   "AbilityEffectTest" ) );

    const AbilityFixture expiry;
    expiry._pAbilities->setCatalog( &catalog );
    SW_REQUIRE_TRUE( expiry._pAbilities->applyEffectToSelf( hashed_string( "GE_Fuse" ) ).isValid() );
    AbilitySystemComponentTestAccess::advanceTime( *expiry._pAbilities, GameSeconds{ 1.5f } );
    SW_EXPECT_EQUAL( 1, expiry._pAbilities->getOwnedTagCounts().getCount( expired ) );
    SW_EXPECT_EQUAL( 0, expiry._pAbilities->getOwnedTagCounts().getCount( removed ) );
    SW_EXPECT_EQUAL( 0, expiry._pAbilities->getOwnedTagCounts().getCount( never ) );

    const AbilityFixture removal;
    removal._pAbilities->setCatalog( &catalog );
    const ActiveEffectHandle fuse = removal._pAbilities->applyEffectToSelf( hashed_string( "GE_Fuse" ) );
    SW_REQUIRE_TRUE( removal._pAbilities->removeActiveEffect( fuse ) );
    SW_EXPECT_EQUAL( 0, removal._pAbilities->getOwnedTagCounts().getCount( expired ) );
    SW_EXPECT_EQUAL( 1, removal._pAbilities->getOwnedTagCounts().getCount( removed ) );

    const AbilityFixture reset;
    reset._pAbilities->setCatalog( &catalog );
    SW_REQUIRE_TRUE( reset._pAbilities->applyEffectToSelf( hashed_string( "GE_Fuse" ) ).isValid() );
    SW_EXPECT_TRUE( reset._pAbilities->resetToSpawnState() == SpawnStateReset::Reset );
    SW_EXPECT_EQUAL( 0u, reset._pAbilities->effects().getCount() );
}

/** @brief [AbilityActivationTest] `ApplyEffects` 어빌리티는 발동하며 `montage` 의 상태를 주인의 애니메이터에 튼다 */
SW_TEST_CASE( AbilityActivationTest, ApplyEffectsPlaysItsMontage )
{
    const shared_ptr<Skeleton> skeleton = PlanarSkinComponentTestAccess::makeSkeleton( 2.0f, 4u );
    SW_REQUIRE_TRUE( skeleton != nullptr );
    const vector<PlanarSkinKey> listKey = {
        {0.0f,  0.0f},
        {2.0f, 20.0f}
    };
    const shared_ptr<AnimationClip> clip = PlanarSkinComponentTestAccess::makeClip( *skeleton, listKey, Duration::zero() );
    SW_REQUIRE_TRUE( clip != nullptr );

    AbilityCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<AbilityCatalog>
  <Ability id="GA_Cast" class="ApplyEffects" montage="Cast"/>
  <AbilitySet id="AS_Cast"><Ability id="GA_Cast"/></AbilitySet>
</AbilityCatalog>)",
                                                   "AbilityActivationTest" ) );
    const AbilityClassRegistry classes;
    AbilityFixture             fixture;
    fixture._pAbilities->setCatalog( &catalog );
    fixture._pAbilities->setClassRegistry( &classes );
    SkeletalAnimatorComponent* const pAnimator = fixture._pAbilities->getOwner().addComponent<SkeletalAnimatorComponent>();
    SW_REQUIRE_NOT_NULL( pAnimator );
    pAnimator->setClip( hashed_string( "Idle" ), clip );
    pAnimator->setClip( hashed_string( "Cast" ), clip );
    pAnimator->setInitialState( "Idle" );
    fixture._manager.beginPlay();
    SW_REQUIRE_TRUE( fixture._pAbilities->giveAbilitySet( hashed_string( "AS_Cast" ), AbilitySetAttributeSetEntry{} ) );
    SW_REQUIRE_TRUE( pAnimator->getCurrentStateName() == hashed_string( "Idle" ) );

    SW_EXPECT_TRUE( fixture._pAbilities->tryActivateAbility( fixture._pAbilities->abilities().findHandle( hashed_string( "GA_Cast" ) ) ) == AbilityActivationResult::Activated );
    SW_EXPECT_TRUE( pAnimator->getCurrentStateName() == hashed_string( "Cast" ) );
    fixture._manager.endPlay();
}

SW_TEST_FILE_END()
