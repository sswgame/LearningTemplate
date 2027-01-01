/**
 * @file MinigamePortalAutomationSteps.cpp
 * @brief 미니게임 정의를 돌며 허브 입구를 하나씩 드나드는 시나리오 단계입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 * @details `<VisitMinigamePortals startX="-24" startZ="32" spacing="7" columns="8" except="…"/>`: 허브에 선 채로 시작해, 입구를 가진 정의(`MinigameSubsystem::collectPortals`)를 자리 순으로 돈다.
 *          - 씬 전환 입구: 자리(X · Z) → 플레이어를 세워 들어간다 → 활성 씬이 정의의 맵이다 → 에셋 일 0 → 나온다 → 복원 수가 하나 늘었다 → 활성 씬이 허브다 → 몇 프레임 머물러도 다시 들어가지 않는다.
 *          - 매치형 입구: 자리 → 트리거가 한 번 발동한다 → 로그인 전이라 들어가지 않는다.
 *          자리의 기대값은 시나리오가 적는다 — 스포너의 계산을 그대로 부르면 그 계산이 틀려도 맞는다고 나온다.
 *          입구마다 볼 것이 더 있는 미니게임(하위 레벨 포함)은 `except` 로 빼고 시나리오가 제 묶음을 쓴다. 입구가 없는 이름은 오류다.
 */
#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Automation/Interface/AutomationComponentWatch.h"
#include "Dev/Tools/Automation/Interface/AutomationResult.h"
#include "Dev/Tools/Automation/Interface/AutomationScenario.h"
#include "Dev/Tools/Automation/Interface/AutomationStepRegistry.h"
#include "Dev/Tools/Automation/Interface/AutomationWatchRegistry.h"
#include "Dev/Tools/Automation/Interface/IAutomationStepContext.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigamePortalSpawnerComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameTriggerComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `VisitMinigamePortals` 의 인자입니다. 자리 번호 n 의 입구는 (startX + spacing * (n % columns), startZ + spacing * (n / columns)) 에 있어야 합니다. */
    REFLECT()
    struct VisitMinigamePortalsStepParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Units = m )
        float32 _startX{ 0.0f };
        PROPERTY( Required, Units = m )
        float32 _startZ{ 0.0f };
        PROPERTY( Required, Units = m )
        float32 _spacing{ 0.0f };
        PROPERTY( Required, Min = 1 )
        int32 _columns{ 1 };
        PROPERTY()
        vector<string> _except{}; ///< 돌지 않을 미니게임 이름 — 시나리오가 제 묶음으로 본다
    };

    namespace
    {
        struct MinigamePortalAutomationStepsInternal
        {
            static constexpr Duration    kPhaseTimeout          = Duration::fromSeconds( 60 );   ///< 씬 로드 하나 · 에셋 일의 벽시계 시한
            static constexpr Duration    kVisitWallBudget       = Duration::fromSeconds( 1800 ); ///< 단계 하나가 시나리오 벽시계 상한에 더하는 몫(입구 전부 — 하나가 멈추면 `kPhaseTimeout` 이 먼저 끝낸다)
            static constexpr uint32      kMatchTriggerFrames    = 30;                            ///< 매치형 입구의 트리거가 발동할 때까지
            static constexpr uint32      kStayFrames            = 4;                             ///< 다시 선 입구는 첫 물리 스텝의 겹침을 나타남으로 걸러 낸다(`TriggerSpawnInterval`) — 그 스텝을 넘긴 뒤 다음 입구로 옮긴다
            static constexpr float32     kPortalTolerance       = 0.01f;                         ///< 입구 자리의 허용 오차(미터)
            static constexpr float32     kPlayerHeight          = 0.05f;                         ///< 플레이어를 세울 높이(미터)
            static constexpr const utf8* kPlayerName            = "Player";
            static constexpr const utf8* kActiveWatchName       = "Minigame.Active"; ///< 없거나 맵을 기다리는 중이면 `none`
            static constexpr const utf8* kRestoreCountWatchName = "Minigame.RestoreCount";
            static constexpr const utf8* kStepTarget            = "MinigamePortal"; ///< 포기 열쇠의 꼬리(`giveUpWait`)

            /** @brief 입구 하나에서 지금 기다리는 것입니다. */
            ENUM()
            enum class VisitPhase : uint8
            {
                Enter,   ///< 미니게임이 켜지고 그 맵이 서기를
                Assets,  ///< 맵의 에셋 일이 0 이 되기를
                Leave,   ///< 허브가 복원되기를
                Stay,    ///< 입구 안에 머무는 몇 프레임이 지나기를
                Refused, ///< 매치형 입구의 트리거가 발동하기를
            };

            /** @brief 도는 동안의 상태입니다. 국면이 바뀔 때마다 새 붙잡기로 옮겨 담는다 — 시한을 국면마다 다시 센다. */
            struct Visit final : IAutomationStepState
            {
                VisitMinigamePortalsStepParams _params{};
                vector<MinigameDef>            _listPortal{};
                string                         _hubPath{}; ///< 시작한 씬 — 나올 때마다 돌아와야 한다
                float64                        _restoreCount{ 0.0 };
                size_t                         _portalIndex{ 0 };
                VisitPhase                     _phase{ VisitPhase::Enter };

                const MinigameDef& getPortal() const { return _listPortal[_portalIndex]; }
            };

            static bool runNothing( IAutomationStepContext& /*context*/, const AutomationStep& /*step*/ )
            {
                return true; // 일은 붙잡기 함수가 했다
            }

            /** @brief 까닭을 적고 시나리오를 끝냅니다 — 입구 하나가 어긋나면 뒤의 입구는 엉뚱한 씬에서 시한까지 기다린다. */
            template <typename... Args>
            static AutomationStepReadiness giveUp( IAutomationStepContext& context, const AutomationStep& step, AutomationFailureType type, string_view format, Args&&... args )
            {
                StringBuilder<constant::buffer::kMax512> reason;
                reason.appendFormat( format, std::forward<Args>( args )... );
                context.giveUpWait( step, type, kStepTarget, reason.view() );
                return AutomationStepReadiness::Skip;
            }

            static string makePortalName( const MinigameDef& definition )
            {
                StringBuilder<constant::buffer::kMax128> name;
                name.appendFormat( "%#%#", MinigamePortalSpawnerComponent::kPortalNamePrefix, definition._name.c_str() );
                return name.toString();
            }

            static string readActiveScenePath()
            {
                const Scene* const pScene = MinigameSubsystem::findActivePlayScene();
                return pScene != nullptr ? pScene->getSourcePath() : string{};
            }

            /** @brief 대상이 없는 감시 값 @p pName 을 읽습니다. 값이 없으면 false 입니다. */
            [[nodiscard]] static bool tryReadWatch( const IAutomationStepContext& context, const utf8* pName, AutomationWatchValue& outValue )
            {
                const AutomationWatchRegistration* const pWatch = AutomationWatchRegistry::find( pName );
                return pWatch != nullptr && AutomationWatchRegistry::read( *pWatch, AutomationWatchQuery::make( context.findActiveObjectManager(), {}, {} ), outValue );
            }

            /** @brief 켜진 미니게임 이름(`kActiveWatchName`)입니다. 읽지 못하면 비어 있어 어떤 이름과도 같지 않습니다. */
            static string readActiveMinigame( const IAutomationStepContext& context )
            {
                AutomationWatchValue value{};
                return tryReadWatch( context, kActiveWatchName, value ) ? value.getText() : string{};
            }

            [[nodiscard]] static bool tryGetRestoreCount( const IAutomationStepContext& context, float64& outCount )
            {
                AutomationWatchValue value{};
                if ( tryReadWatch( context, kRestoreCountWatchName, value ) == false )
                    return false;
                outCount = value._number;
                return true;
            }

            /** @brief 개발 명령 `teleport` 로 플레이어를 (@p x, @p z) 에 세웁니다. 거절되면 그 까닭입니다. */
            static optional<string> teleportPlayer( float32 x, float32 z )
            {
                const DevCommandRegistration* const pCommand = GameInstanceSubsystem::getSubsystem<DevCommandRegistrySubsystem>().findCommand( "teleport" );
                if ( pCommand == nullptr )
                    return string( "the dev command 'teleport' is not registered" );
                vector<string> listToken{ string( pCommand->_pName ), string( kPlayerName ) };
                for ( const float32 coordinate : { x, kPlayerHeight, z } )
                {
                    StringBuilder<constant::buffer::kMax64>::emplaceFormatTo( listToken, "%#", coordinate );
                }
                const DevCommandResult moved = DevCommandRegistrySubsystem::runTokens( *pCommand, listToken );
                return moved.has_value() ? optional<string>{} : optional<string>{ moved.error()._reason };
            }

            /** @brief 돌 입구를 모읍니다. 입구가 없는 이름을 뺐거나, 하위 레벨 입구를 빼지 않았거나, 돌 것이 없으면 오류입니다. */
            static expected<vector<MinigameDef>> collectVisitedPortals( const MinigameSubsystem& flow, const vector<string>& listExcept )
            {
                vector<MinigameDef> listPortal;
                flow.collectPortals( listPortal );
                for ( const string& name : listExcept )
                {
                    const auto itPortal = std::find_if( listPortal.begin(), listPortal.end(), [&]( const MinigameDef& definition )
                    { return definition._name.view() == name; } );
                    if ( itPortal == listPortal.end() )
                        return unexpected( Error{ Error::Type::NotFound, "except names a minigame without a portal", name } );
                    listPortal.erase( itPortal );
                }
                for ( const MinigameDef& definition : listPortal )
                {
                    if ( definition._entry == SceneEntryMode::SubLevel )
                        return unexpected( Error{ Error::Type::InvalidArgument, "a sub-level portal needs its own steps in the scenario (add it to except)", definition._name.view() } );
                }
                if ( listPortal.empty() )
                    return unexpected( Error{ Error::Type::NotFound, "no minigame has a portal to visit" } );
                return listPortal;
            }

            /** @brief 지금 입구의 자리를 보고 그 위에 플레이어를 세웁니다. */
            static AutomationStepReadiness startPortal( IAutomationStepContext& context, const AutomationStep& step, InputSubsystem& input, unique_ptr<Visit> pVisit )
            {
                const MinigameDef&              definition = pVisit->getPortal();
                const string                    portalName = makePortalName( definition );
                const int32                     column     = definition._portalSlot % pVisit->_params._columns;
                const int32                     row        = definition._portalSlot / pVisit->_params._columns;
                const float32                   expectedX  = pVisit->_params._startX + pVisit->_params._spacing * static_cast<float32>( column );
                const float32                   expectedZ  = pVisit->_params._startZ + pVisit->_params._spacing * static_cast<float32>( row );
                const expected<SceneComponent*> root       = AutomationTarget::findComponent<SceneComponent>( context.findActiveObjectManager(), portalName );
                if ( root.has_value() == false )
                    return giveUp( context, step, AutomationFailureType::Assertion, "%#", root.error() );
                if ( tryGetRestoreCount( context, pVisit->_restoreCount ) == false )
                    return giveUp( context, step, AutomationFailureType::Assertion, "watch '%#' has no value", kRestoreCountWatchName );
                const float3 position = ( *root )->getWorldPosition();
                const bool   bInPlace = MathUtil::abs( position._x - expectedX ) <= kPortalTolerance && MathUtil::abs( position._z - expectedZ ) <= kPortalTolerance;
                if ( bInPlace == false )
                    context.recordFailureFormat( step, "'%#' (slot %#) must be at X %#, Z %#, got X %#, Z %#", portalName, definition._portalSlot, expectedX, expectedZ, position._x, position._z );
                const optional<string> refused = teleportPlayer( position._x, position._z );
                if ( refused.has_value() )
                    return giveUp( context, step, AutomationFailureType::Assertion, "the player could not be moved to '%#': %#", portalName, *refused );
                pVisit->_phase = definition.isMatch() ? VisitPhase::Refused : VisitPhase::Enter;
                return holdPhase( context, step, input, std::move( pVisit ) );
            }

            /** @brief 상태를 새 붙잡기에 맡기고 이 프레임을 붙잡습니다. */
            static AutomationStepReadiness holdPhase( IAutomationStepContext& context, const AutomationStep& step, InputSubsystem& input, unique_ptr<Visit> pVisit )
            {
                const Visit& visit = static_cast<Visit&>( context.setHeldStepState( step, std::move( pVisit ) ) );
                return context.waitUntilReady( step, input, false, UINT32_MAX, describeWait( visit ) );
            }

            /** @brief 지금 국면이 기다리는 것 한 줄입니다(대기 보고 · 포기 까닭). */
            static string describeWait( const Visit& visit )
            {
                const utf8* pWhat = "";
                switch ( visit._phase )
                {
                    case VisitPhase::Enter:
                    {
                        pWhat = "to become active";
                        break;
                    }
                    case VisitPhase::Assets:
                    {
                        pWhat = "to finish loading its assets";
                        break;
                    }
                    case VisitPhase::Leave:
                    {
                        pWhat = "to restore the hub after leaving";
                        break;
                    }
                    case VisitPhase::Stay:
                    {
                        pWhat = "to stay at its portal";
                        break;
                    }
                    case VisitPhase::Refused:
                    {
                        pWhat = "to fire its match portal once";
                        break;
                    }
                }
                StringBuilder<constant::buffer::kMax256> text;
                text.appendFormat( "minigame '%#' (portal %# of %#) %#", visit.getPortal()._name.c_str(), visit._portalIndex + 1, visit._listPortal.size(), pWhat );
                return text.toString();
            }

            /** @brief 지금 국면을 한 프레임 기다립니다. Wait 은 아직, Run 은 국면이 끝남, Skip 은 포기입니다. */
            static AutomationStepReadiness waitPhase( IAutomationStepContext& context, const AutomationStep& step, InputSubsystem& input, const Visit& visit )
            {
                if ( visit._phase == VisitPhase::Assets )
                    return context.waitUntilAssetsReady( step, input, kPhaseTimeout );
                if ( visit._phase == VisitPhase::Stay )
                    return context.waitUntilReady( step, input, false, kStayFrames, {} ); // 시간이 조건이다 — 다 지나면 Run
                bool bReady = false;
                if ( visit._phase == VisitPhase::Enter )
                {
                    bReady = readActiveMinigame( context ) == visit.getPortal()._name.view();
                }
                else if ( visit._phase == VisitPhase::Leave )
                {
                    float64 restoreCount = 0.0;
                    bReady               = tryGetRestoreCount( context, restoreCount ) && restoreCount == visit._restoreCount + 1.0;
                }
                else
                {
                    const expected<MinigameTriggerComponent*> trigger = AutomationTarget::findComponent<MinigameTriggerComponent>( context.findActiveObjectManager(), makePortalName( visit.getPortal() ) );
                    bReady                                            = trigger.has_value() && ( *trigger )->getFireCount() == 1;
                }
                const AutomationStepReadiness hold = visit._phase == VisitPhase::Refused ? context.waitUntilReady( step, input, bReady, kMatchTriggerFrames, {} )
                                                                                         : context.waitUntilReadyWithin( step, input, bReady, kPhaseTimeout, {} );
                if ( hold == AutomationStepReadiness::Run && bReady == false )
                    return giveUp( context, step, AutomationFailureType::WaitTimeout, "gave up waiting for %# (active minigame '%#', scene '%#')", describeWait( visit ), readActiveMinigame( context ), readActiveScenePath() );
                return hold;
            }

            /** @brief 활성 씬이 @p expectedPath 인지 단언합니다. */
            static void expectActiveScene( IAutomationStepContext& context, const AutomationStep& step, const Visit& visit, string_view expectedPath )
            {
                const string activePath = readActiveScenePath();
                if ( activePath != expectedPath )
                    context.recordFailureFormat( step, "minigame '%#': the active scene must be '%#', got '%#'", visit.getPortal()._name.c_str(), expectedPath, activePath );
            }

            static void expectNoMinigame( IAutomationStepContext& context, const AutomationStep& step, const Visit& visit )
            {
                const string active = readActiveMinigame( context );
                if ( active != "none" )
                    context.recordFailureFormat( step, "minigame '%#': no minigame must be active at its portal, got '%#'", visit.getPortal()._name.c_str(), active );
            }

            static AutomationStepReadiness visitPortals( IAutomationStepContext& context, const AutomationStep& step, InputSubsystem& input )
            {
                MinigameSubsystem* const pFlow = GameInstanceSubsystem::findSubsystem<MinigameSubsystem>();
                if ( pFlow == nullptr )
                    return giveUp( context, step, AutomationFailureType::Assertion, "no game is running" );
                const Visit* const pHeld = static_cast<const Visit*>( context.findHeldStepState( step ) );
                if ( pHeld == nullptr )
                {
                    unique_ptr<Visit> pFirst                    = make_unique<Visit>();
                    pFirst->_params                             = step.readValidatedProperties<VisitMinigamePortalsStepParams>();
                    pFirst->_hubPath                            = readActiveScenePath();
                    expected<vector<MinigameDef>> listCollected = collectVisitedPortals( *pFlow, pFirst->_params._except );
                    if ( listCollected.has_value() == false )
                        return giveUp( context, step, AutomationFailureType::Assertion, "%#", listCollected.error() );
                    pFirst->_listPortal = std::move( *listCollected );
                    return startPortal( context, step, input, std::move( pFirst ) );
                }
                const AutomationStepReadiness readiness = waitPhase( context, step, input, *pHeld );
                if ( readiness != AutomationStepReadiness::Run )
                    return readiness;
                // 놓인 상태는 이 함수가 돌아올 때까지 산다(`IAutomationStepState`) — 다음 국면의 상태로 베낀다.
                unique_ptr<Visit> pNext = make_unique<Visit>( *pHeld );
                switch ( pHeld->_phase )
                {
                    case VisitPhase::Enter:
                    {
                        expectActiveScene( context, step, *pHeld, pHeld->getPortal()._map.get() );
                        pNext->_phase = VisitPhase::Assets;
                        return holdPhase( context, step, input, std::move( pNext ) );
                    }
                    case VisitPhase::Assets:
                    {
                        if ( pFlow->leave() == false )
                            return giveUp( context, step, AutomationFailureType::Assertion, "minigame '%#' refused to be left (see the log)", pHeld->getPortal()._name.c_str() );
                        pNext->_phase = VisitPhase::Leave;
                        return holdPhase( context, step, input, std::move( pNext ) );
                    }
                    case VisitPhase::Refused:
                    {
                        pNext->_phase = VisitPhase::Stay; // 트리거가 맡긴 진입은 다음 `update` 가 처리한다 — 그 뒤에 들어가지 않았는지 본다
                        return holdPhase( context, step, input, std::move( pNext ) );
                    }
                    case VisitPhase::Leave:
                    {
                        expectActiveScene( context, step, *pHeld, pHeld->_hubPath );
                        pNext->_phase = VisitPhase::Stay;
                        return holdPhase( context, step, input, std::move( pNext ) );
                    }
                    case VisitPhase::Stay:
                    {
                        expectNoMinigame( context, step, *pHeld );
                        break;
                    }
                }
                ++pNext->_portalIndex;
                if ( pNext->_portalIndex < pNext->_listPortal.size() )
                    return startPortal( context, step, input, std::move( pNext ) );
                SW_LOG_INFO_ID( "Automation.PortalsVisited", "[Scenario] %# visited %# minigame portals", step.describe(), pNext->_listPortal.size() );
                return AutomationStepReadiness::Run;
            }
        };
    } // namespace

    SW_AUTOMATION_STEP( visitMinigamePortals, "VisitMinigamePortals", &MinigamePortalAutomationStepsInternal::runNothing, AutomationStepSchema::of<VisitMinigamePortalsStepParams>(),
                        AutomationStepDesc{}.withStepReadiness( &MinigamePortalAutomationStepsInternal::visitPortals ).withWallBudget( MinigamePortalAutomationStepsInternal::kVisitWallBudget ), Simulation );
} // namespace sw

#include "MinigamePortalAutomationSteps.cpp.gen.inl"
