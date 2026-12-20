/**
 * @file DevMethodSignature.h
 * @brief `FUNCTION( DevOnly )` 메서드의 서명 키와 호출 틀입니다(서술자 `DevMethodDesc` 는 `TypeDesc.h`). 생성 코드(`kDevMethods`)와 테스트 도우미(`test::ReflectedMethod`)만 include 한다.
 * @details 호출 틀은 인자 주소 배열을 `P...` 로 되돌려 부른다. 부르는 쪽이 적은 서명의 키가 선언과 다르면 `TypeInfo::requireDevMethod` 가 치명 오류로 멈춘다.
 *          생성 코드가 개발 구성(`#if !defined( SW_SHIPPING )`)에서만 이 틀을 쓰므로 배포에는 호출 함수 · 이름 · 키가 없다.
 */
#pragma once
#include "Core/Concurrency/ThreadRole.h"
#include "Core/Hash/Hash.h"
#include "Core/Memory/Memory.h"

#include <type_traits>
#include <utility>

namespace sw
{
    /** @brief 서명 `R( P... )` 의 호출 틀입니다(`DevMethodSignature` 의 바탕). */
    template <typename R, typename... P>
    struct DevMethodCall
    {
        using Type                   = R( P... );
        static constexpr uint64 kKey = Hash::computeTypeKey<R( P... )>();

        /**
         * @brief @p ppArgument 의 주소들을 `P...` 로 되돌려 @p call 을 부르고 반환값을 @p pResult 에 둡니다.
         * @details 값 형식 인자는 옮겨 넘기고(호출자의 사본이다), 참조 형식 인자는 그 참조 그대로 넘긴다. 참조 반환은 @p pResult 가 가리키는 포인터 칸에 주소를 쓴다.
         */
        template <typename TCall>
        static void invoke( void* const* ppArgument, void* pResult, TCall&& call )
        {
            invokeIndexed( ppArgument, pResult, call, std::index_sequence_for<P...>{} );
        }

    private:
        template <typename TCall, size_t... Index>
        static void invokeIndexed( void* const* ppArgument, void* pResult, TCall& call, std::index_sequence<Index...> )
        {
            (void)ppArgument;
            (void)pResult;
            if constexpr ( std::is_void_v<R> )
                call( static_cast<P&&>( *static_cast<std::remove_reference_t<P>*>( ppArgument[Index] ) )... );
            else if constexpr ( std::is_reference_v<R> )
                *static_cast<std::remove_reference_t<R>**>( pResult ) = &call( static_cast<P&&>( *static_cast<std::remove_reference_t<P>*>( ppArgument[Index] ) )... );
            else
                sw_placement_new( pResult ) R( call( static_cast<P&&>( *static_cast<std::remove_reference_t<P>*>( ppArgument[Index] ) )... ) );
        }
    };

    /** @brief 멤버 · 정적 함수 포인터 형식 @p TMember 에서 서명(`Type`)과 키(`kKey`)를 뽑습니다. 생성 코드가 `decltype( &Self::함수 )` 로 부른다. */
    template <typename TMember>
    struct DevMethodSignature;

    template <typename R, typename... P>
    struct DevMethodSignature<R ( * )( P... )> : DevMethodCall<R, P...>
    {
    };
    template <typename R, typename... P>
    struct DevMethodSignature<R ( * )( P... ) noexcept> : DevMethodCall<R, P...>
    {
    };
    template <typename R, typename TOwner, typename... P>
    struct DevMethodSignature<R ( TOwner::* )( P... )> : DevMethodCall<R, P...>
    {
    };
    template <typename R, typename TOwner, typename... P>
    struct DevMethodSignature<R ( TOwner::* )( P... ) noexcept> : DevMethodCall<R, P...>
    {
    };
    template <typename R, typename TOwner, typename... P>
    struct DevMethodSignature<R ( TOwner::* )( P... ) const> : DevMethodCall<R, P...>
    {
    };
    template <typename R, typename TOwner, typename... P>
    struct DevMethodSignature<R ( TOwner::* )( P... ) const noexcept> : DevMethodCall<R, P...>
    {
    };
} // namespace sw
