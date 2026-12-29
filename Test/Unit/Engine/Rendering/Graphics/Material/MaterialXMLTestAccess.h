/**
 * @file MaterialXMLTestAccess.h
 * @brief 테스트가 `MaterialXML` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Rendering/Graphics/Material/MaterialDef.h"
#include "Engine/Rendering/Graphics/Material/MaterialXML.h"

#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#if defined( SW_SHIPPING )
    #error "MaterialXMLTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct MaterialXMLTestAccess @brief `MaterialXML` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MaterialXMLTestAccess
    {
        static constexpr const utf8* kParsePropertyNode = "parsePropertyNode";

        static bool parsePropertyNode( const XMLNode& item, MaterialProperty& outProp ) { return test::ReflectedMethod<bool( const XMLNode&, MaterialProperty& )>::callStatic<MaterialXML>( kParsePropertyNode, item, outProp ); }
    };
} // namespace sw
