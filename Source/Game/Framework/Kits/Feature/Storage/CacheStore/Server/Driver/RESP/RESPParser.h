/**
 * @file RESPParser.h
 * @brief RESP2 인코더와 증분 파서입니다. Valkey 와 Garnet 이 함께 지원하는 다섯 종류(`+` `-` `:` `$` `*`)만 다룹니다.
 * @details - 명령은 항상 벌크 문자열 배열로 보낸다(`*3\r\n$3\r\nSET\r\n…`). 인라인 명령은 쓰지 않는다.
 *          - 파서는 바이트가 몇 조각으로 나뉘어 와도, 한 바이트씩 와도 같은 값을 낸다. 끝나지 않은 값은 버퍼에 두고 `NeedMore` 를 반환한다.
 *          - 상한은 `RESPParser::kValueLimits`(벌크 바이트 · 배열 원소 · 중첩)와 `kMaxLineSize`(줄)다. 넘으면 `Failed` 를 반환하고 연결을 닫는다(이후 `next` 도 Failed). 계약의 값 상한 64 KiB 보다 충분히 크다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Serialization/ReadLimits.h"

#include "Engine/Net/Network/StreamParseResult.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief RESP2 값의 종류입니다. `$-1` 과 `*-1` 은 둘 다 `Null` 입니다. */
    enum class ResponseType : uint8
    {
        SimpleString = 0,
        Error,
        Integer,
        BulkString,
        Array,
        Null
    };
} // namespace sw

namespace sw
{
    /** @brief RESP2 값 하나입니다. */
    struct SW_KIT_SERVER_API RESPValue
    {
        SecretBuffer      _bytes{};       ///< SimpleString, Error, BulkString 의 내용이다(캐시 값 · 세션 자료). 값이 사라질 때 지운다
        vector<RESPValue> _listElement{}; ///< Array
        int64             _integer{ 0 };  ///< Integer
        ResponseType      _type{ ResponseType::Null };

        bool isNull() const { return _type == ResponseType::Null; }
        bool isError() const { return _type == ResponseType::Error; }
        /** @brief SimpleString, BulkString, Error 의 내용을 문자열로 반환합니다. */
        string_view getText() const;
        /** @brief 내용이 @p text 와 같은 SimpleString 또는 BulkString 이면 true 입니다. `OK`, `QUEUED`, `message` 를 확인할 때 씁니다. */
        bool isText( string_view text ) const;
        /** @brief BulkString 의 내용을 정수로 읽습니다. `ZSCORE` 가 "20" 이나 "1e+16" 을 줄 수 있습니다. 정수가 아니거나 ±2^53 밖이면 false 를 반환합니다. */
        [[nodiscard]] bool tryReadIntegerText( int64& outValue ) const;
    };
} // namespace sw

namespace sw
{
    /**
     * @class RESPCommand
     * @brief 명령 하나(벌크 문자열 배열)를 만듭니다. 인자를 추가한 뒤 `appendTo` 로 전송 바이트를 붙입니다.
     */
    REFLECT( DevOnly )
    class SW_KIT_SERVER_API RESPCommand
    {
    public:
        REFLECT_BODY( DevOnly );

        explicit RESPCommand( string_view name );

        RESPCommand& addText( string_view text );
        RESPCommand& addBytes( const uint8* pData, size_t size );
        RESPCommand& addBytes( const vector<uint8>& bytes ) { return addBytes( bytes.data(), bytes.size() ); }
        RESPCommand& addInteger( int64 value );

        /** @brief 인자 수를 알리는 헤더 줄(`*N` + CRLF)과 인자들을 @p outBytes 뒤에 붙입니다. */
        void appendTo( SecretBuffer& outBytes ) const;

    private:
        SecretBuffer _argumentBytes; ///< `AUTH` 의 비밀번호 · 캐시 값이 실린다. 명령이 사라질 때 지운다(명령은 옮기기만 한다)
        PROPERTY( Transient )
        int32 _argumentCount;
    };
} // namespace sw

namespace sw
{
    /**
     * @class RESPParser
     * @brief 증분 파서입니다. 받은 바이트를 `append` 하고 `next` 가 `NeedMore` 를 반환할 때까지 부릅니다. 한 스레드에서만 씁니다.
     */
    class SW_KIT_SERVER_API RESPParser
    {
    public:
        /** @brief 값 하나의 상한입니다. 개수는 배열 원소, 바이트는 벌크 문자열 하나, 깊이는 배열 중첩(맨 위 값이 0)이다. */
        static constexpr ReadLimits kValueLimits{ 1 << 20, constant::memory::kBytesPerMegabyte, 8 };
        static constexpr int64      kMaxLineSize = 64ll * 1024;
        /**
         * @brief 값 하나가 다 오기 전에 쌓아 두는 바이트의 상한입니다(열린 배열이 가져간 몫 포함). 넘으면 파서가 실패합니다.
         * @details 위 상한은 원소 수와 벌크 하나만 묶어, 원소 2^20 개 × 벌크 1 MB 까지 한 값이 커질 수 있다. 서버나 중간 장치가 보내는 답 하나가 메모리를 다 쓰지 못하게 한다.
         *          가장 큰 정상 답은 `ZREVRANGE` 의 (멤버 256 바이트 이하, 점수) 쌍 목록이라 이 값은 쌍 5 만 개 이상을 담는다.
         */
        static constexpr size_t kMaxPendingBytes = 16 * constant::memory::kBytesPerMegabyte;

        RESPParser();

        void              append( const uint8* pData, size_t size );
        StreamParseResult next( RESPValue& outValue );
        /** @brief 버퍼와 오류 상태를 비웁니다. 다시 연결한 새 스트림을 시작할 때 부릅니다. */
        void reset();

        bool        hasFailed() const { return _bFailed == SW_TRUE; }
        const utf8* getFailureText() const { return _pFailureText; }

    private:
        /** @brief 읽다 만 배열입니다. 읽은 원소를 값으로 쥐고(버퍼 오프셋이 아니라) 남은 원소 수를 센다. */
        struct Frame
        {
            RESPValue _value{};
            int64     _remainingCount{ 0 };
        };

        /**
         * @brief `_readOffset` 에서 항목 하나를 읽고 읽은 만큼 `_readOffset` 을 옮깁니다. 끝나지 않았으면 NeedMore 이고 `_readOffset` 은 그대로입니다.
         * @details 원소가 있는 배열은 값을 만들지 않고 `_listFrame` 에 열어 @p outbOpened 를 true 로 돌려준다. 나머지는 @p outItem 에 담는다.
         */
        StreamParseResult parseItem( RESPValue& outItem, bool& outbOpened );
        /** @brief 끝난 값을 열린 배열의 원소로 넣고, 그 배열이 차면 위로 올려 끝난 맨 위 값을 @p outValue 에 담습니다. 맨 위 값이 끝났으면 true 입니다. */
        bool deliver( RESPValue&& completed, RESPValue& outValue );
        /** @brief CRLF 로 끝나는 줄 하나를 찾아 [@p outLineBegin, @p outLineEnd) 로 돌려줍니다. */
        StreamParseResult findLine( size_t offset, size_t& outLineBegin, size_t& outLineEnd );
        StreamParseResult fail( const utf8* pFailureText );

    private:
        SecretBuffer  _buffer; ///< 받은 답(캐시 값). 앞을 덜 때 밀려 빈 꼬리를 지운다
        vector<Frame> _listFrame;
        const utf8*   _pFailureText;
        size_t        _openValueBytes; ///< 열린 배열이 이미 가져간 바이트 수. 버퍼 밖으로 나간 몫을 `kMaxPendingBytes` 에 센다
        size_t        _readOffset;
        uint8         _bFailed;
    };
} // namespace sw
