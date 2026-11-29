#include "pch.h"

#include "DevTools/Client/Automation/Runner/AutomationReportWriter.h"

#include "Core/File/FileUtil.h"
#include "Core/Foundation/Constants.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Reflection/EnumNameCache.h"
#include "Engine/Serialization/JSON/JSONWriter.h"

#include "sw/config/AutomationReportKeys.gen.h"

namespace sw
{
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
                writer.key( AutomationReportKey::kDifferingFraction );
                writer.valueFloat( sample._difference._differingFraction );
                writer.key( AutomationReportKey::kMeanDistance );
                writer.valueFloat( sample._difference._meanDistance );
                writer.key( AutomationReportKey::kLargestDeepRegionPixels );
                writer.valueUint( sample._difference._largestDeepRegionPixels );
                writer.key( AutomationReportKey::kMaxDifferingFraction );
                writer.valueFloat( sample._limits._maxDifferingFraction );
                writer.key( AutomationReportKey::kMaxMeanDistance );
                writer.valueFloat( sample._limits._maxMeanDistance );
                writer.key( AutomationReportKey::kMaxDeepRegionPixels );
                writer.valueUint( sample._limits._maxDeepRegionPixels );
                writer.endObject();
            }
            writer.endArray();
        }

        [[nodiscard]] uint32 toAutomationMilliseconds( float64 seconds )
        {
            return static_cast<uint32>( seconds * static_cast<float64>( constant::time::kMillisecondsPerSecond ) );
        }

        /** @brief `"timeline": { … }` 을 씁니다 — 프레임 종류마다 `<키>Frames` · `<키>Milliseconds`, 단계 앞 대기 중 가장 긴 것은 `slowestWaits[]`. */
        void writeAutomationTimeline( JSONWriter& writer, const AutomationTimeline& timeline )
        {
            writer.key( AutomationReportKey::kTimeline );
            writer.beginObject();
            for ( uint32 kindIndex = 0; kindIndex < AutomationTimeline::kFrameKindCount; ++kindIndex )
            {
                const AutomationFrameKind               kind  = static_cast<AutomationFrameKind>( kindIndex );
                const AutomationTimelineSlice&          slice = timeline.getSlice( kind );
                StringBuilder<constant::buffer::kMax64> keyText;
                keyText.appendFormat( "%#Frames", AutomationTimeline::getKindKey( kind ) );
                writer.key( keyText.view() );
                writer.valueUint( slice._frameCount );
                keyText.clear();
                keyText.appendFormat( "%#Milliseconds", AutomationTimeline::getKindKey( kind ) );
                writer.key( keyText.view() );
                writer.valueUint( toAutomationMilliseconds( slice._seconds ) );
            }
            writer.key( AutomationReportKey::kSlowestWaits );
            writer.beginArray();
            for ( const AutomationSlowWait& wait : timeline.getSlowestWaits() )
            {
                writer.beginObject();
                writer.key( AutomationReportKey::kBeforeStep );
                StringBuilder<constant::buffer::kMax256> textBuilder;
                textBuilder.appendFormat( "%# #%#", wait._stepKind, wait._stepNumber );
                writer.valueString( textBuilder.view() );
                writer.key( AutomationReportKey::kFrame );
                writer.valueUint( wait._frameIndex );
                writer.key( AutomationReportKey::kFrames );
                writer.valueUint( wait._waitedFrameCount );
                writer.key( AutomationReportKey::kMilliseconds );
                writer.valueUint( toAutomationMilliseconds( wait._seconds ) );
                writer.endObject();
            }
            writer.endArray();
            writer.endObject();
        }
    } // namespace
} // namespace sw

namespace sw
{
    AutomationReportWriter::AutomationReportWriter()
        : _reportPath{}
    {
    }

    void AutomationReportWriter::write( const AutomationReportParams& params ) const
    {
        if ( _reportPath.empty() )
            return;
        // 들여쓰기 2 칸 — 행 감시 보고(`AutomationHangPayload::format`)와 같은 모양이고 `records` 가 마지막 멤버다(`readReportRecords`).
        string     json;
        JSONWriter writer{ json, 2 };
        writer.beginObject();
        writer.key( AutomationReportKey::kName );
        writer.valueString( params._scenarioName );
        writer.key( AutomationReportKey::kResult );
        writer.valueString( params._pResultName );
        writer.key( AutomationReportKey::kExitCode );
        writer.valueInt( params._exitCode );
        writer.key( AutomationReportKey::kFrames );
        writer.valueUint( params._frameCount );
        SW_ASSERT( params._pRunResult != nullptr );
        const AutomationRunResult& runResult = *params._pRunResult;
        writer.key( AutomationReportKey::kReason );
        writer.valueString( runResult.getReason() );
        // 판정 값 — 부모(`AutomationPerBackend`) · 스크립트(`scenario_bisect.py` · `linux_verify.py`)가 이 칸으로 끝 줄을 짓는다(로그 문구를 읽지 않는다).
        writer.key( AutomationReportKey::kFailure );
        writer.beginObject();
        writer.key( AutomationReportKey::kKind );
        writer.valueString( runResult.isFailure() ? getEnumName( runResult.getFailureKind() ) : "" );
        writer.key( AutomationReportKey::kReason );
        writer.valueString( runResult.getReason() );
        writer.key( AutomationReportKey::kStep );
        writer.valueString( runResult.getStepLocation() );
        writer.endObject();
        writer.key( AutomationReportKey::kBackend );
        writer.valueString( params._backendName );
        writer.key( AutomationReportKey::kGame );
        writer.valueString( params._gameName );
        writer.key( AutomationReportKey::kStartedAt );
        writer.valueString( params._startedAt );
        writer.key( AutomationReportKey::kStartedAtUnixMs );
        writer.valueInt( params._startedUnixMs );
        writer.key( AutomationReportKey::kWallMilliseconds );
        writer.valueUint( params._wallMilliseconds );
        writer.key( AutomationReportKey::kWallLimitMilliseconds );
        writer.valueUint( params._wallLimitMilliseconds );
        writer.key( AutomationReportKey::kLastStep );
        writer.valueString( params._lastStep );
        writer.key( AutomationReportKey::kReproduce );
        writer.valueString( params._reproduce );
        if ( params._pTimeline != nullptr )
            writeAutomationTimeline( writer, *params._pTimeline );
        writeAutomationReportList( writer, AutomationReportKey::kFailures, params._pListFailure );
        writeAutomationReportList( writer, AutomationReportKey::kUpdatedGoldens, params._pListUpdatedGolden );
        writeAutomationReportList( writer, AutomationReportKey::kNearLimitGoldens, params._pListNearLimitGolden );
        writeAutomationGoldenSamples( writer, params._pListGoldenSample );
        writeAutomationReportList( writer, AutomationReportKey::kUnhandledLogs, params._pListUnhandledLog );
        writeAutomationReportList( writer, AutomationReportKey::kAllowedLogs, params._pListAllowedLog );
        writeAutomationReportList( writer, AutomationReportKey::kMetrics, params._pListMetric );
        writeAutomationReportList( writer, AutomationReportKey::kRecords, params._pListRecord );
        writer.endObject();
        SW_ASSERT( writer.isComplete() );
        json += '\n';
        if ( FileUtil::writeTextFile( _reportPath, json ).has_value() == false )
            SW_LOG_WARNING_ID( "Automation.CouldNotWriteReport", "[Scenario] could not write the report %#", _reportPath.c_str() );
    }
} // namespace sw
