/**
 * @file ICompressionCodec.h
 * @brief 압축 코덱 인터페이스입니다. 코덱 식별자는 `CompressionCodecKind.h` 입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Foundation/Compression/CompressionCodecKind.h"

namespace sw
{
    /**
     * @class ICompressionCodec
     * @brief 압축 · 해제 알고리즘의 인터페이스입니다.
     * @details 특정 압축 라이브러리(LZ4, Zstd 등)에 묶이지 않도록 인터페이스와 구현을 분리합니다.
     *
     *          동시 호출 계약 — 한 인스턴스의 `compress` · `decompress` · `compressBound` · `decompressBound` 는 여러 스레드에서 동시에 불립니다.
     *          레지스트리(`CompressionCodecRegistrySubsystem`)가 코덱 종류마다 인스턴스 하나만 들고 있고, 팩 쿠커는 항목별 압축을 병렬로 돌리며
     *          (`PackStreamWriter`) 팩 리더 · 네트워크 · 세이브도 같은 인스턴스를 씁니다. 그러므로 구현은 호출 사이에 바뀌는 멤버 · 정적 변수 ·
     *          재사용 버퍼를 두지 않고, 호출마다 문맥(zlib `z_stream`, zstd `CCtx`, LZ4 HC 상태)을 지역으로 만들어 호출 안에서 거둡니다.
     *          호출 횟수를 세는 테스트용 코덱 같은 것은 원자 값으로 셉니다. 상태가 꼭 필요한 압축기(학습 사전 등)는 이 인터페이스를 구현하지
     *          말고 스레드 한 개 전용 별도 클래스로 둡니다.
     */
    class SW_API ICompressionCodec
    {
    public:
        ICompressionCodec()                                          = default;
        virtual ~ICompressionCodec()                                 = default;
        ICompressionCodec( const ICompressionCodec& )                = default;
        ICompressionCodec& operator=( const ICompressionCodec& )     = default;
        ICompressionCodec( ICompressionCodec&& ) noexcept            = default;
        ICompressionCodec& operator=( ICompressionCodec&& ) noexcept = default;

        /**
         * @brief 코덱 유형을 반환합니다.
         */
        virtual CompressionCodecKind getCodecType() const = 0;

        /**
         * @brief 사람이 읽을 수 있는 코덱 이름을 반환합니다.
         */
        virtual const utf8* getCodecName() const = 0;

        /**
         * @brief 원본 크기가 uncompressedSize 일 때 압축 결과가 최악의 경우 차지할 수 있는 크기를 구합니다.
         */
        virtual size_t compressBound( size_t uncompressedSize ) const = 0;

        /**
         * @brief 압축 데이터 compressedSize 바이트가 풀려 나올 수 있는 최대 크기를 구합니다(포맷이 허락하는 최대 팽창률).
         * @details 해제하는 쪽은 스트림 헤더에 적힌 원본 크기를 그대로 할당 크기로 씁니다. 그 값을 할당 전에 이 상한과 비교해야
         *          몇 바이트짜리 망가진 입력이 수백 MB 를 잡고 초기화하게 만들지 못합니다(야간 퍼저 `Compression` 대상의 타임아웃:
         *          81 바이트 입력이 620 MB 를 요구했다). 팽창률은 포맷마다 달라서 코덱만 답할 수 있으므로 순수 가상입니다 —
         *          "모르면 무한대" 같은 기본 구현을 두면 그 코덱으로 적힌 스트림은 다시 헤더 값을 그대로 믿게 됩니다.
         *          팽창률을 곱하는 구현은 `scaleBound` 를 쓴다. size_t 가 32 비트인 대상(Android armv7 · 웹)에서는 압축 몇 MB 에 곱이 감겨 작은 상한이 나온다.
         */
        virtual size_t decompressBound( size_t compressedSize ) const = 0;

        /**
         * @brief 데이터를 압축합니다.
         * @param pSource 원본 데이터
         * @param sourceSize 원본 데이터 크기(바이트)
         * @param pDestination 압축 결과를 쓸 버퍼
         * @param destinationCapacity 대상 버퍼 용량(바이트)
         * @param outCompressedSize 실제로 쓴 압축 데이터 크기(바이트)
         * @param compressionLevel 압축 레벨
         * @return 성공하면 true
         */
        virtual bool compress( const void* pSource,
                               size_t      sourceSize,
                               void*       pDestination,
                               size_t      destinationCapacity,
                               size_t&     outCompressedSize,
                               int32       compressionLevel ) = 0;

        /**
         * @brief 압축된 데이터를 풀어 원본으로 복원합니다.
         * @param pSource 압축 데이터
         * @param sourceSize 압축 데이터 크기(바이트)
         * @param pDestination 복원 결과를 쓸 버퍼
         * @param destinationCapacity 대상 버퍼 용량(바이트)
         * @param outUncompressedSize 실제로 쓴 복원 데이터 크기(바이트)
         * @return 성공하면 true
         */
        virtual bool decompress( const void* pSource,
                                 size_t      sourceSize,
                                 void*       pDestination,
                                 size_t      destinationCapacity,
                                 size_t&     outUncompressedSize ) = 0;

    protected:
        /** @brief @p count * @p ratio 입니다. size_t 를 넘으면 size_t 최댓값으로 멈춥니다(상한이 감겨 작아지면 그 상한을 믿는 할당 · 검사가 틀린다). */
        static constexpr size_t scaleBound( size_t count, size_t ratio ) { return ratio != 0 && count > ~size_t{ 0 } / ratio ? ~size_t{ 0 } : count * ratio; }
    };
} // namespace sw
