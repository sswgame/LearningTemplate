#include "pch.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Game/Framework/Runtime/Character/AI/Director/AIDirectorProfile.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleCatalog.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/TestTags.h"

SW_TEST_FILE_BEGIN( TestAIDirectorPhaseParams )

using namespace sw;

// 태그 목록 칸(`vector<TagID>`)은 속성 하나에 낱말을 잇는다 — 데이터가 쓰는 구분자(쉼표 · 세미콜론 · 세로줄 · 공백)를 모두 받는다. 낱말은 선언된 태그여야 한다.
SW_TEST_CASE( XMLFieldsNameListTest, ReadsEveryDataSeparatorIntoTheList )
{
    for ( const utf8* pTag : { "AIDirectorTest.Boss", "AIDirectorTest.Elite", "AIDirectorTest.Scout", "AIDirectorTest.Runner" } )
    {
        (void)test::TestRunner::declareTestTag( pTag );
    }
    XMLDocument document;
    SW_REQUIRE_TRUE( document.parse( "<Phase id=\"BuildUp\" spawnTags=\"Skeleton, AIDirectorTest.Boss;AIDirectorTest.Elite|AIDirectorTest.Scout AIDirectorTest.Runner\"/>" ) );
    sw::ValidationContext context( "test" );
    auto [phase, bPhaseRead] = XMLFields::readProperties<AIDirectorPhaseDef>( document.getRoot(), context );
    SW_REQUIRE_TRUE( bPhaseRead );
    (void)context.report();
    SW_REQUIRE_EQUAL( 5u, static_cast<uint32>( phase._listSpawnTag.size() ) );
    SW_EXPECT_TRUE( phase._listSpawnTag[0] == "Skeleton"_tag );
    SW_EXPECT_TRUE( phase._listSpawnTag[4] == "AIDirectorTest.Runner"_tag );
}

// 한 구조체에 이름 목록 칸이 둘이면 속성마다 제 칸으로 간다 — 표식이 다음 칸에 붙으면 참가자가 아키타입으로 읽힌다.
SW_TEST_CASE( XMLFieldsNameListTest, EachAttributeGoesToItsOwnListField )
{
    XMLDocument eventDocument;
    SW_REQUIRE_TRUE( eventDocument.parse( "<Event id=\"e\" npcs=\"a,b\" archetypes=\"c\"/>" ) );
    sw::ValidationContext context( "test" );
    auto [event, bEventRead] = XMLFields::readProperties<ScheduleEventDef>( eventDocument.getRoot(), context );
    SW_REQUIRE_TRUE( bEventRead );
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( event._listNPC.size() ) );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( event._listArchetype.size() ) );
    SW_EXPECT_TRUE( event._listArchetype[0] == hashed_string( "c" ) );

    XMLDocument encounterDocument;
    SW_REQUIRE_TRUE( encounterDocument.parse( "<Encounter id=\"e\" areas=\"a,b\" pacing=\"c\"/>" ) );
    auto [encounter, bEncounterRead] = XMLFields::readProperties<AIDirectorEncounterDef>( encounterDocument.getRoot(), context );
    SW_REQUIRE_TRUE( bEncounterRead );
    (void)context.report();
    SW_EXPECT_EQUAL( 2u, static_cast<uint32>( encounter._listArea.size() ) );
    SW_REQUIRE_EQUAL( 1u, static_cast<uint32>( encounter._listPacing.size() ) );
    SW_EXPECT_TRUE( encounter._listPacing[0] == hashed_string( "c" ) );
}

SW_TEST_FILE_END()
