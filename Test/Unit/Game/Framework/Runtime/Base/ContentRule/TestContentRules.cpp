// ContentRulesTest — 콘텐츠 규칙의 선언 범위 · 연령 제한 · 지역 등급 상한(nogpu).
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/Time/DateTime.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Base/ContentRule/ContentAgeProfile.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRatingSubsystem.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRuleCatalog.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRuleDef.h"
#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Base/GameData/GamePackDataUtil.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Save/Local/MemoryLocalStoreBackend.h"
#include "Game/Framework/Runtime/Base/Save/LocalStoreSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Network/Security/FakeNetSecurityProvider.h"
#include "Unit/Game/Framework/Runtime/Base/Save/Local/ImmediateLocalStore.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <utility>

SW_TEST_FILE_BEGIN( TestContentRules )

using namespace sw;

namespace
{
    /** @struct ContentRatingSubsystemTestAccess @brief `ContentRatingSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ContentRatingSubsystemTestAccess
    {
        static constexpr const utf8* kMaskWords = "maskWords";

        static bool maskWords( string& inoutText, const vector<ContentProfanityWord>& listWord ) { return test::ReflectedMethod<bool( string&, const vector<ContentProfanityWord>& )>::callStatic<ContentRatingSubsystem>( kMaskWords, inoutText, listWord ); }
    };

    /** @struct ContentAgeProfileTestAccess @brief `ContentAgeProfile` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ContentAgeProfileTestAccess
    {
        static constexpr const utf8* kComputeAge = "computeAge";
        static constexpr const utf8* kFindBand = "findBand";

        static int32 computeAge( int32 birthYear, int32 birthMonth, const CalendarDate& today ) { return test::ReflectedMethod<int32( int32, int32, const CalendarDate& )>::callStatic<ContentAgeProfile>( kComputeAge, birthYear, birthMonth, today ); }
        static int32 findBand( const vector<ContentAgeBand>& listBand, int32 age ) { return test::ReflectedMethod<int32( const vector<ContentAgeBand>&, int32 )>::callStatic<ContentAgeProfile>( kFindBand, listBand, age ); }
    };
} // namespace

/** @brief [ContentRulesTest] 값은 선언 범위로 맞추고, 허용 나이가 제한 나이보다 낮은 제한이 모두 걸려 가장 낮은 상한이 남는다 */
SW_TEST_CASE( ContentRulesTest, AgeLimitsLowerTheValue )
{
    ContentRuleDef blood;
    blood._maxValue = 2;
    blood._listAgeLimit.resize( 2 );
    blood._listAgeLimit[0]._belowAge = 18;
    blood._listAgeLimit[0]._maxValue = 1;
    blood._listAgeLimit[1]._belowAge = 12;
    blood._listAgeLimit[1]._maxValue = 0;
    SW_EXPECT_EQUAL( 2, blood.limitValue( 9, 18 ) );
    SW_EXPECT_EQUAL( 1, blood.limitValue( 2, 15 ) );
    SW_EXPECT_EQUAL( 0, blood.limitValue( 2, 11 ) );
    SW_EXPECT_EQUAL( 0, blood.limitValue( -3, 18 ) );
}

/** @brief [ContentRulesTest] 고른 값의 글은 규칙 수와 함께 는다 — 옛 상한 4096 바이트를 넘어도 모두 실려 돌아온다 */
SW_TEST_CASE( ContentRulesTest, ChoicesPastTheOldCapRoundTrip )
{
    constexpr int32        kRuleCount = 120;
    GameObjectManager      manager;
    ContentRulesComponent* pSent     = manager.createGameObject( hashed_string( "Sent" ) )->addComponent<ContentRulesComponent>();
    ContentRulesComponent* pReceived = manager.createGameObject( hashed_string( "Received" ) )->addComponent<ContentRulesComponent>();
    SW_REQUIRE_TRUE( pSent != nullptr && pReceived != nullptr );
    vector<ContentRuleDef> listRule;
    for ( int32 index = 0; index < kRuleCount; ++index )
    {
        StringBuilder<constant::buffer::kMax128> id;
        id.appendFormat( "content.rule.with.a.long.descriptive.name.%#", index );
        ContentRuleDef rule;
        rule._id       = hashed_string( id.view() );
        rule._maxValue = 1000;
        listRule.push_back( rule );
    }
    test::ReflectedFieldRead::edit<vector<ContentRuleDef>>( *pSent, "_listRule" )     = listRule;
    test::ReflectedFieldRead::edit<vector<ContentRuleDef>>( *pReceived, "_listRule" ) = listRule;
    for ( int32 index = 0; index < kRuleCount; ++index )
    {
        SW_EXPECT_TRUE( pSent->setRule( listRule[static_cast<size_t>( index )]._id, index + 1 ) );
    }
    SW_EXPECT_TRUE( test::ReflectedFieldRead::readReference<string>( *pSent, "_overrides" ).size() > 4096 );

    Archive saved;
    pSent->writeState( saved );
    vector<uint8> bytes;
    saved.writeData( bytes );
    ComponentStateCodec::restoreComponent( *pReceived, std::move( bytes ) );
    for ( int32 index = 0; index < kRuleCount; ++index )
    {
        SW_EXPECT_EQUAL( index + 1, pReceived->getChosenValue( listRule[static_cast<size_t>( index )] ) );
    }
}

/** @brief [ContentRulesTest] 출하하는 등급 카탈로그 꼴(속성은 `_` 없이, 연령 제한은 `<AgeLimit>` 자식)이 읽히고 제한이 걸린다. 모르는 자식은 파일째 거절한다 */
SW_TEST_CASE( ContentRulesTest, CatalogReadsAgeLimits )
{
    ContentRuleCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<ContentRuleCatalog><Rule id="content.blood" maxValue="2" defaultValue="2" listChoice="Off, Reduced, Full"><AgeLimit belowAge="18" maxValue="1"/></Rule><Policy defaultRegion="kr" parentalLimitLow="12"/></ContentRuleCatalog>)", "test" ) );
    const ContentRuleDef* const pBlood = catalog.find( hashed_string( "content.blood" ) );
    SW_REQUIRE_TRUE( pBlood != nullptr );
    SW_EXPECT_EQUAL( 1, pBlood->limitValue( 2, 15 ) );

    SW_EXPECT_LOG( "Xml.UnknownElement" );
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<ContentRuleCatalog><Rule id="a"><AgeLimits/></Rule></ContentRuleCatalog>)", "test" ) );
}

/**
 * @brief [ContentRulesTest] 손으로 읽는 잎 줄(`<AgeLimit>` — `GameDataXML::readInto`)에 적힌 자식 원소도 파일째 거절한다
 * @details 결함: 줄을 손으로 읽는 카탈로그가 스키마 읽기만 부르고 그 줄의 자식을 보지 않아, 오타 난 자식 원소(지역별 제한을 적으려던 `<Region>`)가 말없이 버려졌다.
 *          판정은 `readInto` · `readDef` 한 곳이라 손으로 읽는 모든 잎 줄에 같다.
 */
SW_TEST_CASE( ContentRulesTest, UnknownChildOfAHandReadLeafRowIsRefused )
{
    ContentRuleCatalog catalog;
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<ContentRuleCatalog><Rule id="content.blood" maxValue="2" defaultValue="2"><AgeLimit belowAge="18" maxValue="1"><Region code="kr"/></AgeLimit></Rule></ContentRuleCatalog>)", "test" ) );
}

/**
 * @brief [ContentRulesTest] 등급 카탈로그는 게임 설정이 고른다 — 적으면 그 파일의 규칙이 걸리고, 적었는데 못 읽으면 기동이 실패하고, 적지 않으면 막는 것이 없다.
 *        결함: 공용 런타임이 허브 팩의 파일 경로를 코드에 박아 읽었고, 못 읽어도 제한 없이 돌았다
 */
SW_TEST_CASE( ContentRulesTest, RatingCatalogComesFromGameSettings )
{
    const hashed_string     bloodRule{ "content.blood" };
    MemoryLocalStoreBackend database;
    LocalStoreSubsystem     store{ make_unique<test::ImmediateLocalStore>( &database, LocalSealContext{} ) };

    string hubSettingsPath;
    SW_REQUIRE_TRUE( GamePackDataUtil::tryMakeTypePath( "game", "gamesettings", hubSettingsPath ) );
    GameSettings hubSettings;
    SW_REQUIRE_TRUE( hubSettings.loadFromAsset( AssetID{ hubSettingsPath } ) );
    SW_REQUIRE_TRUE( hubSettings._contentRating.isSet() );
    ContentRatingSubsystem hubRating{ store, hubSettings };
    SW_REQUIRE_TRUE( hubRating.initializeSubsystem() == SubsystemInitResult::Succeeded );
    SW_EXPECT_TRUE( hubRating.readRule( bloodRule ).has_value() );

    GameSettings missingSettings;
    SW_REQUIRE_TRUE( missingSettings.loadFromDetachedText( R"(<GameSettings startMap="game/probe/maps/start.scene.xml" defaultLanguage="ko_kr" contentRating="game/probe/data/none.contentrules.xml"/>)", "probe" ) );
    ContentRatingSubsystem missingRating{ store, missingSettings };
    SW_EXPECT_LOG( "Xml.ReadFailed" );
    SW_EXPECT_LOG( "ContentRating.CatalogNotRead" );
    SW_EXPECT_TRUE( missingRating.initializeSubsystem() == SubsystemInitResult::Failed );

    GameSettings bareSettings;
    SW_REQUIRE_TRUE( bareSettings.loadFromDetachedText( R"(<GameSettings startMap="game/probe/maps/start.scene.xml" defaultLanguage="ko_kr"/>)", "probe" ) );
    ContentRatingSubsystem bareRating{ store, bareSettings };
    SW_EXPECT_TRUE( bareRating.initializeSubsystem() == SubsystemInitResult::Succeeded );
    SW_EXPECT_FALSE( bareRating.readRule( bloodRule ).has_value() );
}

/** @brief [ContentRulesTest] 허용 나이는 지역 등급 · 확인한 나이 · 보호자 상한 가운데 가장 작고, 모르는 지역은 가장 낮은 등급이다 */
SW_TEST_CASE( ContentRulesTest, AllowedAgeIsTheStrictest )
{
    vector<ContentRegionRating> listRating;
    listRating.resize( 2 );
    listRating[0]._region = hashed_string( "kr" );
    listRating[0]._age    = 15;
    listRating[1]._region = hashed_string( "us" );
    listRating[1]._age    = 17;
    constexpr int32 kNone = ContentRegionRating::kUnknownAge;

    SW_EXPECT_EQUAL( 17, ContentRegionRating::computeAllowedAge( listRating, hashed_string( "us" ), kNone, kNone ) );
    SW_EXPECT_EQUAL( 15, ContentRegionRating::computeAllowedAge( listRating, hashed_string( "jp" ), kNone, kNone ) );
    SW_EXPECT_EQUAL( 13, ContentRegionRating::computeAllowedAge( listRating, hashed_string( "us" ), 13, kNone ) );
    SW_EXPECT_EQUAL( 12, ContentRegionRating::computeAllowedAge( listRating, hashed_string( "us" ), 30, 12 ) );
    SW_EXPECT_EQUAL( MathUtil::kMaxInt32, ContentRegionRating::computeAllowedAge( {}, hashed_string( "kr" ), kNone, kNone ) );
}

/** @brief [ContentRulesTest] 만 나이는 생월이 지나야 늘고, 미래 · 틀린 달은 모름이다. 구간은 나이 이하의 가장 큰 시작 나이다 */
SW_TEST_CASE( ContentRulesTest, AgeAndBand )
{
    CalendarDate today{};
    today._year  = 2026;
    today._month = 6;
    today._day   = 1;
    SW_EXPECT_EQUAL( 11, ContentAgeProfileTestAccess::computeAge( 2015, 1, today ) );
    SW_EXPECT_EQUAL( 10, ContentAgeProfileTestAccess::computeAge( 2015, 7, today ) );
    SW_EXPECT_EQUAL( ContentAgeProfile::kUnknown, ContentAgeProfileTestAccess::computeAge( 2027, 1, today ) );
    SW_EXPECT_EQUAL( ContentAgeProfile::kUnknown, ContentAgeProfileTestAccess::computeAge( 2000, 13, today ) );

    vector<ContentAgeBand> listBand;
    listBand.resize( 3 );
    listBand[0]._minAge = 0;
    listBand[1]._minAge = 7;
    listBand[2]._minAge = 19;
    SW_EXPECT_EQUAL( 7, ContentAgeProfileTestAccess::findBand( listBand, 11 ) );
    SW_EXPECT_EQUAL( 19, ContentAgeProfileTestAccess::findBand( listBand, 40 ) );

    ContentAgeProfile profile;
    SW_EXPECT_TRUE( profile.submitBirthDate( 2015, 1, today, listBand ) );
    SW_EXPECT_EQUAL( 7, profile.getPlayerAge() );
    SW_EXPECT_TRUE( profile.submitBirthDate( 1990, 1, today, listBand ) == false ); // 한 번만 답한다
}

/** @brief [ContentRulesTest] PIN 은 자리수가 맞아야 만들고, 정책 횟수만큼 틀리면 잠기며, 아동 구간에서 만든 PIN 은 신뢰하지 않는다. 기록은 글로 오간다 */
SW_TEST_CASE( ContentRulesTest, PinAndRecord )
{
    test::FakeNetSecurityProvider provider;
    provider._bRandomOk = SW_TRUE;
    provider._bHashOk   = SW_TRUE;
    ContentRatingPolicy policy;
    policy._pinDigits         = 4;
    policy._maxPinAttempts    = 2;
    policy._pinLockoutSeconds = 100;

    ContentAgeProfile child;
    child._band = 7;
    SW_EXPECT_TRUE( child.setPin( provider, "", "12", policy, 0 ) == false );
    SW_EXPECT_TRUE( child.setPin( provider, "", "1234", policy, 0 ) );
    SW_EXPECT_TRUE( child._bTrustedPin == false );
    SW_EXPECT_TRUE( child.verifyPin( provider, "0000", policy, 10 ) == false );
    SW_EXPECT_TRUE( child.verifyPin( provider, "0000", policy, 10 ) == false );
    SW_EXPECT_TRUE( child.verifyPin( provider, "1234", policy, 50 ) == false ); // 잠김
    SW_EXPECT_TRUE( child.verifyPin( provider, "1234", policy, 111 ) );

    child.addPlaySeconds( 3, 40 );
    child.addPlaySeconds( 3, 20 );
    SW_EXPECT_EQUAL( 60, child._playSeconds );
    child.addPlaySeconds( 4, 5 );
    SW_EXPECT_EQUAL( 5, child._playSeconds );

    ContentAgeProfile read;
    SW_EXPECT_TRUE( read.deserialize( child.serialize() ) );
    SW_EXPECT_EQUAL( 7, read._band );
    SW_EXPECT_TRUE( read.verifyPin( provider, "1234", policy, 200 ) );
    SW_EXPECT_TRUE( read.deserialize( "band=abc;" ) == false );
    SW_EXPECT_EQUAL( ContentAgeProfile::kUnknown, read._band );
    SW_EXPECT_TRUE( read.deserialize( "nope=1;" ) == false ); // 수로 읽혀도 모르는 키는 거절한다

    ContentAgeProfile blank;
    SW_EXPECT_TRUE( blank.deserialize( ContentAgeProfile{}.serialize() ) ); // PIN 없는 기록
}

/** @brief [ContentRulesTest] 가릴 말은 글자마다 `*` 가 되고, ASCII 낱말은 다른 낱말 속에서는 남으며, 한국어는 조사가 붙어도 가린다 */
SW_TEST_CASE( ContentRulesTest, MaskWords )
{
    vector<ContentProfanityWord> listWord;
    listWord.resize( 2 );
    listWord[0]._word = "hell";
    listWord[1]._word = "젠장";

    string text{ "Hello, HELL!" };
    SW_EXPECT_TRUE( ContentRatingSubsystemTestAccess::maskWords( text, listWord ) );
    SW_EXPECT_TRUE( text == "Hello, ****!" );

    string korean{ "젠장맞을 등불" };
    SW_EXPECT_TRUE( ContentRatingSubsystemTestAccess::maskWords( korean, listWord ) );
    SW_EXPECT_TRUE( korean == "**맞을 등불" );

    string clean{ "shell" };
    SW_EXPECT_TRUE( ContentRatingSubsystemTestAccess::maskWords( clean, listWord ) == false );
    SW_EXPECT_TRUE( clean == "shell" );
}

SW_TEST_FILE_END()
