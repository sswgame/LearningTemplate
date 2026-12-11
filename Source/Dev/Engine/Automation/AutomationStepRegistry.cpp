#include "pch.h"

#include "Dev/Engine/Automation/AutomationStepRegistry.h"

#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Serialization/JSON/JSONDocument.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( AutomationStepRegistration::getEntries, const AutomationStepRegistration, "AutomationStepRegistry", RegistrationOrder::Insertion, true )
    SW_DEFINE_REGISTRATION_LIST( AutomationBlocker::getEntries, const AutomationBlocker, "AutomationBlocker", RegistrationOrder::Insertion, true )

    namespace
    {
        struct AutomationStepRegistryInternal
        {
            /** @brief @p isInScope 가 고른 조건 가운데 지금 진행 중인 첫 조건입니다. 해당 없음 · 준비됨은 막지 않는다. */
            template <typename TScopeFilter>
            static AutomationWaitingCondition findWaiting( TScopeFilter isInScope )
            {
                for ( const AutomationBlocker* pBlocker : AutomationBlocker::getEntries().getItems() )
                {
                    if ( isInScope( pBlocker->_scope ) == false )
                        continue;
                    const AutomationReadiness readiness = pBlocker->_pReadiness();
                    if ( readiness.isWaiting() )
                        return AutomationWaitingCondition{ pBlocker->_pName, readiness.getWhat(), readiness.getProgress() };
                }
                return AutomationWaitingCondition{};
            }

            /** @brief @p minimumScope 이상(넓은 범위가 좁은 범위를 포함)인 조건 가운데 지금 막는 것입니다. `Finish` · `RenderStable` 은 어느 범위에도 들지 않는다(enum 순서가 그 아래다). */
            static AutomationWaitingCondition findBlocking( AutomationBlockScope minimumScope )
            {
                return findWaiting( [minimumScope]( AutomationBlockScope scope )
                { return scope >= minimumScope; } );
            }

            /** @brief 범위가 정확히 @p scope 인 조건 가운데 지금 막는 것입니다(`Finish` · `RenderStable`). */
            static AutomationWaitingCondition findExactly( AutomationBlockScope exactScope )
            {
                return findWaiting( [exactScope]( AutomationBlockScope scope )
                { return scope == exactScope; } );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool AutomationBlocker::isStartBlocked()
    {
        return AutomationStepRegistryInternal::findBlocking( AutomationBlockScope::Start ).isWaiting();
    }

    AutomationWaitingCondition AutomationBlocker::findCaptureBlocker()
    {
        return AutomationStepRegistryInternal::findBlocking( AutomationBlockScope::Capture );
    }

    AutomationWaitingCondition AutomationBlocker::findClockHolder()
    {
        return AutomationStepRegistryInternal::findBlocking( AutomationBlockScope::Clock );
    }

    AutomationWaitingCondition AutomationBlocker::findFinishBlocker()
    {
        return AutomationStepRegistryInternal::findExactly( AutomationBlockScope::Finish );
    }

    AutomationWaitingCondition AutomationBlocker::findStabilityCondition()
    {
        return AutomationStepRegistryInternal::findExactly( AutomationBlockScope::RenderStable );
    }

    AutomationWaitingCondition AutomationBlocker::findTimedStabilityCondition()
    {
        return AutomationStepRegistryInternal::findExactly( AutomationBlockScope::RenderStableTimed );
    }

    string AutomationBlocker::describeActiveBlockers()
    {
        StringBuilder<constant::buffer::kMax256> text;
        for ( const AutomationBlocker* pBlocker : AutomationBlocker::getEntries().getItems() )
        {
            if ( pBlocker->_scope == AutomationBlockScope::RenderStable || pBlocker->_scope == AutomationBlockScope::RenderStableTimed )
                continue; // 정착 조건은 그것을 기다리는 사진 단계만 막는다 — 그 단계의 대기 까닭(`holdForRenderStable`)이 이름 · 진척을 찍는다
            const AutomationReadiness readiness = pBlocker->_pReadiness();
            if ( readiness.isWaiting() == false )
                continue;
            if ( text.size() != 0 )
                text.append( ", " );
            text.appendFormat( "%# (%#, progress %#)", pBlocker->_pName, readiness.getWhat(), readiness.getProgress() );
        }
        return text.size() == 0 ? string( "none" ) : string( text.view() );
    }

    expected<void> AutomationBlocker::configureConditions( const map<string, float64>& mapThreshold )
    {
        for ( const AutomationBlocker* pBlocker : AutomationBlocker::getEntries().getItems() )
        {
            if ( pBlocker->_pConfigure == nullptr )
                continue;
            const auto thresholdIt = mapThreshold.find( string( pBlocker->_pName ) );
            if ( thresholdIt == mapThreshold.end() )
                return unexpected( Error{ ErrorKind::NotFound, "Config/Dev/DevConfig.json:_scenarioRun _mapConditionThreshold needs an entry for the registered condition", pBlocker->_pName } );
            expected<void> configured = pBlocker->_pConfigure( thresholdIt->second );
            if ( configured.has_value() == false )
                return configured;
        }
        return {};
    }
} // namespace sw
