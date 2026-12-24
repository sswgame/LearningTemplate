#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationLogPolicy.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationRunnerParams.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationStepRegistry.h"

namespace sw
{
    namespace
    {
        /** @brief @p listID 에 @p id 가 있으면 true 입니다. 로그 줄마다 잠금 안에서 부르므로 `string` 을 만들지 않고 글 보기로 견준다. */
        bool containsID( const vector<string>& listID, string_view id )
        {
            return ContainerUtil::containsIf( listID, [&]( const string& candidate )
            { return string_view( candidate ) == id; } );
        }
    } // namespace

    void AutomationLogPolicy::prepare( const AutomationScenario& scenario )
    {
        // 목록은 잠금 밖에서 짓고 바꿔 넣기만 잠근다 — 단계 읽기가 로그를 남겨도 이 잠금을 쥔 채 로거에 들어가지 않는다.
        vector<string> listAllowedID;
        for ( const AutomationAttribute& allowed : scenario.getTestParams()._listAllowedLog )
        {
            if ( allowed._name.empty() == false )
                listAllowedID.push_back( allowed._name );
        }
        vector<string> listExpectedID;
        for ( const AutomationStep& step : scenario.getSteps() )
        {
            // 나올 로그를 선언하는 단계(`_pDeclaredLog`)가 그 id 를 준다.
            const AutomationStepRegistration* pRegistration = AutomationStepRegistry::find( step._kind );
            optional<string>                  id            = pRegistration != nullptr && pRegistration->_pDeclaredLog != nullptr ? pRegistration->_pDeclaredLog( step ) : optional<string>{};
            if ( id.has_value() )
                listExpectedID.push_back( std::move( *id ) );
        }
        ScopedLock<mutex> lock{ _mutex };
        _listExpectedID = std::move( listExpectedID );
        _listAllowedID  = std::move( listAllowedID );
    }

    void AutomationLogPolicy::clear()
    {
        ScopedLock<mutex> lock{ _mutex };
        _listExpectedID.clear();
        _listAllowedID.clear();
    }

    bool AutomationLogPolicy::isRunnerMessage( string_view message )
    {
        return StringUtil::startsWith( message, kRunnerPrefix );
    }

    bool AutomationLogPolicy::isDeclaredIDLocked( string_view id ) const
    {
        if ( id.empty() )
            return false;
        for ( const utf8* pRunnerID : kArrRunnerDeclaredID )
        {
            if ( string_view( pRunnerID ) == id )
                return true;
        }
        return containsID( _listExpectedID, id );
    }

    LogCheckResult AutomationLogPolicy::classify( LogLevel level, string_view id ) const
    {
        if ( LogCheck::isCheckedLevel( level ) == false )
            return LogCheckResult::NotChecked;
        ScopedLock<mutex> lock{ _mutex };
        const bool        bDeclared = isDeclaredIDLocked( id );
        const bool        bAllowed  = id.empty() == false && containsID( _listAllowedID, id );
        return LogCheck::classify( level, id, bDeclared, bAllowed );
    }

    void AutomationLogPolicy::evaluate( LogLevel level, string_view id, string_view message, AutomationLogCheckResult& inoutResult ) const
    {
        const LogCheckResult result = classify( level, id );
        if ( result == LogCheckResult::Allowed )
        {
            if ( containsID( inoutResult._listAllowedID, id ) == false )
                inoutResult._listAllowedID.emplace_back( id );
            return;
        }
        if ( LogCheck::isFailure( result ) == false )
            return;
        const bool bMissingID = result == LogCheckResult::MissingID;
        if ( bMissingID )
            ++inoutResult._missingIDCount;
        else
            ++inoutResult._notAllowedCount;
        StringBuilder<constant::buffer::kMax256> line;
        line.append( level == LogLevel::Error ? "[Error] " : "[Warning] " );
        if ( bMissingID )
            line.append( "(no log id)" );
        else
            line.appendFormat( "(id=%#)", id );
        line.appendFormat( " %#", message );
        inoutResult._listUnhandled.emplace_back( line.view() );
    }
} // namespace sw
