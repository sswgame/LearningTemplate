#include "pch.h"

#include "Editor/Base/Workspace/Undo/CommandStack.h"

#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Progression/Model/SkillTreeEditModel.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/SkillTreeCatalog.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestSkillTreeEditModel )

// SkillTreeEditModelTest — 스킬 트리 편집 모델: 선행 잇기 · 랭크 · 빼기, 스킬 더하기, 스킬을 빼며 그것을 요구하던 조건까지 한 단계로 빼기, 로더가 거절하는 순환 · 랭크.
// 명령마다 실행 → 되돌리기 한 단계를 보고, 고친 원문을 런타임(`SkillTreeCatalog`)으로 다시 읽어 같은 값인지 본다(데이터 왕복). 원문의 주석은 남는다.

using namespace sw;
using namespace sw::editor;

namespace
{
    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 }; ///< 테스트마다 새로 만드는 되돌리기 스택의 한도

    /** @brief 트리 둘. 앞 트리는 power 가 뒤에 적힌 stance 와 basic 의 랭크 2 를 요구한다. */
    constexpr const utf8* kSkillXML = "<SkillTreeCatalog>\n"
                                      "  <Tree id=\"combat\">\n"
                                      "    <!-- 기본기 -->\n"
                                      "    <Skill id=\"basic\" maxRank=\"3\"/>\n"
                                      "    <Skill id=\"power\" name=\"Power\" cost=\"2\" level=\"4\" spent=\"3\" group=\"path\" ability=\"GA_Power\"><Require skillID=\"basic\" rank=\"2\"/><Require skillID=\"stance\"/><Stats attack=\"5\"/></Skill>\n"
                                      "    <Skill id=\"stance\"/>\n"
                                      "    <Skill id=\"burst\"><Require skillID=\"power\"/></Skill>\n"
                                      "  </Tree>\n"
                                      "  <Tree id=\"craft\">\n"
                                      "    <Skill id=\"forge\"/>\n"
                                      "  </Tree>\n"
                                      "</SkillTreeCatalog>\n";

    constexpr uint32 kCombat = 0;
    constexpr uint32 kCraft  = 1;
    constexpr uint32 kBasic  = 0;
    constexpr uint32 kPower  = 1;
    constexpr uint32 kStance = 2;
    constexpr uint32 kBurst  = 3;
} // namespace

// 행은 런타임이 읽은 값이다: 적지 않은 칸의 기본값, 뒤에 적힌 선행의 번호와 랭크, 깊이.
SW_TEST_CASE( SkillTreeEditModelTest, RowsComeFromTheRuntime )
{
    CommandStack       modelStack{ kTestLimit };
    SkillTreeEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kSkillXML ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), model.getTreeRows().size() );
    SW_REQUIRE_EQUAL( size_t( 4 ), model.getTreeRows()[kCombat]._listSkill.size() );

    const SkillTreeEditModel::SkillRow* pPower = model.findSkill( kCombat, kPower );
    SW_REQUIRE_NOT_NULL( pPower );
    SW_EXPECT_EQUAL( string( "Power" ), pPower->_name );
    SW_EXPECT_EQUAL( string( "path" ), pPower->_group );
    SW_EXPECT_EQUAL( string( "GA_Power" ), pPower->_ability );
    SW_EXPECT_EQUAL( 1, pPower->_maxRank );
    SW_EXPECT_EQUAL( 2, pPower->_cost );
    SW_EXPECT_EQUAL( 4, pPower->_requiredLevel );
    SW_EXPECT_EQUAL( 3, pPower->_requiredSpent );
    SW_REQUIRE_EQUAL( size_t( 2 ), pPower->_listRequirement.size() );
    SW_EXPECT_EQUAL( kBasic, pPower->_listRequirement[0]._skill );
    SW_EXPECT_EQUAL( 2, pPower->_listRequirement[0]._rank );
    SW_EXPECT_EQUAL( kStance, pPower->_listRequirement[1]._skill );
    SW_EXPECT_EQUAL( 1, pPower->_listRequirement[1]._rank );

    SW_EXPECT_EQUAL( 1, pPower->_depth );
    SW_EXPECT_EQUAL( 2, model.findSkill( kCombat, kBurst )->_depth );
    SW_EXPECT_TRUE( model.findSkill( kCombat, 9 ) == nullptr );
    SW_EXPECT_TRUE( model.findSkill( 9, 0 ) == nullptr );
}

// 선행을 더하고 랭크를 바꾸고 빼도 다른 선행의 랭크와 주석이 남고, 단계마다 되돌아온다. 같은 선행 · 자기 자신은 더하지 않는다.
SW_TEST_CASE( SkillTreeEditModelTest, RequirementsRoundTrip )
{
    CommandStack       modelStack{ kTestLimit };
    SkillTreeEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kSkillXML ) );

    SW_EXPECT_FALSE( model.addRequirement( kCombat, kPower, kBasic ) );
    SW_EXPECT_FALSE( model.addRequirement( kCombat, kPower, kPower ) );
    SW_REQUIRE_TRUE( model.addRequirement( kCombat, kBurst, kBasic ) );
    SW_REQUIRE_TRUE( model.setRequirementRank( kCombat, kBurst, kBasic, 3 ) );
    SW_EXPECT_FALSE( model.setRequirementRank( kCombat, kBurst, kBasic, 3 ) );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<Require skillID=\"power\"/>" ) != string::npos );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<Require skillID=\"basic\" rank=\"3\"" ) != string::npos );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<!-- 기본기 -->" ) != string::npos );

    SkillTreeCatalog reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( model.getDocument().getText(), "SkillTreeEditModelTest" ) );
    const SkillTreeDef* pTree = reloaded.find( hashed_string( "combat" ) );
    SW_REQUIRE_NOT_NULL( pTree );
    const SkillDef* pBurst = pTree->findSkill( hashed_string( "burst" ) );
    SW_REQUIRE_NOT_NULL( pBurst );
    SW_REQUIRE_EQUAL( size_t( 2 ), pBurst->_listRequirement.size() );
    SW_EXPECT_EQUAL( 3, pBurst->_listRequirement[1]._rank );

    SW_REQUIRE_TRUE( model.removeRequirements( kCombat, {
                                                            SkillTreeEditModel::RequirementLink{ kBurst, kPower }
    } ) );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<Require skillID=\"power\"/>" ) == string::npos );
    SW_REQUIRE_EQUAL( size_t( 1 ), model.findSkill( kCombat, kBurst )->_listRequirement.size() );
    SW_EXPECT_EQUAL( 3, model.findSkill( kCombat, kBurst )->_listRequirement[0]._rank );
    SW_REQUIRE_TRUE( model.removeRequirements( kCombat, {
                                                            SkillTreeEditModel::RequirementLink{ kBurst, kBasic }
    } ) );
    SW_EXPECT_TRUE( model.findSkill( kCombat, kBurst )->_listRequirement.empty() );

    for ( int32 step = 0; step < 4; ++step )
    {
        SW_REQUIRE_TRUE( modelStack.undo() );
    }
    SW_EXPECT_EQUAL( string( kSkillXML ), model.getDocument().getText() );
    SW_EXPECT_FALSE( modelStack.undo() );
}

// 순환과 닿을 수 없는 랭크는 로더가 거절한다 — 원문 · 행은 그대로고 이유가 남는다.
SW_TEST_CASE( SkillTreeEditModelTest, UnlearnableEditsAreRefused )
{
    CommandStack       modelStack{ kTestLimit };
    SkillTreeEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kSkillXML ) );

    SW_EXPECT_LOG( "SkillTree.SkillNeverLearnable" ); // 틀린 후보를 로더가 읽어 보며 내는 오류가 이 테스트가 보려는 판정이다
    SW_EXPECT_FALSE( model.addRequirement( kCombat, kBasic, kBurst ) );
    SW_EXPECT_FALSE( model.getDocument().getError().empty() );
    SW_EXPECT_FALSE( model.setRequirementRank( kCombat, kPower, kBasic, 4 ) );
    SW_EXPECT_FALSE( model.setSkillInteger( kCombat, kBasic, XMLFields::getFieldAttributeName( &SkillDef::_maxRank ), 1 ) ); // power 가 랭크 2 를 요구한다
    SW_EXPECT_EQUAL( string( kSkillXML ), model.getDocument().getText() );
    SW_REQUIRE_NOT_NULL( model.findSkill( kCombat, kBasic ) );
    SW_EXPECT_TRUE( model.findSkill( kCombat, kBasic )->_listRequirement.empty() );
    SW_EXPECT_FALSE( modelStack.undo() );
}

// 스킬을 빼면 그것을 요구하던 조건도 함께 빠지고(다른 선행과 랭크는 남는다) 되돌리기 한 단계로 모두 돌아온다.
SW_TEST_CASE( SkillTreeEditModelTest, RemovingASkillTakesItsRequirementsInOneStep )
{
    CommandStack       modelStack{ kTestLimit };
    SkillTreeEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kSkillXML ) );

    SW_REQUIRE_TRUE( model.removeSkills( kCombat, { kStance } ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), model.getTreeRows()[kCombat]._listSkill.size() );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<Require skillID=\"basic\" rank=\"2\"/>" ) != string::npos );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "stance" ) == string::npos );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<Stats attack=\"5\"/>" ) != string::npos );
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( string( kSkillXML ), model.getDocument().getText() );

    SW_REQUIRE_TRUE( model.removeSkills( kCombat, { kPower } ) );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<Require" ) == string::npos );
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( string( kSkillXML ), model.getDocument().getText() );
    SW_EXPECT_FALSE( model.removeSkills( kCombat, { kBasic, 9 } ) );
}

// 여럿을 한 번에 빼도 되돌리기 한 단계다. 없는 선행이 섞이면 아무것도 빼지 않는다.
SW_TEST_CASE( SkillTreeEditModelTest, RemovingSeveralIsOneStep )
{
    CommandStack       modelStack{ kTestLimit };
    SkillTreeEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kSkillXML ) );

    SW_REQUIRE_TRUE( model.removeSkills( kCombat, { kBasic, kStance } ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), model.getTreeRows()[kCombat]._listSkill.size() );
    SW_EXPECT_TRUE( model.findSkill( kCombat, 0 )->_listRequirement.empty() ); // power 의 선행 둘이 함께 빠졌다
    SW_EXPECT_EQUAL( size_t( 1 ), model.findSkill( kCombat, 1 )->_listRequirement.size() );
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( string( kSkillXML ), model.getDocument().getText() );
    SW_EXPECT_FALSE( modelStack.undo() );

    SW_EXPECT_FALSE( model.removeRequirements( kCombat, {
                                                            SkillTreeEditModel::RequirementLink{kPower,  kBasic},
                                                            SkillTreeEditModel::RequirementLink{kBurst, kStance}
    } ) );
    SW_REQUIRE_TRUE( model.removeRequirements( kCombat, {
                                                            SkillTreeEditModel::RequirementLink{kPower, kBasic},
                                                            SkillTreeEditModel::RequirementLink{kBurst, kPower}
    } ) );
    SW_EXPECT_EQUAL( size_t( 1 ), model.findSkill( kCombat, kPower )->_listRequirement.size() );
    SW_EXPECT_TRUE( model.findSkill( kCombat, kBurst )->_listRequirement.empty() );
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( string( kSkillXML ), model.getDocument().getText() );
}

// 새 스킬은 고른 트리 끝에 겹치지 않는 id 로 서고, 글 · 수 칸이 원문과 행에 함께 남는다. 빈 글은 칸을 뺀다.
SW_TEST_CASE( SkillTreeEditModelTest, AddedSkillTakesItsValues )
{
    CommandStack       modelStack{ kTestLimit };
    SkillTreeEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kSkillXML ) );

    const optional<uint32> added = model.addSkill( kCraft );
    SW_REQUIRE_TRUE( added.has_value() );
    SW_EXPECT_EQUAL( 1u, *added );
    SW_EXPECT_EQUAL( size_t( 4 ), model.getTreeRows()[kCombat]._listSkill.size() );
    SW_REQUIRE_TRUE( model.setSkillInteger( kCraft, *added, XMLFields::getFieldAttributeName( &SkillDef::_maxRank ), 5 ) );
    SW_REQUIRE_TRUE( model.setSkillText( kCraft, *added, XMLFields::getFieldAttributeName( &SkillDef::_name ), "Temper" ) );
    SW_EXPECT_EQUAL( 5, model.findSkill( kCraft, *added )->_maxRank );
    SW_EXPECT_EQUAL( string( "Temper" ), model.findSkill( kCraft, *added )->_name );
    SW_REQUIRE_TRUE( model.setSkillText( kCraft, *added, XMLFields::getFieldAttributeName( &SkillDef::_name ), "" ) );
    SW_EXPECT_TRUE( model.findSkill( kCraft, *added )->_name.empty() );
    SW_EXPECT_FALSE( model.addSkill( 9 ).has_value() );
}

SW_TEST_FILE_END()
