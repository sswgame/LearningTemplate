/**
 * @file TestNavSimulationState.cpp
 * @brief 리플레이 키의 내비게이션 상태(`SceneNavigationSubsystem::writeSimulationState`)를 새 씬에 되돌리면 군중 에이전트가 기록과 비트까지 같게 잇는지 봅니다. 장치 없이 돈다.
 */
#include "pch.h"

#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/SubsystemSimulationRestoreContext.h"

#include "Engine/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/Navigation/INavMesh.h"
#include "Engine/Navigation/NavMeshGeometry.h"
#include "Engine/Navigation/NavMeshSettings.h"
#include "Engine/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneDocument.h"

#include "Framework/TestCaseRegistration.h"

using namespace sw;

namespace
{
    /** @brief 16 m × 16 m 바닥 가운데에 벽 하나를 세운 기하입니다. 에이전트가 벽을 돌아가야 해 통로가 여러 폴리곤이다. */
    class WalledFloorSource final : public INavGeometrySource
    {
    public:
        explicit WalledFloorSource( const GameObject* pOwner )
            : _pOwner{ pOwner }
        {
        }

        const GameObject* getNavGeometryOwner() const override { return _pOwner; }
        bool              shouldOverrideOwnerGeometry() const override { return true; }
        void              collectNavGeometry( NavMeshGeometry& outGeometry, uint8 area ) const override
        {
            SW_EXPECT_TRUE( outGeometry.addBox( float3{ 8.0f, 0.5f, 8.0f }, float4x4::makeTranslation( float3{} ), area ) );
            SW_EXPECT_TRUE( outGeometry.addBox( float3{ 0.5f, 2.0f, 5.0f }, float4x4::makeTranslation( float3{ 0.0f, 2.0f, 0.0f } ), area ) );
        }

    private:
        const GameObject* _pOwner;
    };

    /** @brief 에이전트 하나의 한 틱 결과입니다. */
    struct AgentSample
    {
        float3 _position{};
        float3 _velocity{};
    };

    /** @brief 바닥 씬 하나 — 내비메시를 마련하고 에이전트를 세운다. 기록 쪽과 되돌린 쪽이 같은 모양으로 하나씩 든다. */
    struct NavRestoreWorld
    {
        static constexpr float32 kDeltaTime = 1.0f / 30.0f;

        Scene                          _scene{ "NavRestore" };
        unique_ptr<WalledFloorSource>  _pFloor;
        Subscription                   _floorSubscription;
        vector<NavMeshAgentComponent*> _listAgent;

        static SceneDocument makeDocument()
        {
            SceneDocument doc{};
            doc._name   = "NavRestore";
            doc._bValid = true;
            SceneDocument::SceneObjectNode node{};
            node._fileID      = 1;
            node._name        = "Ground";
            node._embeddedXML = "<GameObject _schemaVersion=\"0\" _name=\"Ground\" _bActive=\"true\"><_listComponent><SceneComponent _localPosition=\"0,0,0\" /></_listComponent></GameObject>";
            doc._listSceneObjectNode.push_back( std::move( node ) );
            return doc;
        }

        static NavMeshSettings makeSettings()
        {
            NavAgentTypeDef agentType;
            agentType._name = hashed_string{ "Walker" };
            NavAreaDef area;
            area._name = hashed_string{ "Walkable" };
            NavMeshSettings settings;
            settings._listAgentType.push_back( agentType );
            settings._listArea.push_back( area );
            settings._defaultAgentType = agentType._name;
            return settings;
        }

        /** @brief 씬을 세우고 내비메시를 굽습니다. 실패하면 false 입니다. */
        bool prepare()
        {
            if ( _scene.instantiate( makeDocument() ) == false )
                return false;
            GameObjectManager& objects     = getObjects();
            _pFloor                        = make_unique<WalledFloorSource>( objects.findGameObjectByName( hashed_string{ "Ground" } ) );
            _floorSubscription             = getNavigation().registerGeometrySource( _pFloor.get() );
            const NavMeshSettings settings = makeSettings();
            getNavigation().setSettings( settings );
            return getNavigation().ensureNavMesh( settings._defaultAgentType ) != nullptr;
        }

        /** @brief 이름 붙은 오브젝트에 씬 컴포넌트 · 에이전트(`Transform` 방식)를 붙입니다. */
        NavMeshAgentComponent* spawnAgent( const utf8* pName, const float3& position, const float3& rotation )
        {
            GameObject* pObject = getObjects().createGameObject( hashed_string{ pName } );
            if ( pObject == nullptr )
                return nullptr;
            SceneComponent* pScene = pObject->addComponent<SceneComponent>();
            pScene->setWorldPosition( position );
            pScene->setLocalRotation( rotation );
            NavMeshAgentComponent* pAgent = pObject->addComponent<NavMeshAgentComponent>();
            pAgent->setMaxSpeed( 3.0f );
            _listAgent.push_back( pAgent );
            return pAgent;
        }

        /** @brief 내비게이션 갱신 한 번(갱신 → 결과 쓰기 — 매니저의 `Navigation` · `FlushPostAnimation` 단계 차례)입니다. */
        void step()
        {
            getNavigation().update( kDeltaTime );
            getNavigation().completeFrameJob();
        }

        void collectSamples( vector<AgentSample>& inoutListSample ) const
        {
            for ( const NavMeshAgentComponent* pAgent : _listAgent )
            {
                inoutListSample.push_back( AgentSample{ pAgent->getAgentPosition(), pAgent->getVelocity() } );
            }
        }

        GameObjectManager&        getObjects() const { return *_scene.getObjectManager(); }
        SceneNavigationSubsystem& getNavigation() const { return getObjects().getSubsystem<SceneNavigationSubsystem>(); }

        static bool isSameBits( const float3& lhs, const float3& rhs ) { return Memory::compare( &lhs, &rhs, sizeof( float3 ) ) == 0; }
    };
} // namespace

/**
 * @brief [NavSimulationStateTest] 결함: 리플레이 키가 군중 상태를 싣지 않아 되돌린 에이전트가 경로를 처음부터 찾고 속도 0 에서 출발했다(키 뒤 적이 쫓는 틱에서 재생이 갈렸다)
 *        — 걷는 중에 뜬 상태를 새 씬에 되돌리면 다음 틱들의 자리 · 속도가 기록과 비트까지 같다
 * @details 두 에이전트가 벽 양쪽에서 엇갈려 걸어 통로 · 지역 경계 · 이웃 회피가 모두 상태를 쓴다. 되돌린 씬은 내비메시를 새로 굽고 에이전트를 새로 세운다(키 복원과 같다).
 */
SW_TEST_CASE( NavSimulationStateTest, RestoredCrowdContinuesBitExact )
{
    constexpr uint32 kWarmTicks   = 20;
    constexpr uint32 kVerifyTicks = 45;
    const float3     arrStart[2]  = {
        float3{-6.0f, 0.5f, -1.0f},
        float3{ 6.0f, 0.5f,  1.0f}
    };
    const float3 arrGoal[2] = {
        float3{ 6.0f, 0.5f, -1.5f},
        float3{-6.0f, 0.5f,  1.5f}
    };
    const utf8* arrName[2] = { "Walker0", "Walker1" };

    NavRestoreWorld recorded;
    SW_REQUIRE_TRUE( recorded.prepare() );
    for ( uint32 agentIndex = 0; agentIndex < 2; ++agentIndex )
    {
        SW_REQUIRE_NOT_NULL( recorded.spawnAgent( arrName[agentIndex], arrStart[agentIndex], float3{} ) );
    }
    recorded.getObjects().beginPlay();
    recorded.step();
    for ( uint32 agentIndex = 0; agentIndex < 2; ++agentIndex )
    {
        recorded._listAgent[agentIndex]->setDestination( arrGoal[agentIndex] );
    }
    for ( uint32 tick = 0; tick < kWarmTicks; ++tick )
    {
        recorded.step();
    }
    for ( const NavMeshAgentComponent* pAgent : recorded._listAgent )
    {
        SW_REQUIRE_TRUE( pAgent->getMoveStatus() == NavMoveStatus::Moving );
        SW_REQUIRE_TRUE( pAgent->getVelocity().getLength() > 0.5f ); // 걷는 중에 뜬다 — 멈춘 상태는 비교할 것이 없다
    }

    // 키: 씬 스냅숏이 싣는 오브젝트 자리 · 회전과 내비게이션 상태.
    vector<uint8> bytes;
    SW_REQUIRE_TRUE( recorded.getNavigation().writeSimulationState( bytes ) );
    float3 arrKeyPosition[2]{};
    float3 arrKeyRotation[2]{};
    for ( uint32 agentIndex = 0; agentIndex < 2; ++agentIndex )
    {
        const SceneComponent* pScene = recorded._listAgent[agentIndex]->getOwner()->getPrimarySceneComponent();
        arrKeyPosition[agentIndex]   = pScene->getWorldPosition();
        arrKeyRotation[agentIndex]   = pScene->getLocalRotation();
    }
    vector<AgentSample> listRecorded;
    for ( uint32 tick = 0; tick < kVerifyTicks; ++tick )
    {
        recorded.step();
        recorded.collectSamples( listRecorded );
    }

    NavRestoreWorld restored;
    SW_REQUIRE_TRUE( restored.prepare() );
    unordered_map<uint64, uint64> mapObjectID;
    for ( uint32 agentIndex = 0; agentIndex < 2; ++agentIndex )
    {
        NavMeshAgentComponent* pAgent = restored.spawnAgent( arrName[agentIndex], arrKeyPosition[agentIndex], arrKeyRotation[agentIndex] );
        SW_REQUIRE_NOT_NULL( pAgent );
        mapObjectID.emplace( recorded._listAgent[agentIndex]->getOwner()->getObjectID(), pAgent->getOwner()->getObjectID() );
    }
    restored.getObjects().beginPlay();
    SW_REQUIRE_TRUE( restored.getNavigation().restoreSimulationState( span<const uint8>{ bytes.data(), bytes.size() }, SubsystemSimulationRestoreContext{ mapObjectID } ) );
    vector<AgentSample> listRestored;
    for ( uint32 tick = 0; tick < kVerifyTicks; ++tick )
    {
        restored.step();
        restored.collectSamples( listRestored );
    }

    SW_REQUIRE_EQUAL( listRecorded.size(), listRestored.size() );
    for ( size_t sampleIndex = 0; sampleIndex < listRecorded.size(); ++sampleIndex )
    {
        SW_EXPECT_TRUE( NavRestoreWorld::isSameBits( listRecorded[sampleIndex]._position, listRestored[sampleIndex]._position ) );
        SW_EXPECT_TRUE( NavRestoreWorld::isSameBits( listRecorded[sampleIndex]._velocity, listRestored[sampleIndex]._velocity ) );
    }
}

namespace
{
    /** @brief 걷는 에이전트 둘의 키를 뜨고, 같은 이름의 에이전트 둘을 세운 되돌릴 씬을 마련합니다(되돌리기 전). */
    struct NavRestorePair
    {
        NavRestoreWorld               _recorded;
        NavRestoreWorld               _restored;
        vector<uint8>                 _bytes;
        unordered_map<uint64, uint64> _mapObjectID;

        bool prepare()
        {
            const utf8* arrName[2] = { "Walker0", "Walker1" };
            if ( _recorded.prepare() == false || _restored.prepare() == false )
                return false;
            for ( uint32 agentIndex = 0; agentIndex < 2; ++agentIndex )
            {
                const float32 z = agentIndex == 0 ? -1.0f : 1.0f;
                if ( _recorded.spawnAgent( arrName[agentIndex], float3{ -6.0f, 0.5f, z }, float3{} ) == nullptr )
                    return false;
            }
            _recorded.getObjects().beginPlay();
            _recorded.step();
            for ( NavMeshAgentComponent* pAgent : _recorded._listAgent )
            {
                pAgent->setDestination( float3{ 6.0f, 0.5f, 0.0f } );
            }
            for ( uint32 tick = 0; tick < 10; ++tick )
            {
                _recorded.step();
            }
            if ( _recorded.getNavigation().writeSimulationState( _bytes ) == false )
                return false;
            for ( uint32 agentIndex = 0; agentIndex < 2; ++agentIndex )
            {
                NavMeshAgentComponent* pAgent = _restored.spawnAgent( arrName[agentIndex], float3{ -6.0f, 0.5f, 0.0f }, float3{} );
                if ( pAgent == nullptr )
                    return false;
                _mapObjectID.emplace( _recorded._listAgent[agentIndex]->getOwner()->getObjectID(), pAgent->getOwner()->getObjectID() );
            }
            _restored.getObjects().beginPlay();
            return true;
        }

        bool restore( const vector<uint8>& bytes ) { return _restored.getNavigation().restoreSimulationState( span<const uint8>{ bytes.data(), bytes.size() }, SubsystemSimulationRestoreContext{ _mapObjectID } ); }
    };
} // namespace

/** @brief [NavSimulationStateTest] 결함: 상태 바이트에 판 표지가 없어 칸이 바뀐 옛 키를 길이로만 걸렀다 — 판이 다른 키는 읽지 않고 거절한다 */
SW_TEST_CASE( NavSimulationStateTest, StateOfAnotherVersionIsRefused )
{
    SW_EXPECT_LOG( "Format.HeadRefused" );
    NavRestorePair pair;
    SW_REQUIRE_TRUE( pair.prepare() );
    vector<uint8> other = pair._bytes;
    SW_REQUIRE_TRUE( other.size() > 8u );
    other[4] = static_cast<uint8>( other[4] + 1u ); // 판(머리의 둘째 uint32)
    SW_EXPECT_FALSE( pair.restore( other ) );
    for ( const NavMeshAgentComponent* pAgent : pair._restored._listAgent )
    {
        SW_EXPECT_FALSE( pAgent->hasDestination() );
    }
    SW_EXPECT_TRUE( pair.restore( pair._bytes ) );
}

/** @brief [NavSimulationStateTest] 결함: 가운데 에이전트에서 바이트가 깨지면 앞 에이전트는 이미 키의 상태로 바뀐 채 false 였다 — 이제 하나도 바꾸지 않는다 */
SW_TEST_CASE( NavSimulationStateTest, BrokenStateLeavesEveryAgentUnchanged )
{
    SW_EXPECT_LOG( "SceneNavigationSubsystem.SimulationStateUnread" );
    NavRestorePair pair;
    SW_REQUIRE_TRUE( pair.prepare() );
    vector<uint8> cut = pair._bytes;
    cut.pop_back(); // 마지막 에이전트의 꼬리만 깨진다
    SW_EXPECT_FALSE( pair.restore( cut ) );
    for ( const NavMeshAgentComponent* pAgent : pair._restored._listAgent )
    {
        SW_EXPECT_FALSE( pAgent->hasDestination() );
        SW_EXPECT_TRUE( pAgent->getMoveStatus() != NavMoveStatus::Moving );
    }
}
