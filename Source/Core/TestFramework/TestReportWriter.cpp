#include "pch.h"

#include "Core/TestFramework/TestReportWriter.h"

#include "Core/Container/EnumArray.h"
#include "Core/Serialization/JSONWriter.h"

#include "sw/config/AutomationReportKeys.gen.h"

namespace sw
{
    TestReportWriter::TestReportWriter( JSONWriter& writer, TestReportKind kind )
        : _writer{ writer }
    {
        _writer.beginObject();
        _writer.key( AutomationReportKey::kSchemaVersion );
        _writer.valueUint( kReportSchemaVersion );
        _writer.key( AutomationReportKey::kKind );
        _writer.valueString( getKindName( kind ) );
        _writer.key( AutomationReportKey::kRun );
        _writer.beginObject();
    }

    const utf8* TestReportWriter::getKindName( TestReportKind kind )
    {
        static constexpr auto kArrName = makeKeyedEnumTable<TestReportKind, const utf8*>( {
            {      TestReportKind::UnitTest,       "UnitTest"},
            {      TestReportKind::Scenario,       "Scenario"},
            {TestReportKind::ScenarioParent, "ScenarioParent"},
        } );
        return kArrName[kind];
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
        _writer.key( AutomationReportKey::kFailureKind );
        _writer.valueString( item._failureKind );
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
