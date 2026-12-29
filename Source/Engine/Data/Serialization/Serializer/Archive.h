/**
 * @file Archive.h
 * @brief 바이너리 아카이브를 읽고 쓰는 클래스입니다. 리플렉션 직렬화는 선택입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"

#include "Foundation/Compression/CompressionCodecType.h"

#include <type_traits>

namespace sw
{
    struct float2;
    struct float3;
    struct float4;
    struct float4x4;
    struct FormatDesc;
    struct ObjectIDRemap;
    struct TypeInfo;

    enum class SerializeFormat : uint8; // 정의는 SerializePurpose.h — 널리 포함되는 아카이브 헤더가 정의 헤더를 끌어오지 않는다

    class SerializeContext;
    class SerializeReadParams;
    class SerializeWriteParams;

    /**
     * @brief 바이너리 아카이브를 읽고 씁니다. 리플렉션 직렬화는 선택입니다.
     * @details 한 값 읽기(`readString` · `readCount` · `readVarUint` …)는 값을 돌려준다(`[[nodiscard]]`, 실패면 0 · 빈 값) — 출력 인자 꼴은 반환 `bool` 을 버리면 실패를
     *          잃었고 실패 때 출력 칸이 옛 값으로 남았다. 실패는 끈적한 `isError()` 하나로 본다(`ByteReader::hasFailed` · 언리얼 `FArchive::IsError` 와 같은 자리).
     */
    class SW_API Archive
    {
    public:
        /// @brief 매직 값과 버전을 담은 헤더입니다.
        struct Header
        {
            uint64 _version{ 0 };

            union Properties
            {
                struct
                {
                    [[maybe_unused]] uint64 _reserved; ///< 깃발을 더할 때 비트 필드로 나눈다
                } _bits;

                uint64 _rawData{ 0 };
            } _properties;
        };

        static_assert( sizeof( Header ) == sizeof( uint64 ) * 2 );

        /** @brief 빈 쓰기 버퍼로 시작합니다. */
        Archive();
        /**
         * @brief 비밀(저장소 레코드 · 비밀 칸을 품은 본문)을 쓰는 빈 쓰기 아카이브입니다. 버퍼가 늘 때 옛 블록을 지우고 놓고(`SecretBuffer::grow`), 비우거나 사라질 때 지운다.
         * @details 비밀 쓰개 `BitWriter::makeSecret` 와 같은 자리다. 지우는 길은 바이트를 버퍼에 직접 쓰는 곳(`writeBytes` · 수 연산자 · `writeVarUint` · `writeVarInt`)이다.
         *          객체 쓰기(`serializeObject` · `BinarySerializer::serialize( …, Archive& )`)는 임시 버퍼를 지우는 블록(`BinarySerializer::serializeForArchive`)으로 고르고, 압축은 거절한다.
         */
        [[nodiscard]] static Archive makeSecret();
        /** @brief 복사는 막는다. 같은 바이트를 다른 커서로 읽으려면 `makeReadView` 를 쓴다(언리얼 `FArchive` 도 복사하지 않는다). */
        Archive( const Archive& ) = delete;
        /** @brief 버퍼 소유권을 넘깁니다. 데이터 위치를 매번 계산하므로 이동 뒤 버퍼 주소가 바뀌어도 된다. */
        Archive( Archive&& ) = default;
        /** @brief 디스크 파일에서 읽거나 쓸 아카이브를 엽니다. 에셋 id 는 받지 않습니다 — 에셋은 `AssetIO::readBinaryAsset` 로 읽어 버퍼 생성자로 엽니다. */
        explicit Archive( const AbsolutePath& fileName, bool bReadMode = true );
        /** @brief 메모리 버퍼를 읽기 전용으로 감쌉니다. */
        Archive( const uint8* pData, uint64 size );
        /** @brief 비밀 아카이브면 버퍼를 지운 뒤 놓습니다. */
        ~Archive();

        Archive& operator=( const Archive& ) = delete;
        /** @brief 이동 대입입니다. 받는 쪽이 비밀 아카이브면 놓는 버퍼를 먼저 지운다. */
        Archive& operator=( Archive&& other ) noexcept;

        /**
         * @brief 같은 바이트를 빌려 읽는 아카이브를 만듭니다. 읽기 위치와 오류 상태를 이어받습니다.
         * @details 이 아카이브가 살아 있고 더 쓰지 않는 동안만 유효합니다(`readSubArchive` 와 같은 빌림).
         */
        [[nodiscard]] Archive makeReadView() const;

        /** @brief 아카이브의 버퍼 데이터를 대상 벡터에 복사합니다. */
        void writeData( vector<uint8>& outListDestination ) const;
        /** @brief 쓴 바이트를 복사 없이 넘겨주고 비웁니다(버퍼째 옮긴다. `BitWriter::releaseBytes` 와 같다). 빌린 바이트면 복사해 넘깁니다. 비밀 아카이브(`makeSecret`)에는 쓸 수 없습니다. */
        [[nodiscard]] vector<uint8> releaseBytes();

        /** @brief 데이터 포인터를 반환합니다. 빌린 바이트가 있으면 그것이고, 없으면 자기 버퍼입니다. */
        const uint8* getData() const { return _pBorrowed != nullptr ? _pBorrowed : _bytes.data(); }
        /** @brief 전체 데이터 크기를 반환합니다. */
        uint64 getSize() const { return _dataSize; }
        /** @brief 현재 읽기/쓰기 오프셋을 반환합니다. */
        uint64 getOffset() const { return _offset; }
        /** @brief 읽기 모드인지 반환합니다. */
        bool isReadMode() const { return _bReadMode; }
        /** @brief 비밀 쓰기 아카이브(`makeSecret`)인지 반환합니다. 객체 쓰기가 임시 버퍼를 지우는 블록으로 고를 때 본다. */
        bool isSecret() const { return _bSecret != 0; }
        /** @brief 상태 바이트의 raw 오브젝트 id 를 옮길 표를 빌려 둡니다(없으면 옮기지 않는다). 읽는 동안 @p pRemap 이 살아 있어야 합니다. */
        void                 setObjectIDRemap( const ObjectIDRemap* pRemap ) { _pObjectIDRemap = pRemap; }
        const ObjectIDRemap* getObjectIDRemap() const { return _pObjectIDRemap; }
        /** @brief 쓰는 동안 상태 바이트에 실린 오브젝트 id(`StateIO::remapObjectID`)를 모을 목록을 빌려 둡니다. 없으면 모으지 않습니다. */
        void            setObjectIDRecord( vector<uint64>* pRecord ) { _pObjectIDRecord = pRecord; }
        vector<uint64>* getObjectIDRecord() const { return _pObjectIDRecord; }

        /**
         * @brief 오프셋을 직접 설정합니다. 데이터 끝을 넘으면 옮기지 않고 false 를 반환합니다.
         * @details 읽기 함수들은 `_offset <= _dataSize` 를 믿고 `_dataSize - _offset` 으로 남은 양을 센다. 끝을 넘긴 위치를 받으면 그 뺄셈이
         *          언더플로되어 다음 읽기가 버퍼 밖을 읽는다.
         */
        bool setOffset( uint64 offset );
        /** @brief 읽기/쓰기 모드를 바꾸고 오프셋을 처음으로 되돌립니다. */
        void setReadModeAndResetPosition( bool bReadMode );
        /**
         * @brief 새로 만든 쓰기 아카이브와 같은 상태로 되돌립니다. 바이트 버퍼의 용량은 남겨 다시 쓸 때 할당하지 않는다.
         * @details 매 틱 상태를 직렬화하는 곳(상태 해시)이 쓴다.
         */
        void resetForWrite();

        /** @brief 현재 버퍼 내용을 파일로 저장합니다. */
        [[nodiscard]] bool saveToFile( const AbsolutePath& fileName ) const;

        /**
         * @brief 형식 @p format 의 머리(표 · 판)를 씁니다.
         * @details 형식은 엔진 바닥(층 0)에 있어 이 층의 `Archive` 를 모른다. 그래서 아카이브를 받는 머리 함수는 형식이 아니라 아카이브에 둔다(`FormatDesc.h`).
         */
        void writeFormatHeader( const FormatDesc& format );
        /** @brief 머리를 읽어 표가 @p format 의 것이면 적힌 판을 돌려줍니다(옛 판도 그대로 — 올려 읽는 쪽이 판을 본다). 잘렸거나 표가 다르면 까닭입니다. 로그는 남기지 않는다. */
        [[nodiscard]] expected<uint32> readFormatVersion( const FormatDesc& format );
        /** @brief 머리를 읽어 @p format 의 지금 판인지 봅니다(`FormatDesc::check` 와 같다). 로그는 남기지 않는다. */
        [[nodiscard]] expected<void> validateFormatHeader( const FormatDesc& format );
        /** @brief `validateFormatHeader` 하고, 아니면 @p sourceName 과 까닭을 적은 오류(`Format.HeadRefused`)를 남기고 false 입니다(`FormatDesc::read` 와 같다). */
        [[nodiscard]] bool readFormatHeader( const FormatDesc& format, string_view sourceName );

        /** @brief 지정된 크기만큼 바이트를 씁니다. */
        void writeBytes( const void* pBuffer, uint64 byteSize );
        /** @brief 지정된 크기만큼 바이트를 읽어 옵니다. */
        [[nodiscard]] bool readBytes( void* pOutBuffer, uint64 byteSize );
        /** @brief 메모리 버퍼에서 데이터를 복사하지 않고 포인터 뷰를 읽어 옵니다(읽기 모드 전용). */
        const uint8* readBytesView( uint64 byteSize );

        /** @brief 문자열을 길이 접두사와 함께 기록합니다. */
        void writeString( string_view str );
        /** @brief 길이 접두사가 붙은 문자열을 읽어 옵니다. 실패면 빈 글이고 `isError()` 가 섭니다. */
        [[nodiscard]] string readString();
        /** @brief 길이 접두사가 붙은 문자열을 복사 없이 뷰로 읽어 옵니다(읽기 모드 전용). 실패면 빈 뷰이고 `isError()` 가 섭니다. */
        [[nodiscard]] string_view readStringView();

        /** @brief 오류가 났는지 반환합니다. */
        bool isError() const { return _bError == SW_TRUE; }
        /** @brief 정상 상태인지 반환합니다. */
        bool isOk() const { return _bError == SW_FALSE; }
        /** @brief 오류 상태로 만듭니다. */
        void setError() { _bError = SW_TRUE; }
        /** @brief 오류 상태를 해제합니다. */
        void clearError() { _bError = SW_FALSE; }
        /** @brief 정상 상태인지를 bool 로 반환합니다. */
        explicit operator bool() const { return isOk(); }

        /** @brief 읽을 수 있는 남은 바이트 수를 반환합니다. */
        uint64 getRemainingBytes() const { return ( getData() != nullptr && _offset < _dataSize ) ? ( _dataSize - _offset ) : 0; }
        /** @brief 남은 바이트가 @p byteSize 이상이면 true 입니다. 뺄셈으로 비교하는데, 덧셈은 큰 값에서 오버플로되기 때문입니다. */
        bool hasBytesAvailable( uint64 byteSize ) const { return ( getData() != nullptr && byteSize <= _dataSize - _offset ); }

        /**
         * @brief 원소 개수(uint32)를 읽습니다. 원소마다 적어도 @p minBytesPerElement 바이트를 쓰므로, 남은 바이트로 담을 수 없는 개수면 오류를 남기고 0 입니다.
         * @details 파일 · 세이브가 적은 개수는 이 함수로 읽은 뒤에만 할당한다 — 깨진 개수 하나가 `reserve` 로 수십 기가를 요구하지 않게 한다(`ReadLimits::canHoldCount`).
         *          할당은 `isError()` 를 본 뒤에만 한다.
         */
        [[nodiscard]] uint32 readCount( uint32 minBytesPerElement );
        /**
         * @brief 실수 @p count 개를 읽습니다. 유한하지 않은 값이 있으면 0 으로 두고 오류를 남깁니다 — `BitReader::readFiniteFloat` 와 같은 규칙이다.
         * @details 아카이브는 세이브와 스냅숏을 읽는다. 쓰는 쪽은 유한한 값만 쓰므로 NaN · 무한대는 깨졌거나 꾸민 데이터다. NaN 체력은 죽지 않는 적이 되고 NaN 시간은 비교가 늘 거짓이다.
         *          키트마다 손으로 검사하면 빠뜨린 칸이 남아 읽기 입구 하나에서 막는다. `operator>>` 의 실수 · 벡터 · 행렬이 이 길이고, 실수 배열을 통째로 읽는 쪽도 `readBytes` 가 아니라 이 함수를 쓴다.
         */
        void readFiniteFloats( float32* pOutValue, uint32 count );

        /** @brief 지정한 바이트 크기만큼을 잘라 읽기 전용 하위 아카이브로 만듭니다. */
        Archive readSubArchive( uint64 byteSize );

        /** @brief 크기 헤더(uint32)와 함께 페이로드 바이트 블록을 기록합니다. 크기가 uint32 를 넘으면 아무것도 쓰지 않고 오류를 남깁니다. */
        void writeSection( const void* pData, uint64 byteSize );
        /** @brief 크기 헤더를 읽고 그 크기만큼 페이로드 바이트 블록을 읽어 옵니다. */
        [[nodiscard]] bool readSection( vector<uint8>& outBytes );

        /**
         * @brief 바이트 그대로 쓰고 읽는 값 형식입니다(정수 · 실수 · 실수 벡터 · 행렬, 쓰기는 bool 도).
         * @details 형식을 하나씩 적는 까닭: 산술 형식 전체를 받으면 `char` · 열거가 승격 없이 제 폭으로 쓰여 읽는 쪽과 어긋난다. 목록 밖 형식은 컴파일 오류다.
         */
        template <typename T>
        static constexpr bool kIsRawInteger = std::is_same_v<T, uint8> || std::is_same_v<T, uint16> || std::is_same_v<T, uint32> || std::is_same_v<T, uint64> || std::is_same_v<T, int8> ||
                                              std::is_same_v<T, int16> || std::is_same_v<T, int32> || std::is_same_v<T, int64>;
        template <typename T>
        static constexpr bool kIsRawWriteValue = kIsRawInteger<T> || std::is_same_v<T, bool> || std::is_same_v<T, float32> || std::is_same_v<T, float64> || std::is_same_v<T, float2> ||
                                                 std::is_same_v<T, float3> || std::is_same_v<T, float4> || std::is_same_v<T, float4x4>;

        /** @brief 값을 바이트 그대로 기록합니다. bool 은 한 바이트(0 · 1)입니다. */
        template <typename T, std::enable_if_t<kIsRawWriteValue<T>, int> = 0>
        Archive& operator<<( const T& data )
        {
            if constexpr ( std::is_same_v<T, bool> )
            {
                const uint8 byte = data ? 1 : 0;
                writeBytes( &byte, sizeof( uint8 ) );
            }
            else
            {
                writeBytes( &data, sizeof( T ) );
            }
            return *this;
        }
        /** @brief 문자열을 uint32 길이 접두사와 함께 기록합니다. 길이가 uint32 를 넘으면 잘라 쓰지 않고 오류를 남깁니다. */
        Archive& operator<<( string_view data );
        /** @brief 바이트 벡터를 uint32 길이 접두사와 함께 기록합니다. 길이가 uint32 를 넘으면 잘라 쓰지 않고 오류를 남깁니다. */
        Archive& operator<<( const vector<uint8>& bytes );

        /** @brief 한 바이트를 읽습니다. 0 · 1 이 아니면 깨진 데이터라 false 로 두고 오류를 남깁니다(정의 없는 `bool` 값을 만들지 않는다). */
        Archive& operator>>( bool& bOutData );
        /** @brief 정수를 바이트 그대로 읽어 옵니다. */
        template <typename T, std::enable_if_t<kIsRawInteger<T>, int> = 0>
        Archive& operator>>( T& outData )
        {
            readLatched( &outData, sizeof( T ) );
            return *this;
        }
        /** @brief 실수를 읽어 옵니다. 유한하지 않으면 0 으로 두고 오류를 남깁니다(`readFiniteFloats`). */
        Archive& operator>>( float32& outData );
        /** @brief 값을 바이트 그대로 읽어 옵니다. */
        Archive& operator>>( float64& outData );
        /** @brief uint32 길이 접두사가 붙은 문자열을 읽어 옵니다. */
        Archive& operator>>( string& outData );
        /** @brief uint32 길이 접두사가 붙은 바이트 벡터를 읽어 옵니다. */
        Archive& operator>>( vector<uint8>& outBytes );
        /** @brief 값을 바이트 그대로 읽어 옵니다. */
        Archive& operator>>( float2& outData );
        /** @brief 값을 바이트 그대로 읽어 옵니다. */
        Archive& operator>>( float3& outData );
        /** @brief 값을 바이트 그대로 읽어 옵니다. */
        Archive& operator>>( float4& outData );
        /** @brief 값을 바이트 그대로 읽어 옵니다. */
        Archive& operator>>( float4x4& outData );

        // ------------------------------------------------------------------------------
        // 1) 형식을 고르는 객체 섹션 (BinarySerializer · JSONSerializer · XMLSerializer 연계)
        // ------------------------------------------------------------------------------
        /**
         * @brief 객체를 형식 @p format 으로 직렬화해 섹션 하나로 넣습니다. 바이너리는 코덱 바이트 + 크기 섹션, JSON · XML 은 길이를 앞에 둔 글입니다.
         * @details 언리얼 `FArchive` 깃발 · `FJsonSerializer` 처럼 형식과 모드를 이름 대신 인자로 받는다. 버전 머리는 @p params(`SerializeWriteParams::versioned`)가 정하고,
         *          들여쓰기는 JSON 만, 압축(`withCompression`)은 바이너리만 본다. 바이너리도 크기를 앞에 두어, 다른 판을 읽기 전에 거절해도 다음 값의 자리가 맞는다.
         *          코덱 바이트가 섹션 앞에 있어 읽는 쪽은 옵션 없이 풀지를 안다 — 쓰기와 읽기의 압축 설정이 어긋날 수 없다.
         *          아카이브는 세이브 · 스냅샷 · 네트워크가 함께 쓰므로 저장 목적(`SerializeContext::getPurpose`)은 늘 부르는 쪽이 정합니다.
         */
        [[nodiscard]] bool serializeObject( const void* pInstance, const TypeInfo& typeInfo, SerializeFormat format, const SerializeWriteParams& params,
                                            const SerializeContext& context );
        /**
         * @brief 형식 @p format 의 섹션 하나에서 객체를 역직렬화합니다. 읽기 모드는 @p params 입니다.
         * @details 버전 읽기(`SerializeReadParams::versioned`)는 판이 정확히 같을 때만 읽고(이관하지 않는다), 다른 판은 읽기 전에 거절해 @p pInstance 를 건드리지 않는다
         *          (`Schema.VersionMismatch` 로그가 판을 적는다).
         */
        [[nodiscard]] bool deserializeObject( void* pInstance, const TypeInfo& typeInfo, SerializeFormat format, const SerializeReadParams& params, const SerializeContext& context );

        /** @brief REFLECT 타입을 직렬화합니다. 타입이 등록되지 않았으면 false 입니다. */
        template <typename T>
        [[nodiscard]] bool serializeObject( const T& instance, SerializeFormat format, const SerializeWriteParams& params, const SerializeContext& context )
        {
            const TypeInfo* pTypeInfo = T::StaticType();
            return pTypeInfo != nullptr && serializeObject( &instance, *pTypeInfo, format, params, context );
        }

        /** @brief REFLECT 타입을 역직렬화합니다. 타입이 등록되지 않았으면 false 입니다. */
        template <typename T>
        [[nodiscard]] bool deserializeObject( T& instance, SerializeFormat format, const SerializeReadParams& params, const SerializeContext& context )
        {
            const TypeInfo* pTypeInfo = T::StaticType();
            return pTypeInfo != nullptr && deserializeObject( &instance, *pTypeInfo, format, params, context );
        }

        // ------------------------------------------------------------------------------
        // 2) 압축 섹션 (CompressionStream 연계). 압축 객체는 `serializeObject` 에 `SerializeWriteParams::withCompression` 이다
        // ------------------------------------------------------------------------------
        /** @brief 압축 코덱을 적용해 페이로드 블록을 기록합니다. */
        [[nodiscard]] bool writeCompressedSection( const void* pData, uint64 byteSize, CompressionCodecType codecType = CompressionCodecType::RLE );
        /** @brief 압축된 페이로드 블록을 읽고 원본 바이트로 복원합니다. */
        [[nodiscard]] bool readCompressedSection( vector<uint8>& outBytes );

        // ------------------------------------------------------------------------------
        // 3) 가변 길이 정수 (VarInt / ZigZag) 스트리밍
        // ------------------------------------------------------------------------------
        /** @brief 64비트 부호 없는 정수를 LEB128 가변 길이 정수로 기록합니다. */
        void writeVarUint( uint64 value );
        /** @brief 64비트 부호 있는 정수를 ZigZag + LEB128 가변 길이 정수로 기록합니다. */
        void writeVarInt( int64 value );
        // 부호가 다른 형식은 받지 않는다(`BitWriter::writeVarUint` 와 같은 규칙).
        template <typename T, std::enable_if_t<std::is_signed_v<T> || std::is_same_v<T, bool>, int> = 0>
        void writeVarUint( T value ) = delete;
        template <typename T, std::enable_if_t<std::is_unsigned_v<T>, int> = 0>
        void writeVarInt( T value ) = delete;

        /**
         * @brief LEB128 인코딩된 부호 없는 정수를 @p T(uint64 · uint32)로 읽습니다. 실패면 0 이고 `isError()` 가 섭니다(`readVarInt` 도 같다).
         * @details T 를 넘으면 잘라 읽지 않고 실패이며 읽기 자리를 되돌립니다(잘라 읽으면 깨진 아카이브가 거부되는 대신 엉뚱하게 읽힌다).
         */
        template <typename T = uint64>
        [[nodiscard]] T readVarUint();
        /** @brief ZigZag + LEB128 인코딩된 부호 있는 정수를 @p T(int64 · int32)로 읽습니다. T 범위 밖이면 실패입니다. */
        template <typename T = int64>
        [[nodiscard]] T readVarInt();

    private:
        /**
         * @brief `operator>>` 가 쓰는 읽기입니다 — 실패는 끈적한 오류 상태(`isError`)에 남고 값은 건드리지 않는다.
         * @details 부른 쪽이 읽기를 마친 뒤 `isError` 를 본다(iostream 과 같은 관용). 연산자마다 결과를 검사하면 체인(`arch >> a >> b`)을 쓸 수 없다.
         *          버리는 자리가 이 함수 하나라 연산자들에 `(void)` 가 흩어지지 않는다.
         */
        void readLatched( void* pOutBuffer, uint64 byteSize );
        /** @brief 길이 접두사(uint32)를 읽습니다. 남은 바이트보다 길면 오류를 남기고 0 입니다(글 · 바이트 목록 · 섹션 읽기가 함께 쓴다). */
        [[nodiscard]] uint32 readSectionSize();
        /** @brief 빌린 바이트를 자기 버퍼로 옮깁니다. 쓰기 전에 부릅니다(새 바이트는 빌린 바이트 뒤에 붙는다). */
        void copyBorrowedBytes();
        /** @brief 비밀 아카이브면 버퍼가 @p size 바이트를 담게 미리 늘립니다(옛 블록은 지우고 놓는다). 보통 아카이브는 vector 의 늘리기에 맡긴다. */
        void reserveBytes( size_t size );
        /** @brief 비밀 아카이브면 버퍼의 바이트를 지웁니다. */
        void wipeIfSecret();

    private:
        vector<uint8> _bytes;
        // 빌린 바이트(버퍼 생성자 · `readSubArchive`)만 가리키고 자기 버퍼면 nullptr 이다. 자기 버퍼를 가리키게 두면 복사 · 이동한 쪽이 원본 버퍼를 가리킨다.
        const uint8*           _pBorrowed;
        const ObjectIDRemap*   _pObjectIDRemap;
        vector<uint64>*        _pObjectIDRecord;
        uint64                 _dataSize;
        uint64                 _offset;
        uint8                  _bReadMode : 1;
        uint8                  _bError    : 1;
        uint8                  _bSecret   : 1; ///< `makeSecret` 으로 만든 쓰기 아카이브
        [[maybe_unused]] uint8 _reserved  : 5;
    };

    // 받는 형식마다 몸통이 .cpp 에 있다(32 비트 판은 범위 밖이면 읽기 자리를 되돌린다). 다른 형식은 몸통이 없어 컴파일에서 걸린다.
    template <>
    uint64 Archive::readVarUint<uint64>();
    template <>
    uint32 Archive::readVarUint<uint32>();
    template <>
    int64 Archive::readVarInt<int64>();
    template <>
    int32 Archive::readVarInt<int32>();
} // namespace sw
