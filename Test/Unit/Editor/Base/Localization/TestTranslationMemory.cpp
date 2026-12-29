#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Editor/Base/Localization/TranslationMemory.h"

#include "Engine/Data/Content/AssetGUID.h"
#include "Engine/Text/Localization/LocalizationProject.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestTranslationMemory )
using namespace sw;

namespace
{
    /** @struct TranslationMemoryTestAccess @brief `TranslationMemory` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TranslationMemoryTestAccess
    {
        static constexpr const utf8* kComputeSimilarity = "computeSimilarity";
        static constexpr const utf8* kCultureField = "_culture";
        static constexpr const utf8* kMapSourceToTextField = "_mapSourceToText";
        static constexpr const utf8* kLoadFromDetachedText = "loadFromDetachedText";

        static float32        computeSimilarity( string_view lhs, string_view rhs ) { return test::ReflectedMethod<float32( string_view, string_view )>::callStatic<TranslationMemory>( kComputeSimilarity, lhs, rhs ); }
        static const string&  getCulture( const TranslationMemory& self ) { return test::ReflectedFieldRead::readReference<string>( self, kCultureField ); }
        static size_t         getEntryCount( const TranslationMemory& self ) { return test::ReflectedFieldRead::readReference<map<string, TranslationMemory::Entry>>( self, kMapSourceToTextField ).size(); }
        static expected<void> loadFromDetachedText( TranslationMemory& self, string_view xmlText, string_view sourceName ) { return test::ReflectedMethod<expected<void>( string_view, string_view )>::call( self, kLoadFromDetachedText, xmlText, sourceName ); }
    };
} // namespace

// TranslationMemoryTest — 번역 메모리의 일치: 같은 원문은 그대로, 정규화가 같거나 비슷한 원문은 근사 일치, 너무 다르면 없음. 유사도는 글자 단위, XML 왕복(nogpu).

/**
 * @brief [TranslationMemoryTest] 정확히 같은 원문 → 그대로, 정규화가 같거나 비슷한 원문 → 근사 일치, 너무 다르면 없음
 */
SW_TEST_CASE( TranslationMemoryTest, ExactNormalizedAndFuzzyMatches )
{
    sw::TranslationMemory memory;
    memory.setCulture( "ko" );
    SW_EXPECT_TRUE( memory.addPair( "Open the door", "문을 연다" ) );
    SW_EXPECT_FALSE( memory.addPair( "Open the door", "문을 연다" ) ); // 같은 쌍은 바뀐 것이 아니다
    (void)memory.addPair( "Save your progress?", "진행 상황을 저장할까요?" );

    sw::TranslationMemory::Match match;
    SW_REQUIRE_TRUE( memory.tryGetBestMatch( "Open the door", match ) );
    SW_EXPECT_TRUE( match._bExact );

    SW_REQUIRE_TRUE( memory.tryGetBestMatch( "open  the door.", match ) ); // 대소문자 · 공백 · 끝 문장부호
    SW_EXPECT_FALSE( match._bExact );
    SW_EXPECT_TRUE( match._score > 0.95f );

    SW_REQUIRE_TRUE( memory.tryGetBestMatch( "Save your progress now?", match ) );
    SW_EXPECT_FALSE( match._bExact );
    SW_EXPECT_EQUAL( sw::string( "진행 상황을 저장할까요?" ), match._text );

    SW_EXPECT_FALSE( memory.tryGetBestMatch( "Completely different words", match ) );
    SW_EXPECT_NEAR( 0.0f, TranslationMemoryTestAccess::computeSimilarity( "abc", "xyz" ), 0.001 );
    SW_EXPECT_NEAR( 0.75f, TranslationMemoryTestAccess::computeSimilarity( "가나다라", "가나다마" ), 0.001 ); // 글자 단위(바이트가 아니다)
    SW_EXPECT_EQUAL( sw::string( "Open the door" ), memory.findSourceOfText( "문을 연다" ) );

    sw::TranslationMemory reloaded;
    SW_REQUIRE_TRUE( TranslationMemoryTestAccess::loadFromDetachedText( reloaded, memory.saveToString(), "tm" ) );
    SW_EXPECT_EQUAL( size_t( 2 ), TranslationMemoryTestAccess::getEntryCount( reloaded ) );
    SW_EXPECT_EQUAL( TranslationMemoryTestAccess::getCulture( memory ), TranslationMemoryTestAccess::getCulture( reloaded ) );
}

/**
 * @brief [TranslationMemoryTest] 빈 메모리도 왕복하고(`<entries>` 는 늘 쓴다), `<entries>` 가 없거나 칸이 빠진 글은 거절하고 지금 내용을 지킨다
 * @details 음성 대조: `_listEntry` 가 필수가 아니면 `<entries>` 없는 글이 빈 메모리로 읽혀 지금 내용을 지운다.
 */
SW_TEST_CASE( TranslationMemoryTest, EmptyRoundTripsAndMissingValuesAreRejected )
{
    sw::TranslationMemory empty;
    empty.setCulture( "ko" );
    sw::TranslationMemory reloaded;
    SW_REQUIRE_TRUE( TranslationMemoryTestAccess::loadFromDetachedText( reloaded, empty.saveToString(), "tm" ) );
    SW_EXPECT_EQUAL( size_t( 0 ), TranslationMemoryTestAccess::getEntryCount( reloaded ) );

    (void)reloaded.addPair( "a", "가" );
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    SW_EXPECT_FALSE( TranslationMemoryTestAccess::loadFromDetachedText( reloaded, R"(<TranslationMemory culture="ko" />)", "tm" ) );
    SW_EXPECT_FALSE( TranslationMemoryTestAccess::loadFromDetachedText( reloaded, R"(<TranslationMemory culture="ko"><entries><entry source="a" /></entries></TranslationMemory>)", "tm" ) );
    SW_EXPECT_EQUAL( size_t( 1 ), TranslationMemoryTestAccess::getEntryCount( reloaded ) );
}

SW_TEST_FILE_END()
