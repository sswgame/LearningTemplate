/**
 * @file TextGathererTestAccess.h
 * @brief 테스트가 `TextGatherer` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Editor/Base/Localization/TextGatherer.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

#if defined( SW_SHIPPING )
    #error "TextGathererTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct TextGathererTestAccess @brief `TextGatherer` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TextGathererTestAccess
    {
        static constexpr const utf8* kListTextField = "_listText";
        static constexpr const utf8* kListIssueField = "_listIssue";

        static void gatherReflectedXML( TextGatherer& self, string_view xmlText, string_view originName )
        {
            XMLDocument document;
            SW_EXPECT_TRUE( document.parse( xmlText, originName ) );
            self.gatherReflectedXML( document.getRoot(), originName );
        }
        static const vector<GatheredText>&    getTexts( const TextGatherer& self ) { return test::ReflectedFieldRead::readReference<vector<GatheredText>>( self, kListTextField ); }
        static const vector<TextGatherIssue>& getIssues( const TextGatherer& self ) { return test::ReflectedFieldRead::readReference<vector<TextGatherIssue>>( self, kListIssueField ); }
    };
} // namespace sw
