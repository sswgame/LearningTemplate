/**
 * @file ItemVisualTestCatalog.h
 * @brief 테스트 글에서 아이템 외형 카탈로그를 읽는 도우미입니다.
 */
#pragma once
#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/ItemVisualCatalog.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw::test
{
    struct ItemVisualTestCatalog
    {
        /** @brief @p pText 의 `<ItemVisualCatalog>` 를 @p outCatalog 에 읽습니다. 오류는 @p outContext 에 쌓이고 원문 이름은 `test` 입니다. XML 이 깨졌으면 false 입니다. */
        static bool load( const utf8* pText, ItemVisualCatalog& outCatalog, ValidationContext& outContext )
        {
            XMLDocument document;
            if ( document.parse( pText ) == false )
                return false;
            return outCatalog.load( document.getRoot( "ItemVisualCatalog" ), outContext, XMLSourceText{ "test", document.getSourceText() } );
        }
    };
} // namespace sw::test
