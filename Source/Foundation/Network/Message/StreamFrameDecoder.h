/**
 * @file StreamFrameDecoder.h
 * @brief 스트림 위의 길이 접두 프레임 — `[u32 길이(LE, 뒤따르는 바이트)][u8 종류][u8 깃발][몸]`. 상한을 넘는 길이 · 모르는 종류 · 모르는 깃발은 거절합니다.
 * @details 길이 필드의 상한 검사는 몸을 받기 전에 한다 — 4 바이트만 와도 4 GB 를 잡지 않는다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

#include <type_traits>

namespace sw
{
    /** @brief 프레임 종류입니다. 끊는 까닭은 프레임 종류가 아니라 키트 메시지로 보낸다(중복 로그인 등) — 그 뒤 우아하게 닫는다. */
    ENUM()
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
} // namespace sw

namespace sw
{
    /** @brief 해독한 프레임 하나 — 몸은 해독기 버퍼를 가리키며 다음 `append` 전까지 유효합니다. 프레임 와이어 형식의 상수(머리 크기 · 몸 상한 · 깃발 비트)와 쓰기(`appendFrame`)도 여기 둔다. */
    struct SW_API StreamFrameView
    {
        static constexpr int32 kHeaderSize          = 6;                                                         ///< 길이 4 + 종류 1 + 깃발 1
        static constexpr int32 kDefaultMaxFrameSize = static_cast<int32>( constant::memory::kBytesPerMegabyte ); ///< 몸 상한
        static constexpr uint8 kCompressedFlag      = 0x01;                                                      ///< 몸이 압축 봉투다(`NetCompressionDesc`) — 받는 쪽은 자기 설정과 상관없이 푼다
        static constexpr uint8 kKnownFlagMask       = kCompressedFlag;                                           ///< 모르는 깃발 비트는 거절한다

        const uint8*    _pBody{ nullptr };
        int32           _bodySize{ 0 };
        StreamFrameKind _kind{ StreamFrameKind::Count };
        uint8           _flags{ 0 };

        /** @brief 프레임 머리(길이 LE · 종류 · 깃발)를 씁니다. 길이는 몸에 종류 · 깃발 두 바이트를 더한 값이다. 읽기(`StreamFrameDecoder::next`)와 같은 TU 에 둔다. */
        static void writeHeader( uint8 ( &arrOutHeader )[kHeaderSize], StreamFrameKind kind, uint8 flags, int32 bodySize );

        /**
         * @brief @p outBytes 끝에 프레임 하나를 붙입니다. 몸이 @p maxBodySize 를 넘으면 붙이지 않고 false 입니다.
         * @details 버퍼 형식을 가리지 않는다 — 연결의 재사용 버퍼(`vector`)와 보내는 쪽 스택의 인라인 버퍼(`small_vector`)가 같은 머리 쓰기를 쓴다.
         */
        template <typename TBytes>
        [[nodiscard]] static bool appendFrame( TBytes& outBytes, StreamFrameKind kind, uint8 flags, const uint8* pBody, int32 bodySize, int32 maxBodySize = kDefaultMaxFrameSize )
        {
            if ( bodySize < 0 || bodySize > maxBodySize )
                return false;
            uint8 arrHeader[kHeaderSize]{};
            writeHeader( arrHeader, kind, flags, bodySize );
            if constexpr ( std::is_same_v<TBytes, SecretBuffer> )
            {
                outBytes.append( arrHeader, kHeaderSize );
                outBytes.append( pBody, static_cast<size_t>( bodySize ) );
            }
            else
            {
                outBytes.insert( outBytes.end(), arrHeader, arrHeader + kHeaderSize );
                if ( bodySize > 0 )
                    outBytes.insert( outBytes.end(), pBody, pBody + bodySize );
            }
            return true;
        }
    };

    /** @brief 바이트 흐름에서 프레임 하나를 읽은 결과입니다. 길이 접두 프레임(`StreamFrameDecoder`)과 WebSocket 프레임(`WebSocketFrameDecoder`)이 함께 쓴다. */
    ENUM()
    enum class [[nodiscard]] FrameDecodeResult : uint8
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
     * @details 서비스 메시지(로그인 비밀번호 · 티켓 · 세션 토큰)가 이 버퍼를 지나므로 지우며 늘고 주는 `SecretReceiveBuffer` 에 든다.
     */
    REFLECT( DevOnly )
    class SW_API StreamFrameDecoder
    {
    public:
        REFLECT_BODY( DevOnly );
        explicit StreamFrameDecoder( int32 maxBodySize = StreamFrameView::kDefaultMaxFrameSize );

        void                            append( const uint8* pData, int32 size );
        [[nodiscard]] FrameDecodeResult next( StreamFrameView& outFrame );

    private:
        PROPERTY( Transient )
        SecretReceiveBuffer _bytes;
        int32               _maxBodySize;
    };
} // namespace sw
