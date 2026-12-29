#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationReportParams.h"

#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Serialization/JSONWriter.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationResult.h"
#include "Dev/Tools/Client/Automation/Scenario/AutomationTimeline.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/JSON/JSONFields.h"

#include "sw/config/AutomationReportKeys.gen.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Framework/TestReportWriter.h"

namespace sw
{
    /** @brief 단계 보고의 `run` 칸 가운데 부모가 읽는 것입니다(`AutomationReportRun::write`). */
    REFLECT()
    struct AutomationReportFileRun
    {
        REFLECT_BODY();

        PROPERTY( Required )
        int32 _exitCode{ 0 };
    };

    /** @brief 단계 보고의 항목 가운데 부모가 읽는 칸입니다(`AutomationReportParams::write`). */
    REFLECT()
    struct AutomationReportFileItem
    {
        REFLECT_BODY();

        PROPERTY()
        string _name{};
        PROPERTY()
        string _failureType{};
        PROPERTY()
        string _reason{};
        PROPERTY( Name = "records", Required )
        vector<AutomationRecord> _listRecord{};
    };

    /** @brief 단계 보고 파일의 뿌리입니다. 키의 정본은 `Config/Dev/AutomationReportKeys.json` 이고, 쓰기와 어긋나면 `AutomationReportTest.WrittenReportReadsBack` 이 진다. */
    REFLECT()
    struct AutomationReportFile
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _type{};
        PROPERTY( Required )
        AutomationReportFileRun _run{};
        PROPERTY( Name = "items", Required )
        vector<AutomationReportFileItem> _listItem{};
    };

    namespace
    {
        /** @brief `"key": [ "a", "b" ]` 한 멤버를 씁니다. @p pListText 가 없거나 비어 있으면 `[]` 입니다. */
        void writeAutomationReportList( JSONWriter& writer, string_view key, const vector<string>* pListText )
        {
            writer.key( key );
            writer.beginArray();
            if ( pListText != nullptr )
            {
                for ( const string& text : *pListText )
                {
                    writer.valueString( text );
                }
            }
            writer.endArray();
        }

        /** @brief `"goldenSamples": [ { golden, 측정값 셋, 상한 셋 } ]` 을 씁니다. 읽는 쪽은 `Scripts/verify/scenario_bisect.py --golden-margins` 다(키 이름을 바꾸지 않는다). */
        void writeAutomationGoldenSamples( JSONWriter& writer, const vector<AutomationGoldenSample>* pListSample )
        {
            writer.key( AutomationReportKey::kGoldenSamples );
            writer.beginArray();
            for ( size_t index = 0; pListSample != nullptr && index < pListSample->size(); ++index )
            {
                const AutomationGoldenSample& sample = ( *pListSample )[index];
                writer.beginObject();
                writer.key( AutomationReportKey::kGolden );
                writer.valueString( sample._goldenID );
                AutomationGoldenUtil::writeDifference( writer, sample._difference );
                AutomationGoldenUtil::writeLimits( writer, sample._limits );
                writer.endObject();
            }
            writer.endArray();
        }

        [[nodiscard]] uint32 toAutomationMilliseconds( Duration time )
        {
            return static_cast<uint32>( time.toMilliseconds() );
        }

        /** @brief `"timeline": { … }` 을 씁니다 — 프레임 종류마다 `<키>Frames` · `<키>Milliseconds`, 단계 앞 대기 중 가장 긴 것은 `slowestWaits[]`, 가장 긴 프레임은 `slowestFrames[]`. */
        void writeAutomationTimeline( JSONWriter& writer, const AutomationTimeline& timeline )
        {
            writer.key( AutomationReportKey::kTimeline );
            writer.beginObject();
            for ( uint32 typeIndex = 0; typeIndex < AutomationTimeline::kFrameTypeCount; ++typeIndex )
            {
                const AutomationFrameType               type  = static_cast<AutomationFrameType>( typeIndex );
                const AutomationTimeline::Slice&        slice = timeline.getSlice( type );
                StringBuilder<constant::buffer::kMax64> keyText;
                keyText.appendFormat( "%#Frames", AutomationTimeline::getTypeKey( type ) );
                writer.key( keyText.view() );
                writer.valueUint( slice._frameCount );
                keyText.clear();
                keyText.appendFormat( "%#Milliseconds", AutomationTimeline::getTypeKey( type ) );
                writer.key( keyText.view() );
                writer.valueUint( toAutomationMilliseconds( slice._time ) );
            }
            const auto writeStep = [&writer]( string_view key, const string& stepType, uint32 stepNumber )
            {
                StringBuilder<constant::buffer::kMax256> stepText;
                if ( stepType.empty() == false )
                    stepText.appendFormat( "%# #%#", stepType, stepNumber );
                writer.key( key );
                writer.valueString( stepText.view() );
            };
            writer.key( AutomationReportKey::kSlowestWaits );
            writer.beginArray();
            for ( const AutomationTimeline::SlowWait& wait : timeline.getSlowestWaits() )
            {
                writer.beginObject();
                writeStep( AutomationReportKey::kBeforeStep, wait._stepType, wait._stepNumber );
                writer.key( AutomationReportKey::kFrame );
                writer.valueUint( wait._frameIndex );
                writer.key( AutomationReportKey::kFrames );
                writer.valueUint( wait._waitedFrameCount );
                writer.key( AutomationReportKey::kMilliseconds );
                writer.valueUint( toAutomationMilliseconds( wait._waited ) );
                writer.endObject();
            }
            writer.endArray();
            writer.key( AutomationReportKey::kSlowestFrames );
            writer.beginArray();
            for ( const AutomationTimeline::SlowFrame& frame : timeline.getSlowestFrames() )
            {
                writer.beginObject();
                writer.key( AutomationReportKey::kType );
                writer.valueString( AutomationTimeline::getTypeKey( frame._type ) );
                writeStep( AutomationReportKey::kStep, frame._stepType, frame._stepNumber );
                writer.key( AutomationReportKey::kFrame );
                writer.valueUint( frame._frameIndex );
                writer.key( AutomationReportKey::kMilliseconds );
                writer.valueUint( toAutomationMilliseconds( frame._time ) );
                writer.key( AutomationReportKey::kLogGapMilliseconds );
                writer.valueUint( toAutomationMilliseconds( frame._logGap._time ) );
                writer.key( AutomationReportKey::kLogGapAfter );
                writer.valueString( frame._logGap._afterLogID );
                writer.key( AutomationReportKey::kLogGapBefore );
                writer.valueString( frame._logGap._beforeLogID );
                writer.endObject();
            }
            writer.endArray();
            writer.endObject();
        }
    } // namespace

    void AutomationReportRun::write( JSONWriter& writer ) const
    {
        writer.key( AutomationReportKey::kBackend );
        writer.valueString( _backend );
        writer.key( AutomationReportKey::kGame );
        writer.valueString( _game );
        writer.key( AutomationReportKey::kStartedAt );
        writer.valueString( _startedAt );
        writer.key( AutomationReportKey::kStartedAtUnixMs );
        writer.valueInt( _startedUnixMs );
        writer.key( AutomationReportKey::kExitCode );
        writer.valueInt( _exitCode );
        writer.key( AutomationReportKey::kWallLimitMilliseconds );
        writer.valueUint( _wallLimitMilliseconds );
        writer.key( AutomationReportKey::kReproduce );
        writer.valueString( _reproduce );
        writer.key( AutomationReportKey::kHang );
        writer.valueBool( _bHang );
    }

    void AutomationReportParams::writeItemTail( JSONWriter& writer, string_view stepLocation ) const
    {
        writer.key( AutomationReportKey::kStep );
        writer.valueString( stepLocation );
        writer.key( AutomationReportKey::kFrames );
        writer.valueUint( _frameCount );
        writer.key( AutomationReportKey::kLastStep );
        writer.valueString( _lastStep );
        writer.key( AutomationReportKey::kOutputFolder );
        writer.valueString( _outputFolder );
        if ( _pTimeline != nullptr )
            writeAutomationTimeline( writer, *_pTimeline );
        writeAutomationReportList( writer, AutomationReportKey::kUpdatedGoldens, _pListUpdatedGolden );
        writeAutomationReportList( writer, AutomationReportKey::kNearLimitGoldens, _pListNearLimitGolden );
        writeAutomationGoldenSamples( writer, _pListGoldenSample );
        writeAutomationReportList( writer, AutomationReportKey::kUnhandledLogs, _pListUnhandledLog );
        writeAutomationReportList( writer, AutomationReportKey::kAllowedLogs, _pListAllowedLog );
        writeAutomationReportList( writer, AutomationReportKey::kMetrics, _pListMetric );
        writer.key( AutomationReportKey::kRecords );
        writer.beginArray();
        for ( size_t index = 0; _pListRecord != nullptr && index < _pListRecord->size(); ++index )
        {
            const AutomationRecord& record = ( *_pListRecord )[index];
            writer.beginObject();
            writer.key( AutomationReportKey::kFrame );
            writer.valueUint( record._frame );
            writer.key( AutomationReportKey::kWatch );
            writer.valueString( record._watch );
            writer.key( AutomationReportKey::kValue );
            writer.valueString( record._value );
            writer.key( AutomationReportKey::kMeasured );
            writer.valueBool( record._bMeasured );
            writer.endObject();
        }
        writer.endArray();
    }

    void AutomationReportParams::write( const AbsolutePath& reportPath ) const
    {
        if ( reportPath.empty() )
            return;
        // 테스트 보고 공통 형식(`TestReportWriter`, 종류 Scenario) — 행 감시 보고(`AutomationHangPayload::format`)와 같은 모양이고 항목은 이 시나리오 하나다.
        string           json;
        JSONWriter       writer{ json, 2 };
        TestReportWriter report{ writer, &TestReportTypes::_pScenario };
        AutomationReportRun{ _backendName, _gameName, _startedAt, _reproduce, _startedUnixMs, _exitCode, _wallLimitMilliseconds, false }.write( writer );
        report.beginItems();
        SW_ASSERT( _pRunResult != nullptr );
        const AutomationRunResult& runResult = *_pRunResult;
        // 판정 값 — 부모(`AutomationPerBackend`) · 스크립트(`scenario_bisect.py` · `linux_verify.py`)가 이 칸으로 끝 줄을 짓는다(로그 문구를 읽지 않는다).
        report.beginItem( TestReportWriter::Item{ _scenarioName, _pResultName, runResult.isFailure() ? EnumNameCache::getEnumName( runResult.getFailureType() ) : "", runResult.getReason(), _wallMilliseconds, _pListFailure } );
        writeItemTail( writer, runResult.getStepLocation() );
        report.endItem();
        report.finish();
        SW_ASSERT( writer.isComplete() );
        json += '\n';
        if ( FileUtil::writeFile( reportPath, json ).has_value() == false )
            SW_LOG_WARNING_ID( "Automation.CouldNotWriteReport", "[Scenario] could not write the report %#", reportPath.c_str() );
    }

    expected<AutomationStageReport> AutomationStageReport::load( const AbsolutePath& reportPath )
    {
        string text;
        if ( FileUtil::readTextFile( reportPath, text ).has_value() == false )
            return unexpected( Error{ Error::Type::NotFound, "could not read the stage report", reportPath.str() } );
        // 다른 판의 앱이 쓴 보고도 온다 — 바깥 문서로 읽어 모르는 칸은 넘긴다.
        JSONDocument document{ TextCase::Exact };
        if ( document.parse( text, reportPath.str() ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the stage report is not JSON", document.getLastError() } );
        vector<string> listIgnoredKey;
        auto [file, bRead]      = JSONFields::readExternal<AutomationReportFile>( document.getRoot(), reportPath.str(), listIgnoredKey );
        const bool bScenarioRun = bRead && file._type == TestReportWriter::getTypeName( &TestReportTypes::_pScenario ) && file._listItem.size() == 1;
        if ( bScenarioRun == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the stage report is not a scenario test report (an older app wrote it - run it again)", reportPath.str() } );
        AutomationReportFileItem& item = file._listItem.front();
        return AutomationStageReport{ std::move( item._name ), std::move( item._failureType ), std::move( item._reason ), std::move( item._listRecord ), file._run._exitCode };
    }
} // namespace sw

#include "AutomationReportParams.cpp.gen.inl"
