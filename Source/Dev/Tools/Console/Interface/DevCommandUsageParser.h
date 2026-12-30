/**
 * @file DevCommandUsageParser.h
 * @brief 개발 명령 사용법 글의 해석기입니다. 받는 인자 개수(`DevCommandRegistration::ArgumentCounts`)와 자동완성(`DevConsoleCompletion`)이 이것 하나를 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    /**
     * @class DevCommandUsageParser
     * @brief 사용법 글을 읽어 @p TBuilder 가 정한 값을 짓습니다. 컴파일 때(개수)와 실행 때(자동완성)가 같은 문법을 읽습니다.
     * @details 첫 낱말은 명령 이름이고 그 뒤가 인자다.
     *          - 낱말 하나가 인자 하나다. `<…>` 안의 공백 · 대괄호는 낱말을 나누지 않는다(`<demo object>`).
     *          - `[ … ]` 묶음은 통째로 뺄 수 있고 겹칠 수 있다(`[build [trustFile]]`).
     *          - 홀로 선 `|` 는 갈래를 나눈다(`on | off | <pass> <draw>`). 맨 바깥 갈래는 명령 이름으로 다시 시작해도 된다. 낱말에 붙은 `|` 는 그 인자가 고르는 값이다(`<on|off>`).
     *          - `<a|b>` 는 그대로 치는 값이고, 값의 설명은 띄어 적는다(`<slot or bag slot>`).
     *          - `...` 로 끝나는 낱말(`<text...>` · `[note...]`)은 하나 이상을, 홀로 선 `...` 은 0 개 이상을 더 받는다.
     *
     *          `TBuilder` 가 낼 것은 다음과 같다. `ArgumentCounts` 의 컴파일 때 계산에 쓰려면 모두 constexpr 이어야 한다.
     *          - `Value` — 지은 값. `Value{}` 는 갈래가 하나도 없는 값이다.
     *          - `makeEmpty()` — 낱말이 없는 갈래 하나
     *          - `makeWord( word, bRepeats )` — 낱말 하나. @p bRepeats 는 `...` 로 끝나는 낱말이다.
     *          - `append( inout, next )` — 낱말 · 묶음을 이어 적는다.
     *          - `addBranch( inout, branch )` — 갈래를 더한다.
     *          - `markBranchHeads( inout )` — 갈래가 둘 이상인 고르기를 다 읽었다.
     */
    class DevCommandUsageParser
    {
    public:
        static constexpr string_view kEllipsis = "...";

        /** @brief 사용법 글 @p usage 의 첫 낱말(명령 이름) 뒤를 읽습니다. 문법에 맞지 않으면 @p outbValid 가 false 이고 돌려준 값은 쓰지 않습니다. */
        template <typename TBuilder>
        [[nodiscard]] static constexpr typename TBuilder::Value parse( string_view usage, bool& outbValid )
        {
            DevCommandUsageParser    parser{ usage };
            typename TBuilder::Value value = parser.parseChoices<TBuilder>( false );
            outbValid                      = parser._bFailed == SW_FALSE && parser.peek() == '\0'; // 남은 글자는 짝 없는 `]` 다
            return value;
        }

    private:
        explicit constexpr DevCommandUsageParser( string_view usage )
            : _usage{ usage }
            , _index{ 0 }
            , _nameLength{ 0 }
            , _bFailed{ SW_FALSE }
        {
            while ( peek() != '\0' && peek() != ' ' )
            {
                ++_index;
            }
            _nameLength = _index;
        }

        /** @brief 읽는 자리에서 @p offset 뒤의 글자입니다. 글 끝을 넘으면 널 문자입니다. */
        constexpr utf8 peek( size_t offset = 0 ) const { return _index + offset < _usage.size() ? _usage[_index + offset] : '\0'; }

        /** @brief 읽는 자리가 명령 이름(뒤가 공백이나 글 끝)이면 건너뛰고 true 입니다. */
        constexpr bool skipName()
        {
            for ( size_t offset = 0; offset < _nameLength; ++offset )
            {
                if ( peek( offset ) != _usage[offset] )
                    return false;
            }
            const utf8 next = peek( _nameLength );
            if ( next != ' ' && next != '\0' )
                return false;
            _index += _nameLength;
            return true;
        }

        constexpr void skipSpaces()
        {
            while ( peek() == ' ' )
            {
                ++_index;
            }
        }

        /** @brief 낱말 하나를 읽습니다. `<…>` 안의 공백 · 대괄호는 낱말의 일부다. */
        template <typename TBuilder>
        constexpr typename TBuilder::Value parseWord()
        {
            const size_t start      = _index;
            int32        angleDepth = 0;
            while ( peek() != '\0' )
            {
                const utf8 ch       = peek();
                const bool bOutside = angleDepth == 0;
                const bool bWordEnd = ch == ' ' || ch == ']';
                if ( bOutside && bWordEnd )
                    break;
                if ( bOutside && ch == '[' )
                    _bFailed = SW_TRUE; // 낱말에 붙은 여는 대괄호(`a[b]`)
                if ( ch == '<' )
                    ++angleDepth;
                if ( ch == '>' )
                    --angleDepth;
                if ( angleDepth < 0 )
                    _bFailed = SW_TRUE; // 짝 없는 `>`
                ++_index;
            }
            const string_view word = _usage.substr( start, _index - start );
            if ( angleDepth != 0 || word.back() == '|' )
                _bFailed = SW_TRUE;                                                                     // 닫지 않은 `<`, 낱말 끝에 붙은 `|`
            const string_view body     = word.back() == '>' ? word.substr( 0, word.size() - 1 ) : word; // `<text...>` 는 닫는 꺾쇠 앞을 본다
            const bool        bRepeats = body.size() >= kEllipsis.size() && body.substr( body.size() - kEllipsis.size() ) == kEllipsis;
            return TBuilder::makeWord( word, bRepeats );
        }

        /** @brief `[ … ]` 묶음을 읽습니다. 통째로 뺄 수 있으니 낱말 없는 갈래를 더합니다. */
        template <typename TBuilder>
        constexpr typename TBuilder::Value parseGroup()
        {
            ++_index;
            typename TBuilder::Value group = parseChoices<TBuilder>( true );
            if ( peek() != ']' )
            {
                _bFailed = SW_TRUE;
                return group;
            }
            ++_index;
            const utf8 next  = peek();
            const bool bEnds = next == '\0' || next == ' ' || next == ']';
            if ( bEnds == false )
                _bFailed = SW_TRUE; // 닫는 대괄호에 붙은 글자(`[a]b`)
            TBuilder::addBranch( group, TBuilder::makeEmpty() );
            return group;
        }

        /** @brief 갈래 하나(낱말 · 대괄호 묶음의 줄)를 읽습니다. 홀로 선 `|` · 닫는 대괄호 · 글 끝에서 멈춥니다. */
        template <typename TBuilder>
        constexpr typename TBuilder::Value parseSequence()
        {
            typename TBuilder::Value sequence = TBuilder::makeEmpty();
            while ( _bFailed == SW_FALSE )
            {
                skipSpaces();
                const utf8 ch = peek();
                if ( ch == '\0' || ch == ']' )
                    break;
                if ( ch == '|' )
                {
                    const utf8 next = peek( 1 );
                    if ( next != ' ' && next != '\0' )
                        _bFailed = SW_TRUE; // 낱말 앞에 붙은 `|`
                    break;
                }
                TBuilder::append( sequence, ch == '[' ? parseGroup<TBuilder>() : parseWord<TBuilder>() );
            }
            return sequence;
        }

        /** @brief 홀로 선 `|` 로 나뉜 갈래를 읽어 합칩니다. @p bInGroup 이 false 면 맨 바깥이라 둘째 갈래부터 명령 이름으로 다시 시작해도 된다. */
        template <typename TBuilder>
        constexpr typename TBuilder::Value parseChoices( bool bInGroup )
        {
            typename TBuilder::Value choices{};
            uint32                   branchCount = 0;
            while ( _bFailed == SW_FALSE )
            {
                skipSpaces();
                const bool bMayRepeatName = bInGroup == false && branchCount > 0;
                const bool bNamed         = bMayRepeatName && skipName();
                skipSpaces();
                const size_t                   start    = _index;
                const typename TBuilder::Value sequence = parseSequence<TBuilder>();
                // 빈 갈래는 맨 바깥의 "인자 없음" 뿐이다(첫 갈래이거나 명령 이름만 적은 갈래).
                const bool bMayBeEmpty = bInGroup == false && ( branchCount == 0 || bNamed );
                if ( _index == start && bMayBeEmpty == false )
                    _bFailed = SW_TRUE;
                TBuilder::addBranch( choices, sequence );
                ++branchCount;
                if ( peek() != '|' )
                    break;
                ++_index;
            }
            if ( branchCount > 1 )
                TBuilder::markBranchHeads( choices );
            return choices;
        }

    private:
        string_view _usage;
        size_t      _index;      ///< 읽는 자리
        size_t      _nameLength; ///< 첫 낱말(명령 이름)의 길이
        uint8       _bFailed : 1;
    };
} // namespace sw
