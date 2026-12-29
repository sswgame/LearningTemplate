/**
 * @file PropertyTestUtil.h
 * @brief 씬 데이터가 채우는 칸(비공개 PROPERTY)을 테스트가 이름으로 쓰는 도우미입니다. 글은 씬 파일을 읽을 때와 같은 길(`PropertySerializer::applyPropertyText`)로 읽습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"

#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    /**
     * @struct PropertyTestUtil
     * @brief 칸은 기반 형식까지 찾습니다(`findProperty`). 실패는 bool · nullptr 로 돌려주고 단언은 부르는 쪽이 합니다.
     */
    struct PropertyTestUtil
    {
        /** @brief @p object 의 칸 @p pName 에 @p text 를 씬 파일 글처럼 읽어 넣습니다. 칸이 없거나 글을 읽지 못하면 false 입니다. */
        template <typename TObject>
        [[nodiscard]] static bool applyText( TObject& object, const utf8* pName, string_view text )
        {
            const PropertyInfo* const pInfo = TObject::StaticType()->findProperty( hashed_string( pName ) );
            return pInfo != nullptr && PropertySerializer::applyPropertyText( *pInfo, MutableObjectAddress{ &object }, text, SerializeContext::getDefault( SerializePurpose::Authoring ) );
        }

        /**
         * @brief @p object 의 칸 @p pName 의 주소입니다. 칸이 없거나 @p T 가 칸의 형식이 아니면 nullptr 입니다.
         * @details 내장 형식(`ReflectBuiltins.xxx`)은 칸의 형식 이름을 별칭까지 풀어 `ReflectBuiltinOf<T>` 와 견준다 — float32 칸에 정수 리터럴을 쓰면 다른 비트열이 들어가던 틈을 막는다.
         *          내장이 아닌 형식(구조체 · 열거형 · 템플릿)은 파서 철자와 `ReflectTypeName::typeFullyQualifiedName` 철자가 다를 수 있어(템플릿 인자 정규화) 칸도 내장이 아니라는 것까지만 본다.
         */
        template <typename T, typename TObject>
        [[nodiscard]] static T* findValue( TObject& object, const utf8* pName )
        {
            const PropertyInfo* const pInfo = TObject::StaticType()->findProperty( hashed_string( pName ) );
            const TypeRegistry&       registry = SerializeContext::getDefault( SerializePurpose::Authoring ).getTypeRegistry();
            if ( pInfo == nullptr || ReflectBuiltinInfo::findBuiltinIndex( pInfo->_typeName, registry ) != ReflectBuiltinOf<std::remove_cv_t<T>>::kIndex )
                return nullptr;
            return pInfo->getValuePointer<T>( static_cast<void*>( &object ) );
        }

        /** @brief @p object 의 칸 @p pName 에 @p value 를 씁니다. 칸이 없거나 @p T 가 칸의 형식이 아니면 false 입니다(`findValue`). */
        template <typename T, typename TObject>
        [[nodiscard]] static bool write( TObject& object, const utf8* pName, const T& value )
        {
            T* const pValue = findValue<T>( object, pName );
            if ( pValue == nullptr )
                return false;
            *pValue = value;
            return true;
        }

        /** @brief `write` 뒤 컴포넌트의 `onPropertyChanged` 까지 부릅니다(씬을 읽을 때와 같다 — 시작 중인 서브틱 · 캐시가 따라 바뀐다). 칸이 없으면 false 이고 알리지 않습니다. */
        template <typename T, typename TComponent>
        [[nodiscard]] static bool writeAndNotify( TComponent& component, const utf8* pName, const T& value )
        {
            if ( write( component, pName, value ) == false )
                return false;
            component.onPropertyChanged( component.getTypeInfo()->requireCodeProperty( hashed_string( pName ) ).getPropertyName() );
            return true;
        }
    };
} // namespace sw
