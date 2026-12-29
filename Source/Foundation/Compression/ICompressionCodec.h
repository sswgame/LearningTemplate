/**
 * @file ICompressionCodec.h
 * @brief 압축 코덱의 식별자(`CompressionCodecType` · `CompressionCodecTypeInfo`)와 인터페이스(`ICompressionCodec`)입니다. 엔진 코덱의 클래스는 `ICompressionCodec.cpp` 안에만 있다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class ICompressionCodec;

    /**
     * @enum CompressionCodecType
     * @brief 지원하는 압축 코덱의 식별자입니다.
     * @details 스트림 헤더(`CompressionStream`) · 팩 헤더(`PackHeader::_compressionType`) · 네트워크 봉투 · 로컬 슬롯 봉투가 이 값을 그대로 디스크 · 와이어에 쓴다.
     *          그래서 값을 열거자마다 적고, 새 코덱은 `Custom` 앞 빈 값에 덧붙인다. 유니티도 압축 종류 하나(`CompressionType`)를 번들 · 빌드가 같이 쓴다.
     *          데이터(PackConfig `_codec`)는 이름으로 읽는다(`ENUM()`).
     */
    ENUM()
    enum class CompressionCodecType : uint8
    {
        None   = 0,   ///< 무압축(그대로 복사)
        RLE    = 1,   ///< 빠른 바이트 단위 RLE
        LZ4    = 2,   ///< LZ4. 해제가 가장 빠르다(로딩 시간이 곧 해제 시간인 곳)
        Zstd   = 3,   ///< Zstandard. 결과가 가장 작다(배포물)
        Zlib   = 4,   ///< Deflate. 팩의 기본 코덱이다(`PackConfig`)
        Custom = 255, ///< 사용자 정의 코덱
    };

    /**
     * @brief `CompressionCodecType` 에 딸린 사실을 묻는 곳입니다 — 디스크 · 와이어 바이트, 레벨 범위, 엔진이 가진 코덱. 셋 다 코덱 표(`ICompressionCodec.cpp`) 하나를 읽는다.
     * @details 디스크 · 와이어 바이트는 쓰는 쪽이 `toByte`, 읽는 쪽이 `tryFromByte` 로만 오간다. 읽은 바이트를 열거로 그냥 캐스팅하면 열거자 밖 값(5 · 254)이 코덱 조회까지 흘러간다.
     */
    struct SW_API CompressionCodecTypeInfo
    {
        static constexpr uint8 toByte( CompressionCodecType type ) { return static_cast<uint8>( type ); }

        /** @brief @p value 가 엔진 코덱이나 `Custom` 이면 @p outType 에 담고 true, 아니면 false 입니다(사용자 코덱이 등록됐는지는 보지 않는다). */
        [[nodiscard]] static bool tryFromByte( uint8 value, CompressionCodecType& outType );

        /**
         * @brief @p level 이 @p type 코덱에 넘길 수 있는 압축 레벨인지 봅니다. 0 은 모든 코덱의 "기본" 이고 음수는 받지 않습니다.
         * @details 레벨을 쓰지 않는 코덱(None · RLE)은 0 만 받고, 사용자 코덱(Custom)은 코덱이 스스로 거절하므로 막지 않는다. 설정 검사(`PackCompressionSettings::validate`)와
         *          팩 쓰기 입구(`PackStreamWriter::open`)가 이 판정 하나를 쓴다. 쿠킹이 한참 돈 뒤 블록 압축에서 지지 않게 하려는 것이다. 레지스트리 없이도 답한다.
         */
        [[nodiscard]] static bool isLevelSupported( CompressionCodecType type, int32 level );

        /** @brief 엔진 코덱을 하나씩 만듭니다. `CompressionCodecRegistrySubsystem` 의 생성자만 부르고, 쓰는 쪽은 그 `findCodec` 으로 받는다. */
        [[nodiscard]] static vector<shared_ptr<ICompressionCodec>> makeCodecs();
    };

    /**
     * @class ICompressionCodec
     * @brief 압축 · 해제 알고리즘의 인터페이스입니다.
     * @details 특정 압축 라이브러리(LZ4, Zstd 등)에 묶이지 않도록 인터페이스와 구현을 분리합니다.
     *
     *          동시 호출 계약 — 한 인스턴스의 `compress` · `decompress` · `compressBound` · `decompressBound` 는 여러 스레드에서 동시에 불립니다.
     *          레지스트리(`CompressionCodecRegistrySubsystem`)가 코덱 종류마다 인스턴스 하나만 들고 있고, 팩 쿠커는 항목별 압축을 병렬로 돌리며
     *          (`PackStreamWriter`) 팩 리더 · 네트워크 · 세이브도 같은 인스턴스를 씁니다. 그러므로 구현은 호출끼리 상태를 나누지
     *          않습니다. 문맥(zlib `z_stream`, zstd `CCtx`, LZ4 HC 상태)은 호출마다 하나를 혼자 쓰고, 다시 쓰려면 잠금을 쥔 유휴 목록에 돌려놓습니다.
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
        virtual CompressionCodecType getCodecType() const = 0;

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
