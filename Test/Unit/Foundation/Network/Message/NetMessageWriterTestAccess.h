#pragma once
#include "Foundation/Network/Message/NetMessageWriter.h"

namespace sw
{
    /** @brief `NetMessageWriter` 의 테스트 전용 읽기 창구입니다. 쓴 평문 바이트는 비밀이 실릴 수 있어 공개 API 로 꺼내지 않고 Source 호출처도 없다. */
    struct NetMessageWriterTestAccess
    {
        /** @brief 쓴 평문 바이트입니다. */
        static const vector<uint8>& getBytes( const NetMessageWriter& writer ) { return writer._writer.getBytes(); }
    };
} // namespace sw
