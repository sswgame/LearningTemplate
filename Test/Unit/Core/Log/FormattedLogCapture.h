/**
 * @file FormattedLogCapture.h
 * @brief 받은 줄의 완성된 글(`LogRecord::_formatted`, 파일 · 콘솔이 쓰는 글)을 모으는 테스트용 출력 장치입니다(Tests 폴더라 배포에 없다).
 * @details 백엔드 작업 스레드가 `write` 를 부르니 목록은 잠금 아래 쌓는다. 케이스는 백엔드를 내린(`shutdown`) 뒤 `_listFormatted` 를 읽는다.
 */
#pragma once
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Log/LogRecord.h"
#include "Core/Log/Output/ILogOutput.h"

namespace sw::test
{
    class FormattedLogCapture final : public ILogOutput
    {
    public:
        mutex              _mutex;
        vector<string>     _listFormatted;
        [[nodiscard]] bool open() override { return true; }
        void               close() override {}
        void               write( const LogRecord& record ) override
        {
            scoped_lock<mutex> lock{ _mutex };
            _listFormatted.push_back( string( record._formatted.view() ) );
        }
    };
} // namespace sw::test
