/**
 * @file CompressionStream.h
 * @brief 압축 바이너리 컨테이너입니다. 헤더 · 체크섬 · 코덱 선택을 다룹니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Container/vector.h"
#include "Core/Serialization/ByteOrderCodec.h"

#include "Foundation/Compression/ICompressionCodec.h"

namespace sw
{
    class CompressionCodecRegistrySubsystem;

    /**
     * @struct CompressionHeader
     * @brief 압축 바이너리 컨테이너의 헤더입니다(28바이트).
     * @details 이 구조체는 그대로 디스크에 기록됩니다. 필드를 더하거나 크기를 바꾸면 예전에 쓴 스트림을 읽지 못합니다.
     *          아래 `static_assert` 가 크기를 고정해 두었으니, 포맷을 정말로 바꿀 때만 `_version` 과 함께 고치십시오.
     *          Engine 의 `FormatDesc` 밖에 남은 유일한 저장 머리다. Foundation 은 Engine 을 볼 수 없고 머리가 한 구조체(판 uint8)라, 읽기는 `CompressionStream::verifyHeader` 한 곳만 한다.
     */
#pragma pack( push, 1 )
    struct SW_API CompressionHeader
    {
        /** @brief 'SWCS'(SW Compression Stream). 스트림의 첫 4바이트입니다. */
        static constexpr uint32 kMagic = ByteOrderCodec::makeFourCC( "SWCS" );
        /** @brief 현재 컨테이너 포맷 버전입니다. 읽을 때는 이 값만 받아들입니다. */
        static constexpr uint8 kVersion = 0;
        /** @brief `_flags` 비트: 해제한 뒤 원본의 FNV-1a 체크섬(`_checksum`)을 검증하라는 표시입니다. 필수라 `_flags` 는 이 값 하나여야 읽힌다(`verifyHeader`). */
        static constexpr uint16 kFlagChecksum = 0x01;

        uint32               _magic{ kMagic };
        uint8                _version{ kVersion };
        CompressionCodecType _codecType{ CompressionCodecType::None }; ///< 1바이트. enum 의 기반 타입이 uint8 이다
        uint16               _flags{ 0 };                              ///< kFlagChecksum 등의 조합
        uint64               _uncompressedSize{ 0 };
        uint64               _compressedSize{ 0 };
        uint32               _checksum{ 0 }; ///< 원본 데이터의 FNV-1a 체크섬(무결성 검증용)
    };

#pragma pack( pop )

    // 디스크 포맷이라 크기가 바뀌면 예전 스트림이 조용히 어긋난다. 주석으로 당부하는 대신 컴파일러가 지키게 한다.
    static_assert( sizeof( CompressionHeader ) == 28, "CompressionHeader 는 디스크 포맷입니다 — 28바이트가 아니면 예전 스트림을 못 읽습니다" );

    /**
     * @class CompressionStream
     * @brief 바이너리 버퍼를 압축하고 해제하는 도우미입니다.
     * @details 헤더를 붙이고 읽는 일, 체크섬 검증, 헤더에 적힌 종류에 맞는 코덱 선택을 맡습니다.
     */
    class SW_API CompressionStream
    {
    public:
        /**
         * @brief 스트림 하나가 풀어 놓을 수 있는 최대 바이트 수(1 GiB)입니다.
         * @details 헤더의 `_uncompressedSize` 는 그대로 할당 크기가 됩니다. 망가진(또는 악의적인) 헤더가 2^60 을 적어 두면 코덱이
         *          한 바이트도 읽기 전에 그 resize 에서 메모리가 바닥납니다. 압축 파일 몇 바이트로 프로세스를 죽일 수 있다는 뜻입니다.
         *          이 값은 절대 상한이고, 해제는 그 전에 코덱의 팽창률 상한(`ICompressionCodec::decompressBound`, RLE 65배 ·
         *          LZ4 255배 · Deflate 1032배 · Zstd 32768배)과도 비교합니다. 팽창률 상한만으로는 Zstd 100 KB 가 3 GB 를 요구해도 통과하므로
         *          둘 다 둡니다. 이 컨테이너가 다루는 가장 큰 데이터(씬 · 세이브 · 팩 조각)보다 넉넉히 크면서, 기계를 멈춰 세우지는
         *          않을 만큼 작은 값으로 고정합니다. 여기에 걸린다면 스트림이 잘못된 것이 아니라 그 데이터가 이 컨테이너에 맞지 않는 것입니다.
         */
        static constexpr uint64 kMaxUncompressedSize = constant::memory::kBytesPerGigabyte;

        /**
         * @brief 메모리 버퍼를 압축해 헤더가 붙은 압축 스트림을 만듭니다. 요청한 코덱이 등록되어 있지 않으면 오류를 남기고 false 입니다(다른 코덱으로 바꾸지 않습니다).
         *        원본이 `kMaxUncompressedSize` 보다 크면 읽을 수 없는 스트림이 되므로 쓰지 않고 false 입니다.
         */
        [[nodiscard]] static bool compressBuffer( const void*                              pSource,
                                                  size_t                                   sourceSize,
                                                  vector<uint8>&                           outBytes,
                                                  CompressionCodecType                     codecType        = CompressionCodecType::RLE,
                                                  int32                                    compressionLevel = 0,
                                                  const CompressionCodecRegistrySubsystem* pRegistry        = nullptr );

        /**
         * @brief 압축 스트림을 풀어 원본 바이트 버퍼를 복원합니다.
         */
        [[nodiscard]] static bool decompressBuffer( const void*                              pSource,
                                                    size_t                                   sourceSize,
                                                    vector<uint8>&                           outBytes,
                                                    const CompressionCodecRegistrySubsystem* pRegistry = nullptr );

        /**
         * @brief 압축 스트림을 풀어 크기가 정해진 출력 버퍼에 복원합니다. 헤더의 원본 크기만큼 풀리지 않으면 false 입니다.
         */
        [[nodiscard]] static bool decompressBuffer( const void*                              pSource,
                                                    size_t                                   sourceSize,
                                                    void*                                    pDestination,
                                                    size_t                                   destinationCapacity,
                                                    size_t&                                  outUncompressedSize,
                                                    const CompressionCodecRegistrySubsystem* pRegistry = nullptr );

        /**
         * @brief 압축 스트림의 헤더를 검증하고 메타데이터를 읽습니다. 두 해제 길이 이것 하나로 머리를 본다.
         * @details `compressBuffer` 가 쓰지 않는 머리(모르는 판 · 코덱 · 플래그, 페이로드보다 큰 압축 크기, 상한을 넘거나 0 인 원본 크기)는 false 입니다.
         */
        [[nodiscard]] static bool verifyHeader( const void*        pData,
                                                size_t             dataSize,
                                                CompressionHeader& outHeader );

        /**
         * @brief 버퍼의 FNV-1a 32비트 체크섬을 구합니다.
         */
        static uint32 computeChecksum( const void* pData, size_t dataSize );
    };
} // namespace sw
