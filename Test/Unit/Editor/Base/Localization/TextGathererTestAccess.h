/**
 * @file TextGathererTestAccess.h
 * @brief 테스트가 `TextGatherer` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Editor/Base/Localization/TextGatherer.h"

#if defined( SW_SHIPPING )
    #error "TextGathererTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct TextGathererTestAccess @brief `TextGatherer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TextGathererTestAccess
    {
        static void                           gatherReflectedXML( TextGatherer& self, string_view xmlText, string_view originName ) { self.gatherReflectedXML( xmlText, originName ); }
        static const vector<GatheredText>&    getTexts( const TextGatherer& self ) { return self._listText; }
        static const vector<TextGatherIssue>& getIssues( const TextGatherer& self ) { return self._listIssue; }
    };
} // namespace sw
