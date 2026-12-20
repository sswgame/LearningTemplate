/**
 * @file ReflectedFieldRead.h
 * @brief 테스트가 런타임 형식의 private 칸을 getter · friend 없이 읽는 도우미입니다(`TypeInfo::requireProperty`, Testing.md 의 friend 규칙).
 * @details 혼자 적은 `PROPERTY( Transient )` · `PROPERTY( CustomState )` 의 값 멤버는 개발 구성에만 칸이 있다(`TypeInfo::_listDevProperty`). 테스트는 배포 구성에서 돌지 않는다.
 */
#pragma once
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/PropertyInfo.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw::test
{
    struct ReflectedFieldRead
    {
        /**
         * @brief @p object 의 칸 @p pName 의 값을 읽습니다. `TObject` 가 선언한 칸이거나 기반의 칸입니다.
         * @details 이름이 틀리면 컴파일 오류가 아니라 `requireProperty` 의 치명 오류다 — 이름은 테스트 파일 한 곳에 상수로 둔다. 깃발은 비트 필드여도 `TValue = bool` 로 읽는다.
         */
        template <typename TValue, typename TObject>
        static TValue read( const TObject& object, const utf8* pName )
        {
            return TObject::StaticType()->requireProperty( hashed_string( pName ) ).template getValue<TValue>( &object );
        }
    };
} // namespace sw::test
