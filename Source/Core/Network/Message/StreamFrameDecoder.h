/**
 * @file StreamFrame.h
 * @brief 스트림 위의 길이 접두 프레임 — `[u32 길이(LE, 뒤따르는 바이트)][u8 종류][u8 깃발][몸]`. 상한을 넘는 길이 · 모르는 종류 · 모르는 깃발은 거절합니다.
 * @details 길이 필드의 상한 검사는 몸을 받기 전에 한다 — 4 바이트만 와도 4 GB 를 잡지 않는다.
 */
#pragma once
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Constants.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

#include <type_traits>

namespace sw
{
    /** @brief 프레임 종류입니다. 끊는 까닭은 프레임 종류가 아니라 키트 메시지로 보낸다(중복 로그인 등) — 그 뒤 우아하게 닫는다. */
    enum class StreamFrameKind : uint8
    {
        Message = 0, ///< 키트 메시지(몸의 해석은 키트 — 보통 첫 2 바이트가 메시지 id)
        Request,     ///< `NetRequestClient` → 서버
        Response,    ///< 서버 → `NetRequestClient`
        Cancel,      ///< 요청 취소
        Ping,        ///< 엔드포인트가 스스로 답한다(키트는 보지 않는다)
        Pong,
        Count
    };

    struct StreamFrameFlag
    {
        static constexpr uint8 kCompressed = 0x01;        ///< 몸이 압축 봉투다(`NetCompressionConfig`) — 받는 쪽은 자기 설정과 상관없이 푼다
        static constexpr uint8 kKnownMask  = kCompressed; ///< 모르는 깃발 비트는 거절한다
    };
} // namespace sw

namespace sw
{
    struct StreamFrameConstant
    {
        static constexpr int32 kHeaderSize          = 6;                                                         ///< 길이 4 + 종류 1 + 깃발 1
        static constexpr int32 kDefaultMaxFrameSize = static_cast<int32>( constant::memory::kBytesPerMegabyte ); ///< 몸 상한
    };
} // namespace sw

namespace sw
{
    /** @brief 해독한 프레임 하나 — 몸은 해독기 버퍼를 가리키며 다음 `append` 전까지 유효합니다. */
    struct StreamFrameView
    {
        const uint8*    _pBody{ nullptr };
        int32           _bodySize{ 0 };
        StreamFrameKind _kind{ StreamFrameKind::Count };
        uint8           _flags{ 0 };
    };

    /** @brief 바이트 흐름에서 프레임 하나를 읽은 결과입니다. 길이 접두 프레임(`StreamFrameDecoder`)과 WebSocket 프레임(`WebSocketFrameDecoder`)이 함께 쓴다. */
    enum class FrameDecodeResult : uint8
    {
        Frame = 0, ///< `outFrame` 에 하나
        NeedMore,  ///< 더 받아야 한다
        Malformed  ///< 형식을 어겼다(상한 초과 · 모르는 종류 · 깃발 · opcode, WebSocket 은 가리지 않은 프레임 · RSV 비트 · 조각난 제어 프레임). 연결을 닫는다
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 받은 바이트를 붙여 프레임을 하나씩 꺼냅니다(연결마다 하나, I/O 스레드).
     * @details 서비스 메시지(로그인 비밀번호 · 티켓 · 세션 토큰)가 이 버퍼를 지나므로 지우며 늘고 주는 `SecretBuffer` 에 든다.
     */
    class SW_API StreamFrameDecoder
    {
    public:
        explicit StreamFrameDecoder( int32 maxBodySize = StreamFrameConstant::kDefaultMaxFrameSize );

        void              append( const uint8* pData, int32 size );
        FrameDecodeResult next( StreamFrameView& outFrame );
        int32             getBufferedBytes() const;

    private:
        SecretBuffer _bytes;
        int32        _readOffset;
        int32        _maxBodySize;
    };
} // namespace sw

namespace sw
{
    struct SW_API StreamFrameEncoder
    {
        /**
         * @brief @p outBytes 끝에 프레임 하나를 붙입니다. 몸이 @p maxBodySize 를 넘으면 붙이지 않고 false 입니다.
         * @details 버퍼 형식을 가리지 않는다 — 연결의 재사용 버퍼(`vector`)와 보내는 쪽 스택의 인라인 버퍼(`small_vector`)가 같은 머리 쓰기를 쓴다.
         */
        template <typename TBytes>
        [[nodiscard]] static bool appendFrame( TBytes& outBytes, StreamFrameKind kind, uint8 flags, const uint8* pBody, int32 bodySize,
                                               int32 maxBodySize = StreamFrameConstant::kDefaultMaxFrameSize )
        {
            if ( bodySize < 0 || bodySize > maxBodySize )
                return false;
            const uint32 length                                      = static_cast<uint32>( bodySize ) + 2;
            const uint8  arrHeader[StreamFrameConstant::kHeaderSize] = {
                static_cast<uint8>( length ),
                static_cast<uint8>( length >> 8 ),
                static_cast<uint8>( length >> 16 ),
                static_cast<uint8>( length >> 24 ),
                static_cast<uint8>( kind ),
                flags,
            };
            if constexpr ( std::is_same_v<TBytes, SecretBuffer> )
            {
                outBytes.append( arrHeader, StreamFrameConstant::kHeaderSize );
                outBytes.append( pBody, static_cast<size_t>( bodySize ) );
            }
            else
            {
                outBytes.insert( outBytes.end(), arrHeader, arrHeader + StreamFrameConstant::kHeaderSize );
                if ( bodySize > 0 )
                    outBytes.insert( outBytes.end(), pBody, pBody + bodySize );
            }
            return true;
        }
    };
} // namespace sw
