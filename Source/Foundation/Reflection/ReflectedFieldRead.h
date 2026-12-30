/**
 * @file ReflectedFieldRead.h
 * @brief 테스트가 런타임 형식의 private 칸을 getter · friend 없이 이름으로 읽고 쓰는 도우미입니다(`TypeInfo::requireCodeProperty`).
 * @details 혼자 적은 `PROPERTY( NoSave )` · `PROPERTY( CustomSave )` 의 멤버는 개발 구성에만 칸이 있다(`TypeInfo::_listDevProperty`). 평범한 값은 `read`, 그 밖의 형식은
 *          `readReference` 로 읽는다. 배포에는 그 칸이 없으므로 배포가 짓는 파일의 include 는 린트 `layers` 가 막는다(`TargetLayers.toml` 의 `clientbuild` · `serverbuild`).
 *          이름은 컴파일러가 못 본다. 개발 도구 · 에디터는 멤버 포인터를 묶어 컴파일 때 검사받는 `PrivateField`(DevTools)를 쓰고, 주소가 없는 비트 필드만 이것으로 읽는다. Foundation 에 두는 까닭: Engine · Foundation 단위 테스트는 제 모듈에 함께 지어져 DevTools 를 못 본다.
 */
#pragma once
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    struct ReflectedFieldRead
    {
        /** @brief @p TObject 의 형식 정보입니다. 개발 전용 반사(`REFLECT( DevReflect )`)는 `StaticType()` 이 없고 `swDevStaticType()` 만 있다. */
        template <typename TObject>
        static const TypeInfo* findTypeInfo()
        {
            return selectTypeInfo<TObject>( 0 );
        }

        /**
         * @brief @p object 의 칸 @p pName 의 값을 읽습니다. `TObject` 가 선언한 칸이거나 기반의 칸입니다.
         * @details 이름이 틀리면 컴파일 오류가 아니라 `requireCodeProperty` 의 치명 오류다 — 이름은 쓰는 파일 한 곳에 상수로 둔다. 깃발은 비트 필드여도 `TValue = bool` 로 읽는다.
         */
        template <typename TValue, typename TObject>
        static TValue read( const TObject& object, const utf8* pName )
        {
            return findTypeInfo<TObject>()->requireCodeProperty( hashed_string( pName ) ).template getValue<TValue>( &object );
        }

        /**
         * @brief @p object 의 칸 @p pName 을 참조로 읽습니다. 자리만 든 개발 구성 칸(포인터 · 스마트 포인터 · `DevCounter` · 원자 · 반사 안 된 구조체)을 읽을 때 쓴다.
         * @details 칸이 형식을 검사하지 않으므로 `TValue` 는 멤버의 선언 형식 그대로 적는다(`getValuePointer` 와 같은 계약). 비트 필드는 `read` 로 읽는다.
         */
        template <typename TValue, typename TObject>
        static const TValue& readReference( const TObject& object, const utf8* pName )
        {
            return *findTypeInfo<TObject>()->requireCodeProperty( hashed_string( pName ) ).template getValuePointer<TValue>( static_cast<const void*>( &object ) );
        }

        /**
         * @brief @p object 의 칸 @p pName 에 @p value 를 씁니다. 깃발은 비트 필드여도 `TValue = bool` 로 쓴다. 자리만 든 칸은 `edit` 로 참조를 받아 쓴다.
         */
        template <typename TValue, typename TObject>
        static void write( TObject& object, const utf8* pName, const TValue& value )
        {
            findTypeInfo<TObject>()->requireCodeProperty( hashed_string( pName ) ).setValue( &object, value );
        }

        /** @brief @p object 의 칸 @p pName 을 고칠 수 있는 참조로 받습니다(`readReference` 와 같은 계약 — 칸이 형식을 검사하지 않으니 `TValue` 는 선언 형식 그대로). */
        template <typename TValue, typename TObject>
        static TValue& edit( TObject& object, const utf8* pName )
        {
            return *findTypeInfo<TObject>()->requireCodeProperty( hashed_string( pName ) ).template getValuePointer<TValue>( static_cast<void*>( &object ) );
        }

    private:
        // `int` 판이 먼저 골라진다. 일반 바탕의 `StaticType()` 을 물려받은 개발 전용 파생도 자기 `swDevStaticType()` 을 답한다.
        template <typename TObject>
        static auto selectTypeInfo( int ) -> decltype( TObject::swDevStaticType() )
        {
            return TObject::swDevStaticType();
        }

        template <typename TObject>
        // NOLINTNEXTLINE(google-runtime-int): 크기가 아니라 `int` 판보다 뒤에 고르게 하는 우선순위 태그다
        static const TypeInfo* selectTypeInfo( long )
        {
            return TObject::StaticType();
        }
    };
} // namespace sw
