/**
 * @file ID128.h
 * @brief 128 비트 고유 값 `ID128<TTag>` 와 그 글 표기입니다. 쓰임(태그)마다 형식이 달라 서로 변환되지 않는다.
 * @details 에셋 정체성(`GUID` → `AssetGUID`), 요청 추적 id(`LogTraceID`), 멱등 키(`NetIdempotencyKey`)가 이 형식이다. 셋이 같은 몸통(앞 · 뒤 64 비트,
 *          모두 0 은 없음, 운영체제 난수 생성)을 따로 들던 것을 하나로 둔다. 언리얼 `FGuid` · 유니티 `Hash128` 자리이고, 태그는 `TypedID` 와 같은 쓰임이다.
 *          - 글 표기는 하나다. 소문자 16진 32 자(하이픈 없음, 유니티 `.meta` 의 guid 표기)이고 앞 64 비트를 먼저 쓴다. 대문자 · 하이픈은 읽지 않는다.
 *            같은 값을 두 철자로 적으면 글로 대조하는 린트 · 색인이 갈린다.
 *          - 모두 0 은 "없음" 이다(`isValid`). 기본 생성이 그 값이다.
 *          - `GUID` 는 windows.h 의 전역 `GUID`(COM 의 `struct _GUID`)와 이름이 같다. sw 이름공간 안에서 Windows 형식을 쓰는 곳은 `::GUID` 로 적는다.
 */
#pragma once
#include "Core/Base/CharUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Math/SecureRandom.h"

namespace sw
{
    /**
     * @class ID128
     * @brief 쓰임 @p TTag 의 128 비트 값(앞 64 비트 `_high` · 뒤 64 비트 `_low`)입니다. 크기 · 복사 비용은 `uint64` 둘이다.
     */
    template <typename TTag>
    class ID128
    {
    public:
        /** @brief 글 표기의 길이(소문자 16진 32 자)입니다. */
        static constexpr size_t kTextLength = 32;

        constexpr ID128() = default;
        constexpr ID128( uint64 high, uint64 low )
            : _high{ high }
            , _low{ low }
        {
        }

        /**
         * @brief 운영체제 난수 128 비트로 새 값을 만듭니다(`SecureRandom`). 모두 0 은 나오지 않는다(다시 뽑는다, 2^-128).
         * @details 32 비트 씨앗 하나로 시작한 난수열은 다른 실행이 같은 씨앗을 뽑으면 같은 값 열을 다시 낸다. 에셋 GUID 는 여러 사람의 작업이 저장소에서 합쳐지고
         *          멱등 키는 재접속한 클라이언트 사이에서 겹치면 안 된다. 언리얼 `FGuid::NewGuid` 도 운영체제의 값을 쓴다.
         */
        [[nodiscard]] static ID128 create()
        {
            for ( ;; )
            {
                const uint64 high = SecureRandom::nextUint64();
                const uint64 low  = SecureRandom::nextUint64();
                if ( high != 0 || low != 0 )
                    return ID128{ high, low };
            }
        }

        /** @brief 글 표기 @p text 를 읽습니다. 소문자 16진 32 자가 아니면 없음입니다(대소문자 · 하이픈을 고쳐 읽지 않는다). 모두 0 도 읽는다. 거절은 쓰는 쪽 몫이다. */
        [[nodiscard]] static optional<ID128> tryParse( string_view text )
        {
            if ( text.size() != kTextLength )
                return nullopt;
            for ( const utf8 ch : text )
            {
                const bool bDigit    = '0' <= ch && ch <= '9';
                const bool bLowerHex = 'a' <= ch && ch <= 'f';
                if ( bDigit == false && bLowerHex == false )
                    return nullopt;
            }
            uint64 high = 0;
            uint64 low  = 0;
            if ( CharUtil::tryParseHexFixed( text.substr( 0, kHalfLength ), high ) == false || CharUtil::tryParseHexFixed( text.substr( kHalfLength ), low ) == false )
                return nullopt;
            return ID128{ high, low };
        }

        /** @brief 글 표기를 @p pOut 에 `kTextLength` 글자로 씁니다(끝의 NUL 은 쓰지 않는다). 할당이 없어 로그 줄 꼬리표가 쓴다. */
        void writeText( utf8* pOut ) const noexcept
        {
            CharUtil::writeHexDigits( pOut, _high, kHalfLength, HexCase::Lower );
            CharUtil::writeHexDigits( pOut + kHalfLength, _low, kHalfLength, HexCase::Lower );
        }

        /** @brief 글 표기(소문자 16진 32 자)입니다. */
        [[nodiscard]] string toString() const
        {
            string out( kTextLength, '0' );
            writeText( out.data() );
            return out;
        }

        /** @brief 앞 64 비트입니다(와이어 · 저장소 열쇠 칸). */
        [[nodiscard]] constexpr uint64 getHigh() const noexcept { return _high; }
        /** @brief 뒤 64 비트입니다(와이어 · 저장소 열쇠 칸). */
        [[nodiscard]] constexpr uint64 getLow() const noexcept { return _low; }
        /** @brief 모두 0 이 아니면 true 입니다. */
        [[nodiscard]] constexpr bool isValid() const noexcept { return ( _high | _low ) != 0; }
        /** @brief 해시 키(`DefaultHash`)입니다. 무작위 값이라 두 반쪽을 섞기만 한다. */
        [[nodiscard]] constexpr uint64 computeHash() const noexcept { return _high ^ _low; }

        [[nodiscard]] constexpr bool operator==( const ID128& other ) const noexcept { return _high == other._high && _low == other._low; }
        [[nodiscard]] constexpr bool operator!=( const ID128& other ) const noexcept { return ( *this == other ) == false; }
        /** @brief 정렬 순서(앞 64 비트 먼저)입니다. 글 표기의 사전순과 같다. */
        [[nodiscard]] constexpr bool operator<( const ID128& other ) const noexcept { return _high != other._high ? _high < other._high : _low < other._low; }

    private:
        static constexpr uint32 kHalfLength = static_cast<uint32>( kTextLength / 2 );
        static_assert( kHalfLength == CharUtil::kMaxHexDigitCount, "글 표기의 반쪽이 uint64 하나다" );

        uint64 _high{ 0 };
        uint64 _low{ 0 };
    };

    // 쓰임은 여기 한 곳에 둔다. 가벼운 헤더라 인터페이스 헤더가 전방 선언 대신 이것을 include 한다(별칭은 전방 선언할 수 없다).

    /** @brief 에셋 정체성(`AssetGUID`)이 드는 128 비트 고유 값입니다. 언리얼 `FGuid` 자리다. */
    using GUID = ID128<struct GUIDTag>;

    /** @brief 요청 추적 id 입니다(W3C `traceparent` 의 trace-id 와 같은 크기). 로그 문맥(`LogContext`)과 요청 헤더가 든다. */
    using LogTraceID = ID128<struct LogTraceIDTag>;

    /**
     * @brief 멱등 키입니다. 같은 키로 다시 보낸 요청은 서버가 처리하지 않고 처음 응답을 돌려줍니다(재접속 뒤에도 주체가 같으면 같습니다). 모두 0 은 키 없음입니다.
     * @details 새 키는 `NetIdempotencyKey::create` 다. 재시도마다 같은 키를 다시 써야 하며, 새로 만들면 다른 요청이 됩니다(`NetRequestClient`).
     */
    using NetIdempotencyKey = ID128<struct NetIdempotencyKeyTag>;
} // namespace sw
