// TickModesTest — 일괄 경로(파도 · 모드)가 기준 길(오브젝트 칸, 한 오브젝트 = 한 스레드)과 같은 상태를 내는지(서브틱 · 선행 조건 · 틱 중 서브틱
// 등록 · 해제 · 남의 오브젝트 쓰기를 섞어), 타입이 선언한 모드(`TickMode`)대로 가는지, 선행 조건 종류(순서만 · 쓰기를 봄)가 태스크 간선 · 레벨 장벽으로
// 갈리는지 본다.
#include "pch.h"

#include "Core/Base/ScopedRollback.h"
#include "Core/Base/atomic.h"
#include "Core/Hash/Hash.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerEnableRequest.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Subsystem/SceneEngineSubsystems.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"
#include "Engine/World/Object/GameObject/Tick/ISceneFrameSystem.h"
#include "Engine/World/Object/GameObject/Tick/SceneFrameSystemList.h"
#include "Engine/World/Object/GameObject/Tick/StructuralChangeBuffer.h"
#include "Engine/World/Object/GameObject/Tick/TickBatchRegistrySubsystem.h"
#include "Engine/World/Scene/GameObjectHash.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/Component/ComponentTestAccess.h"
#include "Unit/Engine/World/Object/GameObject/ObjectDestructionTestAccess.h"
#include "Unit/Engine/World/Object/GameObject/SceneIterationTestAccess.h"
#include "Unit/Engine/World/Object/GameObject/Tick/TickRegistryTestAccess.h"
#include "Unit/Engine/World/Object/GameObject/TickModeMoverTestComponent.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestTickModes )

using namespace sw;

namespace
{
    /** @struct GameObjectManagerTestAccess @brief `GameObjectManager` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct GameObjectManagerTestAccess
    {
        static constexpr const utf8* kFindFrameSystemByKey = "findFrameSystemByKey";
        static constexpr const utf8* kRemoveFrameSystemByKey = "removeFrameSystemByKey";

        static constexpr const utf8* kAttachFrameSystem = "attachFrameSystem";

        static ISceneFrameSystem* findFrameSystem( const GameObjectManager& self, const hashed_string& key ) { return test::ReflectedMethod<ISceneFrameSystem*( const hashed_string& )>::call( self, kFindFrameSystemByKey, key ); }
        static ISceneFrameSystem& attachFrameSystem( GameObjectManager& self, const hashed_string& key, unique_ptr<ISceneFrameSystem> pSystem ) { return test::ReflectedMethod<ISceneFrameSystem&( const hashed_string&, unique_ptr<ISceneFrameSystem>&& )>::call( self, kAttachFrameSystem, key, std::move( pSystem ) ); }
        static void               removeFrameSystem( GameObjectManager& self, const hashed_string& key ) { test::ReflectedMethod<void( const hashed_string& )>::call( self, kRemoveFrameSystemByKey, key ); }
    };
} // namespace

/** @brief 일괄 틱 레지스트리의 등록 수를 보는 테스트 창구입니다(`PROPERTY( NoSave )` 칸을 읽는다). */
struct TickBatchRegistryTestAccess
{
    static constexpr const utf8* kMutexField   = "_mutex";
    static constexpr const utf8* kListEntryMember = "_listEntry";

    static uint32 getRegisteredCount( TickBatchRegistrySubsystem& registry )
    {
        scoped_lock<mutex> lock{ test::ReflectedFieldRead::edit<mutex>( registry, kMutexField ) };
        return test::ReflectedFieldRead::edit<RegistrationList<TickBatchRegistrySubsystem::Entry>>( registry, kListEntryMember ).getCount();
    }
};

namespace
{
    /** @brief 무버 여럿(일부는 남의 오브젝트에 쓰고 일부는 팔로워가 기다린다)을 둔 씬입니다. 병렬 분배 임계값(16)을 넘게 둔다. */
    struct TickModeFixture
    {
        static constexpr uint32  kMoverCount = 40;
        static constexpr float32 kDeltaTime  = 1.0f / 60.0f;

        GameObjectManager                      _manager;
        vector<TickModeMoverTestComponent*>    _listMover;
        vector<SceneComponent*>                _listMoverRoot;
        vector<TickModeFollowerTestComponent*> _listFollower;

        TickModeFixture( const SceneEngineSubsystems& services, bool bBatchPath )
            : _manager{ services }
        {
            TickRegistryTestAccess::setBatchPathEnabled( _manager.getTickRegistry(), bBatchPath );
            SceneComponent* pShared = _manager.createGameObject( hashed_string( "Shared" ) )->addComponent<SceneComponent>();
            for ( uint32 index = 0; index < kMoverCount; ++index )
            {
                GameObject*                 pMoverObject = _manager.createGameObject( hashed_string( "Mover" ) );
                SceneComponent*             pMoverRoot   = pMoverObject->addComponent<SceneComponent>();
                TickModeMoverTestComponent* pMover       = pMoverObject->addComponent<TickModeMoverTestComponent>();
                pMover->_speed                           = 1.0f + static_cast<float32>( index ) * 0.125f;
                pMover->_pShared                         = ( index % 4 == 0 ) ? pShared : nullptr;
                _listMover.push_back( pMover );
                _listMoverRoot.push_back( pMoverRoot );
                if ( index % 5 != 0 )
                    continue;
                addFollower( index, ( index / 5 ) % 2 == 1 );
            }
            _manager.beginPlay();
        }

        /** @brief 무버 @p leaderIndex 를 기다리는 팔로워를 답니다. @p bAlt 면 다른 타입 · 다른 서브틱 id 다(스테이지에서 두 타입이 섞인다). 플레이 중이면 다음 틱이 beginPlay 한다. */
        void addFollower( uint32 leaderIndex, bool bAlt )
        {
            GameObject* pFollowerObject = _manager.createGameObject( hashed_string( "Follower" ) );
            (void)pFollowerObject->addComponent<SceneComponent>();
            TickModeFollowerTestComponent* pFollower = bAlt ? pFollowerObject->addComponent<TickModeFollowerAltTestComponent>()
                                                            : pFollowerObject->addComponent<TickModeFollowerTestComponent>();
            pFollower->_pLeader                      = _listMover[leaderIndex];
            pFollower->_pLeaderRoot                  = _listMoverRoot[leaderIndex];
            _listFollower.push_back( pFollower );
        }

        void run( uint32 frameCount )
        {
            for ( uint32 frame = 0; frame < frameCount; ++frame )
            {
                _manager.update( GameSeconds{ kDeltaTime } );
            }
        }

        /** @brief 트랜스폼(씬 해시)과 컴포넌트가 접은 값입니다. */
        uint64 computeHash() const
        {
            Hasher builder;
            builder.add( GameObjectHash::compute( SceneIterationTestAccess::getKey(), _manager ) );
            for ( const TickModeMoverTestComponent* pMover : _listMover )
            {
                builder.add( static_cast<float32>( pMover->_value ) );
            }
            for ( const TickModeFollowerTestComponent* pFollower : _listFollower )
            {
                builder.add( static_cast<float32>( pFollower->_value ) );
            }
            return builder.finish();
        }
    };

    /** @brief 그룹의 스테이지 중 항목이 있는 첫 스테이지입니다(테스트 씬은 팔로워가 모두 한 레벨 · 한 스테이지에 든다). 없으면 nullptr. */
    const TickStage* findFirstStage( const TickRegistry& registry, uint32 group )
    {
        for ( const TickStage& stage : registry.getStages() )
        {
            if ( stage._group == group && stage._listItem.empty() == false )
                return &stage;
        }
        return nullptr;
    }

    /** @brief 그룹의 파도 원소 수입니다. */
    uint32 countWaveElements( const TickRegistry& registry, uint32 group )
    {
        uint32 count = 0;
        for ( const TickRegistry::Wave& wave : registry.getWaves( group ) )
        {
            for ( const TickBatchList& batchList : wave._listBatch )
            {
                count += static_cast<uint32>( batchList._listElement.size() );
            }
        }
        return count;
    }

    /** @brief 그룹의 일괄 목록이 정렬 키 순이고 빈 자리 · 병합 전 원소가 없는지 보고, 키를 파도 · 목록 순으로 이어 돌려줍니다. */
    vector<uint64> collectSortedKeys( const TickRegistry& registry, uint32 group )
    {
        vector<uint64> listAllKey;
        for ( const TickRegistry::Wave& wave : registry.getWaves( group ) )
        {
            for ( const TickBatchList& batchList : wave._listBatch )
            {
                SW_EXPECT_TRUE( batchList._listPending.empty() );
                SW_EXPECT_EQUAL( batchList._listElement.size(), batchList._listSortKey.size() );
                for ( size_t index = 0; index < batchList._listSortKey.size(); ++index )
                {
                    SW_EXPECT_TRUE( batchList._listElement[index]._pComponent != nullptr );
                    SW_EXPECT_TRUE( index == 0 || batchList._listSortKey[index - 1] < batchList._listSortKey[index] );
                    listAllKey.push_back( batchList._listSortKey[index] );
                }
            }
        }
        return listAllKey;
    }

    /** @brief 잡 컨텍스트로 도는 병렬 시스템입니다 — 씬을 바꾸는 일은 틱 뒤 큐로만 낸다. */
    class ParallelTestSystem final : public ISceneParallelFrameSystem
    {
    public:
        uint32 _runCount      = 0;
        uint32 _deferredCount = 0;

        explicit ParallelTestSystem( bool bWritesStructure )
            : _bWritesStructure{ bWritesStructure }
        {
        }

        void runOnAnyThread( SceneJobContext& context ) override
        {
            ++_runCount;
            uint32* pDeferredCount = &_deferredCount;
            context.deferPostTick( SW_DELEGATE_LAMBDA( SceneJobContext::Callback, [pDeferredCount]()
            { ++*pDeferredCount; } ) );
        }

        SceneFrameAccess getFrameAccess() const override
        {
            SceneFrameAccess access{};
            if ( _bWritesStructure == SW_TRUE )
                access._writes = { SceneDataType::Structure };
            return access;
        }

    private:
        uint8 _bWritesStructure : 1;
    };

    /** @brief 멤버로 든 쓰기 가능한 매니저로 지우는 병렬 시스템입니다. 지운 직후에도 대상이 찾아졌는지 적는다. */
    class DestroyingParallelSystem final : public ISceneParallelFrameSystem
    {
    public:
        uint8 _bAliveAfterDestroy : 1;

        DestroyingParallelSystem( GameObjectManager& manager, GameObjectHandle victim )
            : _bAliveAfterDestroy{ SW_FALSE }
            , _manager{ manager }
            , _victim{ victim }
        {
        }

        void runOnAnyThread( SceneJobContext& /*context*/ ) override
        {
            _manager.destroyGameObject( _victim );
            _bAliveAfterDestroy = _manager.resolveGameObject( _victim ) != nullptr ? SW_TRUE : SW_FALSE;
        }

        SceneFrameAccess getFrameAccess() const override { return SceneFrameAccess{}; }

    private:
        GameObjectManager& _manager;
        GameObjectHandle   _victim;
    };

    /** @brief 게임 스레드 시스템 안에서 남의 컴포넌트를 지웁니다. 지운 직후의 상태만 적는다(파괴 단계 뒤에는 포인터가 무효다). */
    class RemovingMainSystem final : public ISceneMainFrameSystem
    {
    public:
        Component* _pTarget{ nullptr };
        bool       _bDeferredDuringRun{ false };
        bool       _bRemoved{ false };
        bool       _bPendingAfterRemove{ false };

        void runMain( GameObjectManager& manager, GameSeconds /*deltaTime*/ ) override
        {
            _bDeferredDuringRun = manager.isComponentDestroyDeferred();
            if ( _pTarget == nullptr )
                return;
            _bRemoved            = _pTarget->getOwner().removeComponent( _pTarget );
            _bPendingAfterRemove = _pTarget->isPendingDestroy();
            _pTarget             = nullptr;
        }

        SceneFrameAccess getFrameAccess() const override
        {
            SceneFrameAccess access{};
            access._writes = { SceneDataType::Structure };
            return access;
        }
    };

    /** @brief 고리 값이 이번 프레임에 사슬 순서대로 계산된 값과 같은지 봅니다(앞 고리보다 먼저 돈 고리는 지난 프레임 값을 읽어 어긋난다). 서브틱 · 주 틱 사슬이 함께 쓴다. */
    template <typename TLink>
    void expectChainOrder( const vector<TLink*>& listLink, float32 deltaTime )
    {
        float32 expected = static_cast<float32>( listLink[0]->_frame ) * 0.5f + listLink[0]->_gain + deltaTime;
        SW_EXPECT_NEAR( expected, listLink[0]->_value, 1e-4f );
        for ( size_t index = 1; index < listLink.size(); ++index )
        {
            expected = expected * 0.5f + listLink[index]->_gain + deltaTime;
            SW_EXPECT_NEAR( expected, listLink[index]->_value, 1e-4f );
        }
    }

    /**
     * @brief 사슬 고리를 둔 씬입니다 — 머리(0) ← 1 ← 2 ← 3 ←(쓰기를 봄) 4 ← 5 ← 6 ← 7, 그리고 2 번 오브젝트의 둘째 고리(2b ← 3). 4 번만 `ReadsWrites` 이고 나머지는 순서만이다.
     * @details 레벨 0 은 {1, 2, 3} 한 스테이지(간선 둘)와 같은 오브젝트라 칸이 갈린 {2b}, 레벨 1 은 {4..7} 한 스테이지(간선 셋, 적용 먼저)가 된다.
     */
    struct TickChainFixture
    {
        static constexpr uint32  kLinkCount       = 8;
        static constexpr uint32  kReadsWritesLink = 4;
        static constexpr float32 kDeltaTime       = 1.0f / 60.0f;

        GameObjectManager                   _manager;
        vector<TickModeChainTestComponent*> _listLink;
        TickModeChainTestComponent*         _pSecond{ nullptr }; ///< 2 번 오브젝트의 둘째 고리(3 번을 기다린다)

        TickChainFixture( const SceneEngineSubsystems& services, bool bBatchPath )
            : _manager{ services }
        {
            TickRegistryTestAccess::setBatchPathEnabled( _manager.getTickRegistry(), bBatchPath );
            for ( uint32 index = 0; index < kLinkCount; ++index )
            {
                TickModeChainTestComponent* pLink = _manager.createGameObject( hashed_string( "Link" ) )->addComponent<TickModeChainTestComponent>();
                pLink->_gain                      = 1.0f + static_cast<float32>( index ) * 0.25f;
                pLink->_pPrevious                 = index > 0 ? _listLink[index - 1] : nullptr;
                _listLink.push_back( pLink );
            }
            _pSecond             = _listLink[2]->getOwner().addComponent<TickModeChainTestComponent>();
            _pSecond->_gain      = 7.0f;
            _pSecond->_pPrevious = _listLink[3];
            _manager.beginPlay();
            // 선행 조건은 고리마다 서브틱 핸들이 생긴 뒤(beginPlay) 건다.
            for ( uint32 index = 1; index < kLinkCount; ++index )
            {
                const TickPrerequisiteType type = index == kReadsWritesLink ? TickPrerequisiteType::ReadsWrites : TickPrerequisiteType::OrderOnly;
                SW_EXPECT_TRUE( ComponentTestAccess::addTickPrerequisite( *_listLink[index], TickModeChainTestComponent::kChainSubTick, _listLink[index - 1]->_chainHandle, type ) );
            }
            SW_EXPECT_TRUE( ComponentTestAccess::addTickPrerequisite( *_pSecond, TickModeChainTestComponent::kChainSubTick, _listLink[3]->_chainHandle, TickPrerequisiteType::OrderOnly ) );
        }

        void run( uint32 frameCount )
        {
            for ( uint32 frame = 0; frame < frameCount; ++frame )
            {
                _manager.update( GameSeconds{ kDeltaTime } );
            }
        }

        /** @brief 사슬 값과 둘째 고리(3 번 값을 읽는다)를 봅니다. */
        void expectChainValues() const
        {
            expectChainOrder( _listLink, kDeltaTime );
            SW_EXPECT_NEAR( _listLink[3]->_value * 0.5f + _pSecond->_gain + kDeltaTime, _pSecond->_value, 1e-4f );
        }
    };

    constexpr float32 kMainChainDeltaTime = 1.0f / 60.0f;

    /** @brief @p pComponent 의 주 틱 항목이 든 스테이지입니다. 스테이지에 없으면(기본 경로) nullptr 입니다. */
    const TickStage* findMainTickStage( const TickRegistry& registry, const Component* pComponent )
    {
        for ( const TickStage& stage : registry.getStages() )
        {
            for ( const TickStageItem& entry : stage._listItem )
            {
                if ( entry._item._pComponent == pComponent && entry._item._subTickID == 0 )
                    return &stage;
            }
        }
        return nullptr;
    }

    /**
     * @brief 주 틱 고리를 둔 씬입니다. 머리(0) ←(순서만) 1 ←(쓰기를 봄) 2 ←(순서만) 3 이고, 선행 조건은 모두 주 틱에 건다(`addTickPrerequisite`).
     * @details 1 은 기본 경로의 머리를 기다려 레벨 0, 2 는 쓰기를 보는 간선이라 레벨 1, 3 은 순서만이라 2 와 같은 스테이지의 태스크 간선이 된다.
     */
    struct MainTickChainFixture
    {
        static constexpr uint32 kLinkCount       = 4;
        static constexpr uint32 kReadsWritesLink = 2;

        GameObjectManager                       _manager;
        vector<TickModeMainChainTestComponent*> _listLink;

        MainTickChainFixture( const SceneEngineSubsystems& services, bool bBatchPath )
            : _manager{ services }
        {
            TickRegistryTestAccess::setBatchPathEnabled( _manager.getTickRegistry(), bBatchPath );
            for ( uint32 index = 0; index < kLinkCount; ++index )
            {
                TickModeMainChainTestComponent* pLink = _manager.createGameObject( hashed_string( "MainLink" ) )->addComponent<TickModeMainChainTestComponent>();
                pLink->_gain                          = 1.0f + static_cast<float32>( index ) * 0.25f;
                pLink->_pPrevious                     = index > 0 ? _listLink[index - 1] : nullptr;
                _listLink.push_back( pLink );
            }
            // 주 틱 핸들은 오브젝트에 붙자마자 있다 — 플레이 전에 건다.
            for ( uint32 index = 1; index < kLinkCount; ++index )
            {
                const TickPrerequisiteType type = index == kReadsWritesLink ? TickPrerequisiteType::ReadsWrites : TickPrerequisiteType::OrderOnly;
                SW_EXPECT_TRUE( ComponentTestAccess::addTickPrerequisite( *_listLink[index], Component::kMainTickID, ComponentTestAccess::getTickHandle( *_listLink[index - 1] ), type ) );
            }
            _manager.beginPlay();
        }

        void run( uint32 frameCount )
        {
            for ( uint32 frame = 0; frame < frameCount; ++frame )
            {
                _manager.update( GameSeconds{ kMainChainDeltaTime } );
            }
        }

        void expectChainValues() const { expectChainOrder( _listLink, kMainChainDeltaTime ); }
    };

    /** @brief 뒤 그룹(PostPhysics)의 주 틱 리더와, 그 리더를 주 틱 선행 조건으로 기다리는 기본 그룹(DuringPhysics) 팔로워입니다. */
    struct MainTickLeaderFixture
    {
        GameObjectManager                   _manager;
        TickModeProtectedTickTestComponent* _pLeader{ nullptr };
        TickModeMainChainTestComponent*     _pFollower{ nullptr };

        MainTickLeaderFixture( const SceneEngineSubsystems& services, TickPrerequisiteType type )
            : _manager{ services }
        {
            _pLeader   = _manager.createGameObject( hashed_string( "Leader" ) )->addComponent<TickModeProtectedTickTestComponent>();
            _pFollower = _manager.createGameObject( hashed_string( "Follower" ) )->addComponent<TickModeMainChainTestComponent>();
            SW_EXPECT_TRUE( ComponentTestAccess::addTickPrerequisite( *_pFollower, Component::kMainTickID, ComponentTestAccess::getTickHandle( *_pLeader ), type ) );
            _manager.beginPlay();
        }
    };

    /**
     * @brief 병렬 for 본문이 미룬 일의 번호를 도는 차례대로 적습니다.
     * @details 첫 항목은 다른 스레드가 먼저 넣기를 잠깐 기다린다. 넣은 시간 순으로 도는 큐라면 차례가 뒤집혀 드러난다. 기다림이 헛되어도(워커가 바쁘거나 없다) 기대값은 같다.
     */
    struct ParallelOrderTestState
    {
        static constexpr uint32 kItemCount    = 64;
        static constexpr uint32 kMaxYieldLoop = 20000;

        vector<uint32> _listRun{};
        atomic<uint32> _pushedCount{ 0 };

        void waitForOtherThread( uint32 index ) const
        {
            for ( uint32 loop = 0; index == 0 && loop < kMaxYieldLoop && _pushedCount.load( std::memory_order_relaxed ) == 0; ++loop )
            {
                ThreadUtil::yield();
            }
        }

        DeferredDelegateQueue::Callback makeRecord( uint32 tag )
        {
            return SW_DELEGATE_LAMBDA( DeferredDelegateQueue::Callback, [this, tag]()
            { _listRun.push_back( tag ); } );
        }

        /** @brief @p first 부터 하나씩 커지는 번호 @p count 개만 적혔는지입니다. */
        bool isAscending( uint32 first, uint32 count ) const
        {
            bool bAscending = _listRun.size() == count;
            for ( uint32 index = 0; bAscending && index < count; ++index )
            {
                bAscending = _listRun[index] == first + index;
            }
            return bAscending;
        }
    };

    /** @brief 제 번호를 미루는 병렬 시스템입니다. */
    class ParallelOrderTestSystem final : public ISceneParallelFrameSystem
    {
    public:
        ParallelOrderTestSystem( ParallelOrderTestState& testState, uint32 index )
            : _pTestState{ &testState }
            , _index{ index }
        {
        }

        void runOnAnyThread( SceneJobContext& context ) override
        {
            _pTestState->waitForOtherThread( _index );
            context.deferPostTick( _pTestState->makeRecord( _index ) );
            _pTestState->_pushedCount.fetch_add( 1, std::memory_order_relaxed );
        }

        SceneFrameAccess getFrameAccess() const override { return SceneFrameAccess{}; }

    private:
        ParallelOrderTestState* _pTestState;
        uint32                  _index;
    };
} // namespace

/**
 * @brief [TickModesTest] 파도 길(서브틱 · 여러 항목 오브젝트까지 일괄)이 기준 길과 같은 상태를 낸다 — 서브틱 · 선행 조건 · 틱 중 등록 · 해제 · 남의 오브젝트 쓰기를 섞어
 */
SW_TEST_CASE( TickModesTest, WavePathMatchesObjectEntryPath )
{
    const SceneEngineSubsystems services = SceneEngineSubsystems::makeFromBoundEngine();
    TickModeFixture             batched{ services, true };
    TickModeFixture             reference{ services, false };
    batched.run( 12 );
    reference.run( 12 );
    SW_EXPECT_EQUAL( reference.computeHash(), batched.computeHash() );

    // 일괄 길은 서브틱을 가진 무버도 파도로 돈다(칸으로 빠지지 않는다). 기준 길은 파도가 없다.
    const TickRegistry& registry = batched._manager.getTickRegistry();
    const uint32        group    = static_cast<uint32>( TickGroup::DuringPhysics );
    SW_EXPECT_TRUE( registry.getEntries( group ).empty() );
    SW_EXPECT_TRUE( countWaveElements( registry, group ) >= TickModeFixture::kMoverCount * 3 );
    SW_EXPECT_TRUE( reference._manager.getTickRegistry().getWaves( group ).empty() );
}

/**
 * @brief [TickModesTest] 일괄 목록은 풀 칸 번호 순이다 — 파괴 · 재생성 · 다시 짓기를 거쳐도 순서가 유지되고, 같은 이력의 두 씬은 같은 키 열을 낸다
 */
SW_TEST_CASE( TickModesTest, BatchListsStayInPoolOrder )
{
    const SceneEngineSubsystems services = SceneEngineSubsystems::makeFromBoundEngine();
    TickModeFixture             first{ services, true };
    TickModeFixture             second{ services, true };
    const uint32                group = static_cast<uint32>( TickGroup::DuringPhysics );
    for ( TickModeFixture* pRig : { &first, &second } )
    {
        pRig->run( 2 );
        // 팔로워가 기다리지 않는 무버(5 의 배수가 아닌 칸)를 지우고 새로 만든다. 남은 무버 하나는 다시 짓게 표시한다.
        for ( const uint32 index : { 7u, 2u, 31u } )
        {
            pRig->_manager.destroyGameObject( &pRig->_listMover[index]->getOwner() );
        }
        pRig->_manager.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
        for ( uint32 index = 0; index < 2; ++index )
        {
            GameObject* pObject = pRig->_manager.createGameObject( hashed_string( "Late" ) );
            (void)pObject->addComponent<SceneComponent>();
            (void)pObject->addComponent<TickModeMoverTestComponent>();
        }
        pRig->_manager.getTickRegistry().markObjectDirty( &pRig->_listMover[13]->getOwner() );
        pRig->_manager.update( GameSeconds{ TickModeFixture::kDeltaTime } );
    }
    const vector<uint64> listFirstKey = collectSortedKeys( first._manager.getTickRegistry(), group );
    SW_EXPECT_FALSE( listFirstKey.empty() );
    SW_EXPECT_TRUE( listFirstKey == collectSortedKeys( second._manager.getTickRegistry(), group ) );

    // 빈 자리를 메우고 병합해 맞춘 목록이 처음부터 다시 지은 목록과 같다.
    TickRegistry& registry = second._manager.getTickRegistry();
    (void)registry.refresh( second._manager ); // 마지막 틱이 등록 · 해제한 서브틱까지 맞춘다
    const vector<uint64> listMergedKey = collectSortedKeys( registry, group );
    registry.markAllDirty();
    SW_EXPECT_TRUE( registry.refresh( second._manager ) );
    SW_EXPECT_TRUE( listMergedKey == collectSortedKeys( registry, group ) );
}

/**
 * @brief [TickModesTest] 칸 참조(`SceneTransformSlotRef`)의 틱 중 쓰기는 세터와 같은 값을 남긴다 — 남의 오브젝트는 쓰기 큐로 가고, 파괴된 대상은 칸을 새 주인이 받아도 건드리지 않는다
 */
SW_TEST_CASE( TickModesTest, SlotRefWritesLikeTheSetterAndDropsDestroyedTarget )
{
    GameObjectManager           manager{ SceneEngineSubsystems::makeFromBoundEngine() };
    GameObject*                 pOwnObject   = manager.createGameObject( hashed_string( "Own" ) );
    SceneComponent* const       pOwnRoot     = pOwnObject->addComponent<SceneComponent>();
    GameObject*                 pTarget      = manager.createGameObject( hashed_string( "Target" ) );
    SceneComponent* const       pTargetRoot  = pTarget->addComponent<SceneComponent>();
    TickSlotWriteTestComponent* pOwnWriter   = pOwnObject->addComponent<TickSlotWriteTestComponent>();
    TickSlotWriteTestComponent* pOtherWriter = manager.createGameObject( hashed_string( "Other" ) )->addComponent<TickSlotWriteTestComponent>();
    pOwnWriter->_target.link( *pOwnRoot );
    SW_EXPECT_TRUE( pOtherWriter->_target.tryLink( pTargetRoot ) );
    pOwnWriter->_bWritesRotation   = SW_TRUE;
    pOtherWriter->_bWritesRotation = SW_TRUE;
    SceneTransformSlotRef unlinked;
    SW_EXPECT_FALSE( unlinked.tryLink( nullptr ) );
    SW_EXPECT_FALSE( unlinked.isTargetAlive() );
    manager.beginPlay();
    manager.update( GameSeconds{ TickModeFixture::kDeltaTime } );
    SW_EXPECT_EQUAL( pOwnWriter->_elapsed, pOwnRoot->getLocalPosition()._x );
    SW_EXPECT_EQUAL( pOtherWriter->_elapsed, pTargetRoot->getLocalPosition()._x );
    SW_EXPECT_EQUAL( pOwnWriter->_elapsed, pOwnRoot->getLocalRotation()._y );
    SW_EXPECT_EQUAL( pOtherWriter->_elapsed, pTargetRoot->getLocalRotation()._y );

    const uint32 targetSlot = pTargetRoot->getTransformSlot();
    manager.destroyGameObject( pTarget );
    manager.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
    SW_EXPECT_FALSE( pOtherWriter->_target.isTargetAlive() );
    const SceneComponent* const pReused = manager.createGameObject( hashed_string( "Reused" ) )->addComponent<SceneComponent>();
    SW_EXPECT_EQUAL( targetSlot, pReused->getTransformSlot() ); // 놓인 칸을 다시 받았다
    manager.update( GameSeconds{ TickModeFixture::kDeltaTime } );
    SW_EXPECT_EQUAL( 0.0f, pReused->getLocalPosition()._x );
    SW_EXPECT_EQUAL( pOwnWriter->_elapsed, pOwnRoot->getLocalPosition()._x );
}

/**
 * @brief [TickModesTest] 등록한 타입은 자기 일괄 함수로, Main 모드 타입(과 등록 없는 파생)은 게임 스레드에서 돈다 — 상태는 기준 길과 같다
 */
SW_TEST_CASE( TickModesTest, DeclaredModesRunWhereDeclared )
{
    TickBatchRegistrySubsystem        tickBatchRegistry;
    TickBatchRegistrySubsystem::Entry moverEntry{ &TickModeMoverTestComponent::StaticType, &TickBatchOf<TickModeMoverTestComponent>::tickRange,
                                                  TickMode::Batch };
    TickBatchRegistrySubsystem::Entry mainEntry{ &TickModeMainTestComponent::StaticType, nullptr, TickMode::Main };
    const Subscription                moverBinding = tickBatchRegistry.subscribeEntry( moverEntry ); // 함수 끝(씬이 사라진 뒤)에 등록을 지운다
    const Subscription                mainBinding  = tickBatchRegistry.subscribeEntry( mainEntry );
    SW_REQUIRE_TRUE( moverBinding.isActive() );
    SW_REQUIRE_TRUE( mainBinding.isActive() );

    SceneEngineSubsystems services = SceneEngineSubsystems::makeFromBoundEngine();
    services._pTickBatchRegistry   = &tickBatchRegistry;
    {
        TickModeFixture                   batched{ services, true };
        TickModeMainTestComponent*        pMain    = batched._manager.createGameObject( hashed_string( "Main" ) )->addComponent<TickModeMainTestComponent>();
        TickModeMainDerivedTestComponent* pDerived = batched._manager.createGameObject( hashed_string( "Derived" ) )->addComponent<TickModeMainDerivedTestComponent>();
        batched.run( 6 );

        const TickRegistry& registry = batched._manager.getTickRegistry();
        const uint32        group    = static_cast<uint32>( TickGroup::DuringPhysics );
        SW_EXPECT_EQUAL( size_t{ 2 }, registry.getMainEntries( group ).size() );
        SW_EXPECT_TRUE( pMain->_tickCount > 0 && pMain->_tickThread == ThreadUtil::getCurrentThreadID() );
        SW_EXPECT_TRUE( pDerived->_tickCount > 0 && pDerived->_tickThread == ThreadUtil::getCurrentThreadID() );

        // 무버의 주 틱 · 서브틱 목록은 등록한 함수를 든다(가상 호출 함수가 아니다).
        bool bTypedList = false;
        for ( const TickRegistry::Wave& wave : registry.getWaves( group ) )
        {
            for ( const TickBatchList& batchList : wave._listBatch )
            {
                bTypedList = bTypedList || batchList._pFunction == &TickBatchOf<TickModeMoverTestComponent>::tickRange;
            }
        }
        SW_EXPECT_TRUE( bTypedList );

        TickModeFixture reference{ SceneEngineSubsystems::makeFromBoundEngine(), false };
        (void)reference._manager.createGameObject( hashed_string( "Main" ) )->addComponent<TickModeMainTestComponent>();
        (void)reference._manager.createGameObject( hashed_string( "Derived" ) )->addComponent<TickModeMainDerivedTestComponent>();
        reference.run( 6 );
        SW_EXPECT_EQUAL( reference.computeHash(), batched.computeHash() );
    }
}

/**
 * @brief [TickModesTest] Main 모드 칸은 넣고 뺀 이력과 무관하게 오브젝트 id 순이다 — 앞쪽을 파괴하고 새로 만들고 껐다 켜도 같다
 */
SW_TEST_CASE( TickModesTest, MainEntriesStayInObjectIDOrder )
{
    TickBatchRegistrySubsystem        tickBatchRegistry;
    TickBatchRegistrySubsystem::Entry mainEntry{ &TickModeMainTestComponent::StaticType, nullptr, TickMode::Main };
    const Subscription                mainBinding = tickBatchRegistry.subscribeEntry( mainEntry ); // 등록하지 않은 형식은 Batch 모드라 Main 칸에 들지 않는다
    SW_REQUIRE_TRUE( mainBinding.isActive() );
    SceneEngineSubsystems services = SceneEngineSubsystems::makeFromBoundEngine();
    services._pTickBatchRegistry   = &tickBatchRegistry;

    GameObjectManager   manager{ services };
    vector<GameObject*> listObject;
    for ( uint32 index = 0; index < 6; ++index )
    {
        listObject.push_back( manager.createGameObject( hashed_string( "Main" ) ) );
        (void)listObject.back()->addComponent<TickModeMainTestComponent>();
    }
    manager.beginPlay();
    const GameSeconds deltaTime{ TickModeFixture::kDeltaTime };
    manager.update( deltaTime );

    manager.destroyGameObject( listObject[0] ); // 끝 칸이 앞자리로 옮겨진다
    listObject[2]->setActive( false );
    (void)manager.createGameObject( hashed_string( "Late" ) )->addComponent<TickModeMainTestComponent>();
    manager.update( deltaTime );
    listObject[2]->setActive( true ); // 뺐다가 다시 넣는다
    manager.update( deltaTime );

    const vector<TickObjectEntry>& listEntry = manager.getTickRegistry().getMainEntries( static_cast<uint32>( TickGroup::DuringPhysics ) );
    SW_REQUIRE_EQUAL( size_t{ 6 }, listEntry.size() );
    for ( size_t index = 1; index < listEntry.size(); ++index )
    {
        SW_EXPECT_TRUE( listEntry[index - 1]._pObject->getObjectID() < listEntry[index]._pObject->getObjectID() );
    }

    // 정렬 뒤에도 오브젝트가 든 위치가 맞아야 뺄 수 있다.
    manager.destroyGameObject( listObject[3] );
    manager.update( deltaTime );
    SW_EXPECT_EQUAL( size_t{ 5 }, listEntry.size() );
}

/**
 * @brief [TickModesTest] 미룬 일은 (디스패치 순번, 쓴 오브젝트, 넣은 순서) 순으로 돈다 — 틱 밖의 일이 맨 앞, 같은 디스패치 안은 쓴 오브젝트 id 순(워커 순이 아니다)
 */
// 모드를 적지 않은 컴포넌트의 일괄 등록은 틱 함수를 직접 선언한 형식만이다 — 판정은 생성기의 메서드 이름 · 인자 수가 아니라 컴파일(`ReflectAccess<TickAccessTag>::hasDeclaredTick`).
// 물려받은 형식(팔로워 파생 · Main 파생)은 등록하지 않아 가까운 등록 조상의 모드로 가상 호출한다(Main 기반의 파생이 Batch 로 새지 않게).
static_assert( ReflectAccess<TickAccessTag>::hasDeclaredTick<TickModeMoverTestComponent>() );
static_assert( ReflectAccess<TickAccessTag>::hasDeclaredTick<TickModeFollowerTestComponent>() );
static_assert( ReflectAccess<TickAccessTag>::hasDeclaredTick<TickModeFollowerAltTestComponent>() == false );
static_assert( ReflectAccess<TickAccessTag>::hasDeclaredTick<TickModeMainDerivedTestComponent>() == false );
static_assert( ReflectAccess<TickAccessTag>::hasDeclaredTick<LifetimeSpawnOnDestroyTestComponent>() == false );
// 재정의 트레이트도 친구 통로로 본다 — protected 재정의가 하드 오류가 아니라 "재정의함" 이다.
static_assert( HasOnTickOverride_v<TickModeProtectedTickTestComponent> );
static_assert( ReflectAccess<TickAccessTag>::hasDeclaredTick<TickModeProtectedTickTestComponent>() );
static_assert( HasOnTickOverride_v<TickModeMoverTestComponent> && HasOnTickOverride_v<LifetimeSpawnOnDestroyTestComponent> == false );

/**
 * @brief [TickModesTest] 주 틱의 그룹은 형식이 정한다 — 붙이는 순간(플레이 시작 전)에 이미 그 그룹이고, 선언하지 않은 파생은 기반의 것을, 아무도 선언하지 않으면 기본을 쓴다
 */
SW_TEST_CASE( TickModesTest, TickGroupComesFromTheType )
{
    const SceneEngineSubsystems services = SceneEngineSubsystems::makeFromBoundEngine();
    GameObjectManager           manager{ services };
    GameObject*                 pObject = manager.createGameObject( hashed_string( "Grouped" ) );
    SW_REQUIRE_TRUE( pObject != nullptr );
    const Component* pDeclared  = pObject->addComponent<TickModeProtectedTickTestComponent>();
    const Component* pInherited = pObject->addComponent<TickModeInheritedGroupTestComponent>();
    const Component* pDefault   = pObject->addComponent<TickModeMainTestComponent>();
    SW_REQUIRE_TRUE( pDeclared != nullptr && pInherited != nullptr && pDefault != nullptr );
    SW_EXPECT_TRUE( pDeclared->getTickGroup() == TickGroup::PostPhysics );
    SW_EXPECT_TRUE( pInherited->getTickGroup() == TickGroup::PostPhysics );
    SW_EXPECT_TRUE( pDefault->getTickGroup() == TickGroup::DuringPhysics );
}

/**
 * @brief [TickModesTest] 모드 없는 등록 줄(`TickBatchOf::makeDeclaredTickEntry`)은 직접 선언한 형식만 Batch 줄로 오르고, 물려받은 형식의 줄은 레지스트리가 받지 않는다
 */
SW_TEST_CASE( TickModesTest, DeclaredTickEntryRegistersOnlyDeclaringType )
{
    TickBatchRegistrySubsystem        registry;
    TickBatchRegistrySubsystem::Entry declared = TickBatchOf<TickModeMoverTestComponent>::makeDeclaredTickEntry();
    SW_EXPECT_TRUE( declared._pStaticType == &TickModeMoverTestComponent::StaticType );
    SW_EXPECT_TRUE( ( declared._pFunction == &TickBatchOf<TickModeMoverTestComponent>::tickRange ) );
    SW_EXPECT_TRUE( declared._mode == TickMode::Batch );
    Subscription declaredBinding = registry.subscribeEntry( declared );
    SW_EXPECT_TRUE( declaredBinding.isActive() );
    const uint32 generationAfterAdd = registry.getGeneration();

    TickBatchRegistrySubsystem::Entry inherited = TickBatchOf<TickModeMainDerivedTestComponent>::makeDeclaredTickEntry();
    SW_EXPECT_TRUE( inherited._bInheritsTick );
    SW_EXPECT_FALSE( registry.subscribeEntry( inherited ).isActive() );
    SW_EXPECT_FALSE( registry.subscribeEntry( declared ).isActive() ); // 이미 오른 줄은 먼저 받은 구독이 쥔다
    SW_EXPECT_EQUAL( 1u, TickBatchRegistryTestAccess::getRegisteredCount( registry ) );
    SW_EXPECT_EQUAL( generationAfterAdd, registry.getGeneration() );

    // 모드를 적은 형식의 줄은 틱 선언을 묻지 않고 그 모드로 오른다.
    TickBatchRegistrySubsystem::Entry main        = TickBatchOf<TickModeMainDerivedTestComponent>::makeTickEntry( TickMode::Main );
    const Subscription                mainBinding = registry.subscribeEntry( main );
    SW_EXPECT_TRUE( mainBinding.isActive() );
    SW_EXPECT_TRUE( registry.findDispatch( TickModeMainDerivedTestComponent::StaticType() )._mode == TickMode::Main );
    SW_EXPECT_EQUAL( 2u, TickBatchRegistryTestAccess::getRegisteredCount( registry ) );
    const uint32 generationAfterMain = registry.getGeneration();

    // 구독을 풀면 그 줄이 빠지고 세대가 오른다(일괄 목록이 다시 지어진다).
    declaredBinding.reset();
    SW_EXPECT_EQUAL( 1u, TickBatchRegistryTestAccess::getRegisteredCount( registry ) );
    SW_EXPECT_TRUE( registry.getGeneration() != generationAfterMain );
}

SW_TEST_CASE( TickModesTest, DeferredQueueMergesThreadBuffersByKey )
{
    GameObjectManager     manager;
    const GameObject*     pFirst  = manager.createGameObject( hashed_string( "First" ) );
    const GameObject*     pSecond = manager.createGameObject( hashed_string( "Second" ) );
    DeferredDelegateQueue queue;
    vector<uint32>        listRun;
    const auto            pushAs = [&queue, &listRun]( const GameObject* pWriter, uint32 dispatchOrdinal, uint32 tag )
    {
        TickThreadState&      threadState = StructuralChangeBuffer::getThreadState();
        const TickThreadState saved       = threadState;
        threadState._pTickWriter          = pWriter;
        threadState._dispatchOrdinal      = dispatchOrdinal;
        queue.push( SW_DELEGATE_LAMBDA( DeferredDelegateQueue::Callback, [&listRun, tag]()
        { listRun.push_back( tag ); } ) );
        threadState = saved;
    };
    pushAs( pSecond, 2, 4 );
    pushAs( pFirst, 2, 3 );
    pushAs( pSecond, 1, 2 );
    pushAs( nullptr, 0, 1 );
    pushAs( pSecond, 2, 5 );
    queue.flush();
    SW_EXPECT_TRUE( ( listRun == vector<uint32>{ 1, 2, 3, 4, 5 } ) );
    SW_EXPECT_TRUE( queue.isEmpty() );
}

/**
 * @brief [TickModesTest] 프로파일을 켠 큐는 콜백마다 구간을 연다 — 컴포넌트 콜백은 대상 형식 이름, 나머지는 콜백 종류. 켜지 않은 큐(구조 변경)는 열지 않는다
 * @details 틱 뒤 큐 한 구간만 있으면 어느 형식의 콜백이 한 프레임을 썼는지 알 수 없다.
 */
SW_TEST_CASE( TickModesTest, DeferredQueueProfilesCallbacksByTargetType )
{
    FrameProfilerSubsystem&    profiler = engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>();
    FrameProfilerEnableRequest request;
    request.set( profiler, true );
    GameObjectManager     manager;
    GameObject* const     pObject    = manager.createGameObject( hashed_string( "Target" ) );
    const SceneComponent* pComponent = pObject->addComponent<SceneComponent>();
    SW_REQUIRE_TRUE( pComponent != nullptr );
    string typeScopeName = "GT.Scene.tick.postTick.type.";
    typeScopeName += pComponent->getTypeName().c_str();

    DeferredDelegateQueue scopedQueue;
    scopedQueue.enableCallbackProfile();
    DeferredDelegateQueue plainQueue;
    uint32                runCount = 0;
    const auto            pushAll  = [&manager, &runCount, pObject, pComponent]( DeferredDelegateQueue& queue )
    {
        queue.push( manager, pComponent->getHandle(), SW_DELEGATE_LAMBDA( DeferredDelegateQueue::ComponentCallback, [&runCount]( Component& )
        { ++runCount; } ) );
        queue.push( manager, pObject->getObjectID(), SW_DELEGATE_LAMBDA( DeferredDelegateQueue::ObjectCallback, [&runCount]( GameObject& )
        { ++runCount; } ) );
        queue.push( manager, SW_DELEGATE_LAMBDA( DeferredDelegateQueue::SceneCallback, [&runCount]( GameObjectManager& )
        { ++runCount; } ) );
    };
    const auto countLastFrame = [&profiler]( const string& name )
    {
        uint64 calls = 0;
        for ( uint32 slot = 0; slot < profiler.getScopeCount(); ++slot )
        {
            const utf8* const pName = profiler.findScopeName( slot );
            if ( pName != nullptr && name == pName )
                calls += profiler.getLastFrameCount( slot );
        }
        return calls;
    };

    profiler.endFrame(); // 앞서 쌓인 것을 접어 비운다
    pushAll( plainQueue );
    plainQueue.flush();
    profiler.endFrame();
    SW_EXPECT_EQUAL( uint32{ 3 }, runCount );
    SW_EXPECT_EQUAL( uint64{ 0 }, countLastFrame( typeScopeName ) );

    pushAll( scopedQueue );
    scopedQueue.flush();
    profiler.endFrame();
    SW_EXPECT_EQUAL( uint32{ 6 }, runCount );
    SW_EXPECT_EQUAL( uint64{ 1 }, countLastFrame( typeScopeName ) );
    SW_EXPECT_EQUAL( uint64{ 1 }, countLastFrame( "GT.Scene.tick.postTick.object" ) );
    SW_EXPECT_EQUAL( uint64{ 1 }, countLastFrame( "GT.Scene.tick.postTick.scene" ) );
    request.set( profiler, false );
}

/**
 * @brief [TickModesTest] 병렬 시스템은 잡 컨텍스트로 돌고 씬을 바꾸는 일은 틱 뒤 큐로 간다 — 구조를 쓴다고 선언한 병렬 시스템은 붙지 않는다
 */
SW_TEST_CASE( TickModesTest, ParallelFrameSystemRunsThroughJobContext )
{
    SW_EXPECT_LOG( "FrameSystem.ParallelStructure" );
    SceneFrameSystemList refused;
    SW_EXPECT_FALSE( refused.add( hashed_string( "ParallelStructure" ), make_unique<ParallelTestSystem>( true ) ) );
    SW_EXPECT_TRUE( refused.isEmpty() );

    GameObjectManager manager;
    (void)GameObjectManagerTestAccess::attachFrameSystem( manager, hashed_string( "ParallelTest" ), make_unique<ParallelTestSystem>( false ) );
    (void)manager.createGameObject( hashed_string( "Anchor" ) );
    manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );
    const ParallelTestSystem* pSystem = static_cast<const ParallelTestSystem*>( GameObjectManagerTestAccess::findFrameSystem( manager, hashed_string( "ParallelTest" ) ) );
    SW_REQUIRE_TRUE( pSystem != nullptr );
    SW_EXPECT_EQUAL( uint32{ 1 }, pSystem->_runCount );
    SW_EXPECT_EQUAL( uint32{ 1 }, pSystem->_deferredCount ); // 같은 프레임의 `ApplyPrePhysics` 가 돌렸다
}

/**
 * @brief [TickModesTest] 한 파도의 병렬 프레임 시스템이 미룬 일은 어느 스레드가 먼저 넣었든 붙인 차례로 돈다
 */
SW_TEST_CASE( TickModesTest, ParallelFrameSystemsDeferInAttachOrder )
{
    ParallelOrderTestState testState;
    GameObjectManager      manager;
    for ( uint32 index = 0; index < ParallelOrderTestState::kItemCount; ++index )
    {
        utf8 key[constant::buffer::kMax32]{};
        formatstring( key, constant::buffer::kMax32, "ParallelOrder%#", index );
        (void)GameObjectManagerTestAccess::attachFrameSystem( manager, hashed_string( key ), make_unique<ParallelOrderTestSystem>( testState, index ) );
    }
    (void)manager.createGameObject( hashed_string( "Anchor" ) );
    manager.beginPlay();
    manager.update( GameSeconds{ TickModeFixture::kDeltaTime } );
    SW_EXPECT_TRUE( testState.isAscending( 0, ParallelOrderTestState::kItemCount ) );
}

/**
 * @brief [TickModesTest] 틱 본문의 병렬 for 가 미룬 일은 항목 번호 순이고, 그 앞뒤로 틱이 미룬 일 사이에 선다 — 남의 트랜스폼에 쓴 값도 번호가 큰 항목이 이긴다
 */
SW_TEST_CASE( TickModesTest, NestedParallelForInTickDefersInItemOrder )
{
    struct TickBody
    {
        ParallelOrderTestState _testState;
        GameObjectManager      _manager{ SceneEngineSubsystems::makeFromBoundEngine() };
        SceneComponent*        _pShared{ nullptr };
        const GameObject*      _pOwner{ nullptr };
        atomic<uint32>         _foreignBlockCount{ 0 }; ///< 부른 틱의 표지를 물려받지 못한 블록 수

        void deferItems( uint32 start, uint32 end )
        {
            if ( StructuralChangeBuffer::getTickingObject() != _pOwner )
                _foreignBlockCount.fetch_add( 1, std::memory_order_relaxed );
            for ( uint32 index = start; index < end; ++index )
            {
                _testState.waitForOtherThread( index );
                _manager.deferPostTick( _testState.makeRecord( index + 1 ) );
                _pShared->setLocalPosition( float3{ static_cast<float32>( index + 1 ), 0.0f, 0.0f } );
                _testState._pushedCount.fetch_add( 1, std::memory_order_relaxed );
            }
        }
    };
    TickBody body;
    body._pShared                        = body._manager.createGameObject( hashed_string( "Shared" ) )->addComponent<SceneComponent>();
    GameObject*                  pOwner  = body._manager.createGameObject( hashed_string( "Owner" ) );
    DeferredSetterTestComponent* pSetter = pOwner->addComponent<DeferredSetterTestComponent>();
    body._pOwner                         = pOwner;
    SW_REQUIRE_TRUE( body._pShared != nullptr && pSetter != nullptr );
    body._manager.beginPlay();
    pSetter->_onFirstTick = Delegate<void( Component& )>( [&body]( Component& /*self*/ )
    {
        body._manager.deferPostTick( body._testState.makeRecord( 0 ) );
        EngineThreadAccess::parallelFor( ParallelOrderTestState::kItemCount, ParallelSchedule::serialBelow( 2 ), SW_DELEGATE_METHOD( ParallelBlockDelegate, &TickBody::deferItems, &body ) );
        body._manager.deferPostTick( body._testState.makeRecord( ParallelOrderTestState::kItemCount + 1 ) );
    } );
    body._manager.update( GameSeconds{ TickModeFixture::kDeltaTime } );
    SW_EXPECT_TRUE( pSetter->_bRanFrozen == SW_TRUE );
    SW_EXPECT_TRUE( body._testState.isAscending( 0, ParallelOrderTestState::kItemCount + 2 ) );
    SW_EXPECT_EQUAL( 0u, body._foreignBlockCount.load( std::memory_order_relaxed ) );
    SW_EXPECT_EQUAL( static_cast<float32>( ParallelOrderTestState::kItemCount ), body._pShared->getLocalPosition()._x );
}

#if defined( SW_DO_CHECKS )
/**
 * @brief [TickModesTest] 겹친 병렬 for 의 안쪽 본문에서 일을 미루면 단언한다 — 순서 키가 블록 하나만 담는다. 바깥 본문은 허용한다
 */
SW_TEST_CASE( TickModesTest, DeferInsideDoublyNestedParallelForAsserts )
{
    SW_EXPECT_LOG( SW_ASSERT_LOG_ID );
    struct NestedBody
    {
        DeferredDelegateQueue  _queue;
        ParallelOrderTestState _testState;

        void pushItem( uint32 start, uint32 /*end*/ ) { _queue.push( _testState.makeRecord( start ) ); }
        void runOuter( uint32 start, uint32 end )
        {
            pushItem( start, end );
            TaskSubsystem::parallelFor( nullptr, 1, ParallelSchedule::serialBelow( 2 ), SW_DELEGATE_METHOD( ParallelBlockDelegate, &NestedBody::pushItem, this ) );
        }
    };
    NestedBody                body;
    test::ScopedAssertCapture assertCapture;
    StructuralChangeBuffer::runParallelWithTickState( nullptr, 1, ParallelSchedule::serialBelow( 2 ), SW_DELEGATE_METHOD( ParallelBlockDelegate, &NestedBody::runOuter, &body ) );
    if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 1u, assertCapture.getCount() );
    body._queue.clear();
}
#endif

/**
 * @brief [TickModesTest] `attachFrameSystem` 은 붙은 시스템을 돌려준다. 거절은 멈춤이라(`FatalFormat::reportFatalError`) 해제된 시스템의 참조가 나갈 길이 없다
 * @details 거절되는 길은 프로세스를 멈춰 단위 테스트로 부를 수 없다. 여기서는 돌려준 참조가 매니저가 든 것과 같은지만 본다(앞에 다른 시스템이 붙어 있어도).
 */
SW_TEST_CASE( TickModesTest, AttachFrameSystemReturnsTheAttachedSystem )
{
    GameObjectManager  manager;
    ISceneFrameSystem& first  = GameObjectManagerTestAccess::attachFrameSystem( manager, hashed_string( "AttachFirst" ), make_unique<ParallelTestSystem>( false ) );
    ISceneFrameSystem& second = GameObjectManagerTestAccess::attachFrameSystem( manager, hashed_string( "AttachSecond" ), make_unique<ParallelTestSystem>( false ) );
    SW_EXPECT_TRUE( &first == GameObjectManagerTestAccess::findFrameSystem( manager, hashed_string( "AttachFirst" ) ) );
    SW_EXPECT_TRUE( &second == GameObjectManagerTestAccess::findFrameSystem( manager, hashed_string( "AttachSecond" ) ) );
}

/**
 * @brief [TickModesTest] 프레임 사이에 시스템을 떼고 붙이면 다음 프레임의 파도 계획이 바뀐 목록을 따른다
 * @details 계획은 목록이 바뀐 뒤 첫 실행에서만 다시 만든다(`SceneFrameSystemList::run`). 다시 만들지 않으면 뗀 뒤에는 옛 칸 번호로 목록 밖을 읽고, 붙인 뒤에는 새 시스템이 돌지 않는다.
 */
SW_TEST_CASE( TickModesTest, FrameSystemPlanFollowsAttachAndRemoveBetweenFrames )
{
    GameObjectManager manager;
    (void)GameObjectManagerTestAccess::attachFrameSystem( manager, hashed_string( "TestFirst" ), make_unique<ParallelTestSystem>( false ) );
    (void)GameObjectManagerTestAccess::attachFrameSystem( manager, hashed_string( "TestSecond" ), make_unique<ParallelTestSystem>( false ) );
    (void)manager.createGameObject( hashed_string( "Anchor" ) );
    manager.beginPlay();
    const GameSeconds         deltaTime{ 1.0f / 60.0f };
    const ParallelTestSystem* pSecond = static_cast<const ParallelTestSystem*>( GameObjectManagerTestAccess::findFrameSystem( manager, hashed_string( "TestSecond" ) ) );
    SW_REQUIRE_TRUE( pSecond != nullptr );
    manager.update( deltaTime );
    SW_EXPECT_EQUAL( uint32{ 1 }, pSecond->_runCount );

    GameObjectManagerTestAccess::removeFrameSystem( manager, hashed_string( "TestFirst" ) );
    manager.update( deltaTime );
    SW_EXPECT_EQUAL( uint32{ 2 }, pSecond->_runCount );

    (void)GameObjectManagerTestAccess::attachFrameSystem( manager, hashed_string( "TestThird" ), make_unique<ParallelTestSystem>( false ) );
    manager.update( deltaTime );
    const ParallelTestSystem* pThird = static_cast<const ParallelTestSystem*>( GameObjectManagerTestAccess::findFrameSystem( manager, hashed_string( "TestThird" ) ) );
    SW_REQUIRE_TRUE( pThird != nullptr );
    SW_EXPECT_EQUAL( uint32{ 3 }, pSecond->_runCount );
    SW_EXPECT_EQUAL( uint32{ 1 }, pThird->_runCount );
}

/**
 * @brief [TickModesTest] 게임 스레드 프레임 시스템은 콜백 동결 안에서 돈다. 그 안의 컴포넌트 제거는 삭제 대기로 남고, 프레임이 끝나면 동결이 풀린다
 */
SW_TEST_CASE( TickModesTest, MainFrameSystemDefersComponentRemoval )
{
    GameObjectManager              manager;
    unique_ptr<RemovingMainSystem> pSystem    = make_unique<RemovingMainSystem>();
    RemovingMainSystem*            pSystemRaw = pSystem.get();
    (void)GameObjectManagerTestAccess::attachFrameSystem( manager, hashed_string( "RemovingMain" ), std::move( pSystem ) );
    GameObject* pObject  = manager.createGameObject( hashed_string( "Target" ) );
    pSystemRaw->_pTarget = pObject->addComponent<SceneComponent>();
    manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } );

    SW_EXPECT_TRUE( pSystemRaw->_bDeferredDuringRun );
    SW_EXPECT_TRUE( pSystemRaw->_bRemoved );
    SW_EXPECT_TRUE( pSystemRaw->_bPendingAfterRemove );
    SW_EXPECT_FALSE( manager.isComponentDestroyDeferred() );
    manager.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
    SW_EXPECT_TRUE( pObject->getComponent<SceneComponent>() == nullptr );
}

/**
 * @brief [TickModesTest] 선행 조건 스테이지는 같은 (타입, 서브틱) 이웃을 한 일괄 목록으로 묶고 옛 순서(순서 키, 오브젝트 id, 기준 길)와 같은 상태를 낸다.
 *        전체 재구축 뒤에도, 플레이 중 스폰한 팔로워를 증분으로 끼운 뒤(`flushStageEdits`)에도 같은 규칙이다
 */
SW_TEST_CASE( TickModesTest, StageNeighborBatchesMatchOldOrder )
{
    const SceneEngineSubsystems services = SceneEngineSubsystems::makeFromBoundEngine();
    TickModeFixture             batched{ services, true };
    TickModeFixture             reference{ services, false };
    batched.run( 4 );
    reference.run( 4 );
    SW_EXPECT_EQUAL( reference.computeHash(), batched.computeHash() );

    // 팔로워 두 타입이 오브젝트 id 순으로 번갈아 든다 — 새 자리 키는 두 목록, 옛 순서는 번갈아 끊긴다.
    const uint32     group           = static_cast<uint32>( TickGroup::DuringPhysics );
    const TickStage* pBatchedStage   = findFirstStage( batched._manager.getTickRegistry(), group );
    const TickStage* pReferenceStage = findFirstStage( reference._manager.getTickRegistry(), group );
    SW_REQUIRE_TRUE( pBatchedStage != nullptr && pReferenceStage != nullptr );
    SW_EXPECT_EQUAL( pReferenceStage->_listItem.size(), pBatchedStage->_listItem.size() );
    SW_EXPECT_EQUAL( size_t{ 2 }, pBatchedStage->_listBatch.size() );
    SW_EXPECT_TRUE( pReferenceStage->_listBatch.size() > 2 );

    // 플레이 중 스폰한 팔로워는 말단이라 스테이지를 다시 짓지 않고 끼운다 — 끼운 자리도 같은 규칙이라 목록이 늘지 않는다.
    for ( const uint32 leaderIndex : { 1u, 2u, 3u, 4u } )
    {
        batched.addFollower( leaderIndex, leaderIndex % 2 == 0 );
        reference.addFollower( leaderIndex, leaderIndex % 2 == 0 );
    }
    batched.run( 4 );
    reference.run( 4 );
    SW_EXPECT_EQUAL( reference.computeHash(), batched.computeHash() );
    pBatchedStage = findFirstStage( batched._manager.getTickRegistry(), group );
    SW_REQUIRE_TRUE( pBatchedStage != nullptr );
    SW_EXPECT_EQUAL( batched._listFollower.size(), pBatchedStage->_listItem.size() );
    SW_EXPECT_EQUAL( size_t{ 2 }, pBatchedStage->_listBatch.size() );
}

/**
 * @brief [TickModesTest] 한 오브젝트의 같은 순서 키 선행 조건 항목 둘은 타입과 무관하게 컴포넌트 순서대로 앞 · 뒤 스테이지에 든다 — 증분 끼움과 전체 재구축이 같다
 * @details 두 타입의 등록 번호 순서는 정해져 있지 않으므로 붙이는 순서를 둘 다 본다. 타입 순으로 칸을 고르면 둘 중 하나가 뒤집힌다.
 */
SW_TEST_CASE( TickModesTest, StageSlotsFollowComponentOrder )
{
    const SceneEngineSubsystems services = SceneEngineSubsystems::makeFromBoundEngine();

    const auto findStageIndex = []( const TickRegistry& registry, const Component* pComponent )
    {
        const vector<TickStage>& listStage = registry.getStages();
        for ( size_t index = 0; index < listStage.size(); ++index )
        {
            for ( const TickStageItem& entry : listStage[index]._listItem )
            {
                if ( entry._item._pComponent == pComponent )
                    return index;
            }
        }
        return listStage.size();
    };

    for ( const bool bAltFirst : { false, true } )
    {
        // 리더는 틱 중에 소속을 바꾸지 않는 것을 쓴다 — 가리켜진 오브젝트가 바뀌면 끼우지 않고 다시 짓는다.
        GameObjectManager                manager{ services };
        const TickModeMainTestComponent* pLeader = manager.createGameObject( hashed_string( "Leader" ) )->addComponent<TickModeMainTestComponent>();
        manager.beginPlay();
        manager.update( GameSeconds{ TickModeFixture::kDeltaTime } );

        GameObject*                    pObject = manager.createGameObject( hashed_string( "Pair" ) );
        TickModeFollowerTestComponent* pFirst  = bAltFirst ? pObject->addComponent<TickModeFollowerAltTestComponent>() : pObject->addComponent<TickModeFollowerTestComponent>();
        TickModeFollowerTestComponent* pSecond = bAltFirst ? pObject->addComponent<TickModeFollowerTestComponent>() : pObject->addComponent<TickModeFollowerAltTestComponent>();
        manager.update( GameSeconds{ TickModeFixture::kDeltaTime } ); // beginPlay 가 서브틱을 등록한다

        // 선행 조건을 걸면 말단 오브젝트의 항목만 끼운다 — 증분
        for ( TickModeFollowerTestComponent* pFollower : { pFirst, pSecond } )
        {
            SW_REQUIRE_TRUE( ComponentTestAccess::addTickPrerequisite( *pFollower, pFollower->_followSubTickID, ComponentTestAccess::getTickHandle( *pLeader ), TickPrerequisiteType::OrderOnly ) );
        }
        manager.update( GameSeconds{ TickModeFixture::kDeltaTime } );
        const TickRegistry& registry = manager.getTickRegistry();
        SW_EXPECT_TRUE( findStageIndex( registry, pSecond ) < registry.getStages().size() );
        SW_EXPECT_TRUE( findStageIndex( registry, pFirst ) < findStageIndex( registry, pSecond ) );

        // 일괄 경로를 껐다 켜면 처음부터 다시 짓는다 — 전체 재구축
        TickRegistryTestAccess::setBatchPathEnabled( manager.getTickRegistry(), false );
        TickRegistryTestAccess::setBatchPathEnabled( manager.getTickRegistry(), true );
        manager.update( GameSeconds{ TickModeFixture::kDeltaTime } );
        SW_EXPECT_TRUE( findStageIndex( registry, pSecond ) < registry.getStages().size() );
        SW_EXPECT_TRUE( findStageIndex( registry, pFirst ) < findStageIndex( registry, pSecond ) );
    }
}

/**
 * @brief [TickModesTest] 순서만 선행 조건은 같은 레벨 스테이지의 태스크 간선(`runAfter`)이 되고 쓰기를 보는 선행 조건만 레벨 장벽 · 적용을 넘는다 —
 *        순서는 사슬 그대로이고 일괄 길과 기준 길이 같은 값을 낸다
 */
SW_TEST_CASE( TickModesTest, OrderOnlyPrerequisitesBecomeTaskEdges )
{
    const SceneEngineSubsystems services = SceneEngineSubsystems::makeFromBoundEngine();
    TickChainFixture            batched{ services, true };
    TickChainFixture            reference{ services, false };
    batched.run( 6 );
    reference.run( 6 );
    batched.expectChainValues();
    reference.expectChainValues();
    for ( uint32 index = 0; index < TickChainFixture::kLinkCount; ++index )
    {
        SW_EXPECT_EQUAL( reference._listLink[index]->_value, batched._listLink[index]->_value );
    }
    SW_EXPECT_EQUAL( reference._pSecond->_value, batched._pSecond->_value );

    // 스테이지 모양: 레벨 0 = {1, 2, 3}(간선 둘) + {2b}(같은 오브젝트라 다음 칸, 간선 없음), 레벨 1 = {4..7}(간선 셋, 돌기 전에 적용).
    const uint32      group = static_cast<uint32>( TickGroup::DuringPhysics );
    vector<TickStage> listStage; // 복사본 — 아래에서 종류를 바꾸면 레지스트리가 다시 짓는다
    for ( const TickStage& stage : batched._manager.getTickRegistry().getStages() )
    {
        if ( stage._group == group && stage._listItem.empty() == false )
            listStage.push_back( stage );
    }
    SW_REQUIRE_EQUAL( size_t{ 3 }, listStage.size() );
    SW_EXPECT_EQUAL( uint32{ 0 }, listStage[0]._level );
    SW_EXPECT_EQUAL( size_t{ 3 }, listStage[0]._listItem.size() );
    SW_EXPECT_EQUAL( size_t{ 2 }, listStage[0]._listEdge.size() );
    SW_EXPECT_EQUAL( size_t{ 3 }, listStage[0]._listBatch.size() ); // 간선 있는 스테이지는 항목마다 목록 하나
    SW_EXPECT_EQUAL( uint32{ 0 }, listStage[1]._level );
    SW_EXPECT_EQUAL( size_t{ 1 }, listStage[1]._listItem.size() );
    SW_EXPECT_TRUE( listStage[1]._listEdge.empty() );
    SW_EXPECT_EQUAL( uint32{ 1 }, listStage[2]._level );
    SW_EXPECT_EQUAL( size_t{ 4 }, listStage[2]._listItem.size() );
    SW_EXPECT_EQUAL( size_t{ 3 }, listStage[2]._listEdge.size() );
    SW_EXPECT_TRUE( listStage[0]._bApplyBefore == SW_FALSE ); // 순서만 — 머리의 쓰기를 기다리지 않는다
    SW_EXPECT_TRUE( listStage[2]._bApplyBefore == SW_TRUE );  // 쓰기를 보는 간선이 넘는 레벨

    // 종류를 바꾸면 스테이지가 다시 갈린다 — 모두 쓰기를 보면 고리마다 레벨 하나(간선 없는 스테이지, 2b 는 4 와 같은 레벨).
    for ( uint32 index = 1; index < TickChainFixture::kLinkCount; ++index )
    {
        SW_REQUIRE_TRUE( ComponentTestAccess::addTickPrerequisite( *batched._listLink[index], TickModeChainTestComponent::kChainSubTick, batched._listLink[index - 1]->_chainHandle,
                                                                   TickPrerequisiteType::ReadsWrites ) );
    }
    SW_REQUIRE_TRUE( ComponentTestAccess::addTickPrerequisite( *batched._pSecond, TickModeChainTestComponent::kChainSubTick, batched._listLink[3]->_chainHandle, TickPrerequisiteType::ReadsWrites ) );
    batched.run( 2 );
    batched.expectChainValues();
    uint32 maxLevel = 0;
    for ( const TickStage& stage : batched._manager.getTickRegistry().getStages() )
    {
        if ( stage._group != group || stage._listItem.empty() )
            continue;
        SW_EXPECT_TRUE( stage._listEdge.empty() );
        maxLevel = stage._level > maxLevel ? stage._level : maxLevel;
    }
    SW_EXPECT_EQUAL( TickChainFixture::kLinkCount - 2, maxLevel ); // 고리 1..7 이 레벨 0..6
}

/**
 * @brief [TickModesTest] 주 틱 선행 조건(`addTickPrerequisite`)도 서브틱과 같은 스테이지 규칙을 탄다 — 순서만은 같은 레벨의 태스크 간선, 쓰기를 보면 다음 레벨과
 *        적용 먼저. 순서는 사슬 그대로이고 일괄 길과 기준 길이 같은 값을 낸다
 */
SW_TEST_CASE( TickModesTest, MainTickPrerequisitesOrderTheMainTick )
{
    const SceneEngineSubsystems services = SceneEngineSubsystems::makeFromBoundEngine();
    MainTickChainFixture        batched{ services, true };
    MainTickChainFixture        reference{ services, false };
    batched.run( 6 );
    reference.run( 6 );
    batched.expectChainValues();
    reference.expectChainValues();
    for ( uint32 index = 0; index < MainTickChainFixture::kLinkCount; ++index )
    {
        SW_EXPECT_EQUAL( reference._listLink[index]->_value, batched._listLink[index]->_value );
    }

    const TickRegistry& registry = batched._manager.getTickRegistry();
    SW_EXPECT_TRUE( findMainTickStage( registry, batched._listLink[0] ) == nullptr ); // 선행 조건이 없는 머리는 기본 경로(파도)에서 돈다
    const TickStage* pFirst = findMainTickStage( registry, batched._listLink[1] );
    SW_REQUIRE_TRUE( pFirst != nullptr );
    SW_EXPECT_EQUAL( uint32{ 0 }, pFirst->_level );
    const TickStage* pSecond = findMainTickStage( registry, batched._listLink[2] );
    SW_REQUIRE_TRUE( pSecond != nullptr );
    SW_EXPECT_TRUE( pSecond == findMainTickStage( registry, batched._listLink[3] ) ); // 순서만 간선은 같은 스테이지 안의 태스크 간선
    SW_EXPECT_EQUAL( uint32{ 1 }, pSecond->_level );
    SW_EXPECT_EQUAL( size_t{ 1 }, pSecond->_listEdge.size() );
    SW_EXPECT_TRUE( pSecond->_bApplyBefore == SW_TRUE ); // 쓰기를 보는 간선이 넘는 레벨
}

/**
 * @brief [TickModesTest] 주 틱 선행 조건이 뒤 그룹이면 주 틱이 그 그룹으로 올라가 돈다(언리얼 `ActualStartTickGroup`). 풀면 제 그룹의 기본 경로로 돌아간다.
 *        자기 자신은 걸 수 없고, 주 틱 칸(id 0)은 서브틱 해제로 지워지지 않는다
 */
SW_TEST_CASE( TickModesTest, MainTickPrerequisiteRaisesGroupAndIsRemoved )
{
    const SceneEngineSubsystems     services = SceneEngineSubsystems::makeFromBoundEngine();
    MainTickLeaderFixture           fixture{ services, TickPrerequisiteType::OrderOnly };
    TickModeMainChainTestComponent* pFollower = fixture._pFollower;
    SW_EXPECT_FALSE( ComponentTestAccess::addTickPrerequisite( *pFollower, Component::kMainTickID, ComponentTestAccess::getTickHandle( *pFollower ), TickPrerequisiteType::OrderOnly ) );
    SW_EXPECT_FALSE( ComponentTestAccess::unregisterSubTick( *pFollower, 0 ) );
    const vector<SubTickPrerequisite>* pListPrerequisite = pFollower->getSubTicks().findPrerequisites( Component::kMainTickID );
    SW_REQUIRE_TRUE( pListPrerequisite != nullptr );
    SW_EXPECT_EQUAL( size_t{ 1 }, pListPrerequisite->size() );

    fixture._manager.update( GameSeconds{ kMainChainDeltaTime } );
    const TickRegistry& registry = fixture._manager.getTickRegistry();
    const TickStage*    pStage   = findMainTickStage( registry, pFollower );
    SW_REQUIRE_TRUE( pStage != nullptr );
    SW_EXPECT_EQUAL( static_cast<uint32>( TickGroup::PostPhysics ), static_cast<uint32>( pStage->_group ) );
    SW_EXPECT_EQUAL( uint32{ 1 }, pFollower->_frame );
    SW_EXPECT_EQUAL( uint32{ 1 }, fixture._pLeader->_tickCount );

    SW_EXPECT_TRUE( ComponentTestAccess::removeTickPrerequisite( *pFollower, Component::kMainTickID, ComponentTestAccess::getTickHandle( *fixture._pLeader ) ) );
    SW_EXPECT_FALSE( ComponentTestAccess::removeTickPrerequisite( *pFollower, Component::kMainTickID, ComponentTestAccess::getTickHandle( *fixture._pLeader ) ) ); // 이미 빠졌다
    fixture._manager.update( GameSeconds{ kMainChainDeltaTime } );
    SW_EXPECT_TRUE( findMainTickStage( registry, pFollower ) == nullptr );
    SW_EXPECT_FALSE( TickRegistryTestAccess::hasPrerequisites( registry ) );
    SW_EXPECT_EQUAL( uint32{ 2 }, pFollower->_frame ); // 기본 경로로 돌아가 계속 돈다
}

/**
 * @brief [TickModesTest] 주 틱 선행 조건의 대상 오브젝트가 사라지면 스테이지를 다시 짓고, 기다리던 주 틱은 제 그룹으로 돌아가 계속 돈다
 */
SW_TEST_CASE( TickModesTest, MainTickPrerequisiteOnDestroyedTargetKeepsTicking )
{
    const SceneEngineSubsystems services = SceneEngineSubsystems::makeFromBoundEngine();
    MainTickLeaderFixture       fixture{ services, TickPrerequisiteType::ReadsWrites };
    fixture._manager.update( GameSeconds{ kMainChainDeltaTime } );
    const TickRegistry& registry = fixture._manager.getTickRegistry();
    const TickStage*    pStage   = findMainTickStage( registry, fixture._pFollower );
    SW_REQUIRE_TRUE( pStage != nullptr );
    SW_EXPECT_EQUAL( static_cast<uint32>( TickGroup::PostPhysics ), static_cast<uint32>( pStage->_group ) );

    fixture._manager.destroyGameObject( &fixture._pLeader->getOwner() );
    fixture._pLeader = nullptr;
    fixture._manager.processDeferredDestruction( ObjectDestructionTestAccess::getKey() );
    fixture._manager.update( GameSeconds{ kMainChainDeltaTime } );
    fixture._manager.update( GameSeconds{ kMainChainDeltaTime } );
    pStage = findMainTickStage( registry, fixture._pFollower );
    SW_REQUIRE_TRUE( pStage != nullptr ); // 선행 목록은 그대로라 스테이지에 남는다 — 찾지 못한 대상은 순서를 만들지 않는다
    SW_EXPECT_EQUAL( static_cast<uint32>( TickGroup::DuringPhysics ), static_cast<uint32>( pStage->_group ) );
    SW_EXPECT_EQUAL( uint32{ 3 }, fixture._pFollower->_frame );
}

/**
 * @brief [TickModesTest] 틱 중에 건 주 틱 선행 조건은 접수(true)만 하고 틱 뒤로 미룬다 — 그 틱 안에서는 목록이 그대로이고, 다음 프레임부터 스테이지에서 돈다
 */
SW_TEST_CASE( TickModesTest, MainTickPrerequisiteAddedDuringTickIsDeferred )
{
    const SceneEngineSubsystems           services = SceneEngineSubsystems::makeFromBoundEngine();
    GameObjectManager                     manager{ services };
    const TickModeMainChainTestComponent* pLeader = manager.createGameObject( hashed_string( "Leader" ) )->addComponent<TickModeMainChainTestComponent>();
    DeferredSetterTestComponent*          pSetter = manager.createGameObject( hashed_string( "Probe" ) )->addComponent<DeferredSetterTestComponent>();
    SW_REQUIRE_TRUE( pLeader != nullptr && pSetter != nullptr );
    const SubTickHandle leaderHandle    = ComponentTestAccess::getTickHandle( *pLeader );
    bool                bAccepted       = false;
    bool                bListDuringTick = true;
    pSetter->_onFirstTick               = Delegate<void( Component& )>( [&]( Component& self )
    {
        bAccepted       = ComponentTestAccess::addTickPrerequisite( self, Component::kMainTickID, leaderHandle, TickPrerequisiteType::OrderOnly );
        bListDuringTick = self.getSubTicks().findPrerequisites( Component::kMainTickID ) != nullptr;
    } );
    manager.beginPlay();
    manager.update( GameSeconds{ kMainChainDeltaTime } );
    SW_EXPECT_TRUE( pSetter->_bRanFrozen == SW_TRUE );
    SW_EXPECT_TRUE( bAccepted );
    SW_EXPECT_FALSE( bListDuringTick ); // 틱 중에는 목록이 얼어 있다
    const vector<SubTickPrerequisite>* pListPrerequisite = pSetter->getSubTicks().findPrerequisites( Component::kMainTickID );
    SW_REQUIRE_TRUE( pListPrerequisite != nullptr );
    SW_EXPECT_EQUAL( size_t{ 1 }, pListPrerequisite->size() );

    manager.update( GameSeconds{ kMainChainDeltaTime } );
    SW_EXPECT_TRUE( findMainTickStage( manager.getTickRegistry(), pSetter ) != nullptr );
}

/**
 * @brief [TickModesTest] 게임 스레드 서브틱(`SubTickThread::GameThread`)은 틱 뒤 큐에서 돈다 — 게임 스레드에서, 구조가 풀린 채, 오브젝트 id 순으로.
 *        같은 표적을 노린 여럿 가운데 먼저 온(id 가 가장 작은) 하나만 지운다. 일괄 길(파도)과 기준 길(칸)이 같은 차례다
 */
SW_TEST_CASE( TickModesTest, GameThreadSubTickConsumesOnceInObjectOrder )
{
    static constexpr uint32     kConsumerCount = 24; // 병렬 분배 임계값(16)을 넘겨 워커로 나뉜다
    const SceneEngineSubsystems services       = SceneEngineSubsystems::makeFromBoundEngine();
    for ( const bool bBatchPath : { true, false } )
    {
        GameObjectManager manager{ services };
        TickRegistryTestAccess::setBatchPathEnabled( manager.getTickRegistry(), bBatchPath );
        const GameObjectHandle                       target = manager.createGameObject( hashed_string( "Target" ) )->getHandle();
        vector<uint64>                               listRunOrder;
        vector<TickGameThreadConsumerTestComponent*> listConsumer;
        for ( uint32 index = 0; index < kConsumerCount; ++index )
        {
            TickGameThreadConsumerTestComponent* pConsumer = manager.createGameObject( hashed_string( "Consumer" ) )->addComponent<TickGameThreadConsumerTestComponent>();
            pConsumer->_target                             = target;
            pConsumer->_pListRunOrder                         = &listRunOrder;
            listConsumer.push_back( pConsumer );
        }
        manager.beginPlay();
        manager.update( GameSeconds{ TickModeFixture::kDeltaTime } );

        SW_REQUIRE_EQUAL( size_t{ kConsumerCount }, listRunOrder.size() );
        uint32 consumedCount = 0;
        for ( uint32 index = 0; index < kConsumerCount; ++index )
        {
            const TickGameThreadConsumerTestComponent* pConsumer = listConsumer[index];
            SW_EXPECT_EQUAL( uint32{ 1 }, pConsumer->_runCount );
            SW_EXPECT_TRUE( pConsumer->_runThread == ThreadUtil::getCurrentThreadID() );
            SW_EXPECT_TRUE( pConsumer->_bRanFrozen == SW_FALSE );
            SW_EXPECT_EQUAL( pConsumer->getOwner().getObjectID(), listRunOrder[index] ); // 만든 순서가 id 순이다
            consumedCount += pConsumer->_consumedCount;
        }
        SW_EXPECT_EQUAL( uint32{ 1 }, consumedCount );
        SW_EXPECT_EQUAL( uint32{ 1 }, listConsumer[0]->_consumedCount );
        SW_EXPECT_TRUE( manager.resolveGameObject( target ) == nullptr );
    }
}

/**
 * @brief [TickModesTest] 틱 뒤 작업의 "보고 지운다" 는 넣은 순서(스레드가 돈 순서)와 무관하게 쓴 오브젝트 id 가 작은 쪽 하나만 지운다
 * @details 표지(`TickThreadState`)를 손으로 세워, 같은 디스패치의 두 틱이 서로 다른 순서로 일을 넣은 두 실행을 만든다. 두 실행 모두 같은 쪽이 지워야 한다.
 */
SW_TEST_CASE( TickModesTest, PostTickConsumeWinnerIgnoresPushOrder )
{
    for ( const bool bSecondPushesFirst : { false, true } )
    {
        GameObjectManager      manager;
        GameObject* const      pFirst  = manager.createGameObject( hashed_string( "First" ) );
        GameObject* const      pSecond = manager.createGameObject( hashed_string( "Second" ) );
        const GameObjectHandle target  = manager.createGameObject( hashed_string( "Target" ) )->getHandle();
        vector<uint64>         listWinner;
        const auto             consumeAs = [&listWinner, target]( GameObject* pWriter )
        {
            TickThreadState&      threadState = StructuralChangeBuffer::getThreadState();
            const TickThreadState saved       = threadState;
            threadState._pTickWriter          = pWriter;
            threadState._dispatchOrdinal      = 7;
            TickContext           context{ *pWriter, GameSeconds{ 0.0f } };
            vector<uint64>* const pListWinner = &listWinner;
            const uint64          writerID = pWriter->getObjectID();
            context.deferPostTickOnScene( Delegate<void( GameObjectManager& )>( [target, pListWinner, writerID]( GameObjectManager& scene )
            {
                GameObject* const pTarget = scene.resolveGameObject( target );
                if ( pTarget == nullptr || pTarget->isDestroyed() )
                    return;
                scene.destroyGameObject( pTarget );
                pListWinner->push_back( writerID );
            } ) );
            threadState = saved;
        };
        consumeAs( bSecondPushesFirst ? pSecond : pFirst );
        consumeAs( bSecondPushesFirst ? pFirst : pSecond );
        manager.beginPlay();
        manager.update( GameSeconds{ TickModeFixture::kDeltaTime } );
        SW_REQUIRE_EQUAL( size_t{ 1 }, listWinner.size() );
        SW_EXPECT_EQUAL( pFirst->getObjectID(), listWinner[0] );
        SW_EXPECT_TRUE( manager.resolveGameObject( target ) == nullptr );
    }
}

/**
 * @brief [TickModesTest] 병렬 틱 안의 파괴 요청(남의 것 · 제 것 · 컴포넌트)은 표시를 바로 세우지 않고 틱 뒤에 세운다. Main 모드 · 틱 뒤 큐 · 틱 밖은 바로 세운다
 * @details 삭제 표시는 서는 즉시 조회에서 빠지므로 병렬 틱이 세우면 남의 조회가 스레드 순서에 달린다(`StructuralChangeBuffer::isInParallelTick`).
 *          표지를 손으로 세운 호출, 실제 디스패치의 틱 본문, 병렬 프레임 시스템 셋을 본다.
 */
SW_TEST_CASE( TickModesTest, DestroyInParallelTickMarksAfterTheTick )
{
    GameObjectManager            manager{ SceneEngineSubsystems::makeFromBoundEngine() };
    GameObject*                  pTicking     = manager.createGameObject( hashed_string( "Ticking" ) );
    GameObject*                  pOther       = manager.createGameObject( hashed_string( "Other" ) );
    GameObject*                  pKeeper      = manager.createGameObject( hashed_string( "Keeper" ) );
    GameObject*                  pOffTick     = manager.createGameObject( hashed_string( "OffTick" ) );
    GameObject*                  pVictim      = manager.createGameObject( hashed_string( "Victim" ) );
    const GameObjectHandle       systemVictim = manager.createGameObject( hashed_string( "SystemVictim" ) )->getHandle();
    Component*                   pOwnScene    = pKeeper->addComponent<SceneComponent>();
    DeferredSetterTestComponent* pSetter      = manager.createGameObject( hashed_string( "Probe" ) )->addComponent<DeferredSetterTestComponent>();
    SW_REQUIRE_TRUE( pOwnScene != nullptr && pSetter != nullptr );
    manager.beginPlay();
    const GameObjectHandle ticking   = pTicking->getHandle();
    const GameObjectHandle other     = pOther->getHandle();
    const GameObjectHandle victim    = pVictim->getHandle();
    const ComponentHandle  ownScene  = pOwnScene->getHandle();
    const GameSeconds      deltaTime = GameSeconds{ TickModeFixture::kDeltaTime };

    {
        ScopedRollback<TickThreadState> stateScope{ StructuralChangeBuffer::getThreadState() };
        TickThreadState&                threadState = StructuralChangeBuffer::getThreadState();
        threadState._pTickingObject                 = pTicking;
        threadState._parallelTickGroup              = static_cast<uint8>( TickGroup::DuringPhysics );
        manager.destroyGameObject( pOther );
        manager.destroyGameObject( pTicking );
        manager.destroyGameObject( pTicking ); // 두 번 청해도 한 번 지운다
        {
            const ScopedStructuralFreeze freeze = manager.freezeComponentDestroy(); // 틱 중처럼 컴포넌트 제거가 지연 파괴로 간다
            SW_EXPECT_TRUE( pKeeper->removeComponent( pOwnScene ) );
        }
        SW_EXPECT_FALSE( pOther->isPendingDestroy() );
        SW_EXPECT_FALSE( pTicking->isPendingDestroy() );
        SW_EXPECT_FALSE( pOwnScene->isPendingDestroy() );
        SW_EXPECT_TRUE( manager.resolveGameObject( other ) == pOther );    // 남의 조회도 바뀌지 않는다
        threadState._parallelTickGroup = TickThreadState::kNoParallelTick; // Main 모드 · 틱 뒤 큐 · 틱 밖
        manager.destroyGameObject( pOffTick );
        SW_EXPECT_TRUE( pOffTick->isPendingDestroy() );
    }
    manager.update( deltaTime );
    SW_EXPECT_NULL( manager.resolveGameObject( ticking ) );
    SW_EXPECT_NULL( manager.resolveGameObject( other ) );
    SW_EXPECT_NULL( manager.resolveComponent( ownScene ) );

    // 실제 디스패치 — 멤버 · 캡처로 든 쓰기 가능한 매니저로 지워도 디스패치가 세운 표지로 기록만 된다.
    bool bMarkedAtOnce    = false;
    bool bTicked          = false;
    pSetter->_onFirstTick = Delegate<void( Component& )>( [pVictim, &manager, &bMarkedAtOnce, &bTicked]( Component& /*self*/ )
    {
        manager.destroyGameObject( pVictim );
        bMarkedAtOnce = pVictim->isPendingDestroy();
        bTicked       = true;
    } );
    manager.update( deltaTime );
    SW_EXPECT_TRUE( bTicked );
    SW_EXPECT_FALSE( bMarkedAtOnce );
    SW_EXPECT_NULL( manager.resolveGameObject( victim ) );

    // 병렬 프레임 시스템도 같다.
    unique_ptr<DestroyingParallelSystem> pSystem = make_unique<DestroyingParallelSystem>( manager, systemVictim );
    const DestroyingParallelSystem&      system  = *pSystem;
    (void)GameObjectManagerTestAccess::attachFrameSystem( manager, hashed_string( "DestroyingParallel" ), std::move( pSystem ) );
    manager.update( deltaTime );
    SW_EXPECT_TRUE( system._bAliveAfterDestroy == SW_TRUE );
    SW_EXPECT_NULL( manager.resolveGameObject( systemVictim ) );
}

/**
 * @brief [TickModesTest] 프레임 일(`FrameJob`)의 본문이 매니저로 지워도 표시는 다음 비우기에 선다 — 하나로 도는 본문 · 나눠 도는 본문 · 본문이 부른 병렬 for
 * @details 변이: `FrameJob` 이 본문을 표지 없이 부르면 지운 직후 대상이 찾아지지 않는다. 부른 스레드의 상태는 일이 끝나면 돌아온다.
 */
SW_TEST_CASE( TickModesTest, DestroyInFrameJobMarksAtTheNextFlush )
{
    /** @brief 본문이 쥘 것입니다. 주소 하나만 잡아 델리게이트에 담는다. */
    struct DestroyingBody
    {
        GameObjectManager& _manager;
        GameObjectHandle   _single;
        GameObjectHandle   _nested;
        GameObjectHandle   _block;
        atomic<uint32>     _aliveCount{ 0 };

        void destroy( GameObjectHandle victim )
        {
            _manager.destroyGameObject( victim );
            if ( _manager.resolveGameObject( victim ) != nullptr )
                _aliveCount.fetch_add( 1, std::memory_order_relaxed );
        }
        void run()
        {
            destroy( _single );
            EngineThreadAccess::parallelFor( 64, ParallelSchedule::serialBelow( 1 ), SW_DELEGATE_LAMBDA( ParallelBlockDelegate, [this]( uint32 start, uint32 end )
            {
                if ( start <= 63 && 63 < end )
                    destroy( _nested );
            } ) );
        }
        void runBlock( uint32 start, uint32 end )
        {
            if ( start <= 63 && 63 < end )
                destroy( _block );
        }
    };

    GameObjectManager manager{ SceneEngineSubsystems::makeFromBoundEngine() };
    DestroyingBody    body{ manager, manager.createGameObject( hashed_string( "Single" ) )->getHandle(), manager.createGameObject( hashed_string( "Nested" ) )->getHandle(),
                            manager.createGameObject( hashed_string( "Block" ) )->getHandle() };
    manager.beginPlay();

    FrameJob job{ "DestroyingFrameJob" };
    job.launch( SW_DELEGATE_METHOD( Delegate<void()>, &DestroyingBody::run, &body ) );
    job.launchParallel( 64, SW_DELEGATE_METHOD( ParallelBlockDelegate, &DestroyingBody::runBlock, &body ) );
    SW_EXPECT_TRUE( job.finish() );
    SW_EXPECT_EQUAL( 3u, body._aliveCount.load() );
    SW_EXPECT_NOT_NULL( manager.resolveGameObject( body._single ) );
    SW_EXPECT_FALSE( StructuralChangeBuffer::isInParallelTick() );

    manager.update( GameSeconds{ TickModeFixture::kDeltaTime } );
    SW_EXPECT_NULL( manager.resolveGameObject( body._single ) );
    SW_EXPECT_NULL( manager.resolveGameObject( body._nested ) );
    SW_EXPECT_NULL( manager.resolveGameObject( body._block ) );
}

#if defined( SW_DO_CHECKS )
/**
 * @brief [TickModesTest] 병렬 틱 안에서 같은 그룹에서 틱하는 남의 오브젝트 컴포넌트를 찾으면 단언한다 — 자기 오브젝트 · 다른 그룹 · Main 모드 · 남 읽기 길(`readOther`)은 허용한다
 * @details 표지(`TickThreadState`)를 손으로 세워 디스패치 없이 본다. 남의 컴포넌트는 다른 워커가 같은 순간 틱하며 쓸 수 있다(유니티 잡 안전 시스템 · 언리얼 Mass 접근 검증).
 */
SW_TEST_CASE( TickModesTest, OtherObjectLookupInSameParallelGroupAsserts )
{
    SW_EXPECT_LOG( SW_ASSERT_LOG_ID );
    const SceneEngineSubsystems services = SceneEngineSubsystems::makeFromBoundEngine();
    GameObjectManager           manager{ services };
    GameObject*                 pReader = manager.createGameObject( hashed_string( "Reader" ) );
    GameObject*                 pTarget = manager.createGameObject( hashed_string( "Target" ) );
    (void)pReader->addComponent<SceneComponent>();
    const SceneComponent* pTargetRoot = pTarget->addComponent<SceneComponent>();
    (void)pTarget->addComponent<TickModeMainTestComponent>(); // 기본 그룹(DuringPhysics)에서 틱한다
    manager.beginPlay();
    manager.update( GameSeconds{ 1.0f / 60.0f } ); // 틱 항목을 짓는다
    SW_REQUIRE_TRUE( pTargetRoot != nullptr );
    const ComponentHandle targetRootHandle = pTargetRoot->getHandle();

    TickThreadState&      threadState = StructuralChangeBuffer::getThreadState();
    const TickThreadState saved       = threadState;
    threadState._pTickingObject       = pReader;
    {
        test::ScopedAssertCapture assertCapture;
        const GameObjectManager&  readManager = manager;
        threadState._parallelTickGroup        = static_cast<uint8>( TickGroup::DuringPhysics );
        SW_EXPECT_TRUE( pTarget->getComponent<SceneComponent>() == pTargetRoot );          // 단언 1
        SW_EXPECT_TRUE( readManager.resolveComponent( targetRootHandle ) == pTargetRoot ); // 단언 2
        SW_EXPECT_TRUE( pTarget->getTickSafeComponent<SceneComponent>() == pTargetRoot );
        SW_EXPECT_TRUE( pReader->getComponent<SceneComponent>() != nullptr );
        const TickContext context{ *pReader, GameSeconds{ 0.0f } };
        SW_EXPECT_TRUE( context.readOther<SceneComponent>( pTarget->getHandle() ) == pTargetRoot );
        threadState._parallelTickGroup = static_cast<uint8>( TickGroup::PostUpdate ); // 대상은 이 그룹에서 틱하지 않는다 — 그룹 사이는 장벽
        SW_EXPECT_TRUE( pTarget->getComponent<SceneComponent>() == pTargetRoot );
        threadState._parallelTickGroup = TickThreadState::kNoParallelTick; // Main 모드 · 틱 밖
        SW_EXPECT_TRUE( pTarget->getComponent<SceneComponent>() == pTargetRoot );
        if constexpr ( test::ScopedAssertCapture::kAssertsAreActive )
            SW_EXPECT_EQUAL( 2u, assertCapture.getCount() );
    }
    threadState = saved;
}

#endif
SW_TEST_FILE_END()
