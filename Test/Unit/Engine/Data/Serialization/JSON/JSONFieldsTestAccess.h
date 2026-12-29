/**
 * @file JSONFieldsTestAccess.h
 * @brief 테스트가 `JSONFields` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/JSON/JSONFields.h"

#include "Foundation/Reflection/TypeInfo.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "JSONFieldsTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct JSONFieldsTestAccess @brief `JSONFields` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct JSONFieldsTestAccess
    {
        static constexpr const utf8* kReadKeys = "readKeys";

        static constexpr const utf8* kOverlayPropertiesOfType = "overlayPropertiesOfType";

        static bool readProperties( const JSONValue& object, void* pInstance, const void* pDefaults, const TypeInfo& typeInfo, string_view sourceName ) { return test::ReflectedMethod<bool( const JSONValue&, void*, const void*, const TypeInfo&, string_view, std::initializer_list<string_view>, vector<string>*, XMLFields::AcceptAttributeFunction )>::callStatic<JSONFields>( kReadKeys, object, pInstance, pDefaults, typeInfo, sourceName, {}, nullptr, nullptr ); }
        static bool overlayProperties( const JSONValue& object, void* pInstance, const TypeInfo& typeInfo, string_view sourceName, XMLFields::AcceptAttributeFunction pfnOtherSchema = nullptr ) { return test::ReflectedMethod<bool( const JSONValue&, void*, const TypeInfo&, string_view, XMLFields::AcceptAttributeFunction )>::callStatic<JSONFields>( kOverlayPropertiesOfType, object, pInstance, typeInfo, sourceName, pfnOtherSchema ); }
    };
} // namespace sw
