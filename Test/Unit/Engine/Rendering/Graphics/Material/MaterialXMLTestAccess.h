/**
 * @file MaterialXMLTestAccess.h
 * @brief 테스트가 `MaterialXML` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Rendering/Graphics/Material/MaterialDef.h"
#include "Engine/Rendering/Graphics/Material/MaterialXML.h"

#if defined( SW_SHIPPING )
    #error "MaterialXMLTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct MaterialXMLTestAccess @brief `MaterialXML` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MaterialXMLTestAccess
    {
        static bool parsePropertyNode( XMLNode item, MaterialProperty& outProp ) { return MaterialXML::parsePropertyNode( item, outProp ); }
    };
} // namespace sw
