/**
 * @file JSONLinesLogOutput.h
 * @brief JSON lines 로그 장치입니다. 한 줄에 JSON 객체 하나를 표준 출력에 씁니다(컨테이너 · 로그 수집기가 그대로 먹는 모양).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Log/LogRecord.h"
#include "Core/Log/Output/ILogOutput.h"

namespace sw
{
    /**
     * @class JSONLinesLogOutput
     * @brief 줄마다 `{"time":…,"level":…,"tag":…,"msg":…}` 한 줄을 표준 출력에 씁니다.
     * @details 칸: `time` · `ts`(유닉스 밀리초) · `seq`(남긴 순번) · `thread`(남긴 스레드 번호) · `level`(`error` · `warning` · `info` · `trace`) · `tag` · `tick`/`frame` · `trace` · `acct` · `id` · `msg` · `file` · `line`.
     *          `trace` 는 로그 문맥의 요청 추적 id(16 진 32 자)라서 감사 줄과 요청을 한 값으로 묶는다. 표준 출력에는 이 장치 하나만 쓰도록 서버가 콘솔 장치를
     *          끈다(`ConsoleLogOutput::setMuted`). 줄은 백엔드가 만들어 `LogRecord::_json` 에 담아 오므로 이 장치는 쓰기만 한다.
     */
    class SW_API JSONLinesLogOutput final : public ILogOutput
    {
    public:
        /** @brief JSON 한 줄의 재료입니다. 글 칸은 줄을 만드는 동안만 빌려 씁니다. */
        struct Fields
        {
            LogEvent::Metadata _metadata{}; ///< 남긴 순간 — 유닉스 밀리초 · 순번 · 스레드 · 시계 · 문맥 칸의 값이다
            string_view        _time{};     ///< 지역 시각 글(`2026-10-28 9:5:3.042`)
            LogLevel           _level{ LogLevel::Info };
            string_view        _tag{};
            string_view        _message{}; ///< 유효한 UTF-8 이어야 한다(잘못된 바이트는 부르는 쪽이 `\xNN` 으로 바꾼다)
            string_view        _id{};      ///< 줄의 종류 id(`SW_LOG_ERROR_ID`). 비어 있으면 칸을 뺀다
            string_view        _file{};
            int32              _line{ 0 };
        };

        JSONLinesLogOutput();
        ~JSONLinesLogOutput() override;

        JSONLinesLogOutput( const JSONLinesLogOutput& )            = delete;
        JSONLinesLogOutput& operator=( const JSONLinesLogOutput& ) = delete;

        [[nodiscard]] bool open() override { return true; }
        void               close() override;
        void               write( const LogRecord& record ) override;
        void               writeWithoutWaiting( const LogRecord& record ) override;
        void               flushWithoutWaiting() override;
        bool               needsStructuredProperties() const override { return true; }

        /** @brief @p params 를 JSON 한 줄(끝의 줄바꿈 포함)로 만들어 @p outLine 뒤에 붙입니다. 백엔드와 테스트가 같이 씁니다. */
        static void appendLine( string& outLine, const Fields& params );

    private:
        mutex _mutex; ///< 이 장치 전용
    };
} // namespace sw
