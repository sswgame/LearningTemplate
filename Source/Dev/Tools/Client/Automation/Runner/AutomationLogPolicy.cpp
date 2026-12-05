#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationLogPolicy.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Automation/AutomationRunnerParams.h"
#include "Dev/Engine/Automation/AutomationScenario.h"

namespace sw
{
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
            if ( step._kind != "ExpectLog" )
                continue;
            const expected<AutomationExpectLogParams> params  = step.readProperties<AutomationExpectLogParams>();
            const bool                                bAbsent = params.has_value() && params->_count.has_value() && *params->_count == 0;
            if ( bAbsent )
                continue;                                   // count="0" 은 단언이지 선언이 아니다
            const string& id = *step.findAttribute( "id" ); // 검사 함수가 id 를 요구했다
            if ( id.empty() == false )
                listExpectedID.push_back( id );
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

    bool AutomationLogPolicy::isExemptMessage( string_view message )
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
        return VectorUtil::containsIf( _listExpectedID, [&]( const string& expected )
        { return string_view( expected ) == id; } );
    }

    LogCheckResult AutomationLogPolicy::classify( LogLevel level, string_view id ) const
    {
        if ( LogCheck::isCheckedLevel( level ) == false )
            return LogCheckResult::NotChecked;
        ScopedLock<mutex> lock{ _mutex };
        const bool        bDeclared = isDeclaredIDLocked( id );
        const bool        bAllowed  = id.empty() == false && VectorUtil::contains( _listAllowedID, string( id ) );
        return LogCheck::classify( level, id, bDeclared, bAllowed );
    }

    void AutomationLogPolicy::evaluate( LogLevel level, string_view id, string_view message, AutomationLogCheckResult& inoutResult ) const
    {
        const LogCheckResult result = classify( level, id );
        if ( result == LogCheckResult::Allowed )
        {
            const string idText{ id };
            VectorUtil::addUnique( inoutResult._listAllowedID, idText );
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
