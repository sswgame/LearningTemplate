#include "pch.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationStepRegistry.h"

#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Rendering/Renderer/Interface/IEngineRenderer.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( AutomationStepRegistration::getEntries, const AutomationStepRegistration, "AutomationStepRegistry", RegistrationOrder::Insertion )
    SW_DEFINE_REGISTRATION_LIST( AutomationBlocker::getEntries, const AutomationBlocker, "AutomationBlocker", RegistrationOrder::Insertion )
    SW_DEFINE_REGISTRATION_LIST( AutomationScenarioResetRegistration::getEntries, const AutomationScenarioResetRegistration, "AutomationScenarioResetRegistry", RegistrationOrder::Insertion )

    AutomationWaitingCondition AutomationBlocker::findWaiting( AutomationBlockScope scope )
    {
        // `Finish` · `RenderStable` 은 넓은 범위에 들지 않는다(enum 순서가 그 아래다) — 같은 범위만 본다.
        const bool bExactScope = scope == AutomationBlockScope::Finish || scope == AutomationBlockScope::RenderStable;
        for ( const AutomationBlocker* pBlocker : getEntries().getItems() )
        {
            const bool bInScope = bExactScope ? pBlocker->_scope == scope : pBlocker->_scope >= scope;
            if ( bInScope == false )
                continue;
            const AutomationReadiness readiness = pBlocker->_pReadiness();
            if ( readiness.isWaiting() )
                return AutomationWaitingCondition{ pBlocker->_pName, readiness.getWhat(), readiness.getProgress() };
        }
        return AutomationWaitingCondition{};
    }

    string AutomationBlocker::describeActiveBlockers()
    {
        StringBuilder<constant::buffer::kMax256> text;
        for ( const AutomationBlocker* pBlocker : AutomationBlocker::getEntries().getItems() )
        {
            if ( pBlocker->_scope == AutomationBlockScope::RenderStable )
                continue; // 정착 조건은 그것을 기다리는 사진 단계만 막는다 — 그 단계의 대기 까닭(`holdForRenderStable`)이 이름 · 진척을 찍는다
            const AutomationReadiness readiness = pBlocker->_pReadiness();
            if ( readiness.isWaiting() == false )
                continue;
            if ( text.size() != 0 )
                text.append( ", " );
            text.appendFormat( "%# (%#, progress %#)", pBlocker->_pName, readiness.getWhat(), readiness.getProgress() );
        }
        return text.size() == 0 ? string( "none" ) : text.toString();
    }

    expected<void> AutomationBlocker::configureConditions( const map<string, float64>& mapThreshold )
    {
        for ( const AutomationBlocker* pBlocker : AutomationBlocker::getEntries().getItems() )
        {
            if ( pBlocker->_pConfigure == nullptr )
                continue;
            const auto thresholdIt = mapThreshold.find( string_view( pBlocker->_pName ) );
            if ( thresholdIt == mapThreshold.end() )
                return unexpected( Error{ ErrorType::NotFound, "Config/Dev/DevConfig.json:_scenarioRun _mapConditionThreshold needs an entry for the registered condition", pBlocker->_pName } );
            expected<void> configured = pBlocker->_pConfigure( thresholdIt->second );
            if ( configured.has_value() == false )
                return configured;
        }
        return {};
    }

    bool AutomationBlocker::isReadyForCapture( const GameObjectManager* pManager )
    {
        return findWaiting( AutomationBlockScope::Capture ).isWaiting() == false && countPendingCaptureJobs( pManager ) == 0;
    }

    uint32 AutomationBlocker::countPendingCaptureJobs( const GameObjectManager* pManager )
    {
        const IEngineRenderer* const pEngineRenderer = engine::EngineScopeUtil::findSubsystem<IEngineRenderer>();
        return pEngineRenderer != nullptr ? pEngineRenderer->countPendingCaptureJobs( pManager ) : 0u;
    }

    uint32 AutomationScenarioResetRegistry::resetAll()
    {
        const RegistrationList<const AutomationScenarioResetRegistration>& registrations = AutomationScenarioResetRegistration::getEntries();
        for ( uint32 index = 0; index < registrations.getCount(); ++index )
        {
            const AutomationScenarioResetRegistration* pRegistration = registrations.getAt( index );
            SW_LOG_INFO_ID( "AutomationScenarioReset.StageReset", "[Scenario] stage reset: %#", pRegistration->_pName );
            pRegistration->_pFunction();
        }
        return registrations.getCount();
    }
} // namespace sw
