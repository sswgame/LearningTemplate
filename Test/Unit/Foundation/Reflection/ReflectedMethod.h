/**
 * @file ReflectedMethod.h
 * @brief 테스트가 런타임 형식의 비공개 메서드 · 칸을 friend · 공개 접근자 없이 부르는 도우미입니다(`TypeInfo::requireDevMethod` · `requireCodeProperty`, Testing.md 의 friend 규칙).
 * @details 메서드에 `FUNCTION( DevOnly )` 를 달면 개발 구성에만 호출 함수가 생긴다(`TypeInfo::_listDevMethod`). 부르는 쪽은 선언 서명을 `ReflectedMethod<R( P... )>` 로 적는다 —
 *          서명이 선언과 다르면 `requireDevMethod` 의 치명 오류다(인자 주소를 엉뚱한 형식으로 읽지 않는다). 이름은 테스트 도우미 한 곳에 상수로 둔다.
 *          칸은 `PROPERTY( Transient )` 를 단 멤버를 `reflectedField<선언 형식>` 으로 참조한다. 테스트는 배포 구성에서 돌지 않는다.
 */
#pragma once
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/DevMethodSignature.h"
#include "Foundation/Reflection/TypeInfo.h"

#include <cstddef>
#include <memory>
#include <new>
#include <type_traits>

namespace sw::test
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
            const DevMethodInfo& method = TObject::StaticType()->requireDevMethod( hashed_string( pName ), DevMethodCall<R, P...>::kKey );
            return invoke( method, const_cast<std::remove_const_t<TObject>*>( std::addressof( object ) ), argument... );
        }

        /** @brief @p TObject 의 정적 메서드 @p pName 을 부릅니다. */
        template <typename TObject>
        static R callStatic( const utf8* pName, P... argument )
        {
            const DevMethodInfo& method = TObject::StaticType()->requireDevMethod( hashed_string( pName ), DevMethodCall<R, P...>::kKey );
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
                method._pInvoke( pObject, arrArgument, &pResult );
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

    /**
     * @brief @p object 의 비공개 칸 @p pName 의 참조입니다. 칸에 `PROPERTY( Transient )` 를 달면 개발 구성 칸이 된다(`TypeInfo::requireCodeProperty`).
     * @details 형식 @p TField 는 선언 형식과 같아야 한다 — 이 도우미는 이름만 확인하고 바이트를 그 형식으로 읽는다.
     */
    template <typename TField, typename TObject>
    TField& reflectedField( TObject& object, const utf8* pName )
    {
        const PropertyInfo& property = TObject::StaticType()->requireCodeProperty( hashed_string( pName ) );
        return *property.template getValuePointer<TField>( static_cast<void*>( std::addressof( object ) ) );
    }
} // namespace sw::test
