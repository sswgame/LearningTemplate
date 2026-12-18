#include "pch.h"

#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Dev/Engine/Automation/AutomationWatchComponent.h"
#include "Dev/Engine/Automation/AutomationWatchRegistry.h"

#include "Engine/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/Navigation/Scene/NavPathSolver.h"
#include "Engine/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/Object/Component/Component.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Tick/TickContext.h"

#include "Game/Samples/Hub/Dev/ScenarioTest/NavCancelLeakCheck.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class NavPathTestComponent
     * @brief 시작 자리 → 대상 오브젝트의 비동기 경로를 계속 묻는 탐침입니다. 첫 완전 경로가 오면 같은 오브젝트의 에이전트를 보내고, 하나 걸러 버리는 질의가 새지 않는지 셉니다.
     */
    REFLECT()
    class NavPathTestComponent : public Component
    {
    public:
        REFLECT_BODY();

        NavPathTestComponent();
        ~NavPathTestComponent() override = default;

        void onRegister( GameObjectManager& manager ) override;
        void onUnregister( GameObjectManager& manager ) override;
        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;
        /** @brief 질의를 내는 자리를 옮깁니다. */
        void onWorldOriginShifted( const float3& delta ) override;

        /** @brief 마지막으로 받은 경로의 길이(m)입니다. 아직 받지 못했으면 음수입니다. */
        float32 getLastPathLength() const { return _lastPathLength; }
        FUNCTION( Watch = "TestbedNav.TestResultCount", Tooltip = "Async path results the probe on target received" )
        uint32 getResultCount() const { return _resultCount; }
        FUNCTION( Watch = "TestbedNav.TestCancelLeaks", Tooltip = "Cancelled async path queries of the probe on target that still delivered a result (must stay 0)" )
        uint32 getCancelLeakCount() const { return _cancelCheck.getLeakCount(); }

    private:
        /** @brief 결과를 받고(첫 완전 경로면 에이전트를 보낸다), 버리기 시험을 한 칸 진행하고, 기다리는 질의가 없으면 새로 냅니다. */
        void updateProbe();

    private:
        PROPERTY( Category = "Probe", DisplayName = "Target", Tooltip = "Name of the object the probe asks a path to" )
        hashed_string _target{};

        SceneNavigationSubsystem* _pSceneNavigation; ///< 등록한 씬의 내비게이션(등록 동안)
        PROPERTY( Transient )
        float3 _origin; ///< 플레이를 시작한 자리 — 에이전트가 움직여도 질의는 여기서 낸다
        PROPERTY( Transient )
        NavPathTicket      _probe;
        NavCancelLeakCheck _cancelCheck;
        PROPERTY( Transient )
        float32 _lastPathLength;
        PROPERTY( Transient )
        uint32 _requestCount;
        PROPERTY( Transient )
        uint32 _resultCount;
        PROPERTY( Transient )
        uint8                  _bAgentSent : 1; ///< 첫 완전 경로로 에이전트를 대상에 보냈다
        [[maybe_unused]] uint8 _reserved   : 7;
    };

    namespace
    {
        struct NavPathTestInternal
        {
            /** @brief 감시 값 `TestbedNav.TestPathLength` — 탐침이 마지막으로 받은 비동기 경로의 길이(m)입니다. 아직 받지 못했으면 값이 없습니다. */
            [[nodiscard]] static bool readPathLength( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const NavPathTestComponent* pProbe = query.findTargetComponent<NavPathTestComponent>( outValue );
                if ( pProbe == nullptr )
                    return false;
                if ( pProbe->getLastPathLength() < 0.0f )
                {
                    outValue.setText( "no async path result yet" );
                    return false;
                }
                outValue.setNumber( static_cast<float64>( pProbe->getLastPathLength() ) );
                return true;
            }
        };
    } // namespace

    NavPathTestComponent::NavPathTestComponent()
        : _pSceneNavigation{ nullptr }
        , _origin{}
        , _probe{}
        , _cancelCheck{}
        , _lastPathLength{ -1.0f }
        , _requestCount{ 0 }
        , _resultCount{ 0 }
        , _bAgentSent{ SW_FALSE }
        , _reserved{ 0 }
    {
        setCanEverTick( true );
    }

    void NavPathTestComponent::onRegister( GameObjectManager& manager )
    {
        Component::onRegister( manager );
        _pSceneNavigation = &manager.getSubsystem<SceneNavigationSubsystem>();
    }

    void NavPathTestComponent::onUnregister( GameObjectManager& manager )
    {
        _pSceneNavigation = nullptr;
        Component::onUnregister( manager );
    }

    void NavPathTestComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        const SceneComponent* pScene = getOwner()->getPrimarySceneComponent();
        _origin                      = pScene != nullptr ? pScene->getWorldPosition() : float3{};
    }

    void NavPathTestComponent::onEndPlay()
    {
        // 요청자가 사라진다 — 줄에 남은 질의를 버린다. 씬의 내비게이션보다 먼저 놓는다.
        _probe.cancel();
        _cancelCheck.cancel();
        Component::onEndPlay();
    }

    void NavPathTestComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _pSceneNavigation != nullptr )
            updateProbe();
    }

    void NavPathTestComponent::onWorldOriginShifted( const float3& delta )
    {
        _origin += delta;
    }

    void NavPathTestComponent::updateProbe()
    {
        NavMeshAgentComponent* pAgent    = getOwner()->getComponent<NavMeshAgentComponent>();
        const hashed_string    agentType = pAgent != nullptr ? pAgent->getAgentType() : hashed_string{};
        NavPath                path;
        _cancelCheck.update( *_pSceneNavigation );
        if ( _probe.isValid() )
        {
            const PathRequestState state = _pSceneNavigation->takePathResult( _probe, path );
            if ( state == PathRequestState::Pending )
                return;
            if ( state == PathRequestState::Ready )
            {
                ++_resultCount;
                _lastPathLength = path._status == NavPathStatus::Failed ? -1.0f : path.computeLength();
                // 첫 완전 경로가 오면 같은 오브젝트의 에이전트를 보낸다(요청 → 결과 → 도착). 끝점은 대상 자리를 내비메시에 붙인 곳이다.
                const bool bSendAgent = _bAgentSent == SW_FALSE && pAgent != nullptr && path._status == NavPathStatus::Complete && path._listPoint.empty() == false;
                if ( bSendAgent )
                {
                    pAgent->setDestination( path._listPoint.back() );
                    _bAgentSent = SW_TRUE;
                }
            }
        }
        // 대상은 이름으로 찾는다 — 틱 동안 구조가 얼어 있어 읽기만 한다.
        const GameObjectManager* pManager     = findManager();
        const GameObject*        pTarget      = pManager != nullptr ? pManager->findGameObjectByName( _target ) : nullptr;
        const SceneComponent*    pTargetScene = pTarget != nullptr ? pTarget->getPrimarySceneComponent() : nullptr;
        if ( pTargetScene == nullptr )
            return;
        const float3 end = pTargetScene->getWorldPosition();
        _probe           = _pSceneNavigation->requestPath( agentType, _origin, end );
        ++_requestCount;
        // 버리기 시험은 하나 걸러 낸다.
        if ( ( _requestCount % 2u ) == 0 )
            _cancelCheck.request( *_pSceneNavigation, agentType, _origin, end );
    }

    SW_AUTOMATION_QUERY_WATCH( testbedNavTestPathLength, "TestbedNav.TestPathLength", "Length (m) of the last async navmesh path the probe on target received; absent before the first",
                               &NavPathTestInternal::readPathLength, true, false, Simulation );
} // namespace sw

#include "NavPathTestComponent.cpp.gen.inl"
