/**
 * @file NetCompression.h
 * @brief 네트워크 압축 봉투 `[u8 코덱 id][varuint 원래 크기][압축 바이트]` — 스트림 프레임(과 측정이 이기면 UDP 패킷)이 같이 씁니다.
 * @details 코덱은 Core `CompressionCodecRegistrySubsystem` 의 id 로만 고른다(LZ4 · zstd 는 Engine 이 등록한다 — Core 네트워크는 라이브러리를 모른다).
 *          줄지 않으면 봉투를 쓰지 않는다(부르는 쪽이 원문을 보낸다). 받는 쪽은 원래 크기가 상한을 넘으면 풀기 전에 거절한다(압축 폭탄).
 *          순서는 압축 → 암호화(암호문은 줄지 않는다).
 */
#pragma once
#include "Core/Compression/CompressionCodecKind.h" // 설정은 코덱 id 만 든다 — 코덱 인터페이스는 .cpp 가 쓴다
#include "Core/Container/SecretBuffer.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"

namespace sw
{
    class CompressionCodecRegistrySubsystem;
} // namespace sw

namespace sw
{
    /** @brief 압축 설정입니다. 기본은 꺼짐 — 켤지는 측정으로 정한다(`NetCompressionBenchTest`). */
    struct SW_API NetCompressionConfig
    {
        CompressionCodecKind _codec{ CompressionCodecKind::None }; ///< None = 끈다
        int32                _level{ 0 };                          ///< 코덱 레벨(0 = 코덱 기본)
        int32                _minInputBytes{ 128 };                ///< 이보다 작은 몸은 압축하지 않는다

        static constexpr int32 kMaxEnvelopeHeaderSize = 1 + 5; ///< 코덱 표식 + varuint(32 비트)

        /**
         * @brief 압축해 @p outBytes 에 봉투를 씁니다. 줄었으면 true, 코덱이 없거나 줄지 않으면 false(@p outBytes 는 비운다 — 부르는 쪽이 원문을 보낸다).
         * @param pRegistry nullptr 이면 활성 레지스트리(`CompressionCodecRegistrySubsystem::getActive`).
         */
        [[nodiscard]] static bool compressEnvelope( const NetCompressionConfig& settings, const uint8* pData, int32 size, SecretBuffer& outBytes,
                                                    CompressionCodecRegistrySubsystem* pRegistry = nullptr );
        /**
         * @brief 봉투를 풉니다. 원래 크기가 @p maxRawSize 를 넘으면 풀기 전에 false(압축 폭탄), 코덱이 없거나 깨졌거나 푼 크기가 다르면 false.
         * @param pRegistry nullptr 이면 활성 레지스트리.
         * @details 두 함수 모두 서비스 메시지(로그인 비밀번호 · 티켓)를 다루므로 지우는 버퍼에만 쓴다.
         */
        [[nodiscard]] static bool decompressEnvelope( const uint8* pData, int32 size, int32 maxRawSize, SecretBuffer& outBytes,
                                                      CompressionCodecRegistrySubsystem* pRegistry = nullptr );
    };
} // namespace sw
