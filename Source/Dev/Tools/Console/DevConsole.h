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
#include "Core/Path/AbsolutePath.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class DevCommandRegistrySubsystem;
    class GlobalVariableManager;
    struct DevCommandRegistration;

    /** @brief 한 줄을 실행한 결과입니다. */
    ENUM()
    enum class DevConsoleResult : uint8
    {
        Ok = 0,
        Empty,          ///< 빈 줄
        UnknownCommand, ///< 명령도 전역 변수도 아니다
        Failed,         ///< 인자가 잘못됐거나 명령이 실패했다
    };

    /** @brief 콘솔 출력 한 줄입니다. */
    struct DevConsoleLine
    {
        string _text;
        uint8  _bError{ SW_FALSE }; ///< 실패한 명령의 답 · 오류 로그(오버레이가 색을 바꾼다)
    };

    /**
     * @class DevConsole
     * @brief 개발 콘솔 한 개입니다(입력 기록 · 출력 줄을 듭니다).
     * @details 한 줄의 해석 순서 — ① 개발 명령(이 콘솔의 지역 명령, 다음이 `DevCommandRegistrySubsystem`. 내장 `help` · `get` · `set` · `clear` 도 명령 등록 줄이다)
     *          ② 전역 변수 이름으로 시작하면 값 하나는 읽기, 그 뒤가 있으면 쓰기(`gv_timeScale 0.5`). 쓰기는 `setValueFromString` 이라
     *          변경 콜백이 불린다(패널 · 명령줄과 같은 길). 답은 출력 줄에 쌓고 로그(`DevCommand.Reply` · `DevCommand.Failed`)에도 남긴다 — 에디터 Output Log 에 보인다.
     */
    REFLECT( DevReflect )
    class SW_DEV_TOOLS_API DevConsole
    {
    public:
        /** @brief 한 줄을 실행하지 못한 까닭입니다. */
        struct Failure
        {
            DevConsoleResult _result{ DevConsoleResult::Failed }; ///< `Empty` · `UnknownCommand` · `Failed` 중 하나
            string           _reason;                             ///< 사람이 읽는 오류 글(빈 줄이면 비었다)
        };

        /** @brief 한 줄을 실행한 답입니다. 값은 답 글, 실패는 `Failure` 입니다. */
        using Reply = expected<string, Failure>;

        REFLECT_BODY( DevReflect );
        static constexpr uint32 kMaxHistoryCount = 64;
        static constexpr uint32 kMaxOutputCount  = 1024; ///< 거슬러 올라가 볼 수 있는 줄 수

        /**
         * @param pVariables     전역 변수 표. nullptr 이면 엔진 서비스(`engine::EngineScopeUtil::findSubsystem<GlobalVariableManager>`)를 씁니다.
         * @param pLocalCommands 이 콘솔에만 있는 명령(전용 서버의 루프 명령)입니다. 엔진 등록부보다 먼저 찾으며, 콘솔보다 오래 살아야 합니다.
         */
        explicit DevConsole( GlobalVariableManager* pVariables = nullptr, const DevCommandRegistrySubsystem* pLocalCommands = nullptr );

        /** @brief 한 줄을 실행하고, 기록에 넣고, 입력 · 답을 출력 줄과 로그에 남깁니다. */
        DevConsoleResult submit( string_view line );
        /** @brief 한 줄을 실행해 답만 돌려줍니다(기록 · 출력 · 로그를 건드리지 않습니다). */
        [[nodiscard]] Reply execute( string_view line ) const;

        /** @brief 이 콘솔이 부를 수 있는 명령입니다(이름은 대소문자 무시). 없으면 nullptr 입니다. */
        [[nodiscard]] const DevCommandRegistration* findCommand( string_view name ) const;
        /** @brief 이 콘솔이 부를 수 있는 명령 가운데 @p prefix 로 시작하는 이름을 사전순으로 채웁니다. */
        void collectCommandNames( string_view prefix, vector<string>& outListName ) const;
        /** @brief 전역 변수 표입니다. 없으면 nullptr 입니다. */
        GlobalVariableManager* findVariables() const;

        /**
         * @brief 자동완성(Tab)입니다. 후보가 하나면 그 낱말로 바꾸고 공백을 붙이며, 여럿이면 공통 접두어까지 늘립니다(`DevConsoleCompletion`).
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

        /** @brief 개발 콘솔의 입력 기록 파일(사용자 데이터 폴더)입니다. 게임 · 에디터 콘솔이 같이 씁니다. 폴더를 모르면 빈 경로입니다. */
        [[nodiscard]] static AbsolutePath findHistoryFile();
        /** @brief 입력 기록을 @p historyPath 에서 읽고, `saveHistory` 가 쓸 자리로 둡니다. 빈 경로면 아무것도 하지 않습니다. */
        void bindHistoryFile( const AbsolutePath& historyPath );
        /** @brief 입력 기록(비밀 인자를 가린 줄)을 묶은 파일에 씁니다. 묶은 파일이 없으면 아무것도 하지 않습니다. */
        void saveHistory() const;

        const vector<DevConsoleLine>& getOutput() const { return _listOutput; }
        /** @brief 출력 줄이 바뀔 때마다 오르는 수입니다. 그리는 쪽이 줄을 다시 지을 때를 안다(`DevConsoleController::update`). */
        uint64 getOutputRevision() const { return _outputRevision; }
        /** @brief 지금까지 더한 출력 줄 수입니다(버린 줄 · 지운 줄 포함). 거슬러 보는 쪽이 새 줄만큼 자리를 옮긴다. */
        uint64 getAppendedLineCount() const { return _appendedLineCount; }
        /** @brief 실행 결과가 아닌 안내(자동완성 후보 · 로그)를 출력 줄에 더합니다. */
        void appendNote( string_view text, bool bError = false ) { appendOutput( text, bError ); }

    private:
        /** @brief 출력 줄을 더합니다(넘치면 오래된 것을 버립니다). */
        void appendOutput( string_view text, bool bError );
        /** @brief 줄의 마지막 낱말을 마칠 후보를 사전순으로 채웁니다(`DevConsoleCompletion::collectCandidates`). */
        FUNCTION( TestCallable )
        void collectCompletions( string_view line, vector<string>& outListCandidate ) const;

        /** @brief 출력 줄을 비웁니다(내장 명령 `clear` 가 부른다). 기록은 그대로입니다. */
        FUNCTION( TestCallable )
        void clearOutput()
        {
            _listOutput.clear();
            ++_outputRevision;
        }

    private:
        GlobalVariableManager*             _pVariables;
        const DevCommandRegistrySubsystem* _pLocalCommands;
        PROPERTY( NoSave )
        vector<string>         _listHistory;
        vector<DevConsoleLine> _listOutput;
        AbsolutePath           _historyPath; ///< 비었으면 기록을 저장하지 않는다
        uint32                 _historyCursor;
        uint64                 _outputRevision;
        uint64                 _appendedLineCount;
    };
} // namespace sw
