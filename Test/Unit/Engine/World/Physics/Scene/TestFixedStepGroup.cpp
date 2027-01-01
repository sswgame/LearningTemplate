// FixedStepGroupTest — 물리 고정 스텝 훅이 틱 시스템의 고정 스텝 그룹으로 도는지 본다: 한 프레임 여러 스텝의 그룹 차례 · 스텝 수만큼 부름 · 단계 차례
// (바디 → 캐릭터) · 도는 중 켜고 끄기 · 0 스텝 프레임. 기록 컴포넌트(`FixedStepRecorderTestComponent`)는 onRegister 에서 명시 등록한 메서드로 불린다.
#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Tick/FixedStepContext.h"
#include "Engine/World/Object/GameObject/Tick/FixedStepTickList.h"
#include "Engine/World/Physics/Component/PhysicsComponent.h"
#include "Engine/World/Physics/Scene/ScenePhysicsSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/GameObject/FixedStepTickListTestAccess.h"
#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"
#include "Unit/Engine/World/Physics/Scene/ScenePhysicsSubsystemTestAccess.h"

namespace sw
{
    /** @brief 고정 스텝 훅 하나의 기록입니다. */
    struct FixedStepCallRecord
    {
        const Component* _pComponent{ nullptr };
        FixedStepGroup   _group{ FixedStepGroup::FrameBegin };
        uint32           _stepIndex{ 0 };
        uint32           _stepCount{ 0 };
        float32          _alpha{ 0.0f };
    };

    /** @brief 바디 단계의 기록 컴포넌트입니다(파일 머리말). 네 그룹을 모두 등록한다. */
    REFLECT( HideInMenu )
    class FixedStepRecorderTestComponent : public PhysicsComponent
    {
    public:
        REFLECT_BODY();

        vector<FixedStepCallRecord>* _pListLog{ nullptr };          ///< 공용 기록(테스트가 넣는다)
        const Component*             _pToggleTarget{ nullptr }; ///< 스텝 앞 훅에서 끄고(0 번 스텝) 다시 켤(1 번 스텝) 구성원
        uint32                       _toggleFrame{ 0 };         ///< 몇 번째 물리 프레임에서 끄고 켤지(프레임 시작 훅이 센다)
        uint32                       _frameIndex{ 0 };
        Component*                   _pRemoveTarget{ nullptr }; ///< 스텝 앞 훅(0 번 스텝)에서 자기와 함께 지울 다른 구성원
        uint8                        _bRemoved : 1;

        explicit FixedStepRecorderTestComponent( GameObject& owner )
            : FixedStepRecorderTestComponent( owner, PhysicsComponentPhase::Body )
        {
        }

        void onPhysicsFrameBegin( const FixedStepContext& context )
        {
            record( FixedStepGroup::FrameBegin, context );
            ++_frameIndex;
        }
        void onPrePhysicsStep( const FixedStepContext& context )
        {
            record( FixedStepGroup::PreStep, context );
            const bool bRemoveStep = _pRemoveTarget != nullptr && _bRemoved == false && context.getStepIndex() == 0;
            if ( bRemoveStep )
            {
                // 같은 그룹 구간의 뒤 차례(캐릭터 단계)와 자기를 지운다. 구간은 두 포인터를 끝까지 쓴다.
                _bRemoved = true;
                SW_EXPECT_TRUE( _pRemoveTarget->getOwner().removeComponent( _pRemoveTarget ) );
                SW_EXPECT_TRUE( getOwner().removeComponent( this ) );
            }
            const bool bToggleFrame = _pToggleTarget != nullptr && _frameIndex == _toggleFrame + 1;
            const bool bHasManager  = getOwner().getMutableManager() != nullptr;
            if ( bToggleFrame == false || bHasManager == false )
                return;
            // 0 번 스텝에서 끄고 1 번 스텝에서 켠다 — 같은 그룹을 도는 중이라 이번 구간은 그대로 끝까지 돈다.
            FixedStepTickList& list = getOwner().getMutableManager()->getFixedStepTickList();
            if ( context.getStepIndex() == 0 )
                (void)list.setEnabled( *_pToggleTarget, false );
            else if ( context.getStepIndex() == 1 )
                (void)list.setEnabled( *_pToggleTarget, true );
        }
        void onPostPhysicsStep( const FixedStepContext& context ) { record( FixedStepGroup::PostStep, context ); }
        void onPhysicsFrameEnd( const FixedStepContext& context ) { record( FixedStepGroup::FrameEnd, context ); }

    protected:
        explicit FixedStepRecorderTestComponent( GameObject& owner, PhysicsComponentPhase phase )
            : PhysicsComponent( owner, phase )
            , _bRemoved{ SW_FALSE }
        {
        }
        void onRegister( GameObjectManager& manager ) override
        {
            PhysicsComponent::onRegister( manager );
            // 파생(캐릭터 단계)도 이 메서드들을 그대로 등록한다 — 단계는 그 컴포넌트의 것이다.
            registerFixedStep<&FixedStepRecorderTestComponent::onPhysicsFrameBegin>( manager, FixedStepGroup::FrameBegin );
            registerFixedStep<&FixedStepRecorderTestComponent::onPrePhysicsStep>( manager, FixedStepGroup::PreStep );
            registerFixedStep<&FixedStepRecorderTestComponent::onPostPhysicsStep>( manager, FixedStepGroup::PostStep );
            registerFixedStep<&FixedStepRecorderTestComponent::onPhysicsFrameEnd>( manager, FixedStepGroup::FrameEnd );
        }

    private:
        void record( FixedStepGroup group, const FixedStepContext& context )
        {
            if ( _pListLog != nullptr )
                _pListLog->push_back( FixedStepCallRecord{ this, group, context.getStepIndex(), context.getStepCount(), context.getAlpha() } );
        }
    };

    /** @brief 캐릭터 단계의 기록 컴포넌트입니다 — 기반의 등록(`onRegister`)을 물려받는다. 그룹 안에서 바디 단계 뒤에 돈다. */
    REFLECT( HideInMenu )
    class FixedStepLateRecorderTestComponent : public FixedStepRecorderTestComponent
    {
    public:
        REFLECT_BODY();

        explicit FixedStepLateRecorderTestComponent( GameObject& owner )
            : FixedStepRecorderTestComponent( owner, PhysicsComponentPhase::Character )
        {
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestFixedStepGroup )

using namespace sw;

namespace
{
    /** @brief 바디 단계 기록 하나와 캐릭터 단계 기록 하나를 둔 씬입니다. 캐릭터 쪽을 먼저 만들어 단계 차례가 만든 차례가 아님을 본다. */
    struct FixedStepFixture
    {
        GameObjectManager                   _manager;
        vector<FixedStepCallRecord>         _listLog;
        FixedStepLateRecorderTestComponent* _pLate{ nullptr };
        FixedStepRecorderTestComponent*     _pBody{ nullptr };

        FixedStepFixture()
            : _pLate{ _manager.createGameObject( hashed_string( "Late" ) )->addComponent<FixedStepLateRecorderTestComponent>() }
        {
            _pBody = _manager.createGameObject( hashed_string( "Body" ) )->addComponent<FixedStepRecorderTestComponent>();
            SW_REQUIRE_NOT_NULL( _pLate );
            SW_REQUIRE_NOT_NULL( _pBody );
            _pLate->_pListLog = &_listLog;
            _pBody->_pListLog = &_listLog;
        }

        ScenePhysicsSubsystem& getPhysics() { return _manager.getSubsystem<ScenePhysicsSubsystem>(); }

        /** @brief 0 스텝 프레임을 한 번 돌아 누적기를 설정에 맞추고 기록을 비운 뒤, 고정 스텝 길이를 돌려줍니다. */
        float32 configure()
        {
            ScenePhysicsSubsystemTestAccess::step( getPhysics(), GameSeconds{ 0.0f } );
            _listLog.clear();
            return getPhysics().getStepClock().getTimestep().getStep().count();
        }

        /** @brief @p group 기록 수입니다(@p pComponent 가 있으면 그 구성원만). */
        uint32 count( FixedStepGroup group, const Component* pComponent = nullptr ) const
        {
            uint32 result = 0;
            for ( const FixedStepCallRecord& record : _listLog )
            {
                const bool bSameComponent = pComponent == nullptr || record._pComponent == pComponent;
                if ( record._group == group && bSameComponent )
                    ++result;
            }
            return result;
        }
    };
} // namespace

/**
 * @brief [FixedStepGroupTest] 한 프레임 여러 스텝 — FrameBegin, (PreStep → PostStep) × 스텝 수, FrameEnd 차례이고, 그룹마다 바디 단계가 캐릭터 단계보다 먼저다
 */
SW_TEST_CASE( FixedStepGroupTest, GroupsRunInOrderOncePerStep )
{
    FixedStepFixture  fixture;
    const float32 step = fixture.configure();
    SW_REQUIRE_TRUE( step > 0.0f );
    ScenePhysicsSubsystemTestAccess::step( fixture.getPhysics(), GameSeconds{ step * 2.5f } );

    // 기록은 (그룹, 바디, 캐릭터) 쌍으로 온다 — 그룹마다 두 구성원이 단계 차례로 한 번씩.
    SW_REQUIRE_TRUE( fixture._listLog.size() >= 4 && fixture._listLog.size() % 2 == 0 );
    const uint32 stepCount = fixture.count( FixedStepGroup::PreStep, fixture._pBody );
    SW_REQUIRE_TRUE( stepCount >= 2 ); // 프레임당 상한이 두 스텝은 넘긴다(엔진 설정)
    SW_REQUIRE_EQUAL( size_t{ 2 } * ( 2 + 2 * stepCount ), fixture._listLog.size() );
    for ( size_t index = 0; index < fixture._listLog.size(); index += 2 )
    {
        SW_EXPECT_TRUE( fixture._listLog[index]._pComponent == fixture._pBody );
        SW_EXPECT_TRUE( fixture._listLog[index + 1]._pComponent == fixture._pLate );
        SW_EXPECT_TRUE( fixture._listLog[index]._group == fixture._listLog[index + 1]._group );
    }
    SW_EXPECT_TRUE( fixture._listLog.front()._group == FixedStepGroup::FrameBegin );
    SW_EXPECT_TRUE( fixture._listLog.back()._group == FixedStepGroup::FrameEnd );
    for ( uint32 stepIndex = 0; stepIndex < stepCount; ++stepIndex )
    {
        const FixedStepCallRecord& pre  = fixture._listLog[2 + 4 * stepIndex];
        const FixedStepCallRecord& post = fixture._listLog[4 + 4 * stepIndex];
        SW_EXPECT_TRUE( pre._group == FixedStepGroup::PreStep );
        SW_EXPECT_TRUE( post._group == FixedStepGroup::PostStep );
        SW_EXPECT_EQUAL( stepIndex, pre._stepIndex );
        SW_EXPECT_EQUAL( stepIndex, post._stepIndex );
        SW_EXPECT_EQUAL( stepCount, pre._stepCount );
    }
    // 프레임 끝은 남은 시간의 보간 비를 받는다(스텝 길이의 반이 남았다).
    SW_EXPECT_TRUE( fixture._listLog.back()._alpha > 0.0f && fixture._listLog.back()._alpha < 1.0f );
}

/**
 * @brief [FixedStepGroupTest] 0 스텝 프레임 — 스텝 그룹은 돌지 않고 프레임 시작 · 끝만 한 번씩 돈다
 */
SW_TEST_CASE( FixedStepGroupTest, ZeroStepFrameRunsOnlyFrameGroups )
{
    FixedStepFixture fixture;
    const float32    step = fixture.configure();
    ScenePhysicsSubsystemTestAccess::step( fixture.getPhysics(), GameSeconds{ step * 0.25f } );
    SW_EXPECT_EQUAL( 2u, fixture.count( FixedStepGroup::FrameBegin ) );
    SW_EXPECT_EQUAL( 0u, fixture.count( FixedStepGroup::PreStep ) );
    SW_EXPECT_EQUAL( 0u, fixture.count( FixedStepGroup::PostStep ) );
    SW_EXPECT_EQUAL( 2u, fixture.count( FixedStepGroup::FrameEnd ) );
}

/**
 * @brief [FixedStepGroupTest] 도는 중 켜고 끄기 — 스텝 앞 그룹에서 끈 구성원은 그 그룹의 이번 구간을 끝까지 돌고 다음 그룹부터 빠지며, 다시 켜면 다음 그룹부터 돈다
 * @details 0 번 스텝 PreStep 에서 캐릭터 쪽을 끄고(같은 구간이라 이번 PreStep 은 불린다) 1 번 스텝 PreStep 에서 켠다(같은 구간이라 이번 PreStep 은 빠진다).
 *          값으로 다루므로 끄고 곧바로 켜도 마지막 값이 이긴다.
 */
SW_TEST_CASE( FixedStepGroupTest, ToggleDuringRunAppliesFromNextGroup )
{
    FixedStepFixture  fixture;
    const float32 step         = fixture.configure();
    fixture._pBody->_pToggleTarget = fixture._pLate;
    fixture._pBody->_toggleFrame   = fixture._pBody->_frameIndex; // 다음 물리 프레임
    ScenePhysicsSubsystemTestAccess::step( fixture.getPhysics(), GameSeconds{ step * 3.5f } );
    const uint32 stepCount = fixture.count( FixedStepGroup::PreStep, fixture._pBody );
    SW_REQUIRE_TRUE( stepCount >= 3 );

    // 0 번 PreStep(불림) → 0 번 PostStep(빠짐) → 1 번 PreStep(빠짐 — 켜기는 다음 그룹부터) → 1 번 PostStep 부터 다시.
    SW_EXPECT_EQUAL( stepCount - 1, fixture.count( FixedStepGroup::PreStep, fixture._pLate ) );
    SW_EXPECT_EQUAL( stepCount - 1, fixture.count( FixedStepGroup::PostStep, fixture._pLate ) );
    SW_EXPECT_EQUAL( 1u, fixture.count( FixedStepGroup::FrameEnd, fixture._pLate ) );
    SW_EXPECT_TRUE( fixture._manager.getFixedStepTickList().isEnabled( *fixture._pLate ) );

    // 끄고 같은 틈에 다시 켜면 켜진 채다(늦은 비교 결함 없음).
    FixedStepTickList& list = fixture._manager.getFixedStepTickList();
    SW_EXPECT_TRUE( list.setEnabled( *fixture._pLate, false ) );
    SW_EXPECT_TRUE( list.setEnabled( *fixture._pLate, true ) );
    fixture._pBody->_pToggleTarget = nullptr;
    fixture._listLog.clear();
    ScenePhysicsSubsystemTestAccess::step( fixture.getPhysics(), GameSeconds{ step * 0.25f } );
    SW_EXPECT_EQUAL( 1u, fixture.count( FixedStepGroup::FrameBegin, fixture._pLate ) );
}

/**
 * @brief [FixedStepGroupTest] 구성원은 등록 범위다 — 오브젝트를 지우면 목록에서 빠지고, 꺼진 오브젝트(계층 비활성)도 빼지 않는다(물리는 꺼진 것의 바디를 프레임 시작에서 놓는다)
 */
SW_TEST_CASE( FixedStepGroupTest, MembershipFollowsRegistration )
{
    FixedStepFixture       fixture;
    FixedStepTickList& list = fixture._manager.getFixedStepTickList();
    SW_EXPECT_EQUAL( 2u, FixedStepTickListTestAccess::getMemberCount( list ) );
    fixture._pLate->getOwner().setActive( false );
    (void)fixture.configure();
    ScenePhysicsSubsystemTestAccess::step( fixture.getPhysics(), GameSeconds{ 0.0f } );
    SW_EXPECT_EQUAL( 1u, fixture.count( FixedStepGroup::FrameBegin, fixture._pLate ) );

    fixture._manager.destroyGameObject( &fixture._pBody->getOwner() );
    fixture._manager.update( GameSeconds{ 1.0f / 60.0f } ); // 지연 파괴가 해제(`onUnregister`)에서 목록에서 뺀다
    fixture._manager.update( GameSeconds{ 1.0f / 60.0f } );
    SW_EXPECT_EQUAL( 1u, FixedStepTickListTestAccess::getMemberCount( list ) );
}

/**
 * @brief [FixedStepGroupTest] 훅 안의 컴포넌트 제거 — 자기와 같은 구간의 뒤 차례를 지워도 바로 해체하지 않고 삭제 대기로 둔다(구간이 끝까지 그 포인터를 쓴다). 파괴 단계에서 빠진다
 * @details 즉시 해체였을 때는 뒤 차례의 블록이 풀에 반납된 채 일괄 함수가 불렸다(해제 후 사용 — ASan 이 잡는다).
 */
SW_TEST_CASE( FixedStepGroupTest, RemoveComponentInFixedStepIsDeferred )
{
    FixedStepFixture       fixture;
    FixedStepTickList& list    = fixture._manager.getFixedStepTickList();
    const float32      step    = fixture.configure();
    fixture._pBody->_pRemoveTarget = fixture._pLate;
    ScenePhysicsSubsystemTestAccess::step( fixture.getPhysics(), GameSeconds{ step * 1.5f } );

    SW_REQUIRE_TRUE( fixture._pBody->_bRemoved );
    SW_EXPECT_FALSE( fixture._manager.isComponentDestroyDeferred() ); // 물리 프레임이 끝나면 동결이 풀린다
    SW_EXPECT_TRUE( fixture._pBody->isPendingDestroy() );
    SW_EXPECT_TRUE( fixture._pLate->isPendingDestroy() );
    SW_EXPECT_EQUAL( 1u, fixture.count( FixedStepGroup::PreStep, fixture._pLate ) ); // 지운 그룹의 이번 구간은 끝까지 돌았다
    SW_EXPECT_EQUAL( 2u, FixedStepTickListTestAccess::getMemberCount( list ) );

    fixture._manager.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
    SW_EXPECT_EQUAL( 0u, FixedStepTickListTestAccess::getMemberCount( list ) );
}

SW_TEST_FILE_END()

#include "TestFixedStepGroup.cpp.gen.inl"
