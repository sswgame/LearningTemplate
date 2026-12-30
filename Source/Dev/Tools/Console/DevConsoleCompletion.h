/**
 * @file DevConsoleCompletion.h
 * @brief 콘솔 자동완성(Tab)과 `help` 목록의 글 형식입니다. 인자 후보는 사용법 글(`DevCommandRegistration::_pUsage`)의 낱말에서 냅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

namespace sw
{
    /**
     * @class IDevConsoleCompletionSource
     * @brief 자동완성이 후보를 읽는 곳입니다. 게임 · 에디터 콘솔은 이 프로세스(`DevConsole`), 원격 검사기는 서버의 `help` 답과 씬 트리다.
     */
    class IDevConsoleCompletionSource
    {
    public:
        virtual ~IDevConsoleCompletionSource() = default;

        /** @brief 첫 낱말 후보(명령 · 전역 변수 이름)를 더합니다. 치던 글로 거르는 것은 부른 쪽이 한다. */
        virtual void collectNames( vector<string>& outListName ) const = 0;
        /** @brief @p name 명령의 사용법 글입니다. 모르면 빈 글입니다. */
        [[nodiscard]] virtual string_view findUsage( string_view name ) const = 0;
        /**
         * @brief 사용법의 자리 이름 @p placeholder(`<object>` · `[file]`)의 값 후보를 더합니다. 치던 글 @p partial 은 경로처럼 거기서 후보 범위가 정해지는 자리만 본다.
         * @return 아는 자리면 true(후보가 없어도)입니다. false 면 부른 쪽이 그 낱말을 그대로 치는 값으로 볼 수 있다.
         */
        virtual bool collectValues( string_view placeholder, string_view partial, vector<string>& outListValue ) const = 0;
    };

    /** @brief 콘솔 자동완성과 `help` 줄입니다. 게임 · 에디터 콘솔과 원격 검사기가 같이 씁니다. */
    struct SW_DEV_TOOLS_API DevConsoleCompletion
    {
        /** @brief 줄 @p line 의 마지막 낱말을 마칠 후보를 사전순으로 채웁니다. 첫 낱말은 이름, 그 뒤는 그 명령 사용법의 같은 자리다. */
        static void collectCandidates( string_view line, const IDevConsoleCompletionSource& source, vector<string>& outListCandidate );
        /**
         * @brief 후보가 하나면 마지막 낱말을 그것으로 바꾸고 공백을 붙이며(`/` 로 끝나는 폴더는 붙이지 않는다), 여럿이면 공통 접두어까지 늘립니다.
         * @return 줄이 바뀌었으면 true
         */
        static bool apply( string& inoutLine, const vector<string>& listCandidate );

        /** @brief `help` 답의 명령 한 줄(`  <사용법> - <설명>`)을 새 줄로 붙입니다. */
        static void appendHelpLine( string& inoutHelp, string_view usage, string_view help );
        /** @brief `help` 답 @p helpBody 의 명령 줄에서 사용법 글을 읽습니다(`appendHelpLine` 의 짝). 다른 줄은 건너뜁니다. */
        static void parseHelpUsages( string_view helpBody, vector<string>& outListUsage );
    };
} // namespace sw
