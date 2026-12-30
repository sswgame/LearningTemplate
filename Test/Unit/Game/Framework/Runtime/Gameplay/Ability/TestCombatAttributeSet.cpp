// CombatAttributeSetTest — 전투 어트리뷰트 규칙: 범위 자르기, 최대치가 줄 때 현재치 따라 줄이기, 메타 피해 · 회복 옮기기, 피격 · 쓰러짐 이벤트와 한 번만 죽기, 맞음 사건이 피해 이펙트로 드는 길.
#include "pch.h"

#include "Core/Event/EventDispatcherSubsystem.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/TagRegistry.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include "Engine/World/Character/Hit/CharacterHitResult.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/Flow/GameEventUtil.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Gameplay/Ability/Ability.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEffectDef.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEventData.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"
#include "Game/Framework/Runtime/Gameplay/Ability/TagCountContainer.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/CombatAttributeTestUtil.h"

namespace sw
{
    /** @brief 걸어 둔 일을 다음 틱 본문에서 한 번 돌립니다. 틱 워커에서 닿는 길을 틱 표지가 선 채로 부르려고 쓴다. */
    REFLECT( HideInMenu )
    struct TickTestComponent : public Component
    {
        REFLECT_BODY();
        Delegate<void()> _onTick{};

        explicit TickTestComponent( GameObject& owner )
            : Component{ owner }
        {
        }

        void onTick( TickContext& context ) override
        {
            Component::onTick( context );
            if ( _onTick.isBound() )
                _onTick();
            _onTick = Delegate<void()>{};
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestCombatAttributeSet )

using namespace sw;

namespace
{
    /** @struct CombatAttributeSetTestAccess @brief `CombatAttributeSet` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct CombatAttributeSetTestAccess
    {
        static TagID getDeathEventTag() { return TagRegistry::requireNative( "Event.Death" ); }
        static TagID getHitEventTag() { return TagRegistry::requireNative( "Event.Hit" ); }
    };

    /** @brief 발동한 채 머무는 어빌리티입니다. 끝난 까닭을 셉니다. */
    class CombatTestAbility final : public Ability
    {
    public:
        uint32 _activatedCount{ 0 };
        uint32 _cancelledCount{ 0 };

        void activateAbility( const AbilityEventData* pTriggerEvent ) override
        {
            (void)pTriggerEvent;
            ++_activatedCount;
        }
        void onEndAbility( bool bWasCancelled ) override { _cancelledCount += bWasCancelled ? 1u : 0u; }
    };

    /** @brief `CombatAttributeSet` 을 붙인 오브젝트 하나와 피격 · 쓰러짐 이벤트 기록입니다. */
    struct CombatFixture
    {
        GameObjectManager       _manager;
        AbilitySystemComponent* _pAbilities{ nullptr };
        vector<TagID>           _listEventTag{};
        Subscription            _hitSubscription{};
        Subscription            _deathSubscription{};
        float32                 _lastHitMagnitude{ 0.0f };
        GameObjectHandle        _lastHitInstigator{};
        GameObjectHandle        _lastHitTarget{};

        CombatFixture()
            : _pAbilities{ _manager.createGameObject( hashed_string( "Fighter" ) )->addComponent<AbilitySystemComponent>() }
        {
            (void)AbilitySystemComponentTestAccess::addAttributeSet( *_pAbilities, test::CombatAttributeTestUtil::makeCombatAttributeSet() );
            _hitSubscription   = _pAbilities->events().registerGameplayEvent( CombatAttributeSetTestAccess::getHitEventTag(), SW_DELEGATE_LAMBDA( AbilitySystemComponent::AbilityEventDelegate, [this]( const AbilityEventData& event )
            {
                _listEventTag.push_back( CombatAttributeSetTestAccess::getHitEventTag() );
                _lastHitMagnitude  = event._magnitude;
                _lastHitInstigator = event._instigator;
                _lastHitTarget     = event._target;
            } ) );
            _deathSubscription = _pAbilities->events().registerGameplayEvent( CombatAttributeSetTestAccess::getDeathEventTag(), SW_DELEGATE_LAMBDA( AbilitySystemComponent::AbilityEventDelegate, [this]( const AbilityEventData& )
            { _listEventTag.push_back( CombatAttributeSetTestAccess::getDeathEventTag() ); } ) );
        }

        float32 current( const hashed_string& name ) const { return _pAbilities->getAttributeValue( name ).value_or( -9999.0f ); }
        float32 base( const hashed_string& name ) const { return _pAbilities->attributes().findBaseValue( name ).value_or( -9999.0f ); }
        bool    isDead() const { return _pAbilities->getOwnedTagCounts().hasMatchingTag( TargetFilter::getDeadTag() ); }

        /** @brief @p name 에 @p amount 를 더하는 즉시 이펙트를 겁니다. */
        void applyInstant( const hashed_string& name, float32 amount ) { (void)apply( EffectDurationPolicy::Instant, name, amount ); }

        /** @brief @p name 에 @p amount 를 더하는 이펙트를 겁니다. */
        ActiveEffectHandle apply( EffectDurationPolicy policy, const hashed_string& name, float32 amount ) const
        {
            shared_ptr<AbilityEffectDef> pDef = make_shared<AbilityEffectDef>();
            pDef->_durationPolicy             = policy;
            AbilityEffectModifier modifier;
            modifier._attribute                    = name;
            modifier._op                           = AttributeModOp::Add;
            modifier._scalableMagnitude._baseValue = amount;
            pDef->_listModifier.push_back( modifier );
            return _pAbilities->applyEffectSpecToSelf( _pAbilities->makeOutgoingSpec( pDef ) );
        }
    };
} // namespace

/**
 * @brief [CombatAttributeSetTest] 기본값은 문서대로다 - 체력 · 마나 100, 공격력 10, 방어 0, 이동 속도 5, 메타 0
 */
SW_TEST_CASE( CombatAttributeSetTest, DefaultsMatchTheDocumentedValues )
{
    const CombatFixture fixture;
    SW_EXPECT_EQUAL( 100.0f, fixture.current( CombatAttributes::health() ) );
    SW_EXPECT_EQUAL( 100.0f, fixture.current( CombatAttributes::maxHealth() ) );
    SW_EXPECT_EQUAL( 100.0f, fixture.current( CombatAttributes::mana() ) );
    SW_EXPECT_EQUAL( 100.0f, fixture.current( CombatAttributes::maxMana() ) );
    SW_EXPECT_EQUAL( 10.0f, fixture.current( CombatAttributes::attackPower() ) );
    SW_EXPECT_EQUAL( 0.0f, fixture.current( CombatAttributes::armor() ) );
    SW_EXPECT_EQUAL( 5.0f, fixture.current( CombatAttributes::moveSpeed() ) );
    SW_EXPECT_EQUAL( 0.0f, fixture.current( CombatAttributes::incomingDamage() ) );
    SW_EXPECT_EQUAL( 0.0f, fixture.current( CombatAttributes::incomingHealing() ) );
    SW_EXPECT_FALSE( fixture.isDead() );
}

/**
 * @brief [CombatAttributeSetTest] 컴포넌트에 붙기 전에는 최대치를 읽지 않아 아래쪽만 자른다. 범위 규칙이 없는 어트리뷰트(방어)는 음수도 그대로다
 */
SW_TEST_CASE( CombatAttributeSetTest, UnattachedSetClampsOnlyTheFloor )
{
    CombatAttributeSet set;
    float32            value = -5.0f;
    set.preAttributeChange( CombatAttributes::health(), value );
    SW_EXPECT_EQUAL( 0.0f, value );
    value = 500.0f;
    set.preAttributeBaseChange( CombatAttributes::mana(), value );
    SW_EXPECT_EQUAL( 500.0f, value );
    value = -1.0f;
    set.preAttributeChange( CombatAttributes::moveSpeed(), value );
    SW_EXPECT_EQUAL( 0.0f, value );
    value = -3.0f;
    set.preAttributeChange( CombatAttributes::armor(), value );
    SW_EXPECT_EQUAL( -3.0f, value );
}

/**
 * @brief [CombatAttributeSetTest] 체력과 마나는 [0, 최대치] 안에, 이동 속도와 최대치는 0 이상에 머문다 - base 와 current 모두
 */
SW_TEST_CASE( CombatAttributeSetTest, ValuesStayWithinTheirRange )
{
    CombatFixture fixture;
    SW_EXPECT_TRUE( fixture._pAbilities->setAttributeBaseValue( CombatAttributes::health(), 500.0f ) );
    SW_EXPECT_EQUAL( 100.0f, fixture.base( CombatAttributes::health() ) );
    SW_EXPECT_TRUE( fixture._pAbilities->setAttributeBaseValue( CombatAttributes::mana(), -5.0f ) );
    SW_EXPECT_EQUAL( 0.0f, fixture.base( CombatAttributes::mana() ) );
    SW_EXPECT_EQUAL( 0.0f, fixture.current( CombatAttributes::mana() ) );
    SW_EXPECT_TRUE( fixture._pAbilities->setAttributeBaseValue( CombatAttributes::moveSpeed(), -1.0f ) );
    SW_EXPECT_EQUAL( 0.0f, fixture.current( CombatAttributes::moveSpeed() ) );
    SW_EXPECT_TRUE( fixture._pAbilities->setAttributeBaseValue( CombatAttributes::maxHealth(), -1.0f ) );
    SW_EXPECT_EQUAL( 0.0f, fixture.base( CombatAttributes::maxHealth() ) );
    SW_EXPECT_EQUAL( 0.0f, fixture.current( CombatAttributes::health() ) ); // 최대치를 따라 내려왔다
}

/**
 * @brief [CombatAttributeSetTest] 최대치가 줄면 현재치가 따라 줄고, 최대치가 늘 때는 차오르지 않는다 - 마나도 같다
 */
SW_TEST_CASE( CombatAttributeSetTest, LoweringMaximumPullsCurrentDownRaisingDoesNotFill )
{
    CombatFixture fixture;
    SW_EXPECT_TRUE( fixture._pAbilities->setAttributeBaseValue( CombatAttributes::maxHealth(), 60.0f ) );
    SW_EXPECT_EQUAL( 60.0f, fixture.base( CombatAttributes::health() ) );
    SW_EXPECT_EQUAL( 60.0f, fixture.current( CombatAttributes::health() ) );
    SW_EXPECT_TRUE( fixture._pAbilities->setAttributeBaseValue( CombatAttributes::maxHealth(), 200.0f ) );
    SW_EXPECT_EQUAL( 60.0f, fixture.current( CombatAttributes::health() ) );

    SW_EXPECT_TRUE( fixture._pAbilities->setAttributeBaseValue( CombatAttributes::maxMana(), 30.0f ) );
    SW_EXPECT_EQUAL( 30.0f, fixture.current( CombatAttributes::mana() ) );
}

/**
 * @brief [CombatAttributeSetTest] 최대 체력 버프가 풀리면 그 사이 차오른 체력이 원래 최대치로 내려온다
 */
SW_TEST_CASE( CombatAttributeSetTest, MaximumBuffRemovalPullsHealthBack )
{
    CombatFixture            fixture;
    const ActiveEffectHandle handle = fixture.apply( EffectDurationPolicy::Infinite, CombatAttributes::maxHealth(), 50.0f );
    SW_EXPECT_EQUAL( 150.0f, fixture.current( CombatAttributes::maxHealth() ) );
    SW_EXPECT_EQUAL( 100.0f, fixture.current( CombatAttributes::health() ) ); // 버프만으로는 차오르지 않는다
    SW_EXPECT_TRUE( fixture._pAbilities->setAttributeBaseValue( CombatAttributes::health(), 150.0f ) );
    SW_EXPECT_EQUAL( 150.0f, fixture.current( CombatAttributes::health() ) );

    SW_EXPECT_TRUE( fixture._pAbilities->removeActiveEffect( handle ) );
    SW_EXPECT_EQUAL( 100.0f, fixture.current( CombatAttributes::maxHealth() ) );
    SW_EXPECT_EQUAL( 100.0f, fixture.base( CombatAttributes::health() ) );
    SW_EXPECT_EQUAL( 100.0f, fixture.current( CombatAttributes::health() ) );
}

/**
 * @brief [CombatAttributeSetTest] 결함: 최대치가 줄 때 base 만 보아, base 는 새 최대치 안인데 지속 이펙트로 오른 current 가 최대치 위에 남았다. 다시 집계해 자른다
 */
SW_TEST_CASE( CombatAttributeSetTest, LoweringMaximumClampsCurrentRaisedByAnEffect )
{
    CombatFixture fixture;
    SW_EXPECT_TRUE( fixture._pAbilities->setAttributeBaseValue( CombatAttributes::health(), 80.0f ) );
    (void)fixture.apply( EffectDurationPolicy::Infinite, CombatAttributes::health(), 30.0f );
    SW_REQUIRE_TRUE( fixture.current( CombatAttributes::health() ) == 100.0f ); // 80 + 30 이 최대치에 잘렸다

    SW_EXPECT_TRUE( fixture._pAbilities->setAttributeBaseValue( CombatAttributes::maxHealth(), 90.0f ) );
    SW_EXPECT_EQUAL( 80.0f, fixture.base( CombatAttributes::health() ) ); // base 는 범위 안이라 그대로다
    SW_EXPECT_EQUAL( 90.0f, fixture.current( CombatAttributes::health() ) );
}

/**
 * @brief [CombatAttributeSetTest] 메타 피해는 체력으로 옮겨지고 바로 비워진다 - 다음 피해가 쌓이지 않고, 맞을 때마다 깎인 체력을 실은 피격 이벤트가 나간다
 */
SW_TEST_CASE( CombatAttributeSetTest, IncomingDamageMovesToHealthAndClears )
{
    CombatFixture fixture;
    fixture.applyInstant( CombatAttributes::incomingDamage(), 30.0f );
    SW_EXPECT_EQUAL( 70.0f, fixture.current( CombatAttributes::health() ) );
    SW_EXPECT_EQUAL( 0.0f, fixture.base( CombatAttributes::incomingDamage() ) );
    SW_EXPECT_EQUAL( 0.0f, fixture.current( CombatAttributes::incomingDamage() ) );
    SW_EXPECT_EQUAL( 30.0f, fixture._lastHitMagnitude );
    SW_EXPECT_TRUE( fixture._lastHitInstigator == fixture._pAbilities->getOwner().getHandle() ); // 스펙을 만든 쪽
    SW_EXPECT_TRUE( fixture._lastHitTarget == fixture._pAbilities->getOwner().getHandle() );

    fixture.applyInstant( CombatAttributes::incomingDamage(), 5.0f );
    SW_EXPECT_EQUAL( 65.0f, fixture.current( CombatAttributes::health() ) );
    SW_EXPECT_EQUAL( size_t( 2 ), fixture._listEventTag.size() );
    SW_EXPECT_FALSE( fixture.isDead() );
}

/**
 * @brief [CombatAttributeSetTest] 0 이하의 메타 피해는 체력을 올리지 않고 맞은 것도 아니다. 메타는 그래도 비운다
 */
SW_TEST_CASE( CombatAttributeSetTest, NonPositiveDamageIsIgnored )
{
    CombatFixture fixture;
    SW_EXPECT_TRUE( fixture._pAbilities->setAttributeBaseValue( CombatAttributes::health(), 50.0f ) );
    fixture.applyInstant( CombatAttributes::incomingDamage(), -10.0f );
    SW_EXPECT_EQUAL( 50.0f, fixture.current( CombatAttributes::health() ) );
    SW_EXPECT_EQUAL( 0.0f, fixture.base( CombatAttributes::incomingDamage() ) );
    SW_EXPECT_TRUE( fixture._listEventTag.empty() );
}

/**
 * @brief [CombatAttributeSetTest] 치사 피해: 피격 이벤트는 실제로 깎인 체력을 싣고 먼저 나가며, 이어서 쓰러짐 태그 · 어빌리티 취소 · 쓰러짐 이벤트가 온다
 */
SW_TEST_CASE( CombatAttributeSetTest, LethalDamageReportsActualLossThenDies )
{
    CombatFixture                 fixture;
    unique_ptr<CombatTestAbility> pAbility = make_unique<CombatTestAbility>();
    CombatTestAbility&            ability  = *pAbility;
    const AbilitySpecHandle       handle   = AbilitySystemComponentTestAccess::giveAbility( *fixture._pAbilities, std::move( pAbility ) );
    SW_REQUIRE_TRUE( fixture._pAbilities->tryActivateAbility( handle ) == AbilityActivationResult::Activated );

    SW_EXPECT_TRUE( fixture._pAbilities->setAttributeBaseValue( CombatAttributes::health(), 20.0f ) );
    fixture.applyInstant( CombatAttributes::incomingDamage(), 50.0f );

    SW_EXPECT_EQUAL( 0.0f, fixture.current( CombatAttributes::health() ) );
    SW_EXPECT_EQUAL( 20.0f, fixture._lastHitMagnitude );
    SW_EXPECT_TRUE( fixture.isDead() );
    SW_EXPECT_EQUAL( 1u, ability._cancelledCount );
    SW_REQUIRE_EQUAL( size_t( 2 ), fixture._listEventTag.size() );
    SW_EXPECT_TRUE( fixture._listEventTag[0] == CombatAttributeSetTestAccess::getHitEventTag() );
    SW_EXPECT_TRUE( fixture._listEventTag[1] == CombatAttributeSetTestAccess::getDeathEventTag() );
}

/**
 * @brief [CombatAttributeSetTest] 쓰러진 뒤의 피해와 회복은 무시한다 - 다시 죽지 않고 이벤트도 없으며, 메타는 비워진다
 */
SW_TEST_CASE( CombatAttributeSetTest, DeadOwnerIgnoresDamageAndHealing )
{
    CombatFixture fixture;
    fixture.applyInstant( CombatAttributes::incomingDamage(), 100.0f );
    SW_REQUIRE_TRUE( fixture.isDead() );
    const size_t eventCount = fixture._listEventTag.size();

    fixture.applyInstant( CombatAttributes::incomingDamage(), 10.0f );
    fixture.applyInstant( CombatAttributes::incomingHealing(), 40.0f );

    SW_EXPECT_EQUAL( 0.0f, fixture.current( CombatAttributes::health() ) );
    SW_EXPECT_EQUAL( 0.0f, fixture.base( CombatAttributes::incomingDamage() ) );
    SW_EXPECT_EQUAL( 0.0f, fixture.base( CombatAttributes::incomingHealing() ) );
    SW_EXPECT_EQUAL( eventCount, fixture._listEventTag.size() );
    SW_EXPECT_EQUAL( 1, fixture._pAbilities->getOwnedTagCounts().getCount( TargetFilter::getDeadTag() ) );
}

/**
 * @brief [CombatAttributeSetTest] 메타 회복은 체력으로 옮겨지되 최대치에서 잘리고 비워진다. 0 이하는 무시한다
 */
SW_TEST_CASE( CombatAttributeSetTest, IncomingHealingMovesToHealthUpToMaximum )
{
    CombatFixture fixture;
    SW_EXPECT_TRUE( fixture._pAbilities->setAttributeBaseValue( CombatAttributes::health(), 50.0f ) );
    fixture.applyInstant( CombatAttributes::incomingHealing(), 20.0f );
    SW_EXPECT_EQUAL( 70.0f, fixture.current( CombatAttributes::health() ) );
    SW_EXPECT_EQUAL( 0.0f, fixture.base( CombatAttributes::incomingHealing() ) );

    fixture.applyInstant( CombatAttributes::incomingHealing(), 500.0f );
    SW_EXPECT_EQUAL( 100.0f, fixture.current( CombatAttributes::health() ) );

    SW_EXPECT_TRUE( fixture._pAbilities->setAttributeBaseValue( CombatAttributes::health(), 50.0f ) );
    fixture.applyInstant( CombatAttributes::incomingHealing(), -20.0f );
    SW_EXPECT_EQUAL( 50.0f, fixture.current( CombatAttributes::health() ) );
}

/**
 * @brief [CombatAttributeSetTest] 무적이면 치사 피해도 체력을 깎지 못해 피격 · 쓰러짐이 없다. 메타는 그래도 비워져 무적이 끝난 뒤 쏟아지지 않는다
 */
SW_TEST_CASE( CombatAttributeSetTest, InvulnerableOwnerTakesNoHitAndDoesNotDie )
{
    CombatFixture fixture;
    fixture._pAbilities->getOwnedTagCounts().updateCount( AbilitySystemComponentTestAccess::getInvulnerableTag(), 1 );
    fixture.applyInstant( CombatAttributes::incomingDamage(), 500.0f );
    SW_EXPECT_EQUAL( 100.0f, fixture.current( CombatAttributes::health() ) );
    SW_EXPECT_EQUAL( 0.0f, fixture.base( CombatAttributes::incomingDamage() ) );
    SW_EXPECT_TRUE( fixture._listEventTag.empty() );
    SW_EXPECT_FALSE( fixture.isDead() );
}

/**
 * @brief [CombatAttributeSetTest] 메타 피해를 지나지 않고 체력이 0 이 돼도 한 번 쓰러진다 — 체력 직접 수정자, 최대 체력 디버프, 코드가 쓴 base(감사 G-5)
 */
SW_TEST_CASE( CombatAttributeSetTest, DirectHealthModifierToZeroRaisesDeath )
{
    {
        CombatFixture fixture;
        fixture.applyInstant( CombatAttributes::health(), -500.0f );
        SW_EXPECT_EQUAL( 0.0f, fixture.current( CombatAttributes::health() ) );
        SW_EXPECT_TRUE( fixture.isDead() );
        SW_REQUIRE_EQUAL( size_t( 1 ), fixture._listEventTag.size() );
        SW_EXPECT_TRUE( fixture._listEventTag[0] == CombatAttributeSetTestAccess::getDeathEventTag() );
        fixture.applyInstant( CombatAttributes::health(), -10.0f ); // 이미 쓰러졌다 — 다시 죽지 않는다
        SW_EXPECT_EQUAL( size_t( 1 ), fixture._listEventTag.size() );
    }
    {
        CombatFixture fixture;
        (void)fixture.apply( EffectDurationPolicy::Infinite, CombatAttributes::maxHealth(), -100.0f );
        SW_EXPECT_EQUAL( 0.0f, fixture.current( CombatAttributes::health() ) );
        SW_EXPECT_TRUE( fixture.isDead() );
    }
    {
        CombatFixture fixture;
        SW_EXPECT_TRUE( fixture._pAbilities->setAttributeBaseValue( CombatAttributes::health(), 0.0f ) );
        SW_EXPECT_TRUE( fixture.isDead() );
        SW_EXPECT_EQUAL( size_t( 1 ), fixture._listEventTag.size() );
    }
}

/**
 * @brief [CombatAttributeSetTest] 지속 감소가 걸린 체력은 메타 피해로 current 가 0 이 되면 base 가 남아도 쓰러진다
 * @details 결함: 피해 적용이 base 만 보아, current 0 인 채 살아남고 그 뒤로는 전이가 없어 죽지 않았다.
 */
SW_TEST_CASE( CombatAttributeSetTest, DamageThatEmptiesDebuffedHealthKills )
{
    CombatFixture fixture;
    SW_EXPECT_TRUE( fixture._pAbilities->setAttributeBaseValue( CombatAttributes::health(), 50.0f ) );
    (void)fixture.apply( EffectDurationPolicy::Infinite, CombatAttributes::health(), -30.0f );
    SW_REQUIRE_TRUE( fixture.current( CombatAttributes::health() ) == 20.0f );

    fixture.applyInstant( CombatAttributes::incomingDamage(), 25.0f );
    SW_EXPECT_EQUAL( 0.0f, fixture.current( CombatAttributes::health() ) );
    SW_EXPECT_TRUE( fixture.isDead() );
}

/**
 * @brief [CombatAttributeSetTest] 맞음 사건(무기 · 근접 · 장치가 보내는 `CharacterHitResult::deliverHit` 길)이 피해 이펙트로 체력을 깎는다 — 피해 × 히트 존 배율, 방어 감쇠
 * @details 결함: 어빌리티 시스템이 체력 원천이면서 맞음 사건을 듣지 않아, 어빌리티 체력 캐릭터(허브 플레이어)는 무기 · 장치에 다치지 않았다.
 */
SW_TEST_CASE( CombatAttributeSetTest, HitEventDamagesThroughTheDamageEffect )
{
    CombatFixture fixture;
    GameObject*   pAttacker = fixture._manager.createGameObject( hashed_string( "Attacker" ) );
    HitInfo       hit;
    hit._pInstigator      = pAttacker;
    hit._type             = hashed_string( "Hazard" );
    hit._damage           = 10.0f;
    hit._damageMultiplier = 2.0f;
    CharacterHitResult::deliverHit( fixture._pAbilities->getOwner(), hit );
    SW_EXPECT_EQUAL( 80.0f, fixture.current( CombatAttributes::health() ) );
    SW_EXPECT_EQUAL( 0.0f, fixture.base( CombatAttributes::incomingDamage() ) );
    SW_EXPECT_EQUAL( 20.0f, fixture._lastHitMagnitude );
    SW_EXPECT_TRUE( fixture._lastHitInstigator == pAttacker->getHandle() );

    SW_EXPECT_TRUE( fixture._pAbilities->setAttributeBaseValue( CombatAttributes::armor(), 100.0f ) ); // 피해 공식은 어빌리티 피해와 같다 — 방어 100 이면 절반
    CharacterHitResult::deliverHit( fixture._pAbilities->getOwner(), hit );
    SW_EXPECT_EQUAL( 70.0f, fixture.current( CombatAttributes::health() ) );
}

/**
 * @brief [CombatAttributeSetTest] 맞음으로 쓰러지면 맞음 사건은 한 번, 치명 사건(`CharacterHitResult::deliverFatalHit`)도 한 번 온다
 * @details 결함: 치명 표시를 단 사본을 맞음 사건으로 다시 내서 치명타가 맞음 사건에 두 번 왔다. 사본을 거르지 않는 반응(`CharacterBodyDynamicsComponent` 의 몸 흔들림)은
 *          치명타에 충격을 두 번 더했다.
 */
SW_TEST_CASE( CombatAttributeSetTest, LethalHitSendsOneHitAndOneFatalHit )
{
    CombatFixture      fixture;
    GameObject&        owner      = fixture._pAbilities->getOwner();
    uint32             hitCount   = 0;
    uint32             fatalCount = 0;
    float3             fatalDirection{};
    const Subscription hitSubscription   = owner.getOrCreateEvents()._hitReceived.add( [&hitCount]( const HitInfo& )
    { ++hitCount; } );
    const Subscription fatalSubscription = owner.getOrCreateEvents()._fatalHitReceived.add( [&fatalCount, &fatalDirection]( const HitInfo& received )
    {
        ++fatalCount;
        fatalDirection = received._direction;
    } );
    HitInfo            hit;
    hit._damage    = 500.0f;
    hit._direction = float3{ 1.0f, 0.0f, 0.0f };
    CharacterHitResult::deliverHit( owner, hit );
    SW_EXPECT_EQUAL( 0.0f, fixture.current( CombatAttributes::health() ) );
    SW_EXPECT_TRUE( fixture.isDead() );
    SW_EXPECT_EQUAL( 1u, hitCount );
    SW_EXPECT_EQUAL( 1u, fatalCount );
    SW_EXPECT_EQUAL( 1.0f, fatalDirection._x ); // 치명 사건은 맞힌 자리를 싣는다(래그돌 충격 방향)
    SW_REQUIRE_EQUAL( size_t( 2 ), fixture._listEventTag.size() );
    SW_EXPECT_TRUE( fixture._listEventTag[1] == CombatAttributeSetTestAccess::getDeathEventTag() );

    CharacterHitResult::deliverHit( owner, hit ); // 쓰러진 뒤의 맞음 — 다시 죽지 않고 치명 사건도 없다
    SW_EXPECT_EQUAL( 2u, hitCount );
    SW_EXPECT_EQUAL( 1u, fatalCount );
    SW_EXPECT_EQUAL( size_t( 2 ), fixture._listEventTag.size() );
}

/**
 * @brief [CombatAttributeSetTest] 자기 틱에서 맞아 쓰러져도 치명 사건 · 피해 알림은 틱 뒤에 오고, 치명 사건은 때린 쪽을 다시 찾아 싣는다
 * @details 결함: 맞음이 실린 치명타가 틱 본문에서 `getMutableManager` 로 때린 쪽을 찾아 틱 표지 단언에 걸렸다. 피해 알림(`DamageAppliedEvent`)은 게임 스레드면
 *          틱 안에서 바로 구독자를 불렀다.
 */
SW_TEST_CASE( CombatAttributeSetTest, LethalHitInOwnTickDefersFatalHitAndDamageEvent )
{
    EventDispatcherSubsystem dispatcher;
    SubsystemCollection      scope;
    SW_REQUIRE_TRUE( scope.registerBorrowed<EventDispatcherSubsystem>( &dispatcher ) );
    game::ScopedGameScope scopedScope( scope );

    CombatFixture      fixture;
    GameObject&        owner              = fixture._pAbilities->getOwner();
    GameObject*        pAttacker          = fixture._manager.createGameObject( hashed_string( "Attacker" ) );
    TickTestComponent* pTickTestComponent = owner.addComponent<TickTestComponent>();
    SW_REQUIRE_NOT_NULL( pTickTestComponent );
    fixture._manager.beginPlay();

    uint32             fatalCount = 0;
    const GameObject*  pFatalInstigator{ nullptr };
    uint32             damageEventCount   = 0;
    const Subscription fatalSubscription  = owner.getOrCreateEvents()._fatalHitReceived.add( [&fatalCount, &pFatalInstigator]( const HitInfo& received )
    {
        ++fatalCount;
        pFatalInstigator = received._pInstigator;
    } );
    const Subscription damageSubscription = dispatcher.subscribe<DamageAppliedEvent>( GameEventUtil::getChannel(), [&damageEventCount]( const DamageAppliedEvent& )
    { ++damageEventCount; } );

    uint32 fatalCountInTick  = 99;
    uint32 damageCountInTick = 99;
    // 참조 여섯 개는 델리게이트 인라인 버퍼(40 B)를 넘는다 — 본문은 지역 람다에 두고 델리게이트는 그 참조 하나만 쥔다.
    const auto tick = [&]()
    {
        HitInfo hit;
        hit._pInstigator = pAttacker;
        hit._damage      = 500.0f;
        CharacterHitResult::deliverHit( owner, hit );
        fatalCountInTick  = fatalCount;
        damageCountInTick = damageEventCount;
    };
    pTickTestComponent->_onTick = SW_DELEGATE_LAMBDA( Delegate<void()>, [&tick]()
    { tick(); } );
    fixture._manager.update( GameSeconds{ 1.0f / 60.0f } );

    SW_EXPECT_EQUAL( 0u, fatalCountInTick );
    SW_EXPECT_EQUAL( 0u, damageCountInTick );
    SW_EXPECT_TRUE( fixture.isDead() );
    SW_EXPECT_EQUAL( 1u, fatalCount );
    SW_EXPECT_TRUE( pFatalInstigator == pAttacker );
    dispatcher.processEvents();
    SW_EXPECT_EQUAL( 1u, damageEventCount );
}

/** @brief [CombatAttributeSetTest] 남의 틱에서 보낸 게임플레이 이벤트는 쓰기 가능한 매니저를 꺼내지 않고 틱 뒤에 대상에 닿는다 */
SW_TEST_CASE( CombatAttributeSetTest, GameplayEventSentDuringAnotherTickArrivesAfterTheTick )
{
    CombatFixture      fixture;
    TickTestComponent* pTickTestComponent = fixture._manager.createGameObject( hashed_string( "Sender" ) )->addComponent<TickTestComponent>();
    SW_REQUIRE_NOT_NULL( pTickTestComponent );
    fixture._manager.beginPlay();

    size_t eventCountInTick     = 99;
    pTickTestComponent->_onTick = SW_DELEGATE_LAMBDA( Delegate<void()>, [&fixture, &eventCountInTick]()
    {
        AbilityEventData payload;
        payload._eventTag = CombatAttributeSetTestAccess::getHitEventTag();
        AbilitySystemComponent::sendGameplayEventToTarget( fixture._pAbilities, payload._eventTag, payload );
        eventCountInTick = fixture._listEventTag.size();
    } );
    fixture._manager.update( GameSeconds{ 1.0f / 60.0f } );

    SW_EXPECT_EQUAL( size_t( 0 ), eventCountInTick );
    SW_REQUIRE_EQUAL( size_t( 1 ), fixture._listEventTag.size() );
    SW_EXPECT_TRUE( fixture._listEventTag[0] == CombatAttributeSetTestAccess::getHitEventTag() );
}

/** @brief [CombatAttributeSetTest] 기본 능력치는 데이터다 — 일곱 값 가운데 하나라도 정하지 않은 세트는 붙지 않고, 데이터가 정한 값이 그대로 선다 */
SW_TEST_CASE( CombatAttributeSetTest, ValuesComeFromTheData )
{
    SW_EXPECT_LOG( "AbilitySystemComponent.AttributeValueMissing" );
    GameObjectManager       manager;
    AbilitySystemComponent* pAbilities = manager.createGameObject( hashed_string( "Fighter" ) )->addComponent<AbilitySystemComponent>();
    SW_EXPECT_TRUE( AbilitySystemComponentTestAccess::addAttributeSet( *pAbilities, make_unique<CombatAttributeSet>() ) == nullptr );
    unique_ptr<AttributeSet> pIncomplete = make_unique<CombatAttributeSet>();
    for ( const hashed_string& name : vector<hashed_string>( pIncomplete->getUndefinedAttributes() ) )
    {
        if ( name != CombatAttributes::armor() )
            pIncomplete->defineAttribute( name, 1.0f );
    }
    SW_EXPECT_EQUAL( size_t( 1 ), pIncomplete->getUndefinedAttributes().size() );
    SW_EXPECT_TRUE( AbilitySystemComponentTestAccess::addAttributeSet( *pAbilities, std::move( pIncomplete ) ) == nullptr );
    SW_EXPECT_FALSE( pAbilities->attributes().has( CombatAttributes::health() ) );

    unique_ptr<AttributeSet> pComplete = test::CombatAttributeTestUtil::makeCombatAttributeSet();
    pComplete->defineAttribute( CombatAttributes::attackPower(), 17.0f );
    SW_REQUIRE_NOT_NULL( AbilitySystemComponentTestAccess::addAttributeSet( *pAbilities, std::move( pComplete ) ) );
    SW_EXPECT_NEAR( 17.0f, pAbilities->getAttributeValue( CombatAttributes::attackPower() ).value(), 1.0e-5f );
}

SW_TEST_FILE_END()

#include "TestCombatAttributeSet.cpp.gen.inl"
