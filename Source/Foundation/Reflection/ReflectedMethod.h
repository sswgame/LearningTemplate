/**
 * @file ReflectedMethod.h
 * @brief 개발 도구 · 에디터 · 테스트가 런타임 형식의 비공개 메서드를 friend · 공개 접근자 없이 부르는 도우미입니다(`TypeInfo::requireDevMethod`).
 * @details 메서드에 `FUNCTION( TestCallable )` 를 달면 개발 구성에만 호출 함수가 생긴다(`TypeInfo::_listDevMethod`). 부르는 쪽은 선언 서명을 `ReflectedMethod<R( P... )>` 로 적는다 —
 *          서명이 선언과 다르면 `requireDevMethod` 의 치명 오류다(인자 주소를 엉뚱한 형식으로 읽지 않는다). 이름은 쓰는 파일 한 곳에 상수로 둔다.
 *          칸은 `ReflectedFieldRead` 로 읽고 쓴다. 배포가 짓는 파일은 두 헤더 모두 include 하지 못한다(린트 `layers`).
 */
#pragma once
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/DevMethodSignature.h"
#include "Foundation/Reflection/ReflectedFieldRead.h"
#include "Foundation/Reflection/TypeInfo.h"

#include <cstddef>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>

namespace sw
{
    template <typename TSignature>
    struct ReflectedMethod;

    /**
     * @brief 선언 서명 `R( P... )`(`const` · `noexcept` 한정은 적지 않는다)의 개발 메서드를 부릅니다.
     * @details 값 인자는 `P` 로 받아 호출자 사본을 넘기고, 참조 인자는 그 참조 그대로 넘긴다. 반환이 참조면 그 참조를, 값이면 옮겨 돌려준다.
     */
    template <typename R, typename... P>
    struct ReflectedMethod<R( P... )>
    {
        /** @brief @p object 의 비정적 메서드 @p pName 을 부릅니다. 이름 · 서명이 틀리면 치명 오류입니다. */
        template <typename TObject>
        static R call( TObject& object, const utf8* pName, P... argument )
        {
            return bind( object, pName )( std::forward<P>( argument )... );
        }

        /** @brief @p object 의 메서드 @p pName 을 찾아 부를 것만 돌려줍니다. 형식 레지스트리를 잠근 채 불러야 하는 메서드는 잠그기 전에 찾아 둔다(찾기가 그 잠금을 잡는다). */
        template <typename TObject>
        static auto bind( TObject& object, const utf8* pName )
        {
            const DevMethodInfo& method  = ReflectedFieldRead::findTypeInfo<TObject>()->requireDevMethod( hashed_string( pName ), DevMethodCall<R, P...>::kKey );
            void* const          pObject = const_cast<std::remove_const_t<TObject>*>( std::addressof( object ) );
            return [&method, pObject]( P... argument ) -> R
            { return invoke( method, pObject, argument... ); };
        }

        /** @brief @p TObject 의 정적 메서드 @p pName 을 부릅니다. */
        template <typename TObject>
        static R callStatic( const utf8* pName, P... argument )
        {
            const DevMethodInfo& method = ReflectedFieldRead::findTypeInfo<TObject>()->requireDevMethod( hashed_string( pName ), DevMethodCall<R, P...>::kKey );
            return invoke( method, nullptr, argument... );
        }

    private:
        static R invoke( const DevMethodInfo& method, void* pObject, P&... argument )
        {
            // 인자 주소 배열은 길이 0 이어도 선언할 수 있게 한 칸을 더 둔다.
            void* const arrArgument[sizeof...( P ) + 1] = { const_cast<void*>( static_cast<const void*>( std::addressof( argument ) ) )..., nullptr };
            if constexpr ( std::is_void_v<R> )
            {
                method._pInvoke( pObject, arrArgument, nullptr );
            }
            else if constexpr ( std::is_reference_v<R> )
            {
                std::remove_reference_t<R>* pResult = nullptr;
                method._pInvoke( pObject, arrArgument, static_cast<void*>( &pResult ) );
                return static_cast<R>( *pResult );
            }
            else
            {
                alignas( R ) std::byte arrResult[sizeof( R )];
                method._pInvoke( pObject, arrArgument, arrResult );
                R* pValue = std::launder( reinterpret_cast<R*>( arrResult ) );
                R  result( std::move( *pValue ) );
                pValue->~R();
                return result;
            }
        }
    };
} // namespace sw
