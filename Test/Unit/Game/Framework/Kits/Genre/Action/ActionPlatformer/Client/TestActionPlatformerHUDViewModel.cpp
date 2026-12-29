// ActionPlatformerHUDViewModelTest — 가면 칸의 글은 이름과 랭크를 한 줄 메시지로 묶는다(nogpu, 에셋 없음).
#include "pch.h"

#include "Engine/Text/Localization/LocalizationSubsystem.h"
#include "Engine/Text/Localization/LocalizedText.h"

#include "Game/Framework/Kits/Genre/Action/ActionPlatformer/Client/ActionPlatformerHUDViewModel.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestActionPlatformerHUDViewModel )

using namespace sw;

namespace
{
    /** @struct ActionPlatformerHUDViewModelTestAccess @brief `ActionPlatformerHUDViewModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ActionPlatformerHUDViewModelTestAccess
    {
        static constexpr const utf8* kMakeMaskLine = "makeMaskLine";

        static string makeMaskLine( string_view name, optional<int32> rank ) { return test::ReflectedMethod<string( string_view, optional<int32> )>::callStatic<ActionPlatformerHUDViewModel>( kMakeMaskLine, name, std::move( rank ) ); }
    };
} // namespace

/** @brief [ActionPlatformerHUDViewModelTest] 가면을 든 칸은 이름 · 랭크가 든 메시지 한 줄이고 빈 칸은 빈 글이다. 이름의 원문은 키라 언어를 따라 풀린다 */
SW_TEST_CASE( ActionPlatformerHUDViewModelTest, MaskLineCarriesNameAndRank )
{
    LocalizationSubsystem localization;
    localization.setString( "ko", hashed_string( "ActionPlatformer.MaskWithRank" ), "{name}  랭크 {rank}" );
    localization.setString( "ko", hashed_string( "Fox" ), "여우" );
    SW_REQUIRE_TRUE( localization.setCurrentLanguage( "ko" ) );

    const string line = ActionPlatformerHUDViewModelTestAccess::makeMaskLine( "Fox", 2 );
    SW_EXPECT_EQUAL( string( "여우  랭크 2" ), LocalizedText::resolve( &localization, line ) );
    SW_EXPECT_TRUE( ActionPlatformerHUDViewModelTestAccess::makeMaskLine( "", nullopt ).empty() );
}

SW_TEST_FILE_END()
