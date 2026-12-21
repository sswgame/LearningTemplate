#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/TestRunOutputParser.h"

#include "Core/Base/CharUtil.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/Container/unordered_map.h"
#include "Core/Log/ParsedLogLine.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/DevToolsArguments.h"

#include "Engine/CoreSubsystems/EngineDevArguments.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestResultLine.h"

namespace sw
{
    namespace
    {
        struct TestRunOutputParserInternal
        {
            static constexpr string_view kRepeatPrefix = "Repeating all tests (iteration ";

            /** @brief 케이스 이름 형태(`이름.이름` — 영문자 · 숫자 · 밑줄, 점 하나, 매개변수 케이스의 `/번호`)인지입니다. */
            static bool isCaseName( string_view text )
            {
                const size_t dot                  = text.find( '.' );
                const bool   bMalformedDottedName = dot == string_view::npos || dot == 0 || dot + 1 >= text.size() || text.find( '.', dot + 1 ) != string_view::npos;
                if ( bMalformedDottedName )
                    return false;
                for ( const utf8 character : text )
                {
                    const bool bWordCharacter = CharUtil::isAlphaNumeric( character ) || CharUtil::isAnyOf( character, "_./" );
                    if ( bWordCharacter == false )
                        return false;
                }
                return true;
            }

            /** @brief 끝 줄의 `이름 (12.34 ms)` 에서 이름과 시간을 나눕니다. */
            static void splitNameAndTime( string_view rest, string& outName, float32& outMilliseconds )
            {
                outMilliseconds        = 0.0f;
                const size_t openParen = rest.find( " (" );
                outName                = string( openParen == string_view::npos ? rest : rest.substr( 0, openParen ) );
                if ( openParen == string_view::npos )
                    return;
                const string_view timeText = rest.substr( openParen + 2 );
                const size_t      space    = timeText.find( ' ' );
                if ( space != string_view::npos )
                    (void)StringUtil::parseFloat( timeText.substr( 0, space ), outMilliseconds ); // 시간이 읽히지 않으면 0 — 결과 판정에는 쓰지 않는다
            }

            /** @brief 같은 반복의 같은 이름 줄을 찾고 없으면 더합니다. */
            static TestRunCaseResult& getOrCreateResult( vector<TestRunCaseResult>& inoutListResult, unordered_map<string, size_t>& inoutMapIndex, const string& name, uint32 iteration )
            {
                // 전체 단위 테스트 출력은 케이스가 수천이라 줄마다 결과 목록을 선형으로 찾으면 케이스 수의 제곱이다 — 반복마다 이름 → 자리 표로 찾는다.
                const auto [itIndex, bAdded] = inoutMapIndex.try_emplace( name, inoutListResult.size() );
                if ( bAdded == false )
                    return inoutListResult[itIndex->second];
                TestRunCaseResult result;
                result._name      = name;
                result._iteration = iteration;
                inoutListResult.push_back( std::move( result ) );
                return inoutListResult.back();
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    const utf8* TestRunCaseResult::getStateText() const
    {
        switch ( _state )
        {
            case TestRunCaseState::Passed:
                return "OK";
            case TestRunCaseState::Skipped:
                return "SKIPPED";
            case TestRunCaseState::Failed:
                return "FAILED";
            case TestRunCaseState::Running:
                break;
        }
        return "DID NOT FINISH";
    }

    void TestRunOutputParser::collectResults( const vector<string>& listLine, vector<TestRunCaseResult>& outListResult )
    {
        outListResult.clear();
        uint32 iteration = 1;

        unordered_map<uint32, unordered_map<string, size_t>> mapIndexByIteration;
        for ( const string& rawLine : listLine )
        {
            const string_view line = StringUtil::trim( rawLine );
            if ( StringUtil::startsWith( line, TestRunOutputParserInternal::kRepeatPrefix ) )
            {
                const string_view rest  = line.substr( TestRunOutputParserInternal::kRepeatPrefix.size() );
                const size_t      space = rest.find( ' ' );
                uint64            value{ 0 };
                if ( space != string_view::npos && StringUtil::parseUint64( rest.substr( 0, space ), value ) )
                    iteration = static_cast<uint32>( value );
                continue;
            }

            TestRunCaseState state{ TestRunCaseState::Running };
            string_view      rest;
            if ( StringUtil::startsWith( line, test::kCaseRunLinePrefix ) )
            {
                rest = line.substr( test::kCaseRunLinePrefix.size() );
            }
            else if ( StringUtil::startsWith( line, test::kCasePassedLinePrefix ) )
            {
                state = TestRunCaseState::Passed;
                rest  = line.substr( test::kCasePassedLinePrefix.size() );
            }
            else if ( StringUtil::startsWith( line, test::kCaseFailedLinePrefix ) )
            {
                state = TestRunCaseState::Failed;
                rest  = line.substr( test::kCaseFailedLinePrefix.size() );
            }
            else if ( StringUtil::startsWith( line, test::kCaseSkippedLinePrefix ) )
            {
                state = TestRunCaseState::Skipped;
                rest  = line.substr( test::kCaseSkippedLinePrefix.size() );
            }
            else
            {
                continue;
            }

            string  name;
            float32 milliseconds{ 0.0f };
            TestRunOutputParserInternal::splitNameAndTime( rest, name, milliseconds );
            // 요약 블록의 FAILED 줄("[  FAILED  ] 3 tests, listed below:")은 케이스 이름이 아니다.
            if ( TestRunOutputParserInternal::isCaseName( name ) == false )
                continue;
            TestRunCaseResult& result = TestRunOutputParserInternal::getOrCreateResult( outListResult, mapIndexByIteration[iteration], name, iteration );
            // 실패가 한 번 적힌 케이스는 뒤의 요약 줄이 OK 로 덮지 않는다(같은 반복 안에서는 끝 줄이 하나다).
            if ( result._state != TestRunCaseState::Failed )
                result._state = state;
            if ( milliseconds > 0.0f )
                result._milliseconds = milliseconds;
        }
    }

    string_view TestRunOutputParser::findSuiteName( string_view caseName )
    {
        const size_t dot = caseName.find( '.' );
        return dot == string_view::npos ? caseName : caseName.substr( 0, dot );
    }

    vector<string> TestRunOutputParser::makeScenarioArguments( string_view scenarioPath, string_view backendFlag )
    {
        StringBuilder<constant::buffer::kMax256> argumentBuilder;
        argumentBuilder.appendFormat( "/%#", scenarioPath );
        const bool     bEditor = argumentBuilder.view().find( "/automation/editor/" ) != string_view::npos;
        vector<string> listArgument;
        if ( backendFlag.empty() == false )
        {
            argumentBuilder.clear();
            argumentBuilder.appendFormat( "-%#", backendFlag );
            listArgument.push_back( argumentBuilder.toString() );
        }
        if ( bEditor )
        {
            argumentBuilder.clear();
            argumentBuilder.appendFormat( "-%#", EngineDevArguments::kEnableEditor._pSpelling );
            listArgument.push_back( argumentBuilder.toString() );
        }
        argumentBuilder.clear();
        argumentBuilder.appendFormat( "-%#=%#", EngineDevArguments::kScenario._pSpelling, scenarioPath );
        listArgument.push_back( argumentBuilder.toString() );
        argumentBuilder.clear();
        argumentBuilder.appendFormat( "-%#", CommandLine::getArgumentSpelling( CommandLineArgument::UNATTENDED ) );
        listArgument.push_back( argumentBuilder.toString() );
        return listArgument;
    }

    uint32 TestRunOutputParser::countUndeclaredErrorLines( const vector<string>& listLine )
    {
        uint32        count{ 0 };
        int64         declared{ 0 };
        ParsedLogLine parsed;
        for ( const string& line : listLine )
        {
            if ( StringUtil::startsWith( line, test::kDeclaredErrorLinesPrefix ) )
            {
                const string_view number = string_view{ line }.substr( test::kDeclaredErrorLinesPrefix.size() );
                if ( StringUtil::parseInt64( number.substr( 0, number.find( ' ' ) ), declared ) == false )
                    declared = 0; // 모양이 다르면 빼지 않는다(모두 센다)
                continue;
            }
            if ( ParsedLogLine::tryParse( line, parsed ) && parsed._level == LogLevel::Error )
                ++count;
        }
        return static_cast<int64>( count ) > declared ? count - static_cast<uint32>( declared ) : 0;
    }

    string_view TestRunOutputParser::findResultLine( const vector<string>& listLine )
    {
        for ( auto it = listLine.rbegin(); it != listLine.rend(); ++it )
        {
            const string_view line = test::TestResultLine::findLast( *it );
            if ( line.empty() == false )
                return line;
        }
        return {};
    }

    vector<string> TestRunOutputParser::makeUnitTestArguments( string_view filter )
    {
        StringBuilder<constant::buffer::kMax64> testArgument;
        testArgument.appendFormat( "-%#", DevToolsArguments::kTest._pSpelling );
        StringBuilder<constant::buffer::kMax256> filterArgument;
        filterArgument.appendFormat( "-%#=%#", DevToolsArguments::kTestFilter._pSpelling, filter );
        return { testArgument.toString(), filterArgument.toString() };
    }
} // namespace sw
