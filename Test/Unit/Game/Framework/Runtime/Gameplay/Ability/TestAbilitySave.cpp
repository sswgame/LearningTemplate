// AbilitySystemTest(저장) — 어빌리티 컴포넌트의 상태 스냅샷: base 를 훅 없이 다 쓴 뒤 한 번에 자르기, 걸린 이펙트의 남은 시간 · 주기, 이펙트 밖 태그, 실행 중 어빌리티의 단계, 깨진 바이트 거절.
#include "pch.h"

#include "Core/Time/Duration.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"

#include "Game/Framework/Runtime/Base/Condition/GameConditions.h"
#include "Game/Framework/Runtime/Base/Trigger/GameplayAuthority.h"
#include "Game/Framework/Runtime/Gameplay/Ability/Ability.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilityEffectDef.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Ability/CombatAttributeSet.h"
#include "Game/Framework/Runtime/Gameplay/Ability/TagCountContainer.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilityCatalogTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponentTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/AbilityTestAccess.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Ability/CombatAttributeTestUtil.h"

SW_TEST_FILE_BEGIN( TestAbilitySave )

using namespace sw;

namespace
{
    /** @brief 대시 꼴 어빌리티입니다. 커밋하고 자기 이펙트를 건 뒤 지연을 기다리고, 끝날 때 자기에게 피해를 건다(종료 틱 · 피해가 기록과 같아야 한다). */
    class TimedStrikeAbility final : public Ability
    {
    public:
        void activateAbility( const AbilityEventData* pTriggerEvent ) override
        {
            (void)pTriggerEvent;
            if ( AbilityTestAccess::commitOrCancelAbility( *this ) == false )
                return;
            (void)AbilityTestAccess::applyEffectSpecToOwner( *this, AbilityTestAccess::makeOutgoingSpec( *this, hashed_string( "GE_Rush" ) ) );
            (void)AbilityTestAccess::waitDelay( *this, Duration::fromSeconds( 0.5f ), SW_DELEGATE_METHOD( Delegate<void()>, &TimedStrikeAbility::handleDelayFinished, this ) );
        }

    private:
        void handleDelayFinished()
        {
            (void)AbilityTestAccess::applyEffectSpecToOwner( *this, AbilityTestAccess::makeOutgoingSpec( *this, hashed_string( "GE_Strike" ) ) );
            AbilityTestAccess::endAbility( *this );
        }
    };

    /** @brief 이벤트로만 발동하는 어빌리티입니다. 이벤트 크기(초)만큼 돌진 이펙트를 쥐고 있다가 그 핸들로 떼고 끝난다. 이벤트 없이 다시 세우면 바로 취소된다. */
    class EventRushAbility final : public Ability
    {
    public:
        void activateAbility( const AbilityEventData* pTriggerEvent ) override
        {
            if ( pTriggerEvent == nullptr )
            {
                cancelAbility();
                return;
            }
            _rushHandle = AbilityTestAccess::applyEffectSpecToOwner( *this, AbilityTestAccess::makeOutgoingSpec( *this, hashed_string( "GE_Rush" ) ) );
            (void)AbilityTestAccess::waitDelay( *this, Duration::fromSeconds( pTriggerEvent->_magnitude ), SW_DELEGATE_METHOD( Delegate<void()>, &EventRushAbility::handleDelayFinished, this ) );
        }

    private:
        void handleDelayFinished()
        {
            (void)getAbilitySystem()->removeActiveEffect( _rushHandle );
            AbilityTestAccess::endAbility( *this );
        }

    private:
        ActiveEffectHandle _rushHandle{};
    };

    /** @brief 발동 진행을 쓰다 실패하는 어빌리티입니다(작업이 한도를 넘겨 쓰는 경우의 대역). 끝나지 않고 실행 중으로 남는다. */
    class FailingActivationAbility final : public Ability
    {
    public:
        void activateAbility( const AbilityEventData* pTriggerEvent ) override { (void)pTriggerEvent; }

        void serializeActivation( StateIO& io ) override { io.fail(); }
    };

    /** @brief 같은 카탈로그를 쓰는 전투 어트리뷰트 오브젝트 둘(저장하는 쪽 · 받는 쪽)입니다. */
    struct AbilitySaveFixture
    {
        GameObjectManager       _manager;
        AbilityCatalog          _catalog;
        AbilitySystemComponent* _pSource{ nullptr };
        AbilitySystemComponent* _pTarget{ nullptr };

        AbilitySaveFixture()
            : _pSource{ makeHero( "Source" ) }
        {
            _pTarget = makeHero( "Target" );
        }

        AbilitySystemComponent* makeHero( const utf8* pName )
        {
            AbilitySystemComponent* pAbilities = _manager.createGameObject( hashed_string( pName ) )->addComponent<AbilitySystemComponent>();
            pAbilities->setCatalog( &_catalog );
            (void)AbilitySystemComponentTestAccess::addAttributeSet( *pAbilities, test::CombatAttributeTestUtil::makeCombatAttributeSet() );
            return pAbilities;
        }

        void addEffect( const utf8* pID, EffectDurationPolicy policy, Duration duration, Duration period, const hashed_string& attribute, float32 magnitude, TagID grantedTag )
        {
            AbilityEffectDef def;
            def._id                            = hashed_string( pID );
            def._durationPolicy                = policy;
            def._duration._baseValue           = duration.toSecondsFloat32();
            def._period                        = period;
            def._bExecutePeriodicOnApplication = SW_FALSE;
            if ( attribute.empty() == false )
            {
                AbilityEffectModifier modifier;
                modifier._attribute                    = attribute;
                modifier._op                           = AttributeModOp::Add;
                modifier._scalableMagnitude._baseValue = magnitude;
                def._listModifier.push_back( modifier );
            }
            if ( grantedTag.isValid() )
                def._grantedTags.addTag( grantedTag );
            (void)AbilityCatalogTestAccess::addEffect( _catalog, def );
        }

        /** @brief 저장하는 쪽을 써서 받는 쪽에 읽습니다. */
        bool roundTrip() const
        {
            Archive written;
            StateIO::writeObject( *_pSource, written );
            Archive reading( written.getData(), written.getSize() );
            return StateIO::readInPlace( *_pTarget, reading );
        }

        /** @brief 양쪽에 같은 정의의 어빌리티를 줍니다(세트가 플레이 시작에 주는 자리). 받는 쪽 핸들을 돌려주고 저장하는 쪽 핸들은 @p outSourceHandle 에 담는다. */
        template <typename TAbility>
        AbilitySpecHandle giveBoth( const AbilityDef& def, AbilitySpecHandle& outSourceHandle ) const
        {
            unique_ptr<TAbility> pSourceAbility = make_unique<TAbility>();
            pSourceAbility->setDef( def );
            outSourceHandle                     = AbilitySystemComponentTestAccess::giveAbility( *_pSource, std::move( pSourceAbility ), 1, AbilitySpecHandle::kNoInputID );
            unique_ptr<TAbility> pTargetAbility = make_unique<TAbility>();
            pTargetAbility->setDef( def );
            return AbilitySystemComponentTestAccess::giveAbility( *_pTarget, std::move( pTargetAbility ), 1, AbilitySpecHandle::kNoInputID );
        }

        static float32 base( const AbilitySystemComponent& abilities, const hashed_string& name ) { return abilities.attributes().findBaseValue( name ).value_or( -9999.0f ); }
        static float32 current( const AbilitySystemComponent& abilities, const hashed_string& name ) { return abilities.getAttributeValue( name ).value_or( -9999.0f ); }
    };
} // namespace

SW_TEST_CASE( AbilitySystemTest, SaveRoundTripKeepsHealthAboveDefaultMax )
{
    AbilitySaveFixture fixture;
    fixture.addEffect( "GE_ManaBuff", EffectDurationPolicy::Infinite, Duration::zero(), Duration::zero(), CombatAttributes::maxMana(), 100.0f, TagID{} );
    SW_REQUIRE_TRUE( fixture._pSource->setAttributeBaseValue( CombatAttributes::maxHealth(), 200.0f ) ); // 레벨 업으로 오른 base
    SW_REQUIRE_TRUE( fixture._pSource->setAttributeBaseValue( CombatAttributes::health(), 180.0f ) );
    SW_REQUIRE_TRUE( fixture._pSource->applyEffectToSelf( hashed_string( "GE_ManaBuff" ) ).isValid() ); // 버프로 오른 최대치
    SW_REQUIRE_TRUE( fixture._pSource->setAttributeBaseValue( CombatAttributes::mana(), 170.0f ) );

    SW_REQUIRE_TRUE( fixture.roundTrip() );
    // 하나씩 쓰면 체력이 받는 쪽의 그 순간 최대 체력(기본 100)으로 잘린다(180/200 → 100/200).
    SW_EXPECT_NEAR( 180.0f, AbilitySaveFixture::base( *fixture._pTarget, CombatAttributes::health() ), 1.0e-4f );
    SW_EXPECT_NEAR( 180.0f, AbilitySaveFixture::current( *fixture._pTarget, CombatAttributes::health() ), 1.0e-4f );
    SW_EXPECT_NEAR( 200.0f, AbilitySaveFixture::current( *fixture._pTarget, CombatAttributes::maxHealth() ), 1.0e-4f );
    SW_EXPECT_NEAR( 170.0f, AbilitySaveFixture::base( *fixture._pTarget, CombatAttributes::mana() ), 1.0e-4f );
    SW_EXPECT_NEAR( 100.0f, AbilitySaveFixture::base( *fixture._pTarget, CombatAttributes::maxMana() ), 1.0e-4f );
    SW_EXPECT_NEAR( 200.0f, AbilitySaveFixture::current( *fixture._pTarget, CombatAttributes::maxMana() ), 1.0e-4f );
    SW_EXPECT_EQUAL( 1u, fixture._pTarget->effects().getCount() );
}

SW_TEST_CASE( AbilitySystemTest, SaveRoundTripKeepsCooldownAndDot )
{
    AbilitySaveFixture         fixture;
    const TagID cooldownTag = "Cooldown.Fire"_tag;
    const TagID looseTag    = "Test.Loose"_tag;
    fixture.addEffect( "GE_Cooldown", EffectDurationPolicy::HasDuration, Duration::fromSeconds( 10.0f ), Duration::zero(), hashed_string{}, 0.0f, cooldownTag );
    fixture.addEffect( "GE_Burn", EffectDurationPolicy::HasDuration, Duration::fromSeconds( 6.0f ), Duration::fromSeconds( 1.0f ), CombatAttributes::health(), -5.0f, TagID{} );
    SW_REQUIRE_TRUE( fixture._pSource->applyEffectToSelf( hashed_string( "GE_Cooldown" ) ).isValid() );
    SW_REQUIRE_TRUE( fixture._pSource->applyEffectToSelf( hashed_string( "GE_Burn" ) ).isValid() );
    fixture._pSource->getOwnedTagCounts().updateCount( looseTag, 1 );
    AbilitySystemComponentTestAccess::advanceTime( *fixture._pSource, GameSeconds{ 3.0f } ); // 화상이 1 · 2 · 3 초에 5 씩
    SW_REQUIRE_TRUE( AbilitySaveFixture::base( *fixture._pSource, CombatAttributes::health() ) == 85.0f );

    SW_REQUIRE_TRUE( fixture.roundTrip() );
    SW_EXPECT_NEAR( 85.0f, AbilitySaveFixture::base( *fixture._pTarget, CombatAttributes::health() ), 1.0e-4f );
    SW_EXPECT_EQUAL( 2u, fixture._pTarget->effects().getCount() );
    // 부여 태그는 다시 걸린 이펙트가 붙인 하나뿐이다(세이브의 이펙트 밖 몫에 섞이면 둘이 된다).
    SW_EXPECT_EQUAL( 1, fixture._pTarget->getOwnedTagCounts().getCount( cooldownTag ) );
    SW_EXPECT_EQUAL( 1, fixture._pTarget->getOwnedTagCounts().getCount( looseTag ) );
    TagContainer cooldownTags;
    cooldownTags.addTag( cooldownTag );
    SW_EXPECT_NEAR( 7.0f, fixture._pTarget->effects().findLongestRemainingTimeWithGrantedTags( cooldownTags ), 1.0e-3f );

    AbilitySystemComponentTestAccess::advanceTime( *fixture._pTarget, GameSeconds{ 1.0f } );
    SW_EXPECT_NEAR( 80.0f, AbilitySaveFixture::base( *fixture._pTarget, CombatAttributes::health() ), 1.0e-3f );
    AbilitySystemComponentTestAccess::advanceTime( *fixture._pTarget, GameSeconds{ 7.0f } ); // 화상은 6 초에 끝나고(5 · 6 초에 더), 쿨다운은 10 초에 끝난다
    SW_EXPECT_NEAR( 70.0f, AbilitySaveFixture::base( *fixture._pTarget, CombatAttributes::health() ), 1.0e-3f );
    SW_EXPECT_EQUAL( 0, fixture._pTarget->getOwnedTagCounts().getCount( cooldownTag ) );
    SW_EXPECT_EQUAL( 0u, fixture._pTarget->effects().getCount() );
}

/** @brief [AbilitySystemTest] 어빌리티 도중에 뜬 상태를 받은 쪽이 같은 단계로 이어 간다 — 다음 틱마다 태그 · 이펙트 · 체력과 끝나는 틱이 저장한 쪽과 같다 */
SW_TEST_CASE( AbilitySystemTest, SaveRoundTripResumesRunningAbilityAtSameStage )
{
    AbilitySaveFixture         fixture;
    const TagID activationTag = "Test.Striking"_tag;
    const TagID effectTag     = "Test.Rushing"_tag;
    fixture.addEffect( "GE_StrikeCooldown", EffectDurationPolicy::HasDuration, Duration::fromSeconds( 2.0f ), Duration::zero(), hashed_string{}, 0.0f, "Cooldown.Strike"_tag );
    fixture.addEffect( "GE_Rush", EffectDurationPolicy::HasDuration, Duration::fromSeconds( 0.5f ), Duration::zero(), CombatAttributes::maxMana(), 50.0f, effectTag );
    fixture.addEffect( "GE_Strike", EffectDurationPolicy::Instant, Duration::zero(), Duration::zero(), CombatAttributes::health(), -10.0f, TagID{} );
    AbilityDef def;
    def._id = hashed_string( "GA_TimedStrike" );
    def._activationOwnedTags.addTag( activationTag );
    def._pCooldownEffect = fixture._catalog.findEffect( hashed_string( "GE_StrikeCooldown" ) );
    AbilitySpecHandle       sourceHandle;
    const AbilitySpecHandle targetHandle = fixture.giveBoth<TimedStrikeAbility>( def, sourceHandle );
    SW_REQUIRE_TRUE( fixture._pSource->tryActivateAbility( sourceHandle ) == AbilityActivationResult::Activated );
    AbilitySystemComponentTestAccess::advanceTime( *fixture._pSource, GameSeconds{ 0.2f } );

    SW_REQUIRE_TRUE( fixture.roundTrip() );
    SW_EXPECT_TRUE( AbilitySystemComponentTestAccess::isAbilityActive( *fixture._pTarget, targetHandle ) );
    SW_EXPECT_EQUAL( 1, fixture._pTarget->getOwnedTagCounts().getCount( activationTag ) ); // 다시 세운 발동이 붙인 하나뿐이다
    SW_EXPECT_EQUAL( 2u, fixture._pTarget->effects().getCount() );                       // 쿨다운 · 돌진 — 다시 세운 발동은 커밋 · 이펙트를 또 걸지 않는다

    int32 sourceEndStep = -1;
    int32 targetEndStep = -1;
    for ( int32 step = 0; step < 12; ++step )
    {
        AbilitySystemComponentTestAccess::advanceTime( *fixture._pSource, GameSeconds{ 0.05f } );
        AbilitySystemComponentTestAccess::advanceTime( *fixture._pTarget, GameSeconds{ 0.05f } );
        SW_EXPECT_EQUAL( AbilitySystemComponentTestAccess::isAbilityActive( *fixture._pSource, sourceHandle ), AbilitySystemComponentTestAccess::isAbilityActive( *fixture._pTarget, targetHandle ) );
        SW_EXPECT_EQUAL( fixture._pSource->getOwnedTagCounts().getCount( activationTag ), fixture._pTarget->getOwnedTagCounts().getCount( activationTag ) );
        SW_EXPECT_EQUAL( fixture._pSource->getOwnedTagCounts().getCount( effectTag ), fixture._pTarget->getOwnedTagCounts().getCount( effectTag ) );
        SW_EXPECT_EQUAL( AbilitySaveFixture::base( *fixture._pSource, CombatAttributes::health() ), AbilitySaveFixture::base( *fixture._pTarget, CombatAttributes::health() ) );
        if ( sourceEndStep < 0 && AbilitySystemComponentTestAccess::isAbilityActive( *fixture._pSource, sourceHandle ) == false )
            sourceEndStep = step;
        if ( targetEndStep < 0 && AbilitySystemComponentTestAccess::isAbilityActive( *fixture._pTarget, targetHandle ) == false )
            targetEndStep = step;
    }
    SW_EXPECT_TRUE( sourceEndStep >= 0 );
    SW_EXPECT_EQUAL( sourceEndStep, targetEndStep );
    SW_EXPECT_NEAR( 90.0f, AbilitySaveFixture::base( *fixture._pTarget, CombatAttributes::health() ), 1.0e-4f ); // 끝날 때의 피해는 한 번
    SW_EXPECT_EQUAL( 0, fixture._pTarget->getOwnedTagCounts().getCount( activationTag ) );
}

/** @brief [AbilitySystemTest] 이벤트로 발동한 어빌리티는 같은 이벤트로 다시 서고, 다시 세우는 동안 받은 이펙트 핸들로 복원한 이펙트를 뗀다 */
SW_TEST_CASE( AbilitySystemTest, SaveRoundTripResumesEventTriggeredAbilityWithItsEffectHandle )
{
    AbilitySaveFixture         fixture;
    const TagID effectTag = "Test.Rushing"_tag;
    fixture.addEffect( "GE_Rush", EffectDurationPolicy::Infinite, Duration::zero(), Duration::zero(), CombatAttributes::maxMana(), 50.0f, effectTag );
    AbilityDef def;
    def._id = hashed_string( "GA_EventRush" );
    AbilitySpecHandle       sourceHandle;
    const AbilitySpecHandle targetHandle = fixture.giveBoth<EventRushAbility>( def, sourceHandle );
    AbilityEventData        event;
    event._eventTag  = "Event.Rush"_tag;
    event._magnitude = 0.4f;
    event._target    = fixture._pSource->getOwner().getHandle();
    SW_REQUIRE_TRUE( fixture._pSource->tryActivateAbility( sourceHandle, &event ) == AbilityActivationResult::Activated );
    AbilitySystemComponentTestAccess::advanceTime( *fixture._pSource, GameSeconds{ 0.1f } );

    SW_REQUIRE_TRUE( fixture.roundTrip() );
    SW_REQUIRE_TRUE( AbilitySystemComponentTestAccess::isAbilityActive( *fixture._pTarget, targetHandle ) );
    SW_EXPECT_EQUAL( 1u, fixture._pTarget->effects().getCount() ); // 다시 세운 발동은 돌진을 또 걸지 않는다

    for ( int32 step = 0; step < 10; ++step )
    {
        AbilitySystemComponentTestAccess::advanceTime( *fixture._pSource, GameSeconds{ 0.05f } );
        AbilitySystemComponentTestAccess::advanceTime( *fixture._pTarget, GameSeconds{ 0.05f } );
        SW_EXPECT_EQUAL( AbilitySystemComponentTestAccess::isAbilityActive( *fixture._pSource, sourceHandle ), AbilitySystemComponentTestAccess::isAbilityActive( *fixture._pTarget, targetHandle ) );
        SW_EXPECT_EQUAL( fixture._pSource->getOwnedTagCounts().getCount( effectTag ), fixture._pTarget->getOwnedTagCounts().getCount( effectTag ) );
    }
    SW_EXPECT_FALSE( AbilitySystemComponentTestAccess::isAbilityActive( *fixture._pTarget, targetHandle ) );
    SW_EXPECT_EQUAL( 0u, fixture._pTarget->effects().getCount() ); // 받은 핸들이 복원한 이펙트를 가리켜 끝날 때 떼었다
}

/** @brief [AbilitySystemTest] 받는 쪽에 부여되지 않은 어빌리티가 실행 중이던 상태는 통째로 거절한다 — 체력도 바뀌지 않는다 */
SW_TEST_CASE( AbilitySystemTest, SaveRejectsRunningAbilityThatIsNotGranted )
{
    AbilitySaveFixture        fixture;
    AbilityDef def;
    def._id = hashed_string( "GA_TimedStrike" );
    fixture.addEffect( "GE_Rush", EffectDurationPolicy::HasDuration, Duration::fromSeconds( 0.5f ), Duration::zero(), hashed_string{}, 0.0f, TagID{} );
    unique_ptr<TimedStrikeAbility> pAbility = make_unique<TimedStrikeAbility>();
    pAbility->setDef( def );
    const AbilitySpecHandle handle = AbilitySystemComponentTestAccess::giveAbility( *fixture._pSource, std::move( pAbility ), 1, AbilitySpecHandle::kNoInputID );
    SW_REQUIRE_TRUE( fixture._pSource->tryActivateAbility( handle ) == AbilityActivationResult::Activated );
    SW_REQUIRE_TRUE( fixture._pSource->setAttributeBaseValue( CombatAttributes::health(), 40.0f ) );

    SW_EXPECT_LOG( "AbilitySystemComponent.SavedAbilityNotGranted" );
    SW_EXPECT_FALSE( fixture.roundTrip() );
    SW_EXPECT_NEAR( 100.0f, AbilitySaveFixture::base( *fixture._pTarget, CombatAttributes::health() ), 1.0e-4f );
}

/** @brief [AbilitySystemTest] 실행 중 어빌리티가 발동 진행을 쓰지 못하면 잘린 바이트로 세이브하지 않고 쓰기 전체가 실패한다 */
SW_TEST_CASE( AbilitySystemTest, SaveFailsWhenARunningAbilityCannotWriteItsActivation )
{
    AbilitySaveFixture        fixture;
    AbilityDef def;
    def._id = hashed_string( "GA_Unwritable" );
    unique_ptr<FailingActivationAbility> pAbility = make_unique<FailingActivationAbility>();
    pAbility->setDef( def );
    const AbilitySpecHandle handle = AbilitySystemComponentTestAccess::giveAbility( *fixture._pSource, std::move( pAbility ), 1, AbilitySpecHandle::kNoInputID );
    SW_REQUIRE_TRUE( fixture._pSource->tryActivateAbility( handle ) == AbilityActivationResult::Activated );

    SW_EXPECT_LOG( "AbilitySystemComponent.ActivationNotCaptured" );
    vector<uint8> bytes;
    SW_EXPECT_FALSE( StateIO::writeBytes( *fixture._pSource, bytes ) );
    SW_EXPECT_TRUE( bytes.empty() );
}

/** @brief [AbilitySystemTest] 이어지지 않는 일(진행 중 상호작용)이 건 효과는 세이브에 싣지 않고 그 태그도 남지 않는다 — 실으면 불러온 뒤 지울 쪽이 없다 */
SW_TEST_CASE( AbilitySystemTest, SaveDropsEffectsOfTransientOwners )
{
    AbilitySaveFixture         fixture;
    const TagID lockTag = "Test.ChannelLock"_tag;
    fixture.addEffect( "GE_ChannelLock", EffectDurationPolicy::Infinite, Duration::zero(), Duration::zero(), hashed_string{}, 0.0f, lockTag );
    AbilityEffectSpec spec = fixture._pSource->makeOutgoingSpecByID( hashed_string( "GE_ChannelLock" ) );
    SW_REQUIRE_TRUE( spec.isValid() );
    spec._context._bTransientOwner = SW_TRUE;
    SW_REQUIRE_TRUE( fixture._pSource->applyEffectSpecToSelf( spec ).isValid() );
    SW_EXPECT_EQUAL( 1, fixture._pSource->getOwnedTagCounts().getCount( lockTag ) );

    SW_REQUIRE_TRUE( fixture.roundTrip() );
    SW_EXPECT_EQUAL( 0u, fixture._pTarget->effects().getCount() );
    SW_EXPECT_EQUAL( 0, fixture._pTarget->getOwnedTagCounts().getCount( lockTag ) );
}

/** @brief [AbilitySystemTest] 같은 출처가 걸어 둔 끝없는 이펙트는 `ability.applyEffect` 가 다시 걸지 않는다 — 영역 안에서 저장하고 불러오면 세이브와 진입이 둘 다 온다 */
SW_TEST_CASE( AbilitySystemTest, ApplyEffectActionHoldsOneInfiniteEffectPerSource )
{
    AbilitySaveFixture fixture;
    fixture.addEffect( "GE_Swamp", EffectDurationPolicy::Infinite, Duration::zero(), Duration::zero(), hashed_string{}, 0.0f, "Test.Swamp"_tag );
    GameActionCall call;
    SW_REQUIRE_TRUE( GameActionCall::compileText( "ability.applyEffect(effect=GE_Swamp)", "test", call ) );
    const auto applyFrom = [&call, &fixture]( const utf8* pSourceName )
    {
        const ActionSource source{ hashed_string( pSourceName ), GameObjectHandle{} };
        ActionContext      context;
        GameplayAuthorityInfo::setActionTarget( context._world, &fixture._pTarget->getOwner() );
        context._world.set<ActionSourceContextKey>( &source );
        (void)call.invoke( context );
    };
    applyFrom( "volume:Swamp" );
    applyFrom( "volume:Swamp" ); // 불러온 뒤의 진입
    SW_EXPECT_EQUAL( 1u, fixture._pTarget->effects().getCount() );
    applyFrom( "volume:Bog" ); // 다른 영역의 것은 따로다
    SW_EXPECT_EQUAL( 2u, fixture._pTarget->effects().getCount() );
}

SW_TEST_CASE( AbilitySystemTest, SaveRejectsTruncatedOrUnknownStateWithoutChanges )
{
    AbilitySaveFixture fixture;
    fixture.addEffect( "GE_Cooldown", EffectDurationPolicy::HasDuration, Duration::fromSeconds( 10.0f ), Duration::zero(), hashed_string{}, 0.0f, "Cooldown.Fire"_tag );
    SW_REQUIRE_TRUE( fixture._pSource->setAttributeBaseValue( CombatAttributes::health(), 40.0f ) );
    SW_REQUIRE_TRUE( fixture._pSource->applyEffectToSelf( hashed_string( "GE_Cooldown" ) ).isValid() );
    Archive written;
    StateIO::writeObject( *fixture._pSource, written );

    Archive truncated( written.getData(), written.getSize() - 1 );
    SW_EXPECT_FALSE( StateIO::readInPlace( *fixture._pTarget, truncated ) );
    SW_EXPECT_NEAR( 100.0f, AbilitySaveFixture::base( *fixture._pTarget, CombatAttributes::health() ), 1.0e-4f );
    SW_EXPECT_EQUAL( 0u, fixture._pTarget->effects().getCount() );

    // 카탈로그에 없는 이펙트는 조용히 빼지 않고 통째로 거절한다 — 체력도 바뀌지 않는다.
    AbilityCatalog emptyCatalog;
    fixture._pTarget->setCatalog( &emptyCatalog );
    Archive reading( written.getData(), written.getSize() );
    SW_EXPECT_LOG( "AbilitySystemComponent.SavedEffectUnknown" );
    SW_EXPECT_FALSE( StateIO::readInPlace( *fixture._pTarget, reading ) );
    fixture._pTarget->setCatalog( &fixture._catalog ); // 지역 카탈로그를 가리킨 채 남기지 않는다
    SW_EXPECT_NEAR( 100.0f, AbilitySaveFixture::base( *fixture._pTarget, CombatAttributes::health() ), 1.0e-4f );
    SW_EXPECT_EQUAL( 0u, fixture._pTarget->effects().getCount() );
}

/** @brief [AbilitySystemTest] 결함: 세이브 · 리플레이 키의 주기 타이머 · 남은 시간을 정의와 대조하지 않아 조작한 값이 갱신 루프를 멈추지 않게 했다 — 정의의 주기 · 지속보다 큰 타이머는 거절한다 */
SW_TEST_CASE( AbilitySystemTest, SaveRejectsEffectTimersOutsideTheDefinition )
{
    AbilitySaveFixture fixture;
    fixture.addEffect( "GE_Burn", EffectDurationPolicy::HasDuration, Duration::fromSeconds( 6.0f ), Duration::fromSeconds( 1.0f ), CombatAttributes::health(), -5.0f, TagID{} );
    SW_REQUIRE_TRUE( fixture._pSource->applyEffectToSelf( hashed_string( "GE_Burn" ) ).isValid() );
    AbilitySystemComponentTestAccess::advanceTime( *fixture._pSource, GameSeconds{ 0.25f } ); // 주기 타이머 0.75
    Archive written;
    StateIO::writeObject( *fixture._pSource, written );

    // 받는 쪽 정의의 주기가 0.1 초면 0.75 초 타이머는 그 정의로 만들 수 없는 값이다.
    AbilityCatalog   shortPeriodCatalog;
    AbilityEffectDef def = *fixture._catalog.findEffect( hashed_string( "GE_Burn" ) );
    def._period          = Duration::fromSeconds( 0.1f );
    (void)AbilityCatalogTestAccess::addEffect( shortPeriodCatalog, def );
    fixture._pTarget->setCatalog( &shortPeriodCatalog );
    Archive reading( written.getData(), written.getSize() );
    SW_EXPECT_LOG( "AbilitySystemComponent.SavedEffectTimerOutOfRange" );
    SW_EXPECT_FALSE( StateIO::readInPlace( *fixture._pTarget, reading ) );
    fixture._pTarget->setCatalog( &fixture._catalog );
    SW_EXPECT_EQUAL( 0u, fixture._pTarget->effects().getCount() );
}

/** @brief [AbilitySystemTest] 결함: 세이브의 스택 수를 정의와 대조하지 않아 쌓지 않는 이펙트가 스택 3 으로 걸려 모디파이어가 세 배가 됐다 — 정의의 상한을 넘는 스택은 거절한다 */
SW_TEST_CASE( AbilitySystemTest, SaveRejectsStackCountOverTheDefinition )
{
    AbilitySaveFixture fixture;
    fixture.addEffect( "GE_Poison", EffectDurationPolicy::HasDuration, Duration::fromSeconds( 6.0f ), Duration::zero(), CombatAttributes::health(), -1.0f, TagID{} );
    AbilityCatalog   stackingCatalog;
    AbilityEffectDef def = *fixture._catalog.findEffect( hashed_string( "GE_Poison" ) );
    def._stackingPolicy  = EffectStackingPolicy::AggregateByTarget;
    def._stackLimit      = 3;
    (void)AbilityCatalogTestAccess::addEffect( stackingCatalog, def );
    fixture._pSource->setCatalog( &stackingCatalog );
    ActiveEffectHandle handle;
    for ( int32 apply = 0; apply < 3; ++apply )
    {
        handle = fixture._pSource->applyEffectToSelf( hashed_string( "GE_Poison" ) );
    }
    SW_REQUIRE_EQUAL( 3, fixture._pSource->effects().getStackCount( handle ) );
    Archive written;
    StateIO::writeObject( *fixture._pSource, written );
    fixture._pSource->setCatalog( &fixture._catalog );

    // 받는 쪽 정의는 쌓지 않는다 — 스택 3 은 그 정의로 만들 수 없는 값이다.
    Archive reading( written.getData(), written.getSize() );
    SW_EXPECT_LOG( "AbilitySystemComponent.SavedEffectStackOutOfRange" );
    SW_EXPECT_FALSE( StateIO::readInPlace( *fixture._pTarget, reading ) );
    SW_EXPECT_EQUAL( 0u, fixture._pTarget->effects().getCount() );
}

SW_TEST_FILE_END()
