/**
 * @file RespCodec.h
 * @brief RESP2 인코더와 증분 파서입니다. Valkey 와 Garnet 이 함께 지원하는 다섯 종류(`+` `-` `:` `$` `*`)만 다룹니다.
 * @details - 명령은 항상 벌크 문자열 배열로 보낸다(`*3\r\n$3\r\nSET\r\n…`). 인라인 명령은 쓰지 않는다.
 *          - 파서는 바이트가 몇 조각으로 나뉘어 와도, 한 바이트씩 와도 같은 값을 낸다. 끝나지 않은 값은 버퍼에 두고 `NeedMore` 를 반환한다.
 *          - 상한은 벌크 1 MiB, 줄 64 KiB, 배열 원소 2^20, 중첩 8이다. 넘으면 `Error` 를 반환하고 연결을 닫는다. 계약의 값 상한 64 KiB 보다 충분히 크다.
 */
#pragma once
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/TypeAliases.h"

#include "GameFramework/GameFrameworkExports.h"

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
    class SW_KIT_SERVER_API RESPCommand
    {
    public:
        explicit RESPCommand( string_view name );

        RESPCommand& addText( string_view text );
        RESPCommand& addBytes( const uint8* pData, size_t size );
        RESPCommand& addBytes( const vector<uint8>& bytes ) { return addBytes( bytes.data(), bytes.size() ); }
        RESPCommand& addInteger( int64 value );

        /** @brief 인자 수를 알리는 헤더 줄(`*N` + CRLF)과 인자들을 @p outBytes 뒤에 붙입니다. */
        void appendTo( SecretBuffer& outBytes ) const;

        int32 getArgumentCount() const { return _argumentCount; }

    private:
        SecretBuffer _argumentBytes; ///< `AUTH` 의 비밀번호 · 캐시 값이 실린다. 명령이 사라질 때 지운다(명령은 옮기기만 한다)
        int32        _argumentCount;
    };
} // namespace sw

namespace sw
{
    /** @brief 파서가 한 단계를 진행한 결과입니다. */
    enum class RESPParseResult : uint8
    {
        Complete = 0, ///< 값 하나를 꺼냈다
        NeedMore,     ///< 아직 끝나지 않았으므로 더 받아야 한다
        Error         ///< 프레임이 깨졌거나 상한을 넘었다. 연결을 닫으며 이후 `next` 도 Error 를 반환한다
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
        static constexpr int64 kMaxBulkSize    = static_cast<int64>( constant::memory::kBytesPerMegabyte );
        static constexpr int64 kMaxLineSize    = 64ll * 1024;
        static constexpr int64 kMaxArrayCount  = 1 << 20;
        static constexpr int32 kMaxNestedDepth = 8;

        RESPParser();

        void            append( const uint8* pData, size_t size );
        RESPParseResult next( RESPValue& outValue );
        /** @brief 버퍼와 오류 상태를 비웁니다. 다시 연결한 새 스트림을 시작할 때 부릅니다. */
        void reset();

        bool        hasFailed() const { return _bFailed == SW_TRUE; }
        const utf8* getFailureText() const { return _pFailureText; }

    private:
        /** @brief @p inoutOffset 에서 값 하나를 읽습니다. 끝나지 않았으면 NeedMore 를 반환하고 @p inoutOffset 은 그대로 둡니다. */
        RESPParseResult parseValue( size_t& inoutOffset, int32 depth, RESPValue& outValue );
        /** @brief CRLF 로 끝나는 줄 하나를 찾아 [@p outLineBegin, @p outLineEnd) 로 돌려줍니다. */
        RESPParseResult findLine( size_t offset, size_t& outLineBegin, size_t& outLineEnd );
        RESPParseResult fail( const utf8* pFailureText );

    private:
        SecretBuffer _buffer; ///< 받은 답(캐시 값). 앞을 덜 때 밀려 빈 꼬리를 지운다
        const utf8*  _pFailureText;
        size_t       _readOffset;
        uint8        _bFailed;
    };
} // namespace sw
