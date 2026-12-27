/**
 * @file AppearanceTestSlot.h
 * @brief 외형 테스트가 스펙에 슬롯 요청을 더하는 도우미입니다(Tests 폴더라 배포에 없다).
 */
#pragma once
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceSlotRequest.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CharacterAppearanceCatalog.h"

namespace sw::test
{
    struct AppearanceTestSlot
    {
        /** @brief @p inoutSpec 에 슬롯 @p pSlot 요청을 더하고 그 요청을 돌려줍니다. 아이템 id 와 보이는 외형은 둘 다 @p pVisual 이라 케이스가 필요한 칸만 고친다. */
        static AppearanceSlotRequest& equip( ExpandedAppearance& inoutSpec, const utf8* pSlot, const utf8* pVisual )
        {
            AppearanceSlotRequest request;
            request._slot          = hashed_string( pSlot );
            request._itemID        = hashed_string( pVisual );
            request._visibleVisual = hashed_string( pVisual );
            inoutSpec._listSlot.push_back( request );
            return inoutSpec._listSlot.back();
        }
    };
} // namespace sw::test
