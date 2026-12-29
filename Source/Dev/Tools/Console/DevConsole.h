/**
 * @file DevConsole.h
 * @brief 개발 콘솔의 판단(명령 해석 · 전역 변수 get/set · 자동완성 · 기록)입니다. 에디터 Output Log 의 입력 줄과 게임 창 오버레이가 같이 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class GlobalVariableManager;

    /** @brief 한 줄을 실행한 결과입니다. */
    ENUM()
    enum class DevConsoleResult : uint8
    {
        Ok = 0,
        Empty,          ///< 빈 줄
        UnknownCommand, ///< 명령도 전역 변수도 아니다
        Failed,         ///< 인자가 잘못됐거나 명령이 실패했다
    };

    /** @brief 한 줄을 실행하지 못한 까닭입니다. */
    struct DevConsoleFailure
    {
        DevConsoleResult _result{ DevConsoleResult::Failed }; ///< `Empty` · `UnknownCommand` · `Failed` 중 하나
        string           _reason;                             ///< 사람이 읽는 오류 글(빈 줄이면 비었다)
    };

    /** @brief 한 줄을 실행한 답입니다. 값은 답 글, 실패는 `DevConsoleFailure` 입니다. */
    using DevConsoleReply = expected<string, DevConsoleFailure>;

    /** @brief 콘솔 출력 한 줄입니다. */
    struct DevConsoleLine
    {
        string _text;
        uint8  _bError{ SW_FALSE }; ///< 실패한 명령의 답(오버레이가 색을 바꾼다)
    };

    /**
     * @class DevConsole
     * @brief 개발 콘솔 한 개입니다(입력 기록 · 출력 줄을 듭니다).
     * @details 한 줄의 해석 순서 — ① `help [접두어]` · `set <변수> <값>` · `get <변수>` ② 개발 명령(`DevCommandRegistrySubsystem`)
     *          ③ 전역 변수 이름으로 시작하면 값 하나는 읽기, 그 뒤가 있으면 쓰기(`gv_timeScale 0.5`). 쓰기는 `setValueFromString` 이라
     *          변경 콜백이 불린다(패널 · 명령줄과 같은 길). 답은 출력 줄에 쌓고 로그(`DevConsole`)에도 남긴다 — 에디터 Output Log 에 보인다.
     */
    class SW_DEV_TOOLS_API DevConsole
    {
    public:
        static constexpr uint32 kMaxHistoryCount = 64;
        static constexpr uint32 kMaxOutputCount  = 256;

        /** @param pVariables 전역 변수 표. nullptr 이면 엔진 서비스(`engine::EngineScopeUtil::findSubsystem<GlobalVariableManager>`)를 씁니다. */
        explicit DevConsole( GlobalVariableManager* pVariables = nullptr );

        /** @brief 한 줄을 실행하고, 기록에 넣고, 입력 · 답을 출력 줄과 로그에 남깁니다. */
        DevConsoleResult submit( string_view line );
        /** @brief 한 줄을 실행해 답만 돌려줍니다(기록 · 출력 · 로그를 건드리지 않습니다). */
        [[nodiscard]] DevConsoleReply execute( string_view line ) const;

        /**
         * @brief 로그로 내보낼 줄 `> <명령> : <답>` 을 만듭니다. 머리(`> <명령> : `)까지 포함해 `DebugReplyLine::kMaxBytes` 를 넘지 않으며,
         *        넘으면 답을 자르고 끝에 ` truncated=<원래 길이>` 를 붙입니다(명령이 길어도 같다).
         */
        [[nodiscard]] static string makeLogLine( string_view command, string_view reply );

        /**
         * @brief 줄의 마지막 낱말을 마칠 후보를 사전순으로 채웁니다. 첫 낱말은 내장 명령 · 개발 명령 · 전역 변수, `set`/`get` 뒤는 전역 변수,
         *        `help` 뒤는 개발 명령입니다.
         */
        void collectCompletions( string_view line, vector<string>& outListCandidate ) const;
        /**
         * @brief 자동완성(Tab)입니다. 후보가 하나면 그 낱말로 바꾸고 공백을 붙이며, 여럿이면 공통 접두어까지 늘립니다.
         * @return 줄이 바뀌었으면 true. @p outListCandidate 에 후보를 남깁니다(여럿일 때 보여 줄 것)
         */
        bool complete( string& inoutLine, vector<string>& outListCandidate ) const;
        /** @brief @p line 의 비밀 인자를 가린 줄입니다(기록 · 출력 · 로그와 같은 규칙). 그리는 쪽(오버레이 입력 줄)이 비밀을 받지 않게 넘기기 전에 쓴다. */
        [[nodiscard]] string makeMaskedLine( string_view line ) const;

        /** @brief 기록에서 하나 앞(오래된 쪽)으로 가서 그 줄을 @p outLine 에 담습니다(앞 내용은 지운다). 더 없으면 false 이고 @p outLine 은 그대로입니다. */
        [[nodiscard]] bool moveHistoryBack( string& outLine );
        /**
         * @brief 기록에서 하나 뒤(새 쪽)로 가서 그 줄을 @p outLine 에 담습니다(앞 내용은 지운다). 끝을 지나면 빈 줄을 담습니다.
         * @return 기록 밖이면 false 이고 @p outLine 은 그대로입니다.
         */
        [[nodiscard]] bool moveHistoryForward( string& outLine );
        /** @brief 기록 위치를 새 줄로 되돌립니다. */
        void resetHistoryCursor() { _historyCursor = static_cast<uint32>( _listHistory.size() ); }

        const vector<string>&         getHistory() const { return _listHistory; }
        const vector<DevConsoleLine>& getOutput() const { return _listOutput; }
        /** @brief 출력 줄을 비웁니다(내장 명령 `clear` 가 부른다). 기록은 그대로입니다. */
        void clearOutput()
        {
            _listOutput.clear();
            ++_outputRevision;
        }
        /** @brief 출력 줄이 바뀔 때마다 오르는 수입니다. 그리는 쪽이 줄을 다시 지을 때를 안다(`DevConsoleController::update`). */
        uint64 getOutputRevision() const { return _outputRevision; }
        /** @brief 실행 결과가 아닌 안내(자동완성 후보 등)를 출력 줄에 더합니다. */
        void appendNote( string_view text ) { appendOutput( text, false ); }

    private:
        /** @brief 전역 변수 표입니다. 없으면 nullptr 입니다. */
        GlobalVariableManager* findVariables() const;
        /** @brief 출력 줄을 더합니다(넘치면 오래된 것을 버립니다). */
        void appendOutput( string_view text, bool bError );

    private:
        GlobalVariableManager* _pVariables;
        vector<string>         _listHistory;
        vector<DevConsoleLine> _listOutput;
        uint32                 _historyCursor;
        uint64                 _outputRevision;
    };
} // namespace sw
