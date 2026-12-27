/**
 * @file FormatDesc.h
 * @brief 저장 바이트 형식 하나의 선언(네 글자 표 · 지금 판)과 그 머리(표 · 판)를 쓰고 읽고 거절하는 한 길입니다.
 * @details 선언 형식이 둘이고 판을 정하는 방식으로 가른다.
 *          - `FormatDesc`: 다시 만들 수 있는 파생 데이터(쿠킹본 · 캐시 · 도구 상태). 판은 무효화 키라 바이트가 바뀌면 숫자를 올린다(`{ "SWPK", 1 }`).
 *          - `StateFormatDesc`: 게임이 남기는 바이트(세이브 · 상태 절 · 리플레이 · 서버 레코드 · 세션 스냅샷). 판은 올리기 단계 수라 숫자를 주면 컴파일되지 않는다.
 *            판만 올리고 단계를 빠뜨리거나 가운데가 빈 사슬을 쓸 수 없다. 배포 전에는 단계가 없어 판 0 이다.
 *          네 글자 표는 저장소에 하나뿐이다. 같은 표 둘은 서로의 바이트를 거절하지 못해 린트 naming-contracts 가 막는다(언리얼은 `FCustomVersion` 등록 때 GUID 겹침을 단언한다).
 *          언리얼 `FCustomVersion` 은 판을 아카이브에 등록하고 `Serialize` 가 판마다 갈라 읽고, 유니티 · Godot 은 형식 번호를 로더마다 견준다 — 여기는 갈라 읽기 대신
 *          순수 함수 단계를 두고 대조 · 거절 로그(`Format.HeadRefused` · `FormatUpgrade.*`)를 한 곳에 둔다. XML 에셋의 판은 종류 정의(`AssetTypeDesc::_formatVersion`),
 *          리플렉션 본문의 판은 타입(`REFLECT( Version )`)이고 거절 로그는 같다(`FormatUpgradeStep.h`).
 *          형식은 엔진 바닥(층 0)에 둔다. 콘텐츠(팩 · 캐시 머리)가 직렬화 층을 include 하지 않고 형식을 선언하게 하려는 것이다(언리얼 `FCustomVersion` 이 Core 에 있는 자리).
 *          아카이브를 받는 함수는 직렬화 층의 주인에 둔다. 머리 쓰기 · 읽기는 `Archive::writeFormatHeader` · `validateFormatHeader` · `readFormatHeader`,
 *          판 올림은 `FormatUpgradeStep::upgrade` 다. 이 헤더가 선언만 하고 정의를 위 층에 두면, 이 헤더만 본 아래 층 코드가 링크 오류로만 막힌다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"

namespace sw
{
    template <typename T, uint32 N>
    class basic_fixed_string; // `makeTagText` 의 반환형에만 쓴다. 부르는 .cpp 가 fixed_string.h 를 include 한다
    class Archive;
    class BitReader;
    class BitWriter;
    class ByteReader;

    /** @brief 판 n → n+1 순수 함수입니다(배열의 n 번째). 옛 본문에서 자기 칸만 읽어 새 본문 칸으로 쓴다 — 읽지 않은 꼬리(바깥 형식의 칸)는 그대로 붙는다. 못 고치면 false 입니다. */
    using FormatDescUpgradeFunction = bool ( * )( Archive& inOldBody, Archive& outNewBody );

    /**
     * @brief 저장 바이트 형식 하나입니다. 머리는 `[표 uint32][판 uint32]`(비트 스트림은 판이 가변 정수)이다.
     * @details 이 형식으로 바로 선언하는 것은 다시 만들 수 있는 파생 데이터다. 게임이 남기는 바이트는 `StateFormatDesc` 로 선언한다(`StateIO` 는 그것만 받는다).
     */
    struct SW_API FormatDesc
    {
        /** @brief 표 · 판의 바이트 수입니다. */
        static constexpr size_t kHeadBytes = 2 * sizeof( uint32 );
        /** @brief 머리가 잘렸을 때의 까닭입니다. 바이트 · 비트 · 아카이브 읽기가 같은 글을 낸다. */
        static constexpr const utf8* kHeadCutReason = "the bytes are shorter than a format head";

        uint32 _tag;
        uint32 _version;

        /** @brief 판이 다르면 거절하고 다시 만드는 형식입니다. 첫 판은 0 이다. */
        constexpr explicit FormatDesc( const utf8 ( &tag )[5], uint32 version = 0 ) noexcept
            : _tag{ makeTag( tag ) }
            , _version{ version }
        {
        }

        void write( vector<uint8>& outBytes ) const;
        void write( BitWriter& outWriter ) const;
        /** @brief 머리를 읽어 표와 판이 이 형식의 지금 판인지 봅니다. 아니면(다른 표 · 새 판 · 옛 판 · 잘린 바이트) 까닭입니다. 로그는 남기지 않는다. */
        [[nodiscard]] expected<void> check( ByteReader& reader, size_t headBytes = kHeadBytes ) const;
        [[nodiscard]] expected<void> check( BitReader& reader ) const;
        /** @brief 머리에서 읽은 값으로 봅니다(머리를 다른 칸과 함께 읽는 형식). */
        [[nodiscard]] expected<void> check( uint32 tag, uint32 version ) const;
        /** @brief `check` 하고, 아니면 @p sourceName 과 까닭을 적은 오류(`Format.HeadRefused`) 하나를 남기고 false 입니다. */
        template <typename TReader>
        [[nodiscard]] bool read( TReader& reader, string_view sourceName ) const
        {
            return report( check( reader ), sourceName );
        }
        /** @brief 표 · 판 뒤의 고정 칸까지 머리 @p headBytes 바이트가 다 있는지도 봅니다. */
        [[nodiscard]] bool read( ByteReader& reader, string_view sourceName, size_t headBytes ) const { return report( check( reader, headBytes ), sourceName ); }
        /** @brief 종류를 그릇이 아는 형식(봉투 · JSON)의 판 @p version 을 봅니다. 아니면 `read` 와 같은 오류를 남기고 false 입니다. */
        [[nodiscard]] bool accept( uint32 version, string_view sourceName ) const { return report( check( _tag, version ), sourceName ); }

        /** @brief 표가 종류를 말하는 저장 레코드의 머리(판만, 가변 정수)입니다. 읽기는 로그를 남기지 않는다 — 키를 아는 쪽이 레코드 이름과 함께 남긴다. */
        [[nodiscard]] bool readVersion( BitReader& reader ) const;

        /** @brief 판 @p fromVersion 을 @p toVersion 으로 올릴 수 없다는 오류를 남깁니다(새 판이면 `NewerThanSupported`, 아니면 `StepMissing`). 사슬마다 이것을 쓴다. */
        static void reportCannotUpgrade( string_view kind, uint32 fromVersion, uint32 toVersion );

        /** @brief @p checked 가 오류면 `Format.HeadRefused` 를 남깁니다. 오류가 아니면 true 입니다. 로그 앞에 할 일(잠금 놓기)이 있는 읽기가 `check` 뒤에 부른다. */
        static bool report( const expected<void>& checked, string_view sourceName );

        /** @brief 표의 네 글자입니다(파일 앞의 글자 순서). 거절 · 판 올림 로그가 쓴다. */
        basic_fixed_string<utf8, constant::buffer::kMax16> makeTagText() const;

    private:
        /** @brief `ByteOrderCodec::makeFourCC` 와 같은 값입니다(파일 앞의 글자 순서) — 형식을 선언하는 헤더마다 그 헤더를 끌지 않게 여기 둔다. */
        static constexpr uint32 makeTag( const utf8 ( &tag )[5] ) noexcept
        {
            return static_cast<uint32>( static_cast<uint8>( tag[0] ) ) | ( static_cast<uint32>( static_cast<uint8>( tag[1] ) ) << 8 ) | ( static_cast<uint32>( static_cast<uint8>( tag[2] ) ) << 16 ) |
                   ( static_cast<uint32>( static_cast<uint8>( tag[3] ) ) << 24 );
        }
    };

    /**
     * @brief 게임이 남기는 바이트 형식의 선언입니다: `static constexpr StateFormatDesc kStateFormat{ "INVT" };`.
     * @details 숫자 판을 받는 생성자가 없다. 배포 뒤 칸을 바꾸면 올리기 단계 배열을 주고(`{ "INVT", kArrStep }`), 옛 세이브는 `FormatUpgradeStep::upgrade` 가 그 단계로 올린다.
     */
    struct StateFormatDesc : FormatDesc
    {
        const FormatDescUpgradeFunction* _pSteps; ///< `_version` 개. 판 0 이면 비어 있다

        constexpr explicit StateFormatDesc( const utf8 ( &tag )[5] ) noexcept
            : FormatDesc{ tag }
            , _pSteps{ nullptr }
        {
        }
        /** @brief 옛 판을 단계로 올려 읽는 형식입니다. 판은 단계 수다. */
        template <size_t N>
        constexpr StateFormatDesc( const utf8 ( &tag )[5], const FormatDescUpgradeFunction ( &arrStep )[N] ) noexcept
            : FormatDesc{ tag, static_cast<uint32>( N ) }
            , _pSteps{ arrStep }
        {
        }
    };
} // namespace sw
