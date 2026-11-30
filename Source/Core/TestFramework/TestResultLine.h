/**
 * @file TestResultLine.h
 * @brief 실행기의 끝 줄(`TEST_RESULT=` · `SCENARIO_RESULT=` · `EDITOR_TEST_RESULT=`) 쓰기와 읽기입니다. 단위 실행기(`TestRunner`) · 시나리오 부모(`AutomationPerBackend`) ·
 *        에디터 자체 테스트(`EditorSelfTestRunner`)가 같은 꼴을 씁니다.
 * @details 꼴은 `<종류>_RESULT=<결과> <이름>=<수> …` 하나다(`WINDOWS_OK=` 와 같은 꼴 — 출력을 잘라 본 쪽도 결과를 읽는다). 파이썬 쪽 읽기는 `Scripts/common/log_lines.py` 하나다.
 *          GoogleTest 는 끝 요약을 사람이 읽는 글로만 내고, 언리얼 Automation 은 결과를 보고 JSON 으로만 낸다 — 여기서는 보고가 없는 끝(크래시 · 시한)도 읽히게 줄 하나를 더 낸다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"
#include "Core/String/StringUtil.h"
#include "Core/String/formatString.h"

#include <cstring>
#include <initializer_list>

namespace sw::test
{
    /** @brief 끝 줄을 낸 실행기입니다. 줄의 앞말을 정합니다. */
    enum class TestResultKind : uint8
    {
        Test,       ///< `TEST_RESULT=` — 단위 실행기
        Scenario,   ///< `SCENARIO_RESULT=` — 시나리오 부모
        EditorTest, ///< `EDITOR_TEST_RESULT=` — 에디터 자체 테스트(에디터 프레임에서 돈 `TestRunner` 실행을 에디터 로그에 남긴다)
    };

    /** @struct TestResultLine @brief 끝 줄 하나의 쓰기 · 읽기입니다(전부 static). */
    struct TestResultLine
    {
        /** @brief 끝 줄의 `<이름>=<수>` 칸 하나입니다. */
        struct Count
        {
            const utf8* _pName;
            uint32      _value;
        };

        static constexpr const utf8* getPrefix( TestResultKind kind )
        {
            switch ( kind )
            {
                case TestResultKind::Test:
                    return "TEST_RESULT=";
                case TestResultKind::Scenario:
                    return "SCENARIO_RESULT=";
                case TestResultKind::EditorTest:
                    return "EDITOR_TEST_RESULT=";
            }
            return "";
        }

        /** @brief @p pBuffer 에 끝 줄을 씁니다(줄바꿈 없이). 할당 · 잠금이 없다 — 멈춘 케이스를 끊는 감시 스레드도 부른다. */
        static void format( utf8* pBuffer, uint32 capacity, TestResultKind kind, const utf8* pResult, std::initializer_list<Count> listCount ) noexcept
        {
            formatstring( pBuffer, capacity, "%#%#", getPrefix( kind ), pResult );
            for ( const Count& count : listCount )
            {
                const uint32 used = static_cast<uint32>( std::strlen( pBuffer ) );
                formatstring( pBuffer + used, capacity - used, " %#=%#", count._pName, count._value );
            }
        }

        /** @brief @p output 의 마지막 끝 줄(앞말부터 줄 끝까지)입니다. 로그 머리가 붙은 줄에서도 찾는다. 없으면(크래시 · 옛 실행 파일) 빈 글입니다. */
        static string_view findLast( string_view output )
        {
            size_t at = string_view::npos;
            for ( const TestResultKind kind : { TestResultKind::Test, TestResultKind::Scenario, TestResultKind::EditorTest } )
            {
                const string_view prefix = getPrefix( kind );
                for ( size_t found = output.rfind( prefix ); found != string_view::npos; found = found == 0 ? string_view::npos : output.rfind( prefix, found - 1 ) )
                {
                    // 앞 글자가 대문자 · `_` 면 다른 앞말의 꼬리다(`EDITOR_TEST_RESULT=` 안의 `TEST_RESULT=`).
                    const utf8 before = found == 0 ? ' ' : output[found - 1];
                    if ( ( before >= 'A' && before <= 'Z' ) || before == '_' )
                        continue;
                    if ( at == string_view::npos || found > at )
                        at = found;
                    break;
                }
            }
            if ( at == string_view::npos )
                return {};
            const size_t end = output.find( '\n', at );
            return StringUtil::trim( output.substr( at, end == string_view::npos ? string_view::npos : end - at ) );
        }
    };
} // namespace sw::test
