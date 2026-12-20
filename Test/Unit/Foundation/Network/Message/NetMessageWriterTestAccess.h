#pragma once
#include "Foundation/Network/Message/NetMessageWriter.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

namespace sw
{
    /** @brief `NetMessageWriter` 의 테스트 전용 읽기 창구입니다. 쓴 평문 바이트는 비밀이 실릴 수 있어 공개 API 로 꺼내지 않고, 개발 구성 칸(`PROPERTY( Transient )`)으로 읽는다. */
    struct NetMessageWriterTestAccess
    {
        static constexpr const utf8* kWriterField = "_writer";

        /** @brief 쓴 평문 바이트입니다. */
        static const vector<uint8>& getBytes( const NetMessageWriter& writer ) { return test::ReflectedFieldRead::readReference<BitWriter>( writer, kWriterField ).getBytes(); }
    };
} // namespace sw
