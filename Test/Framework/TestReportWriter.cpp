#include "pch.h"

#include "Framework/TestReportWriter.h"

#include "Core/Container/EnumArray.h"
#include "Core/Serialization/JSONWriter.h"

#include "sw/config/AutomationReportKeys.gen.h"

namespace sw
{
    TestReportWriter::TestReportWriter( JSONWriter& writer, TestReportType type )
        : _writer{ writer }
    {
        _writer.beginObject();
        _writer.key( AutomationReportKey::kSchemaVersion );
        _writer.valueUint( kReportSchemaVersion );
        _writer.key( AutomationReportKey::kType );
        _writer.valueString( getTypeName( type ) );
        _writer.key( AutomationReportKey::kRun );
        _writer.beginObject();
    }

    const utf8* TestReportWriter::getTypeName( TestReportType type )
    {
        static constexpr auto kArrName = EnumArray<TestReportType, const utf8*>::makeKeyed( {
            {      TestReportType::UnitTest,       "UnitTest"},
            {      TestReportType::Scenario,       "Scenario"},
            {TestReportType::ScenarioParent, "ScenarioParent"},
        } );
        return kArrName[type];
    }

    void TestReportWriter::beginItems()
    {
        _writer.endObject();
        _writer.key( AutomationReportKey::kItems );
        _writer.beginArray();
    }

    void TestReportWriter::beginItem( const TestReportItem& item )
    {
        _writer.beginObject();
        _writer.key( AutomationReportKey::kName );
        _writer.valueString( item._name );
        _writer.key( AutomationReportKey::kResult );
        _writer.valueString( item._result );
        _writer.key( AutomationReportKey::kFailureType );
        _writer.valueString( item._failureType );
        _writer.key( AutomationReportKey::kReason );
        _writer.valueString( item._reason );
        _writer.key( AutomationReportKey::kMilliseconds );
        _writer.valueUint( item._milliseconds );
        _writer.key( AutomationReportKey::kFailures );
        _writer.beginArray();
        if ( item._pListFailure != nullptr )
        {
            for ( const string& failure : *item._pListFailure )
            {
                _writer.valueString( failure );
            }
        }
        _writer.endArray();
    }

    void TestReportWriter::endItem()
    {
        _writer.endObject();
    }

    void TestReportWriter::finish()
    {
        _writer.endArray();
        _writer.endObject();
    }
} // namespace sw
