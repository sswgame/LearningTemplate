/**
 * @file vector.h
 * @brief 연속 배열 sw::vector 입니다(std::vector 와 인터페이스 호환). 검사 구성에서는 RaceDetectContext 로 동시 접근을 잡아내고, InlineAllocator 와 함께 쓰면 SBO 를 지원합니다.
 * @details 구현은 여기 한 자리에서 구성(`SW_ENABLE_STL_CONTAINER`)으로 고른다. 기본은 자체 구현(`Native/NativeVector.h`)이고, 켜면 `sw::vector` 가 std::vector 의 형식 별칭이라
 *          사용자 코드가 std 와 그대로 바꿔 끼워진다. 레이스 검사 · 범위 밖 단언 후 자르기 · 맨 포인터 반복자 · 옮긴 뒤 빈 목록은 자체 구현에만 있고, std 구성은 표준 계약을 따른다.
 *          두 구성에 남는 검사는 형식으로 거는 `VectorElementCheck`(`vector<bool>` 금지)다. std 에 없는 연산은 멤버로 두지 않고 `VectorUtil` 에 둔다(`resizeForOverwrite`).
 *          언리얼은 `TArray` 하나로 고정해 std 와 바꿀 수 없고, EASTL 은 같은 이름 · 같은 API 의 자체 구현이라 std 와 바꿔 끼울 수 있다. 우리는 EASTL 쪽이고, 바꿔 끼우면 이름째 std 형식이 된다.
 *          `small_vector`(인라인 할당자)는 std 짝이 없어 std 구성에서도 자체 구현(`sw::native::vector`)이다. std::vector 는 할당자 안의 버퍼를 옮기지 못한다.
 *          `frame_vector` 는 아레나 할당자를 준 `vector` 라 std 구성에서 `std::vector<T, FrameAllocator<T>>` 다(std::vector 는 상태 있는 할당자를 받는다).
 */
#pragma once
#include "Core/Concurrency/RaceDetectContext.h"
#include "Core/Container/BitwiseRelocatable.h"
#include "Core/Container/InlineAllocator.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    template <typename Alloc, typename = void>
    struct has_inline_allocator : std::false_type
    {
    };
    template <typename Alloc>
    struct has_inline_allocator<Alloc, std::void_t<decltype( std::declval<Alloc&>().get_inline_buffer() )>> : std::true_type
    {
    };

    /**
     * @brief `vector` 의 원소 · 할당자 형식을 컴파일 시점에 거릅니다. `vector<bool>` 은 오류로 멈춥니다.
     * @details 불 목록은 한 가지 길로 모은다. 비트 목록은 `DynamicBitset`(리플렉션이 값 하나로 다룬다), 주소가 필요한 불 원소(리플렉션 컨테이너)는 `vector<uint8>` 이다.
     *          std 구성의 `vector<bool>` 은 비트로 묶는 프록시라 같은 이름이 구성마다 다른 뜻이 된다. std 구성에서 인라인 할당자를 준 `vector` 는 `small_vector` 로 보낸다
     *          (std::vector 는 옮길 때 버퍼 포인터를 가져가므로 원본 안의 인라인 버퍼를 가리키게 된다).
     */
    template <typename T, typename Allocator = ContainerAllocator<T>>
    struct VectorElementCheck
    {
        static_assert( std::is_same_v<std::remove_cv_t<T>, bool> == false, "sw::vector<bool> is not allowed. Use DynamicBitset (bits) or vector<uint8> (addressable flags)." );
        static_assert( kUsesStdContainers == false || has_inline_allocator<Allocator>::value == false, "std::vector cannot hold an InlineAllocator. Use small_vector<T, N>." );
        using type = void;
    };

    /**
     * @brief @p T 가 입력 반복자(`std::iterator_traits<T>::iterator_category` 가 `std::input_iterator_tag` 로 바뀐다)면 참입니다 — 반복자 쌍을 받는 생성자 · `assign` · `insert` 의 제약.
     * @details `std::vector` 와 같은 조건이다(LegacyInputIterator). 예전 제약은 "정수가 아님" 하나라 같은 형식 둘의 중괄호 목록 `{ a, b }` 가 아무 `vector<U>` 로도
     *          (a, b) 반복자 쌍으로 바뀌어 `vector<A>` · `vector<B>` 오버로드 쌍이 모호했다(RenderGraph::addPass). C++17 의 `iterator_traits` 는 반복자가 아닌 형식에 비어 있다.
     */
    template <typename T, typename = void>
    struct IsInputIterator : std::false_type
    {
    };
    template <typename T>
    struct IsInputIterator<T, std::void_t<typename std::iterator_traits<T>::iterator_category>>
        : std::is_convertible<typename std::iterator_traits<T>::iterator_category, std::input_iterator_tag>
    {
    };
    template <typename T>
    inline constexpr bool kIsInputIterator = IsInputIterator<T>::value;

    /**
     * @brief 원소를 바이트 단위로 통째로 옮겨도 되는 타입인지 판정합니다.
     * @details 복사와 소멸 어느 쪽에도 사용자 코드가 없어야 합니다. 둘 다일 때만 "원소마다 placement new" 루프를 `Memory::copy`
     *          한 번으로 바꿀 수 있습니다. 하나라도 아니면 생성자나 소멸자가 돌아야 하므로 루프가 맞습니다.
     * @note 실측: `GPUInstance`(96바이트) 20,000개를 옮기는 데 원소 루프는 329us, 바이트 복사는 ~130us 입니다. 게임 스레드가
     *       매 프레임 렌더 패킷에 스냅샷을 싣는 곳이라 그 차이가 그대로 프레임 시간입니다.
     */
    template <typename T>
    inline constexpr bool is_bitwise_copyable_v = std::is_trivially_copyable_v<T> && std::is_trivially_destructible_v<T>;

    struct VectorUtil; // 자체 구현의 `resizeForOverwrite` 를 여는 곳(std 에 없는 연산은 멤버로 공개하지 않는다)
} // namespace sw

#define SW_VECTOR_TRAITS_DEFINED 1 // 구현 헤더(Native/NativeVector.h)가 위 판정을 쓰므로 이 파일을 거쳐서만 읽힌다
#include "Core/Container/Native/NativeVector.h"

namespace sw
{
#if defined( SW_ENABLE_STL_CONTAINER )
    /** @brief std::vector 그 자체입니다. 셋째 인자는 형식 검사(`VectorElementCheck`)라 쓰는 쪽은 적지 않습니다. */
    template <typename T, typename Allocator = ContainerAllocator<T>, typename = typename VectorElementCheck<T, Allocator>::type>
    using vector = std::vector<T, Allocator>;
#endif

    template <typename T, size_t N = 32>
#if defined( SW_ENABLE_STL_CONTAINER )
    using small_vector = native::vector<T, InlineAllocator<T, N>>;
#else
    using small_vector = vector<T, InlineAllocator<T, N>>;
#endif

#if !defined( SW_ENABLE_STL_CONTAINER )
    /** @brief 버퍼 포인터와 두 수뿐이다. 인라인 버퍼를 든 것(`small_vector`)은 자기 안을 가리켜 바이트로 옮길 수 없다. std 구성의 std::vector 는 기본 판정(거짓)이다. */
    template <typename T, typename Allocator>
    struct is_bitwise_relocatable<vector<T, Allocator>> : std::bool_constant<has_inline_allocator<Allocator>::value == false && std::is_empty_v<Allocator>>
    {
    };
#endif
} // namespace sw
