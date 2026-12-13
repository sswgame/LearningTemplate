/**
 * @file ReadLimits.h
 * @brief 바깥 바이트(파일 · 패킷 · 세이브)를 읽고 쓸 때 지킬 상한입니다. 개수 · 바이트 · 중첩 깊이 상한과, 넓은 길이를 좁은 접두로 좁히는 `narrowLength` 를 한 곳에 둡니다.
 * @details 읽기기(`ByteReader` · `BitReader` · `Archive` · `LayoutSerializer`)마다 같은 판정을 따로 적던 자리다. 틀린 값은 읽기기의 끈적한 실패로 남긴다. 읽은 실수의 유한 검사는 `MathUtil::isFinite` 다.
 *          언리얼 `FArchive::ArMaxSerializeSize`(한 번에 잡는 크기 상한) · `IsError`(한 번 틀리면 아카이브 전체 실패)와 같은 자리다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"

#include <limits>
#include <type_traits>

namespace sw
{
    /**
     * @struct ReadLimits
     * @brief 입구 하나가 받는 개수 · 바이트 · 중첩 깊이의 상한입니다. 기본값이 없다(입구가 자기 상한을 적는다).
     */
    struct ReadLimits
    {
        uint64 _maxCount;     ///< 목록 · 글 하나가 받는 원소 수
        uint64 _maxByteCount; ///< 입구 하나가 받는 바이트 수
        uint32 _maxDepth;     ///< 중첩 깊이

        /** @brief 비트 스트림(`BitReader` · `BitWriter`)의 비트 위치가 int32 라 한 스트림이 담는 바이트 상한입니다. 쓰기도 이 값을 넘지 않아 쓴 스트림은 늘 읽힌다. */
        static constexpr int32 kMaxBitStreamByteCount = std::numeric_limits<int32>::max() / 8;
        /**
         * @brief XML · JSON 문서 입구(`XMLDocument` 글 파싱 · `XMLBinary` 쿠킹본 검증 · `JSONDocument` 엄격 파싱)가 받는 중첩 깊이입니다.
         * @details 문서를 재귀로 도는 코드(합치기 · 되살리기 · 직렬화 · 상속 합치기)가 모드 글 하나에 C 스택을 다 쓰지 않게 막는다. 자산마다 더 좁은 상한은 그 주인 형식의 `depthOnly` 값이다.
         */
        static constexpr uint32 kMaxDocumentDepth = 256;
        /**
         * @brief XML · JSON 문서 입구가 받는 글 바이트 수입니다. 가장 큰 데이터 파일(Config 1.26 MB, Content 0.71 MB)의 약 50 배다.
         * @details 파서가 나무를 짓기 전에 거른다. 모드나 소켓으로 받은 글 하나가 메모리를 다 쓰지 못하게 한다. pugixml 은 나무를 다 지은 뒤에 노드를 세므로
         *          XML 의 최대 메모리는 이 상한이 묶는다.
         */
        static constexpr uint64 kMaxDocumentByteCount = uint64{ 64 } << 20;
        /**
         * @brief XML · JSON 문서 하나가 담는 노드 수입니다. XML 은 원소와 속성을 더하고, JSON 은 값(객체 · 배열 · 원소)을 센다.
         * @details 가장 큰 데이터 파일(XML 원소 8012 + 속성 20045, JSON 값 8668)의 약 37 배다. 실제 문서는 노드 하나가 약 25 B 라 이 상한이 바이트 상한보다
         *          먼저 걸린다(약 25 MB). 행 하나가 노드 5 개인 생성 목록이면 약 20 만 행이다. 더 큰 목록은 팩 청크처럼 파일을 나눈다.
         */
        static constexpr uint64 kMaxDocumentNodeCount = uint64{ 1 } << 20;

        /** @brief 중첩 깊이 @p maxDepth 만 묶는 입구의 상한입니다. 개수 · 바이트 칸은 0 이라 그 판정을 물으면 거절한다. */
        [[nodiscard]] static constexpr ReadLimits depthOnly( uint32 maxDepth ) noexcept { return ReadLimits{ 0, 0, maxDepth }; }
        /** @brief XML · JSON 문서 입구의 상한입니다(`kMaxDocumentNodeCount` · `kMaxDocumentByteCount` · `kMaxDocumentDepth`). */
        [[nodiscard]] static constexpr ReadLimits forDocument() noexcept { return ReadLimits{ kMaxDocumentNodeCount, kMaxDocumentByteCount, kMaxDocumentDepth }; }

        /** @brief 선언 개수가 상한 안이고, 원소 하나가 적어도 @p minElementSize 를 차지할 때 남은 @p availableSize 에 담기면 true 입니다. 할당은 이 답을 본 뒤에 한다. */
        [[nodiscard]] constexpr bool allowsCount( uint64 declaredCount, uint64 minElementSize, uint64 availableSize ) const noexcept
        {
            return declaredCount <= _maxCount && canHoldCount( declaredCount, minElementSize, availableSize );
        }
        /** @brief 읽으면서 센 개수 @p countedSoFar 가 상한 안이면 true 입니다. 바깥이 미리 적은 개수는 남은 크기까지 보는 `allowsCount` 로 거른다. */
        [[nodiscard]] constexpr bool allowsCounted( uint64 countedSoFar ) const noexcept { return countedSoFar <= _maxCount; }
        [[nodiscard]] constexpr bool allowsByteCount( uint64 byteCount ) const noexcept { return byteCount <= _maxByteCount; }
        /** @brief 이미 받은 @p currentByteCount 에 @p appendedByteCount 를 더해도 상한 안이면 true 입니다. 더하면 넘칠 수 있어 상한에서 빼서 비교한다. */
        [[nodiscard]] constexpr bool allowsAppendedBytes( uint64 currentByteCount, uint64 appendedByteCount ) const noexcept
        {
            return currentByteCount <= _maxByteCount && appendedByteCount <= _maxByteCount - currentByteCount;
        }
        [[nodiscard]] constexpr bool allowsDepth( uint32 depth ) const noexcept { return depth <= _maxDepth; }

        /**
         * @brief 원소 @p declaredCount 개(하나가 적어도 @p minElementSize)가 @p availableSize 안에 담길 수 있으면 true 입니다. 단위(바이트 · 비트)는 셋이 같다.
         * @details 곱하면 넘쳐서 작은 입력과 "맞아" 보이므로 나눈다. 원소 크기 0 은 1 로 본다(개수 상한을 없애지 않는다).
         */
        [[nodiscard]] static constexpr bool canHoldCount( uint64 declaredCount, uint64 minElementSize, uint64 availableSize ) noexcept
        {
            return declaredCount <= availableSize / ( minElementSize > 0 ? minElementSize : 1 );
        }
    };

    /**
     * @struct WriteLimits
     * @brief 쓰는 쪽의 상한입니다. 읽는 쪽과 같은 상수에서 나와, 쓴 스트림이 읽는 쪽 상한에 걸리는 일이 없다.
     */
    struct WriteLimits
    {
        static constexpr int32 kMaxBitStreamBitCount = ReadLimits::kMaxBitStreamByteCount * 8;
        /** @brief 차례로 쓰는 쓰기기(`JSONWriter` · `XMLWriter`)가 여는 중첩 깊이입니다. 고정 배열 크기라 할당하지 않는다. */
        static constexpr uint32 kMaxWriterDepth = 32;
        static_assert( kMaxWriterDepth <= ReadLimits::kMaxDocumentDepth, "쓰기기가 쓴 문서는 문서 입구 깊이 안이어야 다시 읽힌다" );

        /** @brief 지금 @p currentBitCount 비트에 @p addedBitCount 비트를 더해도 비트 스트림 상한 안이면 true 입니다. 더하지 않고 빼서 비교한다(int32 넘침). */
        [[nodiscard]] static constexpr bool canAppendBits( int64 currentBitCount, int64 addedBitCount ) noexcept
        {
            return 0 <= addedBitCount && 0 <= currentBitCount && currentBitCount <= kMaxBitStreamBitCount && addedBitCount <= kMaxBitStreamBitCount - currentBitCount;
        }
    };

    /**
     * @brief 넓은 길이 @p length 를 좁은 길이 접두 형식 @p TNarrow 로 좁힙니다. 담기지 않으면 nullopt 입니다.
     * @details `static_cast<uint32>( size )` 는 4 GiB 에서 조용히 잘려 길이와 본문이 어긋난다. 쓰는 쪽은 nullopt 를 쓰기 실패로 남기고 아무것도 쓰지 않는다.
     */
    template <typename TNarrow, typename TWide>
    [[nodiscard]] optional<TNarrow> narrowLength( TWide length ) noexcept
    {
        static_assert( std::is_unsigned_v<TNarrow> && std::is_unsigned_v<TWide>, "narrowLength narrows unsigned lengths" );
        if ( static_cast<uint64>( length ) > static_cast<uint64>( std::numeric_limits<TNarrow>::max() ) )
            return nullopt;
        return static_cast<TNarrow>( length );
    }
} // namespace sw
